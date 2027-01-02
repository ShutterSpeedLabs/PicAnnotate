#include "detectionscores.h"

#include "cocorle.h"
#include "framenames.h"
#include "imageobjects.h"
#include "maskpolygons.h"

#include "../core/project.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QPainter>
#include <QPolygonF>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <array>
#include <cmath>

namespace DetectionScores {

namespace {

constexpr int kOverlaps = 10;           // 0.50, 0.55 ... 0.95
constexpr int kRecalls = 101;           // 0, 0.01 ... 1
constexpr int kMostPerImage = 100;      // of one class, as COCO does it

QString tr(const char *text)
{
    return QCoreApplication::translate("DetectionScores", text);
}

double areaOf(const QRectF &box)
{
    return std::max(0.0, box.width()) * std::max(0.0, box.height());
}

double areaOf(const QVector<QPointF> &ring)
{
    double twice = 0.0;
    for (qsizetype i = 0; i < ring.size(); ++i) {
        const QPointF &a = ring.at(i), &b = ring.at((i + 1) % ring.size());
        twice += a.x() * b.y() - a.y() * b.x();
    }
    return std::abs(twice) / 2.0;
}

QVector<QPointF> ringOf(const QRectF &box)
{
    return {box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft()};
}

struct Label
{
    QRectF box;
    QVector<QVector<QPointF>> parts;    // of its outline; empty for a box
    double area = 0.0;
    bool crowd = false;
    QString ref;
    int labelId = -1;
};

// The pixels of an outline within `area`, whose bits are packed for counting.
QImage pixelsOf(const QVector<QVector<QPointF>> &parts, const QRectF &box, const QRect &area)
{
    QImage mask(area.size(), QImage::Format_Grayscale8);
    mask.fill(0);
    QPainter p(&mask);
    p.translate(-area.topLeft());
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::white);
    for (const QVector<QPointF> &part : parts)
        p.drawPolygon(QPolygonF(part), Qt::OddEvenFill);
    if (parts.isEmpty())
        p.drawRect(box);
    return mask;
}

// COCO's rule for crowds: only the share of what was found counts, as nobody can say which
// of the crowd it is.
double overlapOf(const Found &found, const Label &label, bool byOutline)
{
    const QRectF both = found.box.intersected(label.box);
    if (both.width() <= 0.0 || both.height() <= 0.0)
        return 0.0;
    if (!byOutline || (found.outline.size() < 3 && label.parts.isEmpty())) {
        const double shared = areaOf(both);
        const double all = label.crowd ? areaOf(found.box) : areaOf(found.box) + areaOf(label.box) - shared;
        return all > 0.0 ? shared / all : 0.0;
    }
    const QRect area = found.box.united(label.box).toAlignedRect();
    if (area.width() > 8000 || area.height() > 8000)
        return 0.0;
    const QImage a = pixelsOf(found.outline.size() >= 3 ? QVector<QVector<QPointF>>{found.outline} : QVector<QVector<QPointF>>(), found.box, area);
    const QImage b = pixelsOf(label.parts, label.box, area);
    qint64 shared = 0, inFound = 0, inLabel = 0;
    for (int y = 0; y < area.height(); ++y) {
        const uchar *p = a.constScanLine(y);
        const uchar *q = b.constScanLine(y);
        for (int x = 0; x < area.width(); ++x) {
            inFound += p[x] ? 1 : 0;
            inLabel += q[x] ? 1 : 0;
            shared += p[x] && q[x] ? 1 : 0;
        }
    }
    const qint64 all = label.crowd ? inFound : inFound + inLabel - shared;
    return all > 0 ? double(shared) / double(all) : 0.0;
}

// One class on one image: what was found with the best score first, and how much of each
// label it covers.
struct Pairing
{
    QVector<const Found *> found;
    QVector<const Label *> labels;
    std::vector<double> overlaps;       // found x labels
    double at(qsizetype f, qsizetype l) const { return overlaps[size_t(f * labels.size() + l)]; }
};

struct Judged
{
    double score = 0.0;
    std::array<bool, kOverlaps> right{};
    std::array<bool, kOverlaps> ignored{};
};

struct AreaRange
{
    double least;
    double most;
    bool leavesOut(double area) const { return area < least || area > most; }
};

// 0.5 to 0.95, rounded as numpy's linspace does it.
double overlapStep(int t)
{
    return t == kOverlaps - 1 ? 0.95 : t * ((0.95 - 0.5) / (kOverlaps - 1)) + 0.5;
}

// As pycocotools' evaluateImg(): each found one takes the label it covers best that is still
// free; labels outside of the range and crowds neither help nor hurt.
int judge(const Pairing &pairing, const AreaRange &range, QVector<Judged> *out)
{
    const qsizetype labels = pairing.labels.size();
    const qsizetype found = std::min<qsizetype>(kMostPerImage, pairing.found.size());
    QVector<bool> skipped(labels);
    int counted = 0;
    for (qsizetype l = 0; l < labels; ++l) {
        skipped[l] = pairing.labels.at(l)->crowd || range.leavesOut(pairing.labels.at(l)->area);
        counted += skipped.at(l) ? 0 : 1;
    }
    // Those that count come first.
    QVector<qsizetype> order(labels);
    for (qsizetype l = 0; l < labels; ++l)
        order[l] = l;
    std::stable_sort(order.begin(), order.end(), [&](qsizetype a, qsizetype b) { return !skipped.at(a) && skipped.at(b); });
    const qsizetype first = out->size();
    for (qsizetype f = 0; f < found; ++f) {
        Judged one;
        one.score = pairing.found.at(f)->score;
        out->append(one);
    }
    for (int t = 0; t < kOverlaps; ++t) {
        QVector<bool> taken(labels, false);
        for (qsizetype f = 0; f < found; ++f) {
            double best = std::min(overlapStep(t), 1.0 - 1e-10);
            qsizetype match = -1;
            for (qsizetype l : std::as_const(order)) {
                if (taken.at(l) && !pairing.labels.at(l)->crowd)
                    continue;
                if (match >= 0 && !skipped.at(match) && skipped.at(l))
                    break;
                if (pairing.at(f, l) < best)
                    continue;
                best = pairing.at(f, l);
                match = l;
            }
            Judged &one = (*out)[first + f];
            if (match >= 0) {
                taken[match] = true;
                one.right[size_t(t)] = true;
                one.ignored[size_t(t)] = skipped.at(match);
            } else {
                const Found &what = *pairing.found.at(f);
                one.ignored[size_t(t)] = range.leavesOut(areaOf(what.box));
            }
        }
    }
    return counted;
}

// The area under precision by recall; -1 when there is no label.
double averagePrecision(const QVector<Judged> &sorted, int labels, int t, QVector<double> *curve = nullptr)
{
    if (labels == 0)
        return -1.0;
    std::vector<double> recall, precision;
    int right = 0, wrong = 0;
    for (const Judged &one : sorted) {
        if (one.ignored[size_t(t)])
            continue;
        (one.right[size_t(t)] ? right : wrong) += 1;
        recall.push_back(double(right) / labels);
        precision.push_back(double(right) / (right + wrong));
    }
    for (size_t i = precision.size(); i-- > 1;)
        precision[i - 1] = std::max(precision[i - 1], precision[i]);
    double sum = 0.0;
    for (int r = 0; r < kRecalls; ++r) {
        // Multiples of 0.01 and not hundredths: 7 * 0.01 is a hair more than 7 / 100, and
        // pycocotools takes the next step there. Our numbers are to be the same as everybody's.
        const auto at = std::lower_bound(recall.begin(), recall.end(), r == kRecalls - 1 ? 1.0 : r * 0.01);
        const double value = at == recall.end() ? 0.0 : precision[size_t(at - recall.begin())];
        sum += value;
        if (curve)
            curve->append(value);
    }
    return sum / kRecalls;
}

double meanOf(const QVector<double> &values)
{
    double sum = 0.0;
    int count = 0;
    for (double value : values) {
        if (value >= 0.0) {
            sum += value;
            ++count;
        }
    }
    return count > 0 ? sum / count : -1.0;
}

} // namespace

