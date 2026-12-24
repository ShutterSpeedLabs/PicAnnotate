#include "labelcomparison.h"

#include "../core/project.h"
#include "../io/datasetdetector.h"
#include "../io/datasetimporter.h"
#include "../io/formatregistry.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QMap>

#include <algorithm>
#include <climits>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("LabelComparison", text);
}

double overlap(const QRectF &a, const QRectF &b)
{
    const QRectF both = a.intersected(b);
    if (both.width() <= 0.0 || both.height() <= 0.0)
        return 0.0;
    const double shared = both.width() * both.height();
    return shared / (a.width() * a.height() + b.width() * b.height() - shared);
}

// The same images again, without labels.
bool openSame(const Project &mine, Project *theirs, QString *error)
{
    if (mine.isVideoSource())
        return theirs->openVideo(mine.sourcePath(), error);
    QStringList names;
    for (int frame = 0; frame < mine.frameCount(); ++frame)
        names << mine.frameLabel(frame);
    const QFileInfo source(mine.sourcePath());
    return theirs->openImageList(source.isDir() ? source.filePath() : source.absolutePath(), names, error);
}

// What a point or a line covers is nothing; so that they can be compared too, they get a
// little room around them.
QRectF roomOf(const AnnoShape &shape)
{
    QRectF box = shape.boundingRect();
    const double least = 6.0;
    if (box.width() < least)
        box.adjust(-(least - box.width()) / 2, 0, (least - box.width()) / 2, 0);
    if (box.height() < least)
        box.adjust(0, -(least - box.height()) / 2, 0, (least - box.height()) / 2);
    return box;
}

} // namespace

bool LabelComparison::read(const Project &mine, const QString &path, Project *theirs, QString *error, const std::function<bool(int, int)> &progress)
{
    if (Project::isProjectFile(path)) {
        const ProjectLoadResult loaded = theirs->loadProject(path, mine.sourcePath());
        if (!loaded.ok) {
            *error = loaded.error;
            return false;
        }
        return true;
    }
    if (!openSame(mine, theirs, error))
        return false;
    const QFileInfo info(path);
    const DatasetDetector::Result found = DatasetDetector::detect(info.isFile() ? info.absolutePath() : path, {}, 0);
    if (!found.scan || !found.hasLabels()) {
        *error = tr("No labels of a type PicAnnotate can read were found in %1.").arg(QDir::toNativeSeparators(path));
        return false;
    }
    int chosen = 0;
    if (info.isFile()) {
        const QString file = QDir(found.scan->root()).relativeFilePath(info.absoluteFilePath());
        for (int i = 0; i < found.sources.size(); ++i) {
            if (found.sources.at(i).files.contains(file))
                chosen = i;
        }
    }
    const DatasetSource &source = found.sources.at(chosen);
    ImportOptions options = DatasetDetector::optionsFor(found, source);
    options.progress = progress;
    ImportedDataset dataset;
    const IoReport report = FormatRegistry::formatById(source.formatId)->importDataset(options, &dataset);
    if (!report.ok) {
        *error = report.error;
        return false;
    }
    if (DatasetImporter::opensNewSource(*theirs, dataset)) {
        *error = tr("These labels are not about the images that are open.");
        return false;
    }
    const IoReport applied = DatasetImporter::apply(*theirs, dataset, true, true);
    if (!applied.ok)
        *error = applied.error;
    return applied.ok;
}

