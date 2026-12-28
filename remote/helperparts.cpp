#include "helperparts.h"

#include "computerfacts.h"
#include "helperpython.h"
#include "helperweb.h"

#include "../ai/cudasetup.h"
#include "../ai/graphicscards.h"
#include "../ai/modeldownload.h"
#include "../ai/onnxsession.h"
#include "../ai/trainrun.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTimer>

#include <algorithm>
#include <memory>

#if defined(Q_OS_WIN)
#include <windows.h>
#else
#include <signal.h>
#include <unistd.h>
#if defined(Q_OS_MACOS)
#include <sys/sysctl.h>
#endif
#endif

namespace {

const QString kOllama = QStringLiteral("http://127.0.0.1:11434");

QString workFolder()
{
    return RemoteHelper::folder() + QStringLiteral("/parts");
}

QString ollamaProgram()
{
#if defined(Q_OS_WIN)
    const QString usual = qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/Programs/Ollama/ollama.exe");
    if (QFileInfo::exists(usual))
        return QDir::cleanPath(usual);
#elif defined(Q_OS_MACOS)
    for (const QString &folder : {QStringLiteral("/Applications"), QDir::homePath() + QStringLiteral("/Applications")}) {
        const QString path = folder + QStringLiteral("/Ollama.app/Contents/Resources/ollama");
        if (QFileInfo::exists(path))
            return path;
    }
#endif
    const QString path = QStandardPaths::findExecutable(QStringLiteral("ollama"));
#if defined(Q_OS_WIN)
    return path;
#else
    return path.isEmpty() ? QStandardPaths::findExecutable(QStringLiteral("ollama"), {QStringLiteral("/usr/local/bin"), QStringLiteral("/opt/homebrew/bin"), QStringLiteral("/usr/bin"), QStringLiteral("/snap/bin")}) : path;
#endif
}

#ifdef Q_OS_LINUX
QByteArray wordIn(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().trimmed() : QByteArray();
}
#endif

// Also a card that no driver knows yet: the system lists those with a driver only.
bool hasNvidia()
{
    if (GraphicsCards::has(GraphicsCard::Maker::Nvidia))
        return true;
#ifdef Q_OS_LINUX
    const QDir devices(QStringLiteral("/sys/bus/pci/devices"));
    for (const QString &one : devices.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        // Display controllers are 0x03....
        if (wordIn(devices.filePath(one + QStringLiteral("/vendor"))) == "0x10de" && wordIn(devices.filePath(one + QStringLiteral("/class"))).startsWith("0x03"))
            return true;
    }
#endif
    return false;
}

// How a driver gets onto this computer: in a terminal ("ubuntu"), or from NVIDIA's page.
QString driverWay()
{
#ifdef Q_OS_LINUX
    if (!QStandardPaths::findExecutable(QStringLiteral("ubuntu-drivers")).isEmpty())
        return QStringLiteral("ubuntu");
    const QByteArray about = wordIn(QStringLiteral("/etc/os-release"));
    static const QRegularExpression ubuntu(QStringLiteral("^ID(_LIKE)?=.*ubuntu"), QRegularExpression::MultilineOption);
    if (ubuntu.match(QString::fromUtf8(about)).hasMatch())
        return QStringLiteral("ubuntu");
#endif
    return QStringLiteral("page");
}

// With everything that it has started itself, such as pip.
void endTree(QProcess *process)
{
    if (process->state() == QProcess::NotRunning)
        return;
#if defined(Q_OS_WIN)
    QProcess::execute(QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("System32/taskkill.exe")), {QStringLiteral("/T"), QStringLiteral("/F"), QStringLiteral("/PID"), QString::number(process->processId())});
#else
    ::kill(-pid_t(process->processId()), SIGTERM);     // a group of its own, see run()
#endif
    process->kill();
}

} // namespace

QJsonObject HelperParts::programs()
{
    QFile file(QStringLiteral(":/remote/programs.json"));
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

QString HelperParts::systemName()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("mac");
#else
    return QStringLiteral("linux");
#endif
}