int Result::count(Mistake::Kind kind) const
{
    return int(std::count_if(mistakes.begin(), mistakes.end(), [kind](const Mistake &one) { return one.kind == kind; }));
}

const ClassScore *Result::of(int labelId) const
{
    for (const ClassScore &one : classes) {
        if (one.labelId == labelId)
            return &one;
    }
    return nullptr;
}

QHash<int, int> Result::mistakesByFrame() const
{
    QHash<int, int> out;
    for (const Mistake &one : mistakes)
        ++out[one.frame];
    return out;
}

Result compute(const Project &project, const QVector<Found> &found, const QList<int> &frames, const Options &options)
{
    Result result;
    result.frames = frames;
    result.images = int(frames.size());

    // ---- by image and class -----------------------------------------------------------
    QHash<int, QVector<Label>> labels;
    QHash<int, QVector<const Found *>> foundOn;
    QMap<int, int> labelledCount;
    const QSet<int> wanted(frames.begin(), frames.end());
    QSet<int> classes;
    for (int frame : frames) {
        QVector<Label> &here = labels[frame];
        QHash<QString, int> objectOf;
        for (const AnnoShape &shape : project.plainShapes(frame)) {
            if (shape.type() != ShapeType::Rect && shape.type() != ShapeType::Polygon)
                continue;
            if (!options.classes.isEmpty() && !options.classes.contains(shape.labelId())) {
                const LabelClass *label = project.labelSchema().findClass(shape.labelId());
                if (label && !result.notKnown.contains(label->name))
                    result.notKnown << label->name;
                continue;
            }
            Label label;
            // What a model for boxes learnt: all of the object, where its dataset says so.
            label.box = options.byOutline ? shape.boundingRect() : SkeletonBox::of(shape, project.frameSize(frame));
            if (label.box.width() <= 0.0 || label.box.height() <= 0.0)
                continue;
            label.labelId = shape.labelId();
            label.ref = shape.ref();
            label.crowd = shape.attributes().value(QLatin1String(ShapeAttribute::kCrowd)).toInt() == 1;
            if (options.byOutline && shape.type() == ShapeType::Polygon && shape.points().size() >= 3)
                label.parts = {shape.points()};
            label.area = label.parts.isEmpty() ? areaOf(label.box) : areaOf(label.parts.first());
            // The parts of one object are one label.
            const QString group = shape.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString();
            const QString key = QStringLiteral("%1 %2").arg(shape.labelId()).arg(group);
            if (!group.isEmpty() && objectOf.contains(key)) {
                Label &whole = here[objectOf.value(key)];
                if (options.byOutline) {
                    // Between a car's two halves is the pole, not the car. A half with only a
                    // box is that box.
                    if (whole.parts.isEmpty())
                        whole.parts = {ringOf(whole.box)};
                    whole.parts += label.parts.isEmpty() ? QVector<QVector<QPointF>>{ringOf(label.box)} : label.parts;
                    whole.area += label.area;
                }
                whole.box = whole.box.united(label.box);
                if (!options.byOutline)
                    whole.area = areaOf(whole.box);
                continue;
            }
            if (!group.isEmpty())
                objectOf.insert(key, int(here.size()));
            here.append(label);
            classes.insert(label.labelId);
            if (!label.crowd) {
                ++labelledCount[label.labelId];
                ++result.labelled;
            }
        }
    }
    for (const Found &one : found) {
        if (!wanted.contains(one.frame))
            continue;
        ++result.found;
        if (one.labelId < 0 || (!options.classes.isEmpty() && !options.classes.contains(one.labelId))) {
            ++result.unknown;
            continue;
        }
        foundOn[one.frame].append(&one);
        classes.insert(one.labelId);
    }
    for (auto it = foundOn.begin(); it != foundOn.end(); ++it)
        std::stable_sort(it->begin(), it->end(), [](const Found *a, const Found *b) { return a->score > b->score; });

    // ---- average precision, class by class -----------------------------------------------
    static const AreaRange ranges[] = {{0.0, 1e10}, {0.0, 32.0 * 32.0}, {32.0 * 32.0, 96.0 * 96.0}, {96.0 * 96.0, 1e10}};
    QVector<double> means[4];
    QVector<double> at50, at75;
    QList<int> ordered(classes.begin(), classes.end());
    std::sort(ordered.begin(), ordered.end(), [&](int a, int b) {
        return labelledCount.value(a) != labelledCount.value(b) ? labelledCount.value(a) > labelledCount.value(b) : a < b;
    });
    int done = 0;
    for (int labelId : std::as_const(ordered)) {
        ClassScore score;
        score.labelId = labelId;
        score.labelled = labelledCount.value(labelId);
        const LabelClass *label = project.labelSchema().findClass(labelId);
        score.name = label ? label->name : tr("(no class)");
        score.color = label ? label->color : QColor(Qt::gray);
        QVector<Judged> judged[4];
        int counted[4] = {0, 0, 0, 0};
        for (int frame : frames) {
            if (options.progress && ++done % 200 == 0 && !options.progress(done, int(ordered.size() * frames.size())))
                return result;
            Pairing pairing;
            const auto there = foundOn.constFind(frame);
            if (there != foundOn.constEnd()) {
                for (const Found *one : *there) {
                    if (one->labelId == labelId)
                        pairing.found.append(one);
                }
            }
            for (const Label &one : *labels.constFind(frame)) {
                if (one.labelId == labelId)
                    pairing.labels.append(&one);
            }
            if (pairing.found.isEmpty() && pairing.labels.isEmpty())
                continue;
            for (const Found *f : std::as_const(pairing.found)) {
                for (const Label *l : std::as_const(pairing.labels))
                    pairing.overlaps.push_back(overlapOf(*f, *l, options.byOutline));
            }
            for (int r = 0; r < 4; ++r)
                counted[r] += judge(pairing, ranges[r], &judged[r]);
        }
        for (int r = 0; r < 4; ++r) {
            std::stable_sort(judged[r].begin(), judged[r].end(), [](const Judged &a, const Judged &b) { return a.score > b.score; });
            QVector<double> overlaps;
            for (int t = 0; t < kOverlaps; ++t)
                overlaps.append(averagePrecision(judged[r], counted[r], t, r == 0 && t == 0 ? &score.precision : nullptr));
            means[r].append(overlaps);
            if (r == 0) {
                score.ap = meanOf(overlaps);
                score.ap50 = overlaps.at(0);
                score.ap75 = overlaps.at(5);
                at50.append(score.ap50);
                at75.append(score.ap75);
            }
        }
        // Where F1 is highest, with an overlap of a half.
        int right = 0, wrong = 0;
        for (qsizetype i = 0; i < judged[0].size(); ++i) {
            const Judged &one = judged[0].at(i);
            if (one.ignored[0])
                continue;
            (one.right[0] ? right : wrong) += 1;
            if (i + 1 < judged[0].size() && judged[0].at(i + 1).score == one.score)
                continue;
            const double f1 = 2.0 * right / std::max(1, right + wrong + counted[0]);
            if (f1 > score.bestF1) {
                score.bestF1 = f1;
                score.bestThreshold = one.score;
            }
        }
        result.classes.append(score);
    }
    result.ap = meanOf(means[0]);
    result.ap50 = meanOf(at50);
    result.ap75 = meanOf(at75);
    result.small = meanOf(means[1]);
    result.medium = meanOf(means[2]);
    result.large = meanOf(means[3]);

    // ---- one threshold for all: mistakes, and which class is taken for which ----------------
    QHash<int, int> place;
    for (int i = 0; i < result.classes.size(); ++i)
        place.insert(result.classes.at(i).labelId, i);
    const auto sweep = [&](double threshold, bool keep) {
        QVector<int> right(result.classes.size(), 0), wrong(result.classes.size(), 0), missed(result.classes.size(), 0);
        for (int frame : frames) {
            const QVector<Label> &here = *labels.constFind(frame);
            QVector<const Found *> there;
            for (const Found *one : foundOn.value(frame)) {
                if (one->score >= threshold)
                    there.append(one);
            }
            QVector<int> taker(here.size(), -1);
            QVector<bool> used(there.size(), false);
            const auto shared = [&](qsizetype f, qsizetype l) { return overlapOf(*there.at(f), here.at(l), options.byOutline); };
            // The right class first, then what lies there under another name.
            for (int turn = 0; turn < 2; ++turn) {
                for (qsizetype f = 0; f < there.size(); ++f) {
                    if (used.at(f))
                        continue;
                    double best = options.overlap;
                    qsizetype match = -1;
                    for (qsizetype l = 0; l < here.size(); ++l) {
                        if (taker.at(l) >= 0 || here.at(l).crowd || (turn == 0) != (here.at(l).labelId == there.at(f)->labelId))
                            continue;
                        const double covers = shared(f, l);
                        if (covers >= best) {
                            best = covers;
                            match = l;
                        }
                    }
                    if (match < 0)
                        continue;
                    taker[match] = int(f);
                    used[f] = true;
                    const int found = place.value(there.at(f)->labelId);
                    const int labelled = place.value(here.at(match).labelId);
                    if (turn == 0) {
                        ++right[found];
                        if (keep)
                            ++result.table[labelled][found];
                    } else {
                        ++wrong[found];
                        ++missed[labelled];
                        if (keep) {
                            ++result.table[labelled][found];
                            result.mistakes.append({Mistake::Kind::OtherClass, frame, here.at(match).ref, here.at(match).labelId, *there.at(f)});
                        }
                    }
                }
            }
            for (qsizetype f = 0; f < there.size(); ++f) {
                if (used.at(f))
                    continue;
                bool inCrowd = false;
                Mistake mistake{Mistake::Kind::NothingThere, frame, QString(), -1, *there.at(f)};
                double most = 0.1;
                for (qsizetype l = 0; l < here.size(); ++l) {
                    const double covers = shared(f, l);
                    if (here.at(l).crowd) {
                        inCrowd = inCrowd || (covers >= 0.5 && here.at(l).labelId == there.at(f)->labelId);
                    } else if (here.at(l).labelId == there.at(f)->labelId && covers > most) {
                        most = covers;
                        mistake.kind = taker.at(l) >= 0 ? Mistake::Kind::Doubled : Mistake::Kind::Place;
                        mistake.shape = here.at(l).ref;
                        mistake.labelId = here.at(l).labelId;
                    }
                }
                if (inCrowd)
                    continue;
                ++wrong[place.value(there.at(f)->labelId)];
                if (keep) {
                    ++result.table[result.classes.size()][place.value(there.at(f)->labelId)];
                    result.mistakes.append(mistake);
                }
            }
            for (qsizetype l = 0; l < here.size(); ++l) {
                if (taker.at(l) >= 0 || here.at(l).crowd)
                    continue;
                ++missed[place.value(here.at(l).labelId)];
                if (keep) {
                    ++result.table[place.value(here.at(l).labelId)][result.classes.size()];
                    result.mistakes.append({Mistake::Kind::Missed, frame, here.at(l).ref, here.at(l).labelId, {}});
                }
            }
        }
        double f1 = 0.0;
        int counted = 0;
        for (int i = 0; i < result.classes.size(); ++i) {
            if (keep) {
                result.classes[i].right = right.at(i);
                result.classes[i].wrong = wrong.at(i);
                result.classes[i].missed = missed.at(i);
            }
            if (result.classes.at(i).labelled == 0)
                continue;
            ++counted;
            f1 += 2.0 * right.at(i) / std::max(1, 2 * right.at(i) + wrong.at(i) + missed.at(i));
        }
        return counted > 0 ? f1 / counted : 0.0;
    };
    result.threshold = options.threshold;
    if (result.threshold < 0.0) {
        double best = -1.0;
        for (int step = 1; step < 20; ++step) {
            if (options.progress && !options.progress(step, 20))
                return result;
            const double f1 = sweep(step * 0.05, false);
            if (f1 > best + 1e-9) {
                best = f1;
                result.threshold = step * 0.05;
            }
        }
    }
    result.table.fill(QVector<int>(result.classes.size() + 1, 0), result.classes.size() + 1);
    sweep(result.threshold, true);
    std::stable_sort(result.mistakes.begin(), result.mistakes.end(), [](const Mistake &a, const Mistake &b) { return a.found.score > b.found.score; });
    result.finished = true;
    return result;
}

