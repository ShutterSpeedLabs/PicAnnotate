#include "helpertraining.h"

#include "helperfiles.h"

#include "../ai/trainrun.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>
#include <filesystem>

namespace {

constexpr qint64 kMostLog = 1 << 20;        // of a log at once
constexpr qint64 kMostPiece = 4 << 20;      // of a file at once

QString jobsFolder()
{
    return RemoteHelper::folder() + QStringLiteral("/trainings");
}

bool isJob(const QString &job)
{
    static const QRegularExpression name(QStringLiteral("^[a-z0-9-]{4,64}$"));
    return name.match(job).hasMatch();
}

QByteArray pieceOf(const QString &path, qint64 from, qint64 most)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || !file.seek(from))
        return QByteArray();
    return file.read(most);
}

QString systemPython()
{
    for (const char *name : {"python3.14", "python3.13", "python3.12", "python3.11", "python3", "python"}) {
        QString path = QStandardPaths::findExecutable(QLatin1String(name));
#ifdef Q_OS_MACOS
        // What launchctl starts does not look where Homebrew and python.org put it.
        if (path.isEmpty() || path.startsWith(QLatin1String("/usr/bin/")))
            path = QStandardPaths::findExecutable(QLatin1String(name), {QStringLiteral("/opt/homebrew/bin"), QStringLiteral("/usr/local/bin"), QStringLiteral("/usr/bin")});
#endif
        // Windows has a "python" that only opens its shop.
        if (!path.isEmpty() && !path.contains(QLatin1String("WindowsApps")))
            return path;
    }
#ifdef Q_OS_WIN
    const QDir programs(QDir::homePath() + QStringLiteral("/AppData/Local/Programs/Python"));
    for (const QString &version : programs.entryList({QStringLiteral("Python3*")}, QDir::Dirs, QDir::Name | QDir::Reversed)) {
        const QString path = programs.filePath(version + QStringLiteral("/python.exe"));
        if (QFileInfo::exists(path))
            return path;
    }
#endif
    return QString();
}

} // namespace