QJsonObject HelperParts::modelFor(double cardGb)
{
    const QJsonArray models = programs()[QStringLiteral("models")].toArray();
    for (const QJsonValue &one : models) {
        if (cardGb >= one[QStringLiteral("least_gb")].toDouble())
            return one.toObject();
    }
    return models.last().toObject();
}

double HelperParts::memoryGb()
{
#if defined(Q_OS_WIN)
    MEMORYSTATUSEX all;
    all.dwLength = sizeof(all);
    return GlobalMemoryStatusEx(&all) ? double(all.ullTotalPhys) / double(1 << 30) : 0.0;
#elif defined(Q_OS_MACOS)
    qint64 bytes = 0;
    size_t size = sizeof(bytes);
    return sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0) == 0 ? double(bytes) / double(1 << 30) : 0.0;
#else
    return double(sysconf(_SC_PHYS_PAGES)) * double(sysconf(_SC_PAGE_SIZE)) / double(1 << 30);
#endif
}

bool HelperParts::isModelName(const QString &name)
{
    static const QRegularExpression plain(QRegularExpression::anchoredPattern(QStringLiteral("[a-z0-9][a-z0-9._-]*(/[a-z0-9._-]+)?(:[A-Za-z0-9._-]+)?")));
    return plain.match(name).hasMatch();
}

HelperParts::HelperParts(RemoteHelper *helper)
    : QObject(helper)
    , m_helper(helper)
    , m_web(new HelperWeb(helper))
    , m_network(new QNetworkAccessManager(this))
    , m_here(new QNetworkAccessManager(this))
{
    m_here->setProxy(QNetworkProxy::NoProxy);
    helper->handle(QStringLiteral("parts.look"), [this](const HelperCallPtr &call) { look(call); });
    helper->handle(QStringLiteral("parts.install"), [this](const HelperCallPtr &call) { install(call); });
    helper->handle(QStringLiteral("parts.state"), [this](const HelperCallPtr &call) {
        // The window's computer says with it that it leads to the internet, also after a break.
        const bool mine = call->head().contains(QStringLiteral("lead")) && m_web->lead(call->session(), call->text("lead"));
        call->answer({{"through", m_running && m_through > 0}, {"led", m_web->isLed()}, {"mine", mine}, {"running", m_running}, {"part", m_part}, {"text", m_text}, {"share", m_share}, {"left", int(m_queue.size())}, {"results", m_results}});
    });
    // For a terminal of the person's: the installer that runs in it fetches things as well.
    helper->handle(QStringLiteral("parts.web"), [this](const HelperCallPtr &call) {
        m_webKept = true;      // until that connection ends, and does not come back for a while
        const quint16 port = m_web->open(call->session());
        // Or the port that leads to one place.
        QString error;
        const QString url = call->text("url");
        call->answer({{"port", int(url.isEmpty() ? port : m_web->to(QUrl(url), &error))}, {"why", error}});
    });
    helper->handle(QStringLiteral("parts.cancel"), [this](const HelperCallPtr &call) {
        call->answer();
        if (!m_running)
            return;
        m_cancelled = true;
        m_queue.clear();
        if (m_part == QLatin1String("cuda"))
            CudaSetup::instance().cancel();
        if (m_download)
            m_download->cancel();
        if (m_process)
            endTree(m_process);
        if (m_reply)
            m_reply->abort();
    });
}

// ---- looking ---------------------------------------------------------------------------

struct HelperParts::Looking
{
    HelperCallPtr call;
    QJsonObject out, parts;
    int waiting = 1;
    bool online = false, answered = false;

    void done()
    {
        if (--waiting > 0 || answered)
            return;
        answered = true;
        out.insert(QStringLiteral("online"), online);
        out.insert(QStringLiteral("parts"), parts);
        call->answer(out);
    }
};

