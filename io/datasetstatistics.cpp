#include "datasetstatistics.h"

#include "../core/project.h"

#include <QCoreApplication>

#include <algorithm>
#include <cmath>

namespace DatasetStatistics {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("DatasetStatistics", text);
}

double medianOf(QVector<double> values)
{
    if (values.isEmpty())
        return 0.0;
    const auto middle = values.begin() + values.size() / 2;
    std::nth_element(values.begin(), middle, values.end());
    return *middle;
}

void count(Bar *bar, int frame)
{
    ++bar->count;
    if (bar->frames.isEmpty() || bar->frames.last() != frame)
        bar->frames.append(frame);
}

// Buckets of a measure: `edges` are where each ends; the last one has no end.
class Buckets
{
public:
    Buckets(QVector<double> edges, const std::function<QString(double from, double to)> &name)
        : m_edges(std::move(edges))
    {
        double from = 0.0;
        for (double to : std::as_const(m_edges)) {
            Bar bar;
            bar.name = name(from, to);
            m_empty.append(bar);
            from = to;
        }
        Bar last;
        last.name = name(from, INFINITY);
        m_empty.append(last);
    }
    QVector<Bar> bars() const { return m_empty; }
    int indexOf(double value) const { return int(std::upper_bound(m_edges.begin(), m_edges.end(), value) - m_edges.begin()); }

private:
    QVector<double> m_edges;
    QVector<Bar> m_empty;
};

void mostFirst(QVector<Bar> *bars)
{
    std::stable_sort(bars->begin(), bars->end(), [](const Bar &a, const Bar &b) { return a.count > b.count; });
}

// The common ones by name; the rest together.
QVector<Bar> commonest(QMap<QString, Bar> all, int most)
{
    QVector<Bar> bars;
    for (auto it = all.begin(); it != all.end(); ++it) {
        it->name = it.key();
        bars.append(it.value());
    }
    mostFirst(&bars);
    if (bars.size() > most) {
        Bar others;
        others.name = tr("%1 others").arg(bars.size() - most + 1);
        for (qsizetype i = most - 1; i < bars.size(); ++i) {
            others.count += bars.at(i).count;
            others.frames += bars.at(i).frames;
        }
        std::sort(others.frames.begin(), others.frames.end());
        others.frames.erase(std::unique(others.frames.begin(), others.frames.end()), others.frames.end());
        bars.resize(most - 1);
        bars.append(others);
    }
    return bars;
}

QByteArray cell(const QString &text)
{
    QString out = text;
    return out.contains(QLatin1Char(',')) || out.contains(QLatin1Char('"'))
               ? ('"' + out.replace(QLatin1Char('"'), QStringLiteral("\"\"")) + '"').toUtf8()
               : out.toUtf8();
}

} // namespace

int Chart::total() const
{
    int sum = 0;
    for (const Bar &bar : bars)
        sum += bar.count;
    return sum;
}

const Chart *Result::chart(const QString &id) const
{
    for (const Chart &one : charts) {
        if (one.id == id)
            return &one;
    }
    return nullptr;
}

const ClassStatistics *Result::of(int labelId) const
{
    for (const ClassStatistics &one : classes) {
        if (one.labelId == labelId)
            return &one;
    }
    return nullptr;
}

