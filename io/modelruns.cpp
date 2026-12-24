#include "modelruns.h"

#include "../core/project.h"
#include "../core/fileio.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

#include <algorithm>

namespace {

constexpr quint32 kMagic = 0x50415255;   // "PARU"
constexpr quint32 kVersion = 1;

QString folderOf(const Project &project)
{
    const QString key = QFileInfo(project.sourcePath()).absoluteFilePath();
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/scores/")
           + QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex());
}

QString nameOf(const Project &project, int frame)
{
    return project.isVideoSource() ? QString::number(frame) : project.frameLabel(frame);
}

// Images and classes by name: both may have moved since.
bool readRun(const Project &project, const QString &path, bool whole, ModelRun *run)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    QDataStream in(&file);
    in.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0, version = 0;
    in >> magic >> version;
    if (magic != kMagic || version != kVersion)
        return false;
    QStringList classes, known, images;
    in >> run->name >> run->when >> run->outlines >> classes >> known >> images;
    run->id = QFileInfo(path).completeBaseName();
    for (const QString &name : std::as_const(known)) {
        if (const LabelClass *label = project.labelSchema().findClassByAnyName(name))
            run->known.insert(label->id);
    }
    QHash<QString, int> frameOf;
    for (int frame = 0; frame < project.frameCount(); ++frame)
        frameOf.insert(nameOf(project, frame), frame);
    QVector<int> frames;
    for (const QString &name : std::as_const(images)) {
        frames.append(frameOf.value(name, -1));
        if (frames.last() >= 0)
            run->frames.append(frames.last());
    }
    if (!whole)
        return in.status() == QDataStream::Ok;
    QVector<int> labels;
    for (const QString &name : std::as_const(classes)) {
        const LabelClass *label = project.labelSchema().findClassByAnyName(name);
        labels.append(label ? label->id : -1);
    }
    qint32 count = 0;
    in >> count;
    for (qint32 i = 0; i < count && in.status() == QDataStream::Ok; ++i) {
        qint32 image = -1, label = -1;
        DetectionScores::Found one;
        in >> image >> label >> one.box >> one.outline >> one.score;
        one.frame = frames.value(image, -1);
        one.labelId = labels.value(label, -1);
        if (one.frame >= 0)
            run->found.append(one);
    }
    std::sort(run->frames.begin(), run->frames.end());
    return in.status() == QDataStream::Ok;
}

} // namespace

QVector<ModelRun> ModelRuns::list(const Project &project)
{
    QVector<ModelRun> runs;
    const QDir folder(folderOf(project));
    for (const QFileInfo &file : folder.entryInfoList({QStringLiteral("*.run")}, QDir::Files)) {
        ModelRun run;
        if (readRun(project, file.filePath(), false, &run))
            runs.append(run);
    }
    std::sort(runs.begin(), runs.end(), [](const ModelRun &a, const ModelRun &b) { return a.when > b.when; });
    return runs;
}

ModelRun ModelRuns::load(const Project &project, const QString &id)
{
    ModelRun run;
    // Only what save() gives as a name: it comes from agents too.
    if (id.isEmpty() || !std::all_of(id.begin(), id.end(), [](QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('-'); }))
        return run;
    return readRun(project, folderOf(project) + QLatin1Char('/') + id + QStringLiteral(".run"), true, &run) ? run : ModelRun();
}

bool ModelRuns::save(const Project &project, ModelRun *run)
{
    const QString folder = folderOf(project);
    if (!FileIO::makePath(folder))
        return false;
    if (run->id.isEmpty())
        run->id = QUuid::createUuid().toString(QUuid::WithoutBraces).left(13);
    if (!run->when.isValid())
        run->when = QDateTime::currentDateTime();
    QSaveFile file(folder + QLatin1Char('/') + run->id + QStringLiteral(".run"));
    if (!file.open(QIODevice::WriteOnly))
        return false;
    QStringList classes, known, images;
    QHash<int, int> labelAt, imageAt;
    for (const LabelClass &label : project.labelSchema().classes()) {
        labelAt.insert(label.id, int(classes.size()));
        classes << label.name;
        if (run->known.contains(label.id))
            known << label.name;
    }
    for (int frame : std::as_const(run->frames)) {
        imageAt.insert(frame, int(images.size()));
        images << nameOf(project, frame);
    }
    QDataStream out(&file);
    out.setVersion(QDataStream::Qt_6_0);
    out << kMagic << kVersion << run->name << run->when << run->outlines << classes << known << images << qint32(run->found.size());
    for (const DetectionScores::Found &one : std::as_const(run->found))
        out << qint32(imageAt.value(one.frame, -1)) << qint32(labelAt.value(one.labelId, -1)) << one.box << one.outline << one.score;
    return out.status() == QDataStream::Ok && file.commit();
}

void ModelRuns::remove(const Project &project, const QString &id)
{
    if (!load(project, id).id.isEmpty())
        QFile::remove(folderOf(project) + QLatin1Char('/') + id + QStringLiteral(".run"));
}

QVector<DetectionScores::Found> ModelRuns::foundIn(const Project &project, int frame, const QVector<Prediction> &predictions)
{
    QVector<DetectionScores::Found> out;
    out.reserve(predictions.size());
    for (const Prediction &one : predictions) {
        DetectionScores::Found found;
        found.frame = frame;
        found.box = one.box;
        if (one.hasPolygon())
            found.outline = one.points;
        found.score = double(one.score);
        const LabelClass *label = project.labelSchema().findClassByAnyName(one.modelClassName);
        found.labelId = one.labelId >= 0 ? one.labelId : label ? label->id : -1;
        out.append(found);
    }
    return out;
}

ModelRun ModelRuns::fromPredictions(const Project &project, const ProjectPredictions &predictions, const QString &name)
{
    ModelRun run;
    run.name = name;
    run.when = QDateTime::currentDateTime();
    QSet<int> frames;
    for (auto it = predictions.frames.constBegin(); it != predictions.frames.constEnd(); ++it) {
        frames.insert(it.key());
        run.found += foundIn(project, it.key(), it.value());
    }
    for (const QSet<int> &looked : predictions.lookedAt)
        frames += looked;
    run.outlines = std::any_of(run.found.cbegin(), run.found.cend(), [](const DetectionScores::Found &one) { return one.outline.size() >= 3; });
    run.frames = frames.values();
    std::sort(run.frames.begin(), run.frames.end());
    return run;
}