void HelperParts::look(const HelperCallPtr &call)
{
    const auto all = std::make_shared<Looking>();
    all->call = call;
    QDir().mkpath(RemoteHelper::folder());
    all->out = {{"system", systemName()}, {"disk_free_gb", double(QStorageInfo(RemoteHelper::folder()).bytesAvailable()) / 1e9}, {"memory_gb", memoryGb()}, {"running", m_running}, {"through", m_running && m_through > 0}, {"led", m_web->isLed()}};

    // Which of the places can be reached; any answer will do.
    for (const char *place : {"https://pypi.org/simple/pip/", "https://github.com/"}) {
        QNetworkRequest request{QUrl(QLatin1String(place))};
        request.setTransferTimeout(8000);
        QNetworkReply *reply = m_here->head(request);
        ++all->waiting;
        connect(reply, &QNetworkReply::finished, this, [reply, all] {
            all->online = all->online || reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() > 0;
            reply->deleteLater();
            all->done();
        });
    }

    const bool nvidia = hasNvidia();
    bool driverFits = false;
    if (nvidia && !CudaSetup::packages().isEmpty()) {
        double driver = 0.0;
        for (const GraphicsCard &card : GraphicsCards::list()) {
            if (card.maker == GraphicsCard::Maker::Nvidia)
                driver = std::max(driver, CudaSetup::nvidiaDriver(card.driver));
        }
        driverFits = driver >= CudaSetup::leastDriver();
        all->parts.insert(QStringLiteral("driver"), QJsonObject{{"state", driverFits ? "there" : driver > 0 ? "old" : "missing"}, {"version", driver}, {"least", CudaSetup::leastDriver()}, {"way", driverWay()}});
        all->parts.insert(QStringLiteral("cuda"), QJsonObject{{"state", !OnnxSession::partPath(ExecutionProvider::Cuda).isEmpty() ? "there" : driverFits ? "missing" : "waits"}, {"bytes", CudaSetup::downloadBytes()},
                                                                {"installed", CudaSetup::installedVersion()}, {"folder", CudaSetup::installedFolder()}, {"whole", CudaSetup::lacking().size() == CudaSetup::packages().size()}});
    }

    const bool pythonThere = HelperPython::isEnough(HelperPython::best());
    const qint64 python = programs()[QStringLiteral("python")][systemName()][QStringLiteral("bytes")].toInteger();
    for (const bool detectors : {true, false}) {
        const QString id = detectors ? QStringLiteral("detectors") : QStringLiteral("language");
        // Rough: PyTorch's build for NVIDIA cards has NVIDIA's libraries with it.
        const double size = driverFits ? 8e9 : systemName() == QLatin1String("mac") ? 2e9 : 3e9;
        QJsonObject about{{"state", "missing"}, {"bytes", size}, {"python", pythonThere}, {"python_bytes", python}};
        const QString path = TrainRun::findPython(detectors);
        if (path.isEmpty()) {
            all->parts.insert(id, about);
            continue;
        }
        ++all->waiting;
        const QStringList wanted = detectors ? QStringList{"torch", "torchvision", "rfdetr", "pytorch_lightning", "onnx"} : QStringList{"torch", "transformers", "peft", "accelerate"};
        TrainRun::examine(path, this, [all, id, about, driverFits, path, chosen = TrainRun::chosenPython(detectors)](const QJsonObject &found) mutable {
            if (all->answered)
                return;
            const bool whole = found[QStringLiteral("error")].toString().isEmpty() && found[QStringLiteral("missing")].toArray().isEmpty();
            // One that was made before the driver was there works with the processor only.
            const bool slow = whole && driverFits && found[QStringLiteral("gpu_kind")].toString() != QLatin1String("cuda");
            about.insert(QStringLiteral("state"), !whole ? "missing" : slow ? "slow" : "there");
            about.insert(QStringLiteral("version"), found[QStringLiteral("torch")].toString());
            about.insert(QStringLiteral("card"), found[QStringLiteral("gpu_kind")].toString());
            about.insert(QStringLiteral("path"), path);
            // One that the person has chosen is not PicAnnotate's to make anew.
            if (path == chosen) {
                about.insert(QStringLiteral("chosen"), true);
                about.insert(QStringLiteral("lacks"), found[QStringLiteral("missing")]);
            }
            all->parts.insert(id, about);
            all->done();
        }, wanted);
    }

    ++all->waiting;
    ComputerFacts::askCard(this, [this, all, driverFits](const QJsonObject &card) {
        double gb = driverFits ? card[QStringLiteral("memory_gb")].toDouble() : 0.0;
        if (systemName() == QLatin1String("mac"))
            gb = memoryGb() * 0.66;     // what macOS lets the graphics part of the chip have
        all->out.insert(QStringLiteral("card_gb"), gb);
        askOllama([this, all, gb](const QString &version, const QStringList &models) {
            const bool installed = !version.isEmpty() || !ollamaProgram().isEmpty();
            const QString system = systemName();
            const QJsonObject file = programs()[QStringLiteral("ollama")][system].toObject();
            all->parts.insert(QStringLiteral("ollama"), QJsonObject{{"state", !version.isEmpty() ? "there" : installed ? "stopped" : "missing"}, {"version", version}, {"bytes", file.isEmpty() ? 1.8e9 : file[QStringLiteral("bytes")].toDouble()},
                                                                    {"way", system == QLatin1String("linux") ? "terminal" : "here"}});
            QJsonObject model = modelFor(gb);
            model.insert(QStringLiteral("models"), QJsonArray::fromStringList(models));
            model.insert(QStringLiteral("state"), !models.isEmpty() ? "there" : version.isEmpty() ? "waits" : "missing");
            all->parts.insert(QStringLiteral("model"), model);
            all->done();
        });
    });
    // A Python that hangs, or a network that swallows everything, must not hold up the rest.
    QTimer::singleShot(60000, this, [all] {
        all->waiting = 1;
        all->done();
    });
    all->done();
}

