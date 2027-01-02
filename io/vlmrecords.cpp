#include "vlmrecords.h"

#include "imageobjects.h"
#include "steadychance.h"

#include "../core/labelschema.h"

#include <QHash>
#include <QMap>
#include <QPainter>
#include <QPolygonF>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace Vlm {

namespace {

double clamp01(double v)
{
    return std::clamp(v, 0.0, 1.0);
}

bool objectBefore(const Object &a, const Object &b)
{
    // Top to bottom, then left to right: a fixed order the model can learn,
    // rather than the order the annotator happened to draw in.
    const double ya = a.hasBox ? a.box.ymin : (a.points.isEmpty() ? 0.0 : a.points.first().y);
    const double yb = b.hasBox ? b.box.ymin : (b.points.isEmpty() ? 0.0 : b.points.first().y);
    if (!qFuzzyCompare(ya + 1.0, yb + 1.0))
        return ya < yb;
    const double xa = a.hasBox ? a.box.xmin : (a.points.isEmpty() ? 0.0 : a.points.first().x);
    const double xb = b.hasBox ? b.box.xmin : (b.points.isEmpty() ? 0.0 : b.points.first().x);
    return xa < xb;
}

void sortObjects(QVector<Object> *objects)
{
    std::stable_sort(objects->begin(), objects->end(), objectBefore);
}

QString className(const AnnoShape &shape, const LabelSchema &schema)
{
    const LabelClass *label = schema.findClass(shape.labelId());
    return label ? label->trainingName() : QString();
}

std::optional<Box> boxFromPixels(const QRectF &rect, const QSize &size)
{
    if (size.isEmpty() || !rect.isValid())
        return std::nullopt;
    Box box;
    box.xmin = clamp01(rect.left() / size.width());
    box.xmax = clamp01(rect.right() / size.width());
    box.ymin = clamp01(rect.top() / size.height());
    box.ymax = clamp01(rect.bottom() / size.height());
    if (box.xmax <= box.xmin || box.ymax <= box.ymin)
        return std::nullopt;
    return box;
}

} // namespace

std::optional<Box> normalisedBox(const AnnoShape &shape, const QSize &imageSize)
{
    if (shape.type() == ShapeType::Keypoint)
        return std::nullopt;
    if (shape.type() == ShapeType::Skeleton) {
        // Only the points that were placed: an unlabelled joint sits wherever
        // the template put it and says nothing about the object's extent.
        QPolygonF placed;
        const QVector<QPointF> points = shape.points();
        for (int i = 0; i < points.size(); ++i) {
            if (shape.visibilityAt(i) != PointVisibility::NotLabeled)
                placed.append(points.at(i));
        }
        if (placed.size() < 2)
            return std::nullopt;
        return boxFromPixels(placed.boundingRect(), imageSize);
    }
    return boxFromPixels(SkeletonBox::of(shape, imageSize), imageSize);
}

DatasetClasses classesInUse(const QVector<QVector<AnnoShape>> &shapesPerFrame,
                            const LabelSchema &schema)
{
    QSet<int> used;
    QSet<int> outlined;
    for (const QVector<AnnoShape> &shapes : shapesPerFrame) {
        for (const AnnoShape &shape : shapes) {
            if (shape.type() != ShapeType::Keypoint)
                used.insert(shape.labelId());
            if (shape.type() == ShapeType::Polygon)
                outlined.insert(shape.labelId());
        }
    }
    // Two classes with one name in training are one class there.
    DatasetClasses names;
    for (const LabelClass &label : schema.classes()) {
        const QString name = label.trainingName();
        if (used.contains(label.id) && !names.boxed.contains(name))
            names.boxed.append(name);
        if (outlined.contains(label.id) && !names.outlined.contains(name))
            names.outlined.append(name);
    }
    return names;
}