QVector<QPointF> joined(const QVector<QVector<QPointF>> &rings)
{
    if (rings.size() < 2)
        return rings.value(0);
    QVector<QPointF> line;
    const QPointF home = rings.first().value(0);
    for (const QVector<QPointF> &ring : rings) {
        if (ring.isEmpty())
            continue;
        line += ring;
        line << ring.first() << home;
    }
    return line;
}

namespace {

// Adds the complete images on which nothing was found, of the parts of the dataset that the
// results are about: with results for validation only, the training images are no misses.
void addEmptyOnes(const Project &project, QSet<int> *seen, const std::function<void(const QString &)> &say)
{
    const QHash<int, int> parts = [&project] {
        QHash<int, int> out;
        const DatasetSplit &split = project.datasetSplit();
        for (auto it = split.frames.constBegin(); it != split.frames.constEnd(); ++it)
            out.insert(it.key(), int(it.value()));
        return out;
    }();
    QSet<int> about;
    for (int frame : std::as_const(*seen))
        about.insert(parts.value(frame, -1));
    int added = 0;
    for (int frame = 0; frame < project.frameCount(); ++frame) {
        if (!seen->contains(frame) && about.contains(parts.value(frame, -1)) && project.annotationsAt(frame).boxesComplete()) {
            seen->insert(frame);
            ++added;
        }
    }
    if (added > 0)
        say(tr("%1 complete image(s) without any result count as images where nothing was found.").arg(added));
}

// The number at the end of the name of an image, as COCO names them: 139 of 000000000139.jpg.
qint64 numberIn(const QString &label)
{
    static const QRegularExpression atEnd(QStringLiteral("(\\d{1,18})$"));
    const QRegularExpressionMatch match = atEnd.match(QFileInfo(label).completeBaseName());
    return match.hasMatch() ? match.captured(1).toLongLong() : -1;
}

// Which images the numbers of a plain list mean. The exports here count the images from 1;
// the ids of a public dataset are mostly the numbers in the names of its files.
QHash<qint64, int> framesByNumber(const Project &project, const QJsonArray &list, const QStringList &labels, const std::function<void(const QString &)> &say)
{
    QSet<qint64> ids;
    for (const QJsonValue &value : list) {
        if (value["image_id"].isDouble())
            ids.insert(value["image_id"].toInteger());
    }
    QHash<qint64, int> counted, named;
    if (ids.isEmpty())
        return counted;
    for (qint64 id : std::as_const(ids)) {
        if (id >= 1 && id <= project.frameCount())
            counted.insert(id, int(id) - 1);
    }
    if (!project.isVideoSource()) {
        QSet<qint64> several;
        for (int frame = 0; frame < labels.size(); ++frame) {
            const qint64 number = numberIn(labels.at(frame));
            if (!ids.contains(number))
                continue;
            if (named.contains(number))
                several.insert(number);
            named.insert(number, frame);
        }
        for (qint64 number : std::as_const(several))
            named.remove(number);
    }
    const bool byName = named.size() > counted.size();
    const QHash<qint64, int> &chosen = byName ? named : counted;
    if (!chosen.isEmpty() && !named.isEmpty() && named != counted) {
        const qint64 one = *std::min_element(chosen.keyBegin(), chosen.keyEnd());
        const QString name = QFileInfo(labels.at(chosen.value(one))).fileName();
        say(byName ? tr("The numbers of images are taken from their names: %1 is %2.").arg(one).arg(name)
                   : tr("The images are counted as in an export of this project: %1 is %2.").arg(one).arg(name));
    }
    return chosen;
}

// The outline of a mask in runs, {"size": [height, width], "counts": ...}. Only the part of the
// image that it covers is made into pixels: a file may hold a hundred thousand of them.
QVector<QPointF> outlineOf(const QJsonObject &mask)
{
    const QJsonArray size = mask["size"].toArray();
    const qint64 height = size.at(0).toInt(), width = size.at(1).toInt();
    bool ok = false;
    const QVector<quint32> runs = CocoRle::decodeCounts(mask["counts"], &ok);
    if (!ok || height <= 0 || width <= 0 || height * width > 400000000)
        return {};
    // Down each column, one column after the other.
    qint64 left = width, right = -1, top = height, bottom = -1, at = 0;
    for (qsizetype i = 0; i < runs.size(); ++i) {
        const qint64 from = at;
        at += runs.at(i);
        if (at > height * width)
            return {};
        if (i % 2 == 0 || at == from)
            continue;
        const qint64 first = from / height, last = (at - 1) / height;
        left = std::min(left, first);
        right = std::max(right, last);
        top = std::min(top, first == last ? from % height : 0);
        bottom = std::max(bottom, first == last ? (at - 1) % height : height - 1);
    }
    if (right < left || bottom < top)
        return {};
    const int w = int(right - left + 1), h = int(bottom - top + 1);
    QByteArray pixels(qsizetype(w) * h, 0);
    at = 0;
    for (qsizetype i = 0; i < runs.size(); ++i) {
        const qint64 from = at;
        at += runs.at(i);
        for (qint64 k = from; i % 2 == 1 && k < at; ++k)
            pixels[qsizetype((k % height - top) * w + k / height - left)] = 1;
    }
    QVector<QVector<QPointF>> rings = MaskPolygons::ringsWithHoles(pixels, w, h, 0.0);
    for (QVector<QPointF> &ring : rings) {
        for (QPointF &point : ring)
            point += QPointF(left, top);
    }
    return joined(rings);
}

} // namespace