void HelperParts::askOllama(const std::function<void(const QString &, const QStringList &)> &done)
{
    QNetworkRequest request{QUrl(kOllama + QStringLiteral("/api/version"))};
    request.setTransferTimeout(3000);
    QNetworkReply *reply = m_here->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, done] {
        reply->deleteLater();
        const QString version = QJsonDocument::fromJson(reply->readAll()).object()[QStringLiteral("version")].toString();
        if (version.isEmpty()) {
            done(QString(), {});
            return;
        }
        QNetworkRequest second{QUrl(kOllama + QStringLiteral("/api/tags"))};
        second.setTransferTimeout(5000);
        QNetworkReply *list = m_here->get(second);
        connect(list, &QNetworkReply::finished, this, [list, version, done] {
            list->deleteLater();
            QStringList names;
            for (const QJsonValue &one : QJsonDocument::fromJson(list->readAll()).object()[QStringLiteral("models")].toArray())
                names << one[QStringLiteral("name")].toString();
            done(version, names);
        });
    });
}

// ---- installing ------------------------------------------------------------------------

void HelperParts::install(const HelperCallPtr &call)
{
    static const QStringList order{QStringLiteral("cuda"), QStringLiteral("detectors"), QStringLiteral("language"), QStringLiteral("ollama"), QStringLiteral("model")};
    if (m_running) {
        call->refuse(QStringLiteral("busy"), tr("Something is being installed there already."));
        return;
    }
    QStringList wanted;
    for (const QJsonValue &one : call->head()[QStringLiteral("what")].toArray())
        wanted << one.toString();
    m_queue.clear();
    for (const QString &one : order) {
        if (wanted.contains(one))
            m_queue << one;
    }
    m_model = call->text("model");
    if (m_queue.isEmpty() || (m_queue.contains(QStringLiteral("model")) && !isModelName(m_model))) {
        m_queue.clear();
        call->refuse(QStringLiteral("what"), tr("There is nothing to install."));
        return;
    }
    m_through = call->head()[QStringLiteral("through")].toBool() ? m_web->open(call->session()) : quint16(0);
    // What leads through the window ends at this computer's own ports, where no proxy belongs.
    m_network->setProxy(m_through > 0 ? QNetworkProxy(QNetworkProxy::NoProxy) : QNetworkProxy(QNetworkProxy::DefaultProxy));
    m_dry = call->head()[QStringLiteral("dry")].toBool();
    m_again = call->head()[QStringLiteral("again")].toBool();
    m_fetchPython = call->head()[QStringLiteral("fetch")].toBool();      // also where there is one
    m_running = true;
    m_cancelled = false;
    m_results = QJsonObject();
    m_helper->setBusy(QStringLiteral("parts"), true);
    call->answer();
    QTimer::singleShot(0, this, &HelperParts::next);
}

