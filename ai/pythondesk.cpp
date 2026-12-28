#include "pythondesk.h"

#include "pythonfinder.h"
#include "trainrun.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>
#include <QTimer>

#include <utility>

QStringList PythonDesk::s_drives;

namespace {

const QString kFound = QStringLiteral("python/found");
const QString kSearched = QStringLiteral("python/searched");

QString kindName(PythonFinder::Found::Kind kind)
{
    using Kind = PythonFinder::Found::Kind;
    return kind == Kind::Venv ? QStringLiteral("venv") : kind == Kind::Conda ? QStringLiteral("conda") : kind == Kind::Installed ? QStringLiteral("installed") : QStringLiteral("program");
}

QString partName(bool detectors) { return detectors ? QStringLiteral("detectors") : QStringLiteral("language"); }

} // namespace

PythonDesk::PythonDesk()
    : m_stop(std::make_shared<std::atomic_bool>(false))
{
}

PythonDesk::~PythonDesk()
{
    *m_stop = true;
}

PythonDesk &PythonDesk::instance()
{
    static PythonDesk desk;
    return desk;
}

void PythonDesk::answer(const QJsonObject &question, QObject *context, const Done &done)
{
    const QString op = question[QStringLiteral("op")].toString(), path = question[QStringLiteral("path")].toString();
    const bool detectors = question[QStringLiteral("detectors")].toBool();
    if (op == QLatin1String("python.list")) {
        list(context, done);
    } else if (op == QLatin1String("python.search")) {
        search();
        done({}, {});
    } else if (op == QLatin1String("python.stop")) {
        *m_stop = true;
        if (m_process)
            m_process->kill();
        done({}, {});
    } else if (op == QLatin1String("python.choose")) {
        const auto one = PythonFinder::look(QFileInfo(path).isDir() ? PythonFinder::pythonIn(path) : path, true);
        if (!path.isEmpty() && (!one || !one->isNewEnough())) {
            done({}, one ? tr("Trainings need Python 3.11 or newer; this is %1.").arg(one->version) : tr("There is no Python at %1.").arg(path));
            return;
        }
        TrainRun::rememberPython(one ? one->path : QString(), detectors);
        done({{"path", TrainRun::localPython(detectors)}}, {});
    } else if (op == QLatin1String("python.plan")) {
        plan(path, detectors, context, done);
    } else if (op == QLatin1String("python.install")) {
        done({}, install(path, detectors));
    } else {
        done({}, tr("PicAnnotate there does not know this question."));
    }
}

void PythonDesk::list(QObject *context, const Done &done)
{
    QStringList more = QSettings().value(kFound).toStringList();
    QJsonObject chosen, used;
    for (const bool detectors : {true, false}) {
        chosen.insert(partName(detectors), TrainRun::chosenPython(detectors));
        used.insert(partName(detectors), TrainRun::localPython(detectors));
        more << TrainRun::chosenPython(detectors) << TrainRun::localPython(detectors);
    }
    QJsonObject answer{{"chosen", chosen}, {"used", used}, {"searching", m_searching}, {"at", m_at}, {"searched", QSettings().value(kSearched).toString()}, {"installing", m_installing}};
    // Many small files on several disks: beside the window.
    QThreadPool::globalInstance()->start([context = QPointer<QObject>(context), done, more, answer, bare = !s_drives.isEmpty()]() mutable {
        QStringList installed;
        QStringList paths = bare ? QStringList() : PythonFinder::known(&installed);
        for (const QString &path : std::as_const(more)) {
            if (!path.isEmpty() && !paths.contains(path, Qt::CaseInsensitive))
                paths << path;
        }
        QJsonArray found;
        for (const QString &path : std::as_const(paths)) {
            const auto one = PythonFinder::look(path, installed.contains(path));
            if (!one)
                continue;
            found.append(QJsonObject{{"path", one->path}, {"folder", one->folder}, {"kind", kindName(one->kind)}, {"version", one->version}, {"torch", one->torch}, {"enough", one->isNewEnough()},
                                     {"lacks", QJsonObject{{"detectors", QJsonArray::fromStringList(one->lacks(true))}, {"language", QJsonArray::fromStringList(one->lacks(false))}}}});
        }
        answer.insert(QStringLiteral("found"), found);
        QMetaObject::invokeMethod(&PythonDesk::instance(), [context, done, answer] {
            if (context)
                done(answer, {});
        }, Qt::QueuedConnection);
    });
}

