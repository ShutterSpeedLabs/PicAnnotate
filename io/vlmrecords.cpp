#include "vlmrecords.h"

#include "../core/labelschema.h"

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
    return label ? label->name : QString();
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
    return boxFromPixels(shape.boundingRect(), imageSize);
}

QStringList classesInUse(const QVector<QVector<AnnoShape>> &shapesPerFrame,
                         const LabelSchema &schema)
{
    QSet<int> used;
    for (const QVector<AnnoShape> &shapes : shapesPerFrame) {
        for (const AnnoShape &shape : shapes)
            used.insert(shape.labelId());
    }
    QStringList names;
    for (const LabelClass &label : schema.classes()) {
        if (used.contains(label.id) && !names.contains(label.name))
            names.append(label.name);
    }
    return names;
}

QVector<Record> recordsForFrame(const QVector<AnnoShape> &shapes,
                                const QVector<ImageText> &texts, const LabelSchema &schema,
                                const QSize &imageSize, bool reviewedEmpty,
                                const QStringList &datasetClasses, const Options &options,
                                std::mt19937 &rng)
{
    QVector<Record> records;

    // ---- boxes, by class ------------------------------------------------------
    QVector<Object> boxed;
    QMap<QString, QVector<Object>> boxedByClass;
    for (const AnnoShape &shape : shapes) {
        const QString name = className(shape, schema);
        if (name.isEmpty() || !datasetClasses.contains(name))
            continue;
        if (const std::optional<Box> box = normalisedBox(shape, imageSize)) {
            Object object;
            object.label = name;
            object.box = *box;
            boxed.append(object);
            boxedByClass[name].append(object);
        }
    }
    sortObjects(&boxed);
    for (QVector<Object> &objects : boxedByClass)
        sortObjects(&objects);

    // A frame with shapes is taken as fully annotated, as detection datasets
    // usually are; one with none only counts as empty once marked done.
    const bool detectionKnown = !boxed.isEmpty() || (reviewedEmpty && shapes.isEmpty());

    if (options.detectAll && detectionKnown && !datasetClasses.isEmpty()) {
        Record record;
        record.task = Task::DetectAll;
        record.classes = datasetClasses;
        record.objects = boxed;
        records.append(record);
    }

    if (options.detectPerClass && detectionKnown) {
        QStringList absent;
        for (const QString &name : datasetClasses) {
            if (boxedByClass.contains(name)) {
                Record record;
                record.task = Task::DetectClass;
                record.classes = {name};
                record.objects = boxedByClass.value(name);
                records.append(record);
            } else {
                absent.append(name);
            }
        }
        std::shuffle(absent.begin(), absent.end(), rng);
        for (int i = 0; i < absent.size() && i < options.absentClassesPerImage; ++i) {
            Record record;
            record.task = Task::DetectClass;
            record.classes = {absent.at(i)};
            records.append(record);
        }
    }

    // ---- outlines ---------------------------------------------------------------
    if (options.segment && !imageSize.isEmpty()) {
        QMap<QString, QVector<Object>> byClass;
        for (const AnnoShape &shape : shapes) {
            if (shape.type() != ShapeType::Polygon || shape.points().size() < 3)
                continue;
            const QString name = className(shape, schema);
            const std::optional<Box> box = normalisedBox(shape, imageSize);
            if (name.isEmpty() || !box)
                continue;
            Object object;
            object.label = name;
            object.box = *box;
            for (const QPointF &p : shape.points()) {
                object.polygon.append(QPointF(clamp01(p.x() / imageSize.width()),
                                              clamp01(p.y() / imageSize.height())));
            }
            byClass[name].append(object);
        }
        for (auto it = byClass.begin(); it != byClass.end(); ++it) {
            Record record;
            record.task = Task::Segment;
            record.classes = {it.key()};
            record.objects = it.value();
            sortObjects(&record.objects);
            records.append(record);
        }
    }

    // ---- keypoints ----------------------------------------------------------------
    if (options.keypoints && !imageSize.isEmpty()) {
        QMap<QString, QVector<Object>> byClass;
        for (const AnnoShape &shape : shapes) {
            if (shape.type() != ShapeType::Skeleton && shape.type() != ShapeType::Keypoint)
                continue;
            const QString name = className(shape, schema);
            if (name.isEmpty())
                continue;
            Object object;
            object.label = name;
            const QVector<QPointF> points = shape.points();
            if (shape.type() == ShapeType::Keypoint) {
                if (points.isEmpty())
                    continue;
                object.hasBox = false;
                NamedPoint point;
                point.name = name;
                point.x = clamp01(points.first().x() / imageSize.width());
                point.y = clamp01(points.first().y() / imageSize.height());
                object.points.append(point);
            } else {
                const std::optional<Box> box = normalisedBox(shape, imageSize);
                if (!box)
                    continue;
                object.box = *box;
                const QStringList names = schema.templateForClass(shape.labelId()).pointNames;
                for (int i = 0; i < points.size(); ++i) {
                    const PointVisibility visibility = shape.visibilityAt(i);
                    if (visibility == PointVisibility::NotLabeled)
                        continue;
                    NamedPoint point;
                    point.name = i < names.size() ? names.at(i) : QStringLiteral("point%1").arg(i);
                    point.x = clamp01(points.at(i).x() / imageSize.width());
                    point.y = clamp01(points.at(i).y() / imageSize.height());
                    point.occluded = visibility == PointVisibility::Occluded;
                    object.points.append(point);
                }
            }
            byClass[name].append(object);
        }
        for (auto it = byClass.begin(); it != byClass.end(); ++it) {
            Record record;
            record.task = Task::Keypoints;
            record.classes = {it.key()};
            record.objects = it.value();
            sortObjects(&record.objects);
            records.append(record);
        }
    }

    // ---- text about the image ----------------------------------------------------------
    for (const ImageText &text : texts) {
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
            record.question = text.text.trimmed();
            record.text = text.answer.trimmed();
            break;
        case ImageText::Kind::Ocr:
            if (!options.ocr)
                continue;
            record.task = Task::Ocr;
            record.text = text.text.trimmed();
            break;
        }
        records.append(record);
    }

    // ---- text on shapes -------------------------------------------------------------------
    if (options.regionText) {
        QMap<QString, Record> byPhrase;   // one record per phrase, all its objects
        QStringList phraseOrder;
        Record words;
        words.task = Task::RegionText;
        for (const AnnoShape &shape : shapes) {
            const ShapeText &text = shape.text();
            if (text.isEmpty())
                continue;
            const std::optional<Box> box = normalisedBox(shape, imageSize);
            if (!box)
                continue;
            Object object;
            object.label = text.text.simplified();
            object.box = *box;
            if (text.kind == ShapeText::Kind::Words) {
                if (words.objects.isEmpty())
                    words.language = text.language;
                words.objects.append(object);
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
            byPhrase[object.label].objects.append(object);
        }
        for (const QString &phrase : std::as_const(phraseOrder)) {
            Record record = byPhrase.value(phrase);
            sortObjects(&record.objects);
            records.append(record);
        }
        if (!words.objects.isEmpty()) {
            sortObjects(&words.objects);
            records.append(words);
        }
    }

    return records;
}