QVector<Item> itemsOf(const Frame &frame, const LabelSchema &schema)
{
    QVector<Item> items;
    QHash<QString, int> byGroup;
    for (const AnnoShape &shape : frame.shapes) {
        Item item;
        item.object.label = className(shape, schema);
        if (item.object.label.isEmpty())
            continue;
        item.crowd = shape.attributes().value(QLatin1String(ShapeAttribute::kCrowd)).toInt() == 1;
        item.text = shape.text();
        const std::optional<Box> box = normalisedBox(shape, frame.imageSize);
        const QRectF bounds = shape.boundingRect();
        if (!box && (bounds.right() <= 0.0 || bounds.bottom() <= 0.0
                     || bounds.left() >= frame.imageSize.width()
                     || bounds.top() >= frame.imageSize.height())) {
            continue;   // outside the image, so there is nothing to see
        }
        item.object.hasBox = box.has_value();
        if (box)
            item.object.box = *box;

        const auto normalised = [&](const QPointF &p) {
            return QPointF(clamp01(p.x() / frame.imageSize.width()),
                           clamp01(p.y() / frame.imageSize.height()));
        };
        const QVector<QPointF> points = shape.points();
        if (shape.type() == ShapeType::Polygon && points.size() >= 3 && box) {
            QVector<QPointF> outline;
            for (const QPointF &p : points)
                outline.append(normalised(p));
            item.object.outlines.append(outline);
        } else if (shape.type() == ShapeType::Keypoint && !points.isEmpty()) {
            const QPointF p = normalised(points.first());
            item.object.points.append({item.object.label, p.y(), p.x(), false});
        } else if (shape.type() == ShapeType::Skeleton) {
            const QStringList names = schema.templateForClass(shape.labelId()).pointNames;
            for (int i = 0; i < points.size(); ++i) {
                const PointVisibility visibility = shape.visibilityAt(i);
                if (visibility == PointVisibility::NotLabeled)
                    continue;
                const QPointF p = normalised(points.at(i));
                item.object.points.append(
                    {i < names.size() ? names.at(i) : QStringLiteral("point%1").arg(i), p.y(),
                     p.x(), visibility == PointVisibility::Occluded});
            }
        }

        // Another part of an object seen already: one object, one box around
        // all of its parts.
        const QString group =
            shape.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString();
        if (!group.isEmpty()) {
            const QString key = QStringLiteral("%1/%2").arg(shape.labelId()).arg(group);
            const auto known = byGroup.constFind(key);
            if (known == byGroup.constEnd()) {
                byGroup.insert(key, int(items.size()));
            } else {
                Item &whole = items[known.value()];
                // An object is outlined only when all of its parts are.
                if (whole.object.outlines.isEmpty() || item.object.outlines.isEmpty())
                    whole.object.outlines.clear();
                else
                    whole.object.outlines += item.object.outlines;
                whole.object.points += item.object.points;
                if (item.object.hasBox) {
                    Box &all = whole.object.box;
                    const Box &part = item.object.box;
                    all = whole.object.hasBox
                              ? Box{std::min(all.ymin, part.ymin), std::min(all.xmin, part.xmin),
                                    std::max(all.ymax, part.ymax), std::max(all.xmax, part.xmax)}
                              : part;
                    whole.object.hasBox = true;
                }
                if (whole.text.isEmpty())
                    whole.text = item.text;
                continue;
            }
        }
        items.append(item);
    }
    return items;
}

namespace {

// The object with only what one task writes.
Object forDetection(const Item &item)
{
    Object object;
    object.label = item.object.label;
    object.box = item.object.box;
    return object;
}

} // namespace