QVector<Found> read(const Project &project, const QString &path, QList<int> *frames, QString *error, QStringList *notes)
{
    QVector<Found> out;
    QSet<int> seen;
    QStringList labels;
    for (int frame = 0; frame < project.frameCount(); ++frame)
        labels << project.frameLabel(frame);
    const FrameNames names(labels);
    int strangers = 0;                 // names of no image here, or of several
    const auto frameOf = [&names](const QString &name) { return names.find(name, true); };
    const auto say = [notes](const QString &what) {
        if (notes)
            *notes << what;
    };
    // As this project's own exports number them.
    QHash<int, int> byIndex;
    for (const LabelClass &label : project.labelSchema().classes())
        byIndex.insert(label.exportIndex, label.id);
    const auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return QVector<Found>();
    };

    const QFileInfo info(path);
    if (info.isDir()) {
        const QDir dir(QFileInfo::exists(info.filePath() + QStringLiteral("/labels")) ? info.filePath() + QStringLiteral("/labels") : info.filePath());
        const QStringList files = dir.entryList({QStringLiteral("*.txt")}, QDir::Files);
        int scored = 0;
        for (const QString &name : files) {
            const int frame = frameOf(name);
            if (frame < 0) {
                ++strangers;
                continue;
            }
            QFile file(dir.filePath(name));
            if (!file.open(QIODevice::ReadOnly))
                continue;
            seen.insert(frame);
            const QSize size = project.frameSize(frame);
            while (!file.atEnd()) {
                const QList<QByteArray> parts = file.readLine().simplified().split(' ');
                if (parts.size() < 5)
                    continue;
                Found one;
                one.frame = frame;
                one.labelId = byIndex.value(parts.at(0).toInt(), -1);
                QVector<double> numbers;
                for (const QByteArray &part : parts.mid(1))
                    numbers.append(part.toDouble());
                // A box, or the points of an outline; an odd number ends with the score.
                const bool hasScore = numbers.size() % 2 == 1;
                one.score = hasScore ? numbers.takeLast() : 1.0;
                scored += hasScore ? 1 : 0;
                if (numbers.size() == 4) {
                    one.box = QRectF((numbers.at(0) - numbers.at(2) / 2) * size.width(), (numbers.at(1) - numbers.at(3) / 2) * size.height(),
                                     numbers.at(2) * size.width(), numbers.at(3) * size.height());
                } else {
                    for (qsizetype i = 0; i + 1 < numbers.size(); i += 2)
                        one.outline.append(QPointF(numbers.at(i) * size.width(), numbers.at(i + 1) * size.height()));
                    one.box = QPolygonF(one.outline).boundingRect();
                }
                out.append(one);
            }
        }
        if (seen.isEmpty())
            return fail(tr("No .txt file here belongs to an image of this project."));
        if (scored == 0 && !out.isEmpty())
            return fail(tr("These files have no scores. Let the program write them too, in Ultralytics with save_conf=True."));
        // An image where nothing was found often has no file.
        addEmptyOnes(project, &seen, say);
        if (strangers > 0)
            say(tr("%1 file(s) are left out, as they belong to no image of this project, or their name to several.").arg(strangers));
    } else {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return fail(tr("Could not read %1: %2").arg(path, file.errorString()));
        QJsonParseError problem;
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &problem);
        if (document.isNull())
            return fail(tr("This is no JSON file: %1").arg(problem.errorString()));
        const QJsonObject root = document.object();
        const QJsonArray list = document.isArray() ? document.array()
                                : root.contains("predictions") ? root["predictions"].toArray() : root["annotations"].toArray();
        QHash<qint64, int> imageFrames;
        for (const QJsonValue &image : root["images"].toArray()) {
            const int frame = image.isString() ? frameOf(image.toString()) : frameOf(image["file_name"].toString());
            if (frame < 0)
                continue;
            if (image.isObject())
                imageFrames.insert(image["id"].toInteger(), frame);
            seen.insert(frame);
        }
        const bool saysWhich = !seen.isEmpty();
        const QHash<qint64, int> numbered = imageFrames.isEmpty() ? framesByNumber(project, list, labels, say) : imageFrames;
        int badMasks = 0;
        QHash<int, int> categories;
        for (const QJsonValue &category : root["categories"].toArray()) {
            if (const LabelClass *label = project.labelSchema().findClassByAnyName(category["name"].toString()))
                categories.insert(category["id"].toInt(), label->id);
        }
        for (const QJsonValue &value : list) {
            Found one;
            if (value["image"].isString() || value["file_name"].isString())
                one.frame = frameOf(value["image"].isString() ? value["image"].toString() : value["file_name"].toString());
            else if (value["image_id"].isString())
                one.frame = frameOf(value["image_id"].toString());
            else
                one.frame = numbered.value(value["image_id"].toInteger(-1), -1);
            if (one.frame < 0) {
                ++strangers;
                continue;
            }
            const QString name = value["class"].isString() ? value["class"].toString() : value["category"].toString();
            if (!name.isEmpty()) {
                const LabelClass *label = project.labelSchema().findClassByAnyName(name);
                one.labelId = label ? label->id : -1;
            } else {
                const int category = value["category_id"].toInt(-1);
                one.labelId = categories.isEmpty() ? byIndex.value(category - 1, -1) : categories.value(category, -1);
            }
            const QJsonArray box = value["bbox"].toArray();
            one.box = QRectF(box.at(0).toDouble(), box.at(1).toDouble(), box.at(2).toDouble(), box.at(3).toDouble());
            if (value["segmentation"].isObject()) {
                one.outline = outlineOf(value["segmentation"].toObject());
                badMasks += one.outline.isEmpty() ? 1 : 0;
            } else {
                QVector<QVector<QPointF>> rings;
                for (const QJsonValue &part : value["segmentation"].toArray()) {
                    const QJsonArray numbers = part.toArray();
                    QVector<QPointF> ring;
                    for (qsizetype i = 0; i + 1 < numbers.size(); i += 2)
                        ring.append(QPointF(numbers.at(i).toDouble(), numbers.at(i + 1).toDouble()));
                    if (ring.size() >= 3)
                        rings.append(ring);
                }
                one.outline = joined(rings);
            }
            if (box.size() < 4 && one.outline.size() >= 3)
                one.box = QPolygonF(one.outline).boundingRect();
            one.score = value["score"].toDouble(1.0);
            if (one.box.width() <= 0 || one.box.height() <= 0)
                continue;
            seen.insert(one.frame);
            out.append(one);
        }
        if (seen.isEmpty())
            return fail(strangers > 0 ? tr("None of it is about an image of this project.")
                                      : tr("There are no results in this file. It should be a list with image_id, category_id, bbox and score."));
        // A plain list says nothing of the images on which nothing was found.
        if (!saysWhich)
            addEmptyOnes(project, &seen, say);
        if (strangers > 0)
            say(tr("%1 result(s) are left out, as they belong to no image of this project, or their name to several.").arg(strangers));
        if (badMasks > 0)
            say(tr("%1 mask(s) could not be read; their boxes are used.").arg(badMasks));
    }
    if (frames) {
        *frames = seen.values();
        std::sort(frames->begin(), frames->end());
    }
    return out;
}