LabelComparison::Result LabelComparison::compare(const Project &mine, const Project &theirs, const Options &options)
{
    Result result;
    // Theirs in my classes, by name; those I do not have get numbers of their own.
    QHash<int, int> asMine;
    QHash<int, QString> strangers;
    int next = -10;
    for (const LabelClass &label : theirs.labelSchema().classes()) {
        const LabelClass *own = mine.labelSchema().findClassByAnyName(label.name);
        asMine.insert(label.id, own ? own->id : next);
        if (!own)
            strangers.insert(next--, label.name);
    }
    QHash<QString, int> theirFrame;
    for (int frame = 0; frame < theirs.frameCount(); ++frame)
        theirFrame.insert(theirs.frameLabel(frame), frame);

    QMap<int, ClassAgreement> classes;
    QHash<QPair<int, int>, int> together;
    double fits = 0.0;
    int both = 0;
    for (int frame = 0; frame < mine.frameCount(); ++frame) {
        if (options.progress && frame % 100 == 0 && !options.progress(frame, mine.frameCount()))
            return result;
        const int other = mine.isVideoSource() ? frame : theirFrame.value(mine.frameLabel(frame), -1);
        if (other < 0 || other >= theirs.frameCount())
            continue;
        const QVector<AnnoShape> a = mine.resolvedShapes(frame);
        const QVector<AnnoShape> b = theirs.resolvedShapes(other);
        // Without labels on one side: nothing there, or nobody came to it yet? Only an
        // image that is marked as complete says so.
        const bool doneHere = !a.isEmpty() || mine.annotationsAt(frame).boxesComplete();
        const bool doneThere = !b.isEmpty() || theirs.annotationsAt(other).boxesComplete();
        if (options.everyImage ? !doneHere && !doneThere : !doneHere || !doneThere) {
            result.onlyOne += doneHere != doneThere ? 1 : 0;
            continue;
        }
        ++result.images;
        const qsizetype before = result.differences.size();
        QVector<int> partner(a.size(), -1);
        QVector<bool> used(b.size(), false);
        struct Pair
        {
            double fits;
            int i, k;
        };
        QVector<Pair> pairs;
        for (int i = 0; i < a.size(); ++i) {
            for (int k = 0; k < b.size(); ++k) {
                const double covers = overlap(roomOf(a.at(i)), roomOf(b.at(k)));
                if (covers >= options.sameObject)
                    pairs.append({covers + (asMine.value(b.at(k).labelId(), -1) == a.at(i).labelId() ? 0.2 : 0.0), i, k});
            }
        }
        std::stable_sort(pairs.begin(), pairs.end(), [](const Pair &x, const Pair &y) { return x.fits > y.fits; });
        for (const Pair &pair : std::as_const(pairs)) {
            if (partner.at(pair.i) < 0 && !used.at(pair.k)) {
                partner[pair.i] = pair.k;
                used[pair.k] = true;
            }
        }
        const auto name = [&](int labelId) {
            const LabelClass *label = mine.labelSchema().findClass(labelId);
            return label ? label->name : strangers.value(labelId, tr("(no class)"));
        };
        const auto seenBy = [&](const AnnoShape &shape) {
            Prediction one;
            one.type = shape.type() == ShapeType::Polygon || shape.type() == ShapeType::Ellipse ? ShapeType::Polygon : ShapeType::Rect;
            one.box = shape.boundingRect();
            one.points = one.type == ShapeType::Polygon ? shape.outline() : QVector<QPointF>{one.box.topLeft(), one.box.bottomRight()};
            one.score = 1.0f;
            one.modelClassName = name(asMine.value(shape.labelId(), -1));
            return one;
        };
        for (int i = 0; i < a.size(); ++i) {
            const int own = a.at(i).labelId();
            LabelMistake difference;
            difference.frame = frame;
            difference.shape = a.at(i).ref();
            difference.labelId = own;
            if (partner.at(i) < 0) {
                ++classes[own].onlyMine;
                ++together[{own, INT_MIN}];
                difference.kind = LabelMistake::Kind::NothingThere;
                difference.likely = 0.5;
                result.differences.append(difference);
                continue;
            }
            const AnnoShape &them = b.at(partner.at(i));
            const int their = asMine.value(them.labelId(), -1);
            ++together[{own, their}];
            const double covers = overlap(roomOf(a.at(i)), roomOf(them));
            difference.found = seenBy(them);
            difference.theirs = them;
            if (their != own) {
                ++classes[own].otherClass;
                ++classes[their].otherClass;
                difference.kind = LabelMistake::Kind::OtherClass;
                difference.likely = 1.0;
                result.differences.append(difference);
                continue;
            }
            ++classes[own].both;
            classes[own].fits += covers;
            fits += covers;
            ++both;
            if (covers < options.fitsBadly) {
                difference.kind = LabelMistake::Kind::Loose;
                difference.likely = 0.4 * (1.0 - covers);
                result.differences.append(difference);
            }
        }
        for (int k = 0; k < b.size(); ++k) {
            if (used.at(k))
                continue;
            const int their = asMine.value(b.at(k).labelId(), -1);
            ++classes[their].onlyTheirs;
            ++together[{INT_MIN, their}];
            LabelMistake difference;
            difference.kind = LabelMistake::Kind::Missing;
            difference.frame = frame;
            difference.labelId = their;
            difference.found = seenBy(b.at(k));
            difference.theirs = b.at(k);
            difference.likely = 0.6;
            result.differences.append(difference);
        }
        result.same += result.differences.size() == before ? 1 : 0;
    }

    int all = 0;
    for (auto it = classes.begin(); it != classes.end(); ++it) {
        it->labelId = it.key();
        const LabelClass *label = mine.labelSchema().findClass(it.key());
        it->name = label ? label->name : strangers.value(it.key(), tr("(no class)"));
        it->color = label ? label->color : QColor(Qt::gray);
        it->fits = it->both > 0 ? it->fits / it->both : 0.0;
        all += 2 * it->both + it->onlyMine + it->onlyTheirs + it->otherClass;
        result.classes.append(*it);
    }
    std::stable_sort(result.classes.begin(), result.classes.end(), [](const ClassAgreement &x, const ClassAgreement &y) {
        return x.both + x.otherClass + x.onlyMine + x.onlyTheirs > y.both + y.otherClass + y.onlyMine + y.onlyTheirs;
    });
    result.agreement = all > 0 ? 2.0 * both / all : 1.0;
    result.fits = both > 0 ? fits / both : 0.0;

    const int n = int(result.classes.size());
    QHash<int, int> place;
    for (int i = 0; i < n; ++i)
        place.insert(result.classes.at(i).labelId, i);
    place.insert(INT_MIN, n);
    result.table.fill(QVector<int>(n + 1, 0), n + 1);
    for (auto it = together.constBegin(); it != together.constEnd(); ++it)
        result.table[place.value(it.key().first)][place.value(it.key().second)] += it.value();
    double paired = 0.0, right = 0.0, chance = 0.0;
    for (int i = 0; i < n; ++i) {
        for (int k = 0; k < n; ++k)
            paired += result.table.at(i).at(k);
        right += result.table.at(i).at(i);
    }
    for (int i = 0; i < n && paired > 0; ++i) {
        double row = 0.0, column = 0.0;
        for (int k = 0; k < n; ++k) {
            row += result.table.at(i).at(k);
            column += result.table.at(k).at(i);
        }
        chance += row / paired * (column / paired);
    }
    if (paired > 0)
        result.kappa = chance < 1.0 - 1e-9 ? (right / paired - chance) / (1.0 - chance) : 1.0;
    std::stable_sort(result.differences.begin(), result.differences.end(), [](const LabelMistake &x, const LabelMistake &y) { return x.likely > y.likely; });
    return result;
}