QVector<Record> recordsForFrame(const Frame &frame, const LabelSchema &schema,
                                const DatasetClasses &dataset, const Options &options,
                                std::mt19937 &rng, LeftOut *leftOut)
{
    LeftOut ignored;
    LeftOut &out = leftOut ? *leftOut : ignored;
    const QStringList &datasetClasses = dataset.boxed;
    QVector<Record> records;
    if (frame.imageSize.isEmpty())
        return records;

    const QVector<Item> items = itemsOf(frame, schema);
    QMap<QString, QVector<Item>> byClass;
    for (const Item &item : items)
        byClass[item.object.label].append(item);

    const bool listsAnything = options.detectAll || options.detectPerClass || options.segment
                               || options.keypoints;
    if (!frame.boxesComplete && !items.isEmpty() && listsAnything)
        ++out.incompleteFrames;

    if (frame.boxesComplete) {
        // Classes this frame cannot give a full list of boxes for: part of them
        // is a crowd region, or a point, which has no box.
        QSet<QString> unsure;
        for (auto it = byClass.constBegin(); it != byClass.constEnd(); ++it) {
            const bool crowd = std::any_of(it->begin(), it->end(),
                                           [](const Item &item) { return item.crowd; });
            out.crowds += crowd ? 1 : 0;
            if (crowd || std::any_of(it->begin(), it->end(),
                                     [](const Item &item) { return !item.object.hasBox; })) {
                unsure.insert(it.key());
            }
        }
        const bool sureOfAll = std::none_of(datasetClasses.begin(), datasetClasses.end(),
                                            [&](const QString &name) { return unsure.contains(name); });

        // ---- boxes ------------------------------------------------------------
        if (options.detectAll && sureOfAll && !datasetClasses.isEmpty()) {
            Record record;
            record.task = Task::DetectAll;
            record.classes = datasetClasses;
            for (const Item &item : items) {
                if (item.object.hasBox && datasetClasses.contains(item.object.label))
                    record.objects.append(forDetection(item));
            }
            sortObjects(&record.objects);
            records.append(record);
        }

        if (options.detectPerClass) {
            QStringList absent;
            for (const QString &name : datasetClasses) {
                const auto here = byClass.constFind(name);
                if (here == byClass.constEnd()) {
                    absent.append(name);
                    continue;
                }
                if (unsure.contains(name))
                    continue;
                Record record;
                record.task = Task::DetectClass;
                record.classes = {name};
                for (const Item &item : *here)
                    record.objects.append(forDetection(item));
                sortObjects(&record.objects);
                records.append(record);
            }
            SteadyChance::shuffle(&absent, rng);
            for (int i = 0; i < absent.size() && i < options.absentClassesPerImage; ++i) {
                Record record;
                record.task = Task::DetectClass;
                record.classes = {absent.at(i)};
                records.append(record);
            }
        }

        // ---- outlines and keypoints, one class per prompt ---------------------
        const auto addClassRecords = [&](Task task, const auto &fits, int *mixed) {
            for (auto it = byClass.constBegin(); it != byClass.constEnd(); ++it) {
                const int fitting = int(std::count_if(it->begin(), it->end(), fits));
                if (fitting == 0)
                    continue;
                if (fitting < it->size()) {
                    ++*mixed;
                    continue;
                }
                if (std::any_of(it->begin(), it->end(), [](const Item &item) { return item.crowd; }))
                    continue;
                Record record;
                record.task = task;
                record.classes = {it.key()};
                for (const Item &item : *it) {
                    Object object = item.object;
                    if (task == Task::Segment)
                        object.points.clear();
                    else
                        object.outlines.clear();
                    record.objects.append(object);
                }
                sortObjects(&record.objects);
                records.append(record);
            }
        };
        if (options.segment) {
            addClassRecords(Task::Segment,
                            [](const Item &item) { return !item.object.outlines.isEmpty(); },
                            &out.mixedOutlines);
            // As for boxes: what "segment" answers when there is nothing.
            QStringList absent;
            for (const QString &name : dataset.outlined) {
                if (!byClass.contains(name))
                    absent.append(name);
            }
            SteadyChance::shuffle(&absent, rng);
            for (int i = 0; i < absent.size() && i < options.absentClassesPerImage; ++i) {
                Record record;
                record.task = Task::Segment;
                record.classes = {absent.at(i)};
                records.append(record);
            }
        }
        if (options.keypoints) {
            addClassRecords(Task::Keypoints,
                            [](const Item &item) { return !item.object.points.isEmpty(); },
                            &out.mixedPoints);
        }
    }

    // ---- text about the image ----------------------------------------------------------
    for (const ImageText &text : frame.texts) {
        if (text.isEmpty())
            continue;
        Record record;
        record.language = text.language.isEmpty() ? QStringLiteral("en") : text.language;
        switch (text.kind) {
        case ImageText::Kind::Caption:
            if (!options.captions)
                continue;
            record.task = Task::Caption;
            record.text = text.text.trimmed();
            break;
        case ImageText::Kind::Question:
            if (!options.questions)
                continue;
            record.task = Task::Question;
            record.question = text.text.simplified();   // a prompt is one line
            record.text = text.answer.trimmed();
            break;
        case ImageText::Kind::Ocr:
            if (!options.ocr)
                continue;
            record.task = Task::Ocr;
            record.text = text.text.trimmed();
            break;
        }
        if (text.origin.isDraft() && !options.unreviewedText) {
            ++out.unreviewedTexts;
            continue;
        }
        records.append(record);
    }

    // ---- text on shapes -------------------------------------------------------------------
    if (options.regionText || options.regionCaptions) {
        QMap<QString, Record> byPhrase;   // one record per phrase, all its objects
        QStringList phraseOrder;
        Record words;
        words.task = Task::RegionText;
        bool allWords = frame.boxesComplete;
        for (const Item &item : items) {
            const ShapeText &text = item.text;
            if (text.isEmpty() || !item.object.hasBox)
                continue;
            const bool isWords = text.kind == ShapeText::Kind::Words;
            if (text.origin.isDraft() && !options.unreviewedText) {
                ++out.unreviewedTexts;
                allWords = allWords && !isWords;   // the list would miss this one
                continue;
            }
            Object object = forDetection(item);
            object.label = text.text.simplified();
            if (isWords) {
                if (!options.regionText)
                    continue;
                if (words.objects.isEmpty())
                    words.language = text.language;
                words.objects.append(object);
                continue;
            }
            // The other way round: the box is given, and the phrase is the answer.
            if (options.regionCaptions) {
                Record record;
                record.task = Task::RegionCaption;
                record.region = object.box;
                record.text = object.label;
                record.language = text.language;
                records.append(record);
            }
            if (!options.regionText)
                continue;
            // "detect car" asks for every car. The same words as a phrase for
            // one of them would ask the same question with another answer.
            const bool isClass = std::any_of(
                datasetClasses.begin(), datasetClasses.end(), [&](const QString &name) {
                    return name.compare(object.label, Qt::CaseInsensitive) == 0;
                });
            if (isClass) {
                if (!out.phrasesLikeClasses.contains(object.label, Qt::CaseInsensitive))
                    out.phrasesLikeClasses.append(object.label);
                continue;
            }
            if (!byPhrase.contains(object.label)) {
                Record record;
                record.task = Task::Refer;
                record.phrase = object.label;
                record.language = text.language;
                byPhrase.insert(object.label, record);
                phraseOrder.append(object.label);
            }
            object.outlines = item.object.outlines;
            byPhrase[object.label].objects.append(object);
        }
        for (const QString &phrase : std::as_const(phraseOrder)) {
            Record record = byPhrase.value(phrase);
            sortObjects(&record.objects);
            const bool outlined = std::all_of(record.objects.begin(), record.objects.end(),
                                              [](const Object &o) { return !o.outlines.isEmpty(); });
            records.append(record);
            if (options.segment && outlined) {
                record.task = Task::ReferSegment;
                records.append(record);
            }
        }
        if (!words.objects.isEmpty() && allWords) {
            sortInReadingOrder(&words.objects);
            records.append(words);
        }
    }

    return records;
}