QImage maskCrop64(const QVector<QPointF> &polygon, const Box &box, const QSize &imageSize)
{
    // The box in pixels, at least one pixel each way.
    const double x0 = box.xmin * imageSize.width();
    const double y0 = box.ymin * imageSize.height();
    const int w = std::max(1, int(std::ceil(box.xmax * imageSize.width() - x0)));
    const int h = std::max(1, int(std::ceil(box.ymax * imageSize.height() - y0)));

    QImage crop(w, h, QImage::Format_ARGB32_Premultiplied);
    crop.fill(Qt::black);
    QPainter painter(&crop);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    QPolygonF pixels;
    for (const QPointF &p : polygon)
        pixels.append(QPointF(p.x() * imageSize.width() - x0, p.y() * imageSize.height() - y0));
    painter.drawPolygon(pixels);
    painter.end();

    // Resized smoothly and thresholded again, so the 64x64 mask follows the
    // outline instead of a nearest-neighbour staircase.
    QImage small = crop.scaled(64, 64, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                       .convertToFormat(QImage::Format_Grayscale8);
    for (int y = 0; y < small.height(); ++y) {
        uchar *line = small.scanLine(y);
        for (int x = 0; x < small.width(); ++x)
            line[x] = line[x] >= 128 ? 255 : 0;
    }
    return small;
}

} // namespace Vlm