void HelperParts::next()
{
    if (m_queue.isEmpty()) {
        m_running = false;
        m_part.clear();
        m_text.clear();
        m_share = -1.0;
        if (!m_webKept)
            m_web->close();
        QDir(workFolder()).removeRecursively();
        m_helper->setBusy(QStringLiteral("parts"), false);
        return;
    }
    m_part = m_queue.takeFirst();
    QDir().mkpath(workFolder());
    say(QString());
    if (m_dry && m_part != QLatin1String("detectors") && m_part != QLatin1String("language")) {
        QTimer::singleShot(50, this, [this] { finish(!m_cancelled); });
    } else if (m_part == QLatin1String("cuda")) {
        installCuda();
    } else if (m_part == QLatin1String("detectors") || m_part == QLatin1String("language")) {
        installPython(m_part == QLatin1String("detectors"));
    } else if (m_part == QLatin1String("ollama")) {
        installOllama();
    } else {
        installModel();
    }
}

void HelperParts::finish(bool ok, const QString &error)
{
    m_download = nullptr;
    m_process = nullptr;
    m_reply = nullptr;
    m_results.insert(m_part, QJsonObject{{"ok", ok && !m_cancelled}, {"error", m_cancelled ? tr("Cancelled.") : error}});
    QTimer::singleShot(0, this, &HelperParts::next);
}

void HelperParts::say(const QString &text, double share)
{
    m_text = text;
    m_share = share;
}

ModelDownload::Way HelperParts::way() const
{
    if (m_through == 0)
        return {};
    return [web = m_web](const QUrl &url, QString *error) { return web->to(url, error); };
}

void HelperParts::fetch(const QJsonObject &file, const std::function<void(const QString &)> &done)
{
    ModelSpec spec;
    spec.id = file[QStringLiteral("name")].toString();
    spec.downloadUrl = file[QStringLiteral("url")].toString();
    spec.sha256 = file[QStringLiteral("sha256")].toString();
    spec.downloadBytes = file[QStringLiteral("bytes")].toInteger();
    const QString path = workFolder() + QLatin1Char('/') + spec.id;
    m_download = new ModelDownload(spec, path, m_network, this);
    m_download->setWay(way());
    connect(m_download, &ModelDownload::progress, this, [this, spec](qint64 received, qint64) {
        say(tr("Downloading %1: %2 of %3 MB").arg(spec.id).arg(received / 1000000).arg(spec.downloadBytes / 1000000), double(received) / double(std::max<qint64>(1, spec.downloadBytes)));
    });
    connect(m_download, &ModelDownload::finished, this, [this, path, done](bool ok, const QString &error) {
        m_download->deleteLater();
        m_download = nullptr;
        if (ok && !m_cancelled)
            done(path);
        else
            finish(false, error);
    });
    m_download->start();
}