void PythonDesk::search()
{
    if (m_searching)
        return;
    m_searching = true;
    m_at.clear();
    m_stop = std::make_shared<std::atomic_bool>(false);
    emit busyChanged(true);
    // Not in the pool: it takes minutes, and others wait there.
    QThread *thread = QThread::create([this, stop = m_stop, drives = s_drives] {
        const QStringList found = PythonFinder::search(drives.isEmpty() ? PythonFinder::drives() : drives, *stop, [this, stop](const QString &folder, int) {
            if (!*stop)
                QMetaObject::invokeMethod(this, [this, folder] { m_at = folder; }, Qt::QueuedConnection);
        });
        QMetaObject::invokeMethod(this, [this, stop, found] {
            QSettings settings;
            // One that was stopped has not seen everything: what was known stays.
            QStringList all = *stop ? settings.value(kFound).toStringList() + found : found;
            all.removeDuplicates();
            settings.setValue(kFound, all);
            if (!*stop)
                settings.setValue(kSearched, QDateTime::currentDateTime().toString(Qt::ISODate));
            m_searching = false;
            m_at.clear();
            emit busyChanged(isBusy());
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowPriority);
}

QString PythonDesk::script()
{
    if (!m_folder)
        m_folder = std::make_unique<QTemporaryDir>();
    const QString path = m_folder->filePath(QStringLiteral("make_environment.py"));
    if (!QFileInfo::exists(path) && QFile::copy(QStringLiteral(":/remote/make_environment.py"), path))
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
    return QFileInfo::exists(path) ? path : QString();
}

void PythonDesk::plan(const QString &path, bool detectors, QObject *context, const Done &done)
{
    const QString file = script();
    if (file.isEmpty() || !QFileInfo::exists(path)) {
        done({}, file.isEmpty() ? tr("Could not write there. Is the disk full?") : tr("There is no Python at %1.").arg(path));
        return;
    }
    auto *process = new QProcess(this);
    process->setProcessEnvironment(PythonFinder::environment(path));
    const QPointer<QObject> asker(context);
    const auto over = [process, asker, done](const QJsonObject &answer, const QString &error) {
        process->disconnect();
        process->deleteLater();
        if (asker)
            done(answer, error);
    };
    connect(process, &QProcess::errorOccurred, this, [over, path](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            over({}, tr("%1 could not be started.").arg(path));
    });
    connect(process, &QProcess::finished, this, [over, process] {
        const QByteArray said = process->readAllStandardOutput();
        const qsizetype at = said.lastIndexOf("@@");
        const QJsonObject answer = at < 0 ? QJsonObject() : QJsonDocument::fromJson(said.mid(at + 2).trimmed()).object();
        over(answer, answer.isEmpty() ? TrainRun::explain(QString::fromUtf8(process->readAllStandardError())) : QString());
    });
    // pip asks for every package; that takes long with a slow internet.
    QTimer::singleShot(240000, process, [process] { process->kill(); });
    process->start(path, {QStringLiteral("-u"), file, QStringLiteral("--kind"), partName(detectors), QStringLiteral("--into"), QStringLiteral("--plan")});
}

QString PythonDesk::install(const QString &path, bool detectors)
{
    if (m_process)
        return tr("Something is being installed there already.");
    const QString file = script();
    if (file.isEmpty())
        return tr("Could not write there. Is the disk full?");
    if (!PythonFinder::look(path, true))
        return tr("There is no Python at %1.").arg(path);
    m_installing = {{"running", true}, {"path", path}, {"detectors", detectors}, {"text", QString()}};
    m_process = new QProcess(this);
    m_process->setProcessEnvironment(PythonFinder::environment(path));
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    QProcess *process = m_process;
    const auto said = std::make_shared<QString>();
    const auto over = [this, process](bool ok, const QString &error) {
        process->disconnect();
        process->deleteLater();
        m_process = nullptr;
        m_installing.insert(QStringLiteral("running"), false);
        m_installing.insert(QStringLiteral("ok"), ok);
        m_installing.insert(QStringLiteral("error"), error);
        emit busyChanged(isBusy());
    };
    connect(process, &QProcess::readyRead, this, [this, process, said] {
        while (process->canReadLine()) {
            const QString line = QString::fromUtf8(process->readLine()).trimmed();
            if (line.isEmpty())
                continue;
            if (line.startsWith(QLatin1String("@@"))) {
                const QJsonObject event = QJsonDocument::fromJson(line.mid(2).toUtf8()).object();
                if (const QString before = event[QStringLiteral("before")].toString(); !before.isEmpty())
                    m_installing.insert(QStringLiteral("before"), before);
                continue;
            }
            *said = said->right(6000) + line + QLatin1Char('\n');
            m_installing.insert(QStringLiteral("text"), line.left(160));
        }
    });
    connect(process, &QProcess::errorOccurred, this, [over, path](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            over(false, tr("%1 could not be started.").arg(path));
    });
    connect(process, &QProcess::finished, this, [over, said](int code, QProcess::ExitStatus status) {
        const bool ended = status == QProcess::NormalExit;
        over(ended && code == 0, !ended ? tr("Stopped.") : code == 0 ? QString() : TrainRun::explain(*said));
    });
    emit busyChanged(true);
    process->start(path, {QStringLiteral("-u"), file, QStringLiteral("--kind"), partName(detectors), QStringLiteral("--into")});
    return QString();
}
