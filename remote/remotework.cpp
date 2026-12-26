#include "remotework.h"

#include "remotedisk.h"
#include "workplace.h"

#include "../core/project.h"
#include "../io/datasetformat.h"

#include <QDeadlineTimer>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>

#include <atomic>

namespace {

QualityCheck::Measures asked(const char *op, const QString &path)
{
    QualityCheck::Measures none;
    none.unanswered = true;
    RemoteLink *link = WorkPlace::linkTo(RemoteDisk::computerOf(path));
    if (!link)
        return none;
    // After a break the line comes back by itself; a run over thousands of images waits.
    const QDeadlineTimer until(RemoteWork::s_patienceMs);
    do {
        const RemoteAnswer answer = link->call({{"op", QLatin1String(op)}, {"path", RemoteDisk::nativeOf(path)}}, {}, 120000);
        if (answer.ok)
            return QualityCheck::unpacked(answer.parts.value(0));
        const bool gone = answer.code == QLatin1String("gone") || answer.code == QLatin1String("late") || answer.code == QLatin1String("closing");
        if (!gone && link->state() == RemoteLink::State::Ready)
            return {};      // it was looked at there, and could not be opened
        if (answer.code != QLatin1String("gone") || link->about().isEmpty())
            break;
        QThread::msleep(500);
    } while (!until.hasExpired());
    return none;
}

} // namespace

int RemoteWork::s_patienceMs = 90000;

QualityCheck::Measures RemoteWork::measure(const QString &path)
{
    return asked("image.measure", path);
}

ImageLikeness RemoteWork::likeness(const QString &path)
{
    return asked("image.like", path).like;
}

QJsonObject RemoteWork::fromOptions(const ExportOptions &o)
{
    return {{"empty", int(o.emptyFrames)}, {"texts", o.includeTextFrames}, {"val", o.valSplit}, {"test", o.testSplit}, {"seed", double(o.splitSeed)}, {"new_split", o.newSplit},
            {"shares", o.keepClassShares}, {"nth", o.everyNth}, {"leave_out", o.leaveOutNeedsFix}, {"checked", o.onlyChecked}, {"task", int(o.task)}};
}

ExportOptions RemoteWork::optionsFrom(const QJsonObject &json)
{
    ExportOptions o;
    o.emptyFrames = ExportOptions::EmptyFrames(std::clamp(json[QStringLiteral("empty")].toInt(), 0, 2));
    o.includeTextFrames = json[QStringLiteral("texts")].toBool();
    o.valSplit = json[QStringLiteral("val")].toDouble();
    o.testSplit = json[QStringLiteral("test")].toDouble();
    o.splitSeed = quint32(json[QStringLiteral("seed")].toDouble());
    o.newSplit = json[QStringLiteral("new_split")].toBool();
    o.keepClassShares = json[QStringLiteral("shares")].toBool(true);
    o.everyNth = std::max(1, json[QStringLiteral("nth")].toInt(1));
    o.leaveOutNeedsFix = json[QStringLiteral("leave_out")].toBool(true);
    o.onlyChecked = json[QStringLiteral("checked")].toBool();
    o.task = DatasetTask(json[QStringLiteral("task")].toInt());
    return o;
}

QJsonObject RemoteWork::fromResult(const DatasetTransform::Result &result)
{
    QJsonArray frames;
    for (auto it = result.split.frames.constBegin(); it != result.split.frames.constEnd(); ++it) {
        frames.append(it.key());
        frames.append(int(it.value()));
    }
    return {{"images", result.images}, {"copies", result.copies}, {"dropped", result.dropped}, {"notes", QJsonArray::fromStringList(result.notes)},
            {"split", QJsonObject{{"seed", double(result.split.seed)}, {"val", result.split.val}, {"test", result.split.test}, {"frames", frames}}}};
}

DatasetTransform::Result RemoteWork::resultFrom(const QJsonObject &json)
{
    DatasetTransform::Result result;
    result.images = json[QStringLiteral("images")].toInt();
    result.copies = json[QStringLiteral("copies")].toInt();
    result.dropped = json[QStringLiteral("dropped")].toInt();
    for (const QJsonValue &note : json[QStringLiteral("notes")].toArray())
        result.notes << note.toString();
    const QJsonObject split = json[QStringLiteral("split")].toObject();
    result.split.seed = quint32(split[QStringLiteral("seed")].toDouble());
    result.split.val = split[QStringLiteral("val")].toDouble();
    result.split.test = split[QStringLiteral("test")].toDouble();
    const QJsonArray frames = split[QStringLiteral("frames")].toArray();
    for (qsizetype i = 0; i + 1 < frames.size(); i += 2)
        result.split.frames.insert(frames.at(i).toInt(), DatasetPart(frames.at(i + 1).toInt()));
    result.ok = true;
    return result;
}

DatasetTransform::Result RemoteWork::prepareExport(const Project &project, const ExportOptions &options, const DatasetRecipe &recipe, QString *folder, Project *out)
{
    DatasetTransform::Result result;
    const QString computer = RemoteDisk::computerOf(project.sourcePath());
    RemoteLink *link = WorkPlace::linkTo(computer);
    if (!link) {
        result.error = QObject::tr("The computer with the images is not in the list any more.");
        return result;
    }
    // As a project file of that computer, so that it finds its images under their own names.
    QTemporaryDir here;
    const QString path = here.filePath(QStringLiteral("project.json"));
    if (!Project::writeSnapshot(project.snapshot(RemoteDisk::pathFor(computer, QStringLiteral("/project.json"))), path, &result.error))
        return result;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return result;
    const QString work = QUuid::createUuid().toString(QUuid::WithoutBraces);
    std::atomic_int done{0}, total{0};
    const QMetaObject::Connection told = QObject::connect(link, &RemoteLink::said, link, [&, work](const QJsonObject &message) {
        if (message[QStringLiteral("work")].toString() == work) {
            done = message[QStringLiteral("done")].toInt();
            total = message[QStringLiteral("total")].toInt();
        }
    }, Qt::DirectConnection);
    const auto pending = link->begin({{"op", "export.prepare"}, {"work", work}, {"options", fromOptions(options)}, {"recipe", recipe.toJson()}}, {qCompress(file.readAll(), 1)}, 24 * 3600 * 1000);
    bool stopped = false;
    while (!link->isThere(pending)) {
        QThread::msleep(60);
        if (total > 0 && !stopped && !options.keepGoing(done, total)) {
            stopped = true;
            link->tell({{"op", "work.stop"}, {"work", work}});
        }
    }
    QObject::disconnect(told);
    const RemoteAnswer answer = link->finish(pending);
    if (!answer.ok) {
        result.error = stopped ? QString() : answer.error;
        return result;
    }
    *folder = RemoteDisk::pathFor(computer, answer.data[QStringLiteral("folder")].toString());
    const ProjectLoadResult loaded = out->loadProject(RemoteDisk::pathFor(computer, answer.data[QStringLiteral("project")].toString()));
    if (!loaded.ok) {
        result.error = loaded.error;
        return result;
    }
    // What it leads to is exported now: only images of that computer, never files of this one.
    bool ours = RemoteDisk::computerOf(out->sourcePath()) == computer;
    for (int frame = 0; ours && frame < out->frameCount(); ++frame)
        ours = RemoteDisk::computerOf(out->framePath(frame)) == computer;
    if (!ours) {
        result.error = QObject::tr("What %1 has prepared for the export is not about its own images.").arg(link->computer().name);
        return result;
    }
    return resultFrom(answer.data[QStringLiteral("result")].toObject());
}