void HelperParts::run(const QString &program, const QStringList &arguments, const std::function<void(const QString &)> &line, const std::function<void(int, const QString &)> &done)
{
    auto *process = new QProcess(this);
    m_process = process;
    process->setProcessChannelMode(QProcess::MergedChannels);
    process->setStandardInputFile(QProcess::nullDevice());
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("PYTHONUTF8"), QStringLiteral("1"));
    environment.insert(QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1"));
    environment.insert(QStringLiteral("PIP_NO_INPUT"), QStringLiteral("1"));
    // Of the AppImage or the folder that this program lies in; Python has its own.
    for (const char *mine : {"LD_LIBRARY_PATH", "PYTHONHOME", "PYTHONPATH"})
        environment.remove(QLatin1String(mine));
    if (m_through > 0) {
        for (const char *name : {"HTTPS_PROXY", "https_proxy"})
            environment.insert(QLatin1String(name), QStringLiteral("http://127.0.0.1:%1").arg(m_through));
    }
    process->setProcessEnvironment(environment);
#ifndef Q_OS_WIN
    process->setChildProcessModifier([] { ::setpgid(0, 0); });
#endif
    const auto rest = std::make_shared<QByteArray>();
    const auto last = std::make_shared<QStringList>();
    const auto read = [process, rest, last, line] {
        *rest += process->readAll();
        qsizetype end;
        while ((end = rest->indexOf('\n')) >= 0) {
            const QString one = QString::fromUtf8(rest->left(end)).trimmed();
            rest->remove(0, end + 1);
            if (one.isEmpty())
                continue;
            if (!one.startsWith(QLatin1String("@@")))
                last->append(one);
            if (last->size() > 8)
                last->removeFirst();
            line(one);
        }
    };
    connect(process, &QProcess::readyRead, this, read);
    const auto over = [this, process, last, rest, done](int code) {
        process->disconnect(this);
        if (m_process == process)
            m_process = nullptr;
        process->deleteLater();
        if (!rest->trimmed().isEmpty())
            last->append(QString::fromUtf8(rest->trimmed()));
        done(code, last->join(QLatin1Char('\n')));
    };
    connect(process, &QProcess::finished, this, [read, over](int code, QProcess::ExitStatus status) {
        read();
        over(status == QProcess::NormalExit ? code : -1);
    });
    connect(process, &QProcess::errorOccurred, this, [process, last, over](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        last->append(process->errorString());
        over(-1);
    });
    process->start(program, arguments);
}

void HelperParts::installCuda()
{
    CudaSetup &cuda = CudaSetup::instance();
    if (cuda.isRunning()) {
        finish(false, tr("CUDA is being fetched there already."));
        return;
    }
    if (const QString why = CudaSetup::obstacle(); !why.isEmpty()) {
        finish(false, why);
        return;
    }
    cuda.setWay(way());
    auto *mine = new QObject(this);
    connect(&cuda, &CudaSetup::progress, mine, [this](qint64 received, qint64) {
        const qint64 all = std::max<qint64>(1, CudaSetup::downloadBytes());
        say(tr("Downloading CUDA: %1 of %2 MB").arg(received / 1000000).arg(all / 1000000), double(received) / double(all));
    });
    connect(&cuda, &CudaSetup::unpacking, mine, [this] { say(tr("Unpacking CUDA ...")); });
    connect(&cuda, &CudaSetup::finished, mine, [this, mine](bool ok, const QString &error) {
        mine->deleteLater();
        finish(ok, error);
    });
    cuda.start();
}