Result compute(const Project &project, const QVector<int> &chosen, bool withLeftOut, const std::function<bool(int, int)> &progress)
{
    Result result;
    QVector<int> frames = chosen;
    if (frames.isEmpty()) {
        for (int frame = 0; frame < project.frameCount(); ++frame)
            frames.append(frame);
    }
    std::sort(frames.begin(), frames.end());

    const Buckets sizes({8, 16, 32, 64, 96, 128, 256, 512}, [](double from, double to) {
        return std::isinf(to) ? tr("%1 px and more").arg(from) : from == 0.0 ? tr("under %1 px").arg(to) : tr("%1 to %2 px").arg(from).arg(to);
    });
    const Buckets shapes({0.2, 0.5, 0.8, 1.25, 2.0, 5.0}, [](double from, double to) {
        if (to == 1.25)
            return tr("about square");
        if (to < 1.0)
            return tr("%1 times as tall as wide").arg(from == 0.0 ? tr("over 5") : from == 0.2 ? tr("2 to 5") : tr("up to 2"));
        return tr("%1 times as wide as tall").arg(std::isinf(to) ? tr("over 5") : to == 5.0 ? tr("2 to 5") : tr("up to 2"));
    });
    const Buckets perImage({1, 2, 3, 5, 10, 20, 50, 100}, [](double from, double to) {
        return std::isinf(to) ? tr("%1 and more").arg(from) : to - from == 1.0 ? QString::number(from) : tr("%1 to %2").arg(from).arg(to - 1);
    });
    const Buckets lengths({2, 10, 30, 100, 300, 1000}, [](double from, double to) {
        return std::isinf(to) ? tr("%1 frames and more").arg(from) : from == 0.0 ? tr("1 frame") : tr("%1 to %2 frames").arg(from).arg(to - 1);
    });

    QMap<int, ClassStatistics> byClass;
    QMap<int, QVector<double>> widths, heights, shares;
    QMap<int, QMap<QString, QMap<QString, Bar>>> fields;
    QVector<Bar> aspectBars = shapes.bars();
    QVector<Bar> imageBars = perImage.bars();
    QMap<QString, Bar> imageSizes, imageClasses, tags, parts, sources, states;
    QMap<QPair<int, int>, int> pairs;
    const auto fresh = [&](int labelId) {
        ClassStatistics one;
        one.labelId = labelId;
        one.sizes = sizes.bars();
        one.heat.fill(0, kHeat * kHeat);
        if (const LabelClass *label = project.labelSchema().findClass(labelId)) {
            one.name = label->name;
            one.color = label->color;
        } else {
            one.name = labelId < 0 ? tr("(no class)") : tr("(removed class)");
            one.color = QColor(Qt::gray);
        }
        return one;
    };
    result.all = fresh(-1);
    result.all.name = tr("All classes");
    static const char *const kParts[] = {QT_TRANSLATE_NOOP("DatasetStatistics", "training"), QT_TRANSLATE_NOOP("DatasetStatistics", "validation"),
                                         QT_TRANSLATE_NOOP("DatasetStatistics", "test")};
    static const char *const kSources[] = {QT_TRANSLATE_NOOP("DatasetStatistics", "drawn by hand"), QT_TRANSLATE_NOOP("DatasetStatistics", "tracked"),
                                           QT_TRANSLATE_NOOP("DatasetStatistics", "between keyframes"), QT_TRANSLATE_NOOP("DatasetStatistics", "found by a model")};
    static const char *const kStates[] = {QT_TRANSLATE_NOOP("DatasetStatistics", "not started"), QT_TRANSLATE_NOOP("DatasetStatistics", "in progress"),
                                          QT_TRANSLATE_NOOP("DatasetStatistics", "done"), QT_TRANSLATE_NOOP("DatasetStatistics", "skipped"),
                                          QT_TRANSLATE_NOOP("DatasetStatistics", "needs fixing"), QT_TRANSLATE_NOOP("DatasetStatistics", "checked")};
    const DatasetSplit &split = project.datasetSplit();
    result.hasParts = !split.isEmpty();

    for (int i = 0; i < frames.size(); ++i) {
        if (progress && i % 256 == 0 && !progress(i, int(frames.size())))
            return result;
        const int frame = frames.at(i);
        const FrameAnnotations &stored = project.annotationsAt(frame);
        if (stored.isLeftOut()) {
            ++result.leftOut;
            if (!withLeftOut)
                continue;
        }
        ++result.images;
        const QVector<AnnoShape> here = project.resolvedShapes(frame);
        const bool something = !here.isEmpty() || stored.hasContent();
        result.labelled += something ? 1 : 0;
        result.empty += !something && (stored.boxesComplete() || stored.isDone()) ? 1 : 0;
        const int state = int(stored.status()) == int(ReviewStatus::Unlabeled) && something ? int(ReviewStatus::InProgress) : int(stored.status());
        count(&states[tr(kStates[state])], frame);
        for (int id : stored.imageClasses()) {
            if (const LabelClass *one = project.imageClasses().schema.findClass(id)) {
                count(&imageClasses[one->name], frame);
                imageClasses[one->name].color = one->color;
            }
        }
        for (const QString &tag : stored.tags())
            count(&tags[tag], frame);
        const auto part = split.frames.constFind(frame);
        if (part != split.frames.constEnd())
            count(&parts[tr(kParts[int(part.value())])], frame);
        // Sizes of images without anything on them would mean opening each of them.
        const QSize size = something ? project.frameSize(frame) : stored.imageSize();
        if (size.isValid() && !size.isEmpty())
            count(&imageSizes[QStringLiteral("%1 x %2").arg(size.width()).arg(size.height())], frame);
        if (something || stored.boxesComplete())
            count(&imageBars[perImage.indexOf(double(here.size()))], frame);

        QVector<int> classesHere;
        for (const AnnoShape &shape : here) {
            auto found = byClass.find(shape.labelId());
            if (found == byClass.end())
                found = byClass.insert(shape.labelId(), fresh(shape.labelId()));
            if (!classesHere.contains(shape.labelId()))
                classesHere.append(shape.labelId());
            const QRectF box = shape.boundingRect();
            count(&sources[tr(kSources[int(shape.source())])], frame);
            for (ClassStatistics *one : {&found.value(), &result.all}) {
                ++one->objects;
                if (part != split.frames.constEnd())
                    ++one->parts[int(part.value())];
                if (one->frames.isEmpty() || one->frames.last() != frame)
                    one->frames.append(frame);
            }
            if (const LabelClass *label = project.labelSchema().findClass(shape.labelId())) {
                for (const ClassField &field : label->fields) {
                    const QVariant value = field.accepted(shape.attributes().value(field.name));
                    const QString text = !value.isValid()                          ? tr("(empty)")
                                         : field.kind == ClassField::Kind::YesNo ? (value.toBool() ? tr("yes") : tr("no"))
                                                                                 : value.toString();
                    count(&fields[label->id][field.name][text], frame);
                }
            }
            if (shape.type() == ShapeType::Keypoint || box.width() <= 0.0 || box.height() <= 0.0)
                continue;
            count(&aspectBars[shapes.indexOf(box.width() / box.height())], frame);
            const int bucket = sizes.indexOf(std::sqrt(box.width() * box.height()));
            for (ClassStatistics *one : {&found.value(), &result.all})
                count(&one->sizes[bucket], frame);
            for (int id : {shape.labelId(), -1000}) {
                widths[id].append(box.width());
                heights[id].append(box.height());
                if (!size.isEmpty())
                    shares[id].append(box.width() * box.height() / (double(size.width()) * size.height()));
            }
            if (size.isEmpty())
                continue;
            const int left = std::clamp(int(box.left() / size.width() * kHeat), 0, kHeat - 1);
            const int right = std::clamp(int(std::ceil(box.right() / size.width() * kHeat)) - 1, left, kHeat - 1);
            const int top = std::clamp(int(box.top() / size.height() * kHeat), 0, kHeat - 1);
            const int bottom = std::clamp(int(std::ceil(box.bottom() / size.height() * kHeat)) - 1, top, kHeat - 1);
            for (int y = top; y <= bottom; ++y) {
                for (int x = left; x <= right; ++x) {
                    ++found->heat[y * kHeat + x];
                    ++result.all.heat[y * kHeat + x];
                }
            }
        }
        for (int a : std::as_const(classesHere)) {
            for (int b : std::as_const(classesHere))
                ++pairs[{a, b}];
        }
    }

    QVector<Bar> lengthBars = lengths.bars();
    for (const AnnoTrack &track : project.tracks().tracks()) {
        ++result.tracks;
        if (byClass.contains(track.labelId()))
            ++byClass[track.labelId()].tracks;
        const int live = track.liveFrameCount();
        if (live > 0)
            count(&lengthBars[lengths.indexOf(live)], track.firstFrame());
    }
    result.all.tracks = result.tracks;
    result.objects = result.all.objects;

    const auto typical = [&](ClassStatistics *one, int id) {
        one->typicalWidth = medianOf(widths.value(id));
        one->typicalHeight = medianOf(heights.value(id));
        one->typicalShare = medianOf(shares.value(id));
    };
    typical(&result.all, -1000);
    for (auto it = byClass.begin(); it != byClass.end(); ++it) {
        typical(&it.value(), it.key());
        const QMap<QString, QMap<QString, Bar>> mine = fields.value(it.key());
        for (auto field = mine.constBegin(); field != mine.constEnd(); ++field)
            it->fields.insert(field.key(), commonest(field.value(), 12));
        result.classes.append(it.value());
    }
    std::stable_sort(result.classes.begin(), result.classes.end(),
                     [](const ClassStatistics &a, const ClassStatistics &b) { return a.objects > b.objects; });
    for (const ClassStatistics &a : std::as_const(result.classes)) {
        QVector<int> row;
        for (const ClassStatistics &b : std::as_const(result.classes))
            row.append(pairs.value({a.labelId, b.labelId}));
        result.together.append(row);
    }

    const auto chart = [&result](const char *id, const QString &title, const QString &note, const QVector<Bar> &bars, bool ordered) {
        const bool any = std::any_of(bars.begin(), bars.end(), [](const Bar &bar) { return bar.count > 0; });
        if (any)
            result.charts.append({QString::fromLatin1(id), title, note, bars, ordered});
    };
    QVector<Bar> classObjects, classImages;
    for (const ClassStatistics &one : std::as_const(result.classes)) {
        classObjects.append({one.name, one.objects, one.frames, one.color});
        classImages.append({one.name, int(one.frames.size()), one.frames, one.color});
    }
    // Classes that nobody has drawn yet are missing data too.
    for (const LabelClass &label : project.labelSchema().classes()) {
        if (!byClass.contains(label.id))
            classObjects.append({label.name, 0, {}, label.color});
    }
    mostFirst(&classImages);
    chart("class_objects", tr("Objects of each class"), tr("A class with few objects is learnt badly."), classObjects, false);
    chart("class_images", tr("Images with each class"), tr("Many objects on few images are worth less than they seem."), classImages, false);
    chart("object_sizes", tr("Size of the objects"), tr("The side of a square with the area of the box. Under 32 pixels an object counts as small."),
          result.all.sizes, true);
    chart("object_shapes", tr("Shape of the objects"), tr("The width of the box by its height."), aspectBars, true);
    chart("objects_per_image", tr("Objects on an image"), tr("Of images that are labelled, or marked as empty."), imageBars, true);
    chart("image_sizes", tr("Size of the images"), tr("Of images with something on them."), commonest(imageSizes, 10), false);
    if (result.hasParts)
        chart("parts", tr("Parts of the dataset"), tr("How the images were divided at the last export."), commonest(parts, 3), false);
    chart("image_classes", tr("Classes of whole images"), QString(), commonest(imageClasses, 30), false);
    chart("tags", tr("Tags"), QString(), commonest(tags, 30), false);
    chart("states", tr("State of the work"), QString(), commonest(states, 6), false);
    chart("sources", tr("Where the objects come from"), QString(), commonest(sources, 4), false);
    chart("track_lengths", tr("Length of the tracks"), QString(), lengthBars, true);
    result.finished = true;
    return result;
}