QByteArray toCsv(const Result &r)
{
    const auto number = [](double value) { return value < 0.0 ? QByteArray() : QByteArray::number(value, 'f', 4); };
    const auto name = [](QString text) {
        return text.contains(QLatin1Char(',')) || text.contains(QLatin1Char('"'))
                   ? ('"' + text.replace(QLatin1Char('"'), QStringLiteral("\"\"")) + '"').toUtf8() : text.toUtf8();
    };
    QByteArray out = "class,labels,AP,AP50,AP75,precision,recall,right,wrong,missed,best threshold,best F1\n";
    for (const ClassScore &one : r.classes) {
        out += name(one.name) + ',' + QByteArray::number(one.labelled) + ',' + number(one.ap) + ',' + number(one.ap50) + ',' + number(one.ap75) + ','
               + number(one.precisionThere()) + ',' + number(one.recallThere()) + ',' + QByteArray::number(one.right) + ','
               + QByteArray::number(one.wrong) + ',' + QByteArray::number(one.missed) + ',' + number(one.bestThreshold) + ',' + number(one.bestF1) + '\n';
    }
    out += "all," + QByteArray::number(r.labelled) + ',' + number(r.ap) + ',' + number(r.ap50) + ',' + number(r.ap75) + '\n';
    out += "\nsmall,medium,large,threshold\n" + number(r.small) + ',' + number(r.medium) + ',' + number(r.large) + ',' + number(r.threshold) + '\n';
    out += "\nlabelled as / found as";
    for (const ClassScore &one : r.classes)
        out += ',' + name(one.name);
    out += "," + tr("nothing").toUtf8() + '\n';
    for (int row = 0; row < r.table.size(); ++row) {
        out += row < r.classes.size() ? name(r.classes.at(row).name) : tr("nothing").toUtf8();
        for (int n : r.table.at(row))
            out += ',' + QByteArray::number(n);
        out += '\n';
    }
    return out;
}

} // namespace DetectionScores