void HelperParts::installPython(bool detectors)
{
    say(tr("Looking for Python ..."));
    const QString python = m_fetchPython ? HelperPython::own() : HelperPython::best();
    // Without a download the test of the order of things takes any that is there.
    if (HelperPython::isEnough(python) || (m_dry && !m_fetchPython)) {
        makeEnvironment(detectors, python);
        return;
    }
    fetch(programs()[QStringLiteral("python")][systemName()].toObject(), [this, detectors](const QString &archive) {
        say(tr("Unpacking Python ..."));
        // Beside its place, not where the download is: that may be another disk, and only on
        // the same one a folder takes its place at once.
        const QString fresh = HelperPython::ownFolder() + QStringLiteral(".new");
        QDir(fresh).removeRecursively();
        QDir().mkpath(fresh);
#ifdef Q_OS_WIN
        const QString tar = qEnvironmentVariable("SystemRoot", QStringLiteral("C:\\Windows")) + QStringLiteral("\\System32\\tar.exe");
#else
        const QString tar = QStringLiteral("tar");
#endif
        run(tar, {QStringLiteral("-xf"), QDir::toNativeSeparators(archive), QStringLiteral("-C"), QDir::toNativeSeparators(fresh)}, [](const QString &) {}, [this, detectors, archive, fresh](int code, const QString &said) {
            QFile::remove(archive);
            const QString place = HelperPython::ownFolder();
            QDir().mkpath(QFileInfo(place).absolutePath());
            // What is there without a Python in it is half of an earlier try.
            if (code == 0 && QFileInfo::exists(place) && HelperPython::own().isEmpty())
                QDir(place).removeRecursively();
            const bool moved = code == 0 && QDir().rename(fresh + QStringLiteral("/python"), place);
            QDir(fresh).removeRecursively();
            if (!moved || HelperPython::own().isEmpty()) {
                finish(false, tr("Python could not be put into %1. %2").arg(QDir::toNativeSeparators(place), said));
                return;
            }
            // So that only this one goes when PicAnnotate is taken away again.
            if (QFile mark(place + QStringLiteral("/made-by-helper.txt")); mark.open(QIODevice::WriteOnly))
                mark.write("PicAnnotate fetched this Python for trainings: https://github.com/astral-sh/python-build-standalone\n");
            makeEnvironment(detectors, HelperPython::own());
        });
    });
}

void HelperParts::makeEnvironment(bool detectors, const QString &python)
{
    const QString script = workFolder() + QStringLiteral("/make_environment.py");
    QFile::remove(script);
    if (!QFile::copy(QStringLiteral(":/remote/make_environment.py"), script)) {
        finish(false, tr("Could not write there. Is the disk full?"));
        return;
    }
    QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner);
    QStringList arguments{script, QStringLiteral("--kind"), detectors ? QStringLiteral("detectors") : QStringLiteral("language"), QStringLiteral("--target"),
                          TrainRun::homeFolder() + QLatin1Char('/') + (detectors ? QStringLiteral("detector-env") : QStringLiteral("training-env"))};
    if (m_dry)
        arguments << QStringLiteral("--dry-run");
    if (m_again)
        arguments << QStringLiteral("--again");
    const auto share = std::make_shared<double>(-1.0);
    run(python, arguments, [this, share](const QString &line) {
        if (line.startsWith(QLatin1String("@@"))) {
            const QJsonObject event = QJsonDocument::fromJson(line.mid(2).toUtf8()).object();
            if (event[QStringLiteral("event")].toString() == QLatin1String("step"))
                *share = event[QStringLiteral("step")].toDouble() / std::max(1.0, event[QStringLiteral("steps")].toDouble());
            return;
        }
        say(line.left(160), *share);
    }, [this](int code, const QString &said) { finish(code == 0, said); });
}

void HelperParts::installOllama()
{
    if (!ollamaProgram().isEmpty()) {
        startOllama();
        return;
    }
    const QJsonObject file = programs()[QStringLiteral("ollama")][systemName()].toObject();
    if (file.isEmpty()) {
        finish(false, tr("Ollama is installed in a terminal on this system."));
        return;
    }
    fetch(file, [this](const QString &path) {
        say(tr("Installing Ollama ..."));
#if defined(Q_OS_MACOS)
        const QString fresh = workFolder() + QStringLiteral("/ollama");
        run(QStringLiteral("/usr/bin/ditto"), {QStringLiteral("-x"), QStringLiteral("-k"), path, fresh}, [](const QString &) {}, [this, path, fresh](int code, const QString &said) {
            QFile::remove(path);
            const QString all = QStringLiteral("/Applications"), mine = QDir::homePath() + QStringLiteral("/Applications");
            const QString folder = QFileInfo(all).isWritable() ? all : mine;
            QDir().mkpath(folder);
            if (code != 0 || !QDir().rename(fresh + QStringLiteral("/Ollama.app"), folder + QStringLiteral("/Ollama.app"))) {
                finish(false, tr("Ollama could not be put into %1. %2").arg(folder, said));
                return;
            }
            startOllama();
        });
#else
        // Into the person's own folder, as Ollama's installer always does.
        run(path, {QStringLiteral("/VERYSILENT"), QStringLiteral("/NORESTART"), QStringLiteral("/SUPPRESSMSGBOXES")}, [](const QString &) {}, [this, path](int code, const QString &said) {
            QFile::remove(path);
            if (code != 0 || ollamaProgram().isEmpty())
                finish(false, tr("Ollama's installer ended with %1. %2").arg(code).arg(said));
            else
                startOllama();
        });
#endif
    });
}