QByteArray toCsv(const Result &result)
{
    QByteArray out;
    out += "class,objects,images,training,validation,test,tracks,typical width,typical height,share of image\n";
    for (const ClassStatistics &one : result.classes) {
        out += cell(one.name) + ',' + QByteArray::number(one.objects) + ',' + QByteArray::number(one.frames.size());
        for (int part : one.parts)
            out += ',' + QByteArray::number(part);
        out += ',' + QByteArray::number(one.tracks) + ',' + QByteArray::number(one.typicalWidth, 'f', 1) + ','
               + QByteArray::number(one.typicalHeight, 'f', 1) + ',' + QByteArray::number(one.typicalShare, 'g', 4) + '\n';
    }
    for (const Chart &chart : result.charts) {
        out += '\n' + cell(chart.title) + ",count,images\n";
        for (const Bar &bar : chart.bars)
            out += cell(bar.name) + ',' + QByteArray::number(bar.count) + ',' + QByteArray::number(bar.frames.size()) + '\n';
    }
    if (!result.classes.isEmpty()) {
        out += '\n' + cell(tr("Images with both classes"));
        for (const ClassStatistics &one : result.classes)
            out += ',' + cell(one.name);
        out += '\n';
        for (int row = 0; row < result.classes.size(); ++row) {
            out += cell(result.classes.at(row).name);
            for (int n : result.together.at(row))
                out += ',' + QByteArray::number(n);
            out += '\n';
        }
    }
    return out;
}

} // namespace DatasetStatistics