void sortInReadingOrder(QVector<Object> *words)
{
    struct Line
    {
        double centre = 0.0;   // means over its words
        double height = 0.0;
        QVector<Object> words;
    };
    const auto centreOf = [](const Object &word) { return (word.box.ymin + word.box.ymax) / 2.0; };

    QVector<Object> byCentre = *words;
    std::stable_sort(byCentre.begin(), byCentre.end(), [&](const Object &a, const Object &b) {
        return centreOf(a) < centreOf(b);
    });

    QVector<Line> lines;
    for (const Object &word : std::as_const(byCentre)) {
        const double centre = centreOf(word);
        const double height = word.box.ymax - word.box.ymin;
        // The nearest line whose middle this word covers, and the reverse, so
        // a tall sign beside small print does not swallow its lines.
        Line *best = nullptr;
        for (Line &line : lines) {
            const double distance = std::abs(centre - line.centre);
            if (distance < 0.5 * std::min(height, line.height)
                && (!best || distance < std::abs(centre - best->centre))) {
                best = &line;
            }
        }
        if (!best) {
            lines.append(Line());
            best = &lines.last();
        }
        const double n = best->words.size();
        best->centre = (best->centre * n + centre) / (n + 1.0);
        best->height = (best->height * n + height) / (n + 1.0);
        best->words.append(word);
    }
    std::stable_sort(lines.begin(), lines.end(),
                     [](const Line &a, const Line &b) { return a.centre < b.centre; });

    words->clear();
    for (Line &line : lines) {
        std::stable_sort(line.words.begin(), line.words.end(), [](const Object &a, const Object &b) {
            return a.box.xmin < b.box.xmin;
        });
        *words += line.words;
    }
}

QImage maskCrop64(const QVector<QVector<QPointF>> &outlines, const Box &box,
                  const QSize &imageSize)
{
    // The crop window as big_vision computes it for PaliGemma: each edge at
    // round(size * coordinate), halves to even, end exclusive. At least one
    // pixel each way.
    const int x0 = int(std::nearbyint(box.xmin * imageSize.width()));
    const int y0 = int(std::nearbyint(box.ymin * imageSize.height()));
    const int w = std::max(1, int(std::nearbyint(box.xmax * imageSize.width())) - x0);
    const int h = std::max(1, int(std::nearbyint(box.ymax * imageSize.height())) - y0);

    QImage crop(w, h, QImage::Format_ARGB32_Premultiplied);
    crop.fill(Qt::black);
    QPainter painter(&crop);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    for (const QVector<QPointF> &outline : outlines) {
        QPolygonF pixels;
        for (const QPointF &p : outline)
            pixels.append(QPointF(p.x() * imageSize.width() - x0, p.y() * imageSize.height() - y0));
        painter.drawPolygon(pixels);
    }
    painter.end();

    // Smooth (antialiased) resize, kept soft: big_vision feeds the encoder the
    // filtered values, not a re-thresholded mask.
    return crop.scaled(64, 64, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
        .convertToFormat(QImage::Format_Grayscale8);
}

} // namespace Vlm