void HelperParts::startOllama()
{
    say(tr("Starting Ollama ..."));
    const auto tries = std::make_shared<int>(0);
    const auto look = std::make_shared<std::function<void()>>();
    *look = [this, tries, look] {
        askOllama([this, tries, look](const QString &version, const QStringList &) {
            if (!version.isEmpty() || m_cancelled) {
                *look = {};
                finish(!m_cancelled);
                return;
            }
            const int now = ++*tries;
            const QString program = ollamaProgram();
            // Its own window's program starts the server. Where that does not help, the server alone.
            if (now == 4) {
#if defined(Q_OS_WIN)
                if (const QString window = QFileInfo(program).absolutePath() + QStringLiteral("/ollama app.exe"); QFileInfo::exists(window))
                    QProcess::startDetached(window, {QStringLiteral("hidden")});
#elif defined(Q_OS_MACOS)
                if (const qsizetype end = program.indexOf(QLatin1String(".app/")); end > 0)
                    QProcess::startDetached(QStringLiteral("/usr/bin/open"), {QStringLiteral("-a"), program.left(end + 4), QStringLiteral("--args"), QStringLiteral("hidden")});
#endif
            } else if (now == 25) {
                QProcess::startDetached(program, {QStringLiteral("serve")});
            } else if (now > 60) {
                *look = {};
                finish(false, tr("Ollama is there, but it does not answer. Start it once at that computer."));
                return;
            }
            QTimer::singleShot(1000, this, [look] {
                if (*look)
                    (*look)();
            });
        });
    };
    (*look)();
}

void HelperParts::installModel()
{
    say(tr("Asking Ollama for %1 ...").arg(m_model));
    QNetworkRequest request{QUrl(kOllama + QStringLiteral("/api/pull"))};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    m_reply = m_here->post(request, QJsonDocument(QJsonObject{{"model", m_model}, {"stream", true}}).toJson(QJsonDocument::Compact));
    const auto rest = std::make_shared<QByteArray>();
    const auto failed = std::make_shared<QString>();
    const auto good = std::make_shared<bool>(false);
    QNetworkReply *reply = m_reply;
    const auto read = [this, reply, rest, failed, good] {
        *rest += reply->readAll();
        qsizetype end;
        while ((end = rest->indexOf('\n')) >= 0) {
            const QJsonObject now = QJsonDocument::fromJson(rest->left(end)).object();
            rest->remove(0, end + 1);
            if (now.contains(QStringLiteral("error")))
                *failed = now[QStringLiteral("error")].toString();
            const QString status = now[QStringLiteral("status")].toString();
            if (status == QLatin1String("success"))
                *good = true;
            const double all = now[QStringLiteral("total")].toDouble(), done = now[QStringLiteral("completed")].toDouble();
            if (all > 0)
                say(tr("Downloading %1: %2 of %3 MB").arg(m_model).arg(qint64(done / 1e6)).arg(qint64(all / 1e6)), done / all);
            else if (!status.isEmpty())
                say(status);
        }
    };
    connect(reply, &QNetworkReply::readyRead, this, read);
    connect(reply, &QNetworkReply::finished, this, [this, reply, rest, failed, good, read] {
        *rest += '\n';
        read();
        reply->deleteLater();
        if (failed->isEmpty() && !*good)
            *failed = reply->error() == QNetworkReply::ConnectionRefusedError ? tr("Ollama does not answer there.") : reply->errorString();
        finish(*good, *failed);
    });
}