HelperTraining::HelperTraining(RemoteHelper *helper)
    : QObject(helper)
    , m_helper(helper)
{
    helper->handle(QStringLiteral("train.python"), [this](const HelperCallPtr &call) { python(call); });
    helper->handle(QStringLiteral("train.prepare"), [this](const HelperCallPtr &call) { prepare(call); });
    helper->handle(QStringLiteral("train.start"), [this](const HelperCallPtr &call) { start(call); });
    helper->handle(QStringLiteral("train.environment"), [this](const HelperCallPtr &call) { makeEnvironment(call); });
    helper->handle(QStringLiteral("train.look"), [this](const HelperCallPtr &call) { look(call); });
    helper->handle(QStringLiteral("train.get"), [this](const HelperCallPtr &call) { get(call); });
    helper->handle(QStringLiteral("train.stop"), [this](const HelperCallPtr &call) {
        if (TrainRun *run = m_runs.value(call->text("job")))
            run->askToStop();
        call->answer();
    });
    helper->handle(QStringLiteral("train.kill"), [this](const HelperCallPtr &call) {
        if (TrainRun *run = m_runs.value(call->text("job")))
            run->kill();
        call->answer();
    });
    // Those that were at work before this helper was.
    for (const QFileInfo &one : QDir(jobsFolder()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
        watch(one.fileName());
}

QString HelperTraining::folderOf(const QString &job)
{
    return jobsFolder() + QLatin1Char('/') + job;
}

void HelperTraining::watch(const QString &job)
{
    TrainRun *&run = m_runs[job];
    if (!run) {
        run = new TrainRun(this);
        connect(run, &TrainRun::changed, this, [this, job, run] { m_helper->setBusy(QStringLiteral("training ") + job, run->isActive()); });
    }
    run->attach(folderOf(job) + QStringLiteral("/out"));
    m_helper->setBusy(QStringLiteral("training ") + job, run->isActive());
}

void HelperTraining::python(const HelperCallPtr &call)
{
    const bool detectors = call->head()[QStringLiteral("detectors")].toBool();
    const QString path = TrainRun::findPython(detectors);
    if (path.isEmpty()) {
        call->answer({{"path", QString()}, {"system", systemPython()}});
        return;
    }
    QStringList wanted;
    for (const QJsonValue &one : call->head()[QStringLiteral("wanted")].toArray())
        wanted << one.toString();
    TrainRun::examine(path, this, [call, path](const QJsonObject &found) {
        QJsonObject out = found;
        out.insert(QStringLiteral("path"), path);
        call->answer(out);
    }, wanted);
}

void HelperTraining::prepare(const HelperCallPtr &call)
{
    const QString job = call->text("job");
    if (!isJob(job)) {
        call->refuse(QStringLiteral("path"), tr("This training cannot be taken in there."));
        return;
    }
    const QString data = folderOf(job) + QStringLiteral("/data");
    const QJsonArray files = call->head()[QStringLiteral("files")].toArray();
    QJsonArray missing;
    for (const QJsonValue &one : files) {
        const QString name = one[QStringLiteral("name")].toString(), sha256 = one[QStringLiteral("sha256")].toString();
        if (!HelperFiles::isBelow(name) || !HelperFiles::isSha256(sha256)) {
            call->refuse(QStringLiteral("path"), tr("This training cannot be taken in there."));
            return;
        }
        if (!QFileInfo::exists(HelperFiles::storePath(sha256)))
            missing.append(sha256);
    }
    if (!missing.isEmpty()) {
        call->answer({{"missing", missing}});
        return;
    }
    QDir(data).removeRecursively();
    QString last;
    for (const QJsonValue &one : files) {
        const QString target = data + QLatin1Char('/') + one[QStringLiteral("name")].toString();
        const QString source = HelperFiles::storePath(one[QStringLiteral("sha256")].toString());
        if (const QString folder = QFileInfo(target).absolutePath(); folder != last) {
            QDir().mkpath(folder);
            last = folder;
        }
        // The same image in ten trainings takes the room of one.
        std::error_code failed;
        std::filesystem::create_hard_link(std::filesystem::path(source.toStdWString()), std::filesystem::path(target.toStdWString()), failed);
        if (failed && !QFile::copy(source, target)) {
            call->refuse(QStringLiteral("disk"), tr("Could not write there. Is the disk full?"));
            return;
        }
    }
    call->answer({{"missing", missing}});
}

void HelperTraining::start(const HelperCallPtr &call)
{
    const QString job = call->text("job"), script = call->text("script");
    const QString data = folderOf(job) + QStringLiteral("/data"), out = folderOf(job) + QStringLiteral("/out");
    if (!isJob(job) || !HelperFiles::isBelow(script)) {
        call->refuse(QStringLiteral("path"), tr("This training cannot be taken in there."));
        return;
    }
    if (TrainRun *run = m_runs.value(job); run && run->isActive()) {
        call->refuse(QStringLiteral("busy"), tr("This training is at work already."));
        return;
    }
    TrainRun::Setup setup;
    setup.python = TrainRun::findPython(call->head()[QStringLiteral("detectors")].toBool());
    if (setup.python.isEmpty()) {
        call->refuse(QStringLiteral("python"), tr("There is no Python for training on this computer yet."));
        return;
    }
    setup.script = data + QLatin1Char('/') + script;
    setup.output = out;
    for (const QJsonValue &one : call->head()[QStringLiteral("arguments")].toArray()) {
        // Paths of the window's computer mean nothing here; it writes these words instead.
        setup.arguments << one.toString().replace(QStringLiteral("{data}"), data).replace(QStringLiteral("{output}"), out);
    }
    if (call->head()[QStringLiteral("afresh")].toBool())
        QDir(out).removeRecursively();
    TrainRun begin;
    QString error;
    if (!begin.start(setup, &error)) {
        call->refuse(QStringLiteral("training"), error);
        return;
    }
    watch(job);
    call->answer({{"folder", folderOf(job)}});
}

void HelperTraining::makeEnvironment(const HelperCallPtr &call)
{
    const bool detectors = call->head()[QStringLiteral("detectors")].toBool();
    const QString job = detectors ? QStringLiteral("environment-detectors") : QStringLiteral("environment-language");
    const QString python = systemPython();
    if (python.isEmpty()) {
        call->refuse(QStringLiteral("python"), tr("There is no Python on that computer. Install Python 3.12 from python.org there, then try again."));
        return;
    }
    if (TrainRun *run = m_runs.value(job); run && run->isActive()) {
        call->answer({{"job", job}});
        return;
    }
    const QString data = folderOf(job) + QStringLiteral("/data");
    QDir().mkpath(data);
    const QString script = data + QStringLiteral("/make_environment.py");
    QFile::remove(script);
    if (!QFile::copy(QStringLiteral(":/remote/make_environment.py"), script)) {
        call->refuse(QStringLiteral("disk"), tr("Could not write there. Is the disk full?"));
        return;
    }
    QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner);
    TrainRun::Setup setup;
    setup.python = python;
    setup.script = script;
    setup.output = folderOf(job) + QStringLiteral("/out");
    setup.arguments << QStringLiteral("--kind") << (detectors ? QStringLiteral("detectors") : QStringLiteral("language")) << QStringLiteral("--target")
                    << TrainRun::homeFolder() + QLatin1Char('/') + (detectors ? QStringLiteral("detector-env") : QStringLiteral("training-env"));
    if (call->head()[QStringLiteral("dry")].toBool())
        setup.arguments << QStringLiteral("--dry-run");
    TrainRun begin;
    QString error;
    if (!begin.start(setup, &error)) {
        call->refuse(QStringLiteral("python"), error);
        return;
    }
    watch(job);
    call->answer({{"job", job}});
}

void HelperTraining::look(const HelperCallPtr &call)
{
    const QString job = call->text("job");
    TrainRun *run = isJob(job) ? m_runs.value(job) : nullptr;
    if (!run) {
        call->refuse(QStringLiteral("unknown"), tr("This training is not on that computer any more."));
        return;
    }
    const QString out = folderOf(job) + QStringLiteral("/out");
    // Asked first, so that the last words of one that has just ended are read below.
    const bool running = run->isActive();
    const qint64 from = call->head()[QStringLiteral("log")].toInteger();
    const QByteArray log = pieceOf(out + QStringLiteral("/train_log.txt"), from, kMostLog);
    const QString errorFile = out + QStringLiteral("/train_errors.txt");
    const QByteArray errors = pieceOf(errorFile, std::max<qint64>(0, QFileInfo(errorFile).size() - 6000), 6000);
    QJsonArray files;
    if (!running) {
        QDirIterator all(out, QDir::Files, QDirIterator::Subdirectories);
        while (all.hasNext()) {
            const QFileInfo file(all.next());
            files.append(QJsonObject{{"name", QDir(out).relativeFilePath(file.absoluteFilePath())}, {"size", file.size()}});
        }
    }
    call->answer({{"running", running}, {"log_size", QFileInfo(out + QStringLiteral("/train_log.txt")).size()}, {"files", files}, {"folder", folderOf(job)}}, {log, errors});
}

void HelperTraining::get(const HelperCallPtr &call)
{
    const QString job = call->text("job"), name = call->text("name");
    if (!isJob(job) || !HelperFiles::isBelow(name)) {
        call->refuse(QStringLiteral("path"), tr("There is no such file."));
        return;
    }
    const QString path = folderOf(job) + QStringLiteral("/out/") + name;
    if (!QFileInfo(path).isFile()) {
        call->refuse(QStringLiteral("unknown"), tr("There is no such file."));
        return;
    }
    call->answer({{"size", QFileInfo(path).size()}}, {pieceOf(path, call->head()[QStringLiteral("offset")].toInteger(), std::clamp<qint64>(call->head()[QStringLiteral("size")].toInteger(kMostPiece), 1, kMostPiece))});
}
