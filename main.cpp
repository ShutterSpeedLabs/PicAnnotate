#include "ai/cudasetup.h"
#include "ai/gputrials.h"
#include "ai/graphicscards.h"
#include "ai/modeldownload.h"
#include "ai/modelmanager.h"
#include "ai/onnxsession.h"
#include "mcp/mcphost.h"
#include "mcp/mcpstdio.h"
#include "picannotate.h"
#include "remote/helper.h"
#include "remote/relay.h"
#include "remote/remotedisk.h"
#include "remote/wire.h"
#include "remote/workplace.h"
#include "ui/branding.h"
#include "ui/theme.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QEventLoop>
#include <QLocale>
#include <QSettings>
#include <QSplashScreen>
#include <QTimer>
#include <QTranslator>
#include <QtGlobal>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include <opencv2/core/utils/logger.hpp>

namespace {

// --version: what this build is, which graphics cards the computer has, and what came
// of trying them. Touches no card.
int tellVersion()
{
    std::printf("PicAnnotate %s, Qt %s, OpenCV %s, ONNX Runtime %s\n", qPrintable(Branding::version()), qVersion(),
                CV_VERSION, qPrintable(ModelManager::onnxRuntimeVersion()));
    for (const GraphicsCard &card : GraphicsCards::list())
        std::printf("card: %s\n", card.describe().toUtf8().constData());
    for (ExecutionProvider provider : OnnxSession::availableProviders()) {
        if (provider != ExecutionProvider::Cpu)
            std::printf("%s\n", GpuTrials::describe(provider, GpuTrials::result(provider)).toUtf8().constData());
    }
    std::printf("models run on: %s\n",
                executionProviderDisplayName(ModelManager::instance().preferredProvider()).toUtf8().constData());
    // Whether a window on another computer can work with it, and in which language.
    std::printf("helper: %d\n", RemoteWire::kProtocol);
    return 0;
}

// --get-cuda: what "Get CUDA" in Preferences does, for a computer without a screen.
int getCuda()
{
    if (CudaSetup::packages().isEmpty()) {
        std::printf("%s\n", qPrintable(CudaSetup::obstacle()));
        return 1;
    }
    // Only a word of warning: the card may be put in later.
    if (const QString why = CudaSetup::obstacle(); !why.isEmpty())
        std::printf("Note: %s\n", qPrintable(why));
    CudaSetup &cuda = CudaSetup::instance();
    qint64 told = -1;
    QObject::connect(&cuda, &CudaSetup::progress, [&told](qint64 received, qint64 total) {
        if (total > 0 && received * 20 / total != told) {
            told = received * 20 / total;
            std::printf("%lld of %lld MB\n", received / 1000000, total / 1000000);
            std::fflush(stdout);
        }
    });
    QObject::connect(&cuda, &CudaSetup::finished, [](bool ok, const QString &error) {
        std::printf("%s\n", ok ? qPrintable(QStringLiteral("CUDA is in ") + CudaSetup::folder()) : qPrintable(error));
        QCoreApplication::exit(ok ? 0 : 1);
    });
    QTimer::singleShot(0, &cuda, &CudaSetup::start);
    return QCoreApplication::exec();
}

// --get-model ID...: downloads models of the catalogue, with their other halves, and
// selects them. For setting up a computer from a script.
int getModels(const QStringList &wanted)
{
    ModelManager &manager = ModelManager::instance();
    for (const QString &id : wanted) {
        if (!manager.registry().model(id)) {
            std::printf("There is no model called %s. The models:\n", qPrintable(id));
            for (const ModelSpec &spec : manager.registry().allModels()) {
                if (spec.isDownloadable())
                    std::printf("  %-28s %5lld MB  %s\n", qPrintable(spec.id), (long long)(spec.totalBytes() / 1000000),
                                spec.displayName.toUtf8().constData());
            }
            return 2;
        }
        for (const QString &missing : manager.toDownload(id)) {
            QString error;
            ModelDownload *download = manager.startDownload(missing, &error);
            bool ok = false;
            if (download) {
                const ModelSpec *spec = manager.registry().model(missing);
                std::printf("%s: %lld MB, licence: %s %s\n", qPrintable(missing), (long long)(spec->totalBytes() / 1000000),
                            qPrintable(spec->license), qPrintable(spec->licenseUrl));
                std::fflush(stdout);
                QEventLoop loop;
                QObject::connect(download, &ModelDownload::finished, &loop, [&](bool worked, const QString &why) {
                    ok = worked;
                    error = why;
                    loop.quit();
                });
                loop.exec();
            }
            if (!ok) {
                std::printf("%s could not be downloaded: %s\n", qPrintable(missing), qPrintable(error));
                return 1;
            }
        }
        QString why;
        if (!manager.isUsable(id, &why)) {
            std::printf("%s\n", qPrintable(why));
            return 1;
        }
        manager.use(id);
        std::printf("%s is ready and in use.\n", qPrintable(id));
    }
    return 0;
}

// The last step, when everything is closed and saved.
int leave(int code)
{
#ifdef Q_OS_LINUX
    // Some drivers for graphics cards crash while they are unloaded, which the system would
    // report as a crash of this program.
    if (OnnxSession::loadedADriver()) {
        QSettings().sync();
        std::fflush(nullptr);
        std::_Exit(code);
    }
#endif
    return code;
}

// For an agent alone: no window that anybody sees.
int serve()
{
    PicAnnotate w;
    w.resize(1600, 1000);
    w.show();   // onto nothing, but everything is laid out and can be drawn
    ModelManager::instance().tryGraphicsCards();
    McpHost host(&w, true);
    McpStdio stdio;
    serveStdio(host.server(), &stdio);
    return QApplication::exec();
}

int show(QApplication &a)
{
    // The splash stays up while the main window is built, and at least long
    // enough to be seen; a click dismisses it early.
    QSplashScreen splash(Branding::splash(a.devicePixelRatio()));
    splash.setAttribute(Qt::WA_TranslucentBackground);
    splash.show();
    QApplication::processEvents();
    QElapsedTimer splashShown;
    splashShown.start();

    PicAnnotate w;
    McpHost agents(&w, false);
    w.setMcpHost(&agents);
    w.show();
    agents.apply();
    // Something to open on the command line, as when a file is dropped on the program's icon.
    for (const QString &given : a.arguments().mid(1)) {
        if (given.startsWith(QLatin1String("--")) || !QFileInfo::exists(given))
            continue;
        QTimer::singleShot(0, &w, [&w, path = QFileInfo(given).absoluteFilePath()] { w.openAtStart(path); });
        break;
    }
    const int remaining = std::max(0, 900 - int(splashShown.elapsed()));
    QTimer::singleShot(remaining, &splash, [&splash, &w] { splash.finish(&w); });
    return a.exec();
}

} // namespace

/**
+ * Main function that initializes the application, sets up the translator for internationalization,
+ * creates the main application window, and starts the event loop.
+ *
+ * @param argc number of command line arguments
+ * @param argv array of command line arguments
+ *
+ * @return exit code indicating the termination status of the program
+ *
+ * @throws None
+ */
int main(int argc, char *argv[])
{
    OnnxSession::forbidTelemetry();

    // OpenCV logs at INFO by default here, so every plugin probe and every ONNX
    // node it parses lands in the console and buries the application's own
    // output. Warnings and above are the level worth reading. OPENCV_LOG_LEVEL
    // is OpenCV's own override, so anyone who set it deliberately keeps it.
    if (qEnvironmentVariableIsEmpty("OPENCV_LOG_LEVEL"))
        cv::utils::logging::setLogLevel(cv::utils::logging::LOG_LEVEL_WARNING);

    // How agents start PicAnnotate (see docs/AGENTS_MCP.md):
    //   --mcp-stdio     passes messages between the agent and the open window
    //   --mcp-headless  serves the agent from this process, with no window
    // How PicAnnotate starts itself, so that a bad graphics driver ends that process
    // and not this one (see GpuTrials):
    //   --try-gpu webgpu|cuda
    // How it works for a window on another computer (see docs/REMOTE.md):
    //   --helper          does the work
    //   --helper-connect  what SSH starts: passes messages to the helper
    //   --helper-stop     ends it; --helper-forget also deletes what it has kept
    // And --get-cuda, --get-model, --version: see above.
    bool bridge = false;
    bool headless = false;
    for (int i = 1; i < argc; ++i) {
        bridge = bridge || qstrcmp(argv[i], "--mcp-stdio") == 0;
        headless = headless || qstrcmp(argv[i], "--mcp-headless") == 0;
        if (qstrcmp(argv[i], "--try-gpu") == 0 && i + 1 < argc) {
            QCoreApplication app(argc, argv);
            QCoreApplication::setOrganizationName("ShutterSpeedLabs");
            QCoreApplication::setApplicationName("PicAnnotate");
            WorkPlace::stayHere();
            return leave(GpuTrials::run(executionProviderFromString(QString::fromLatin1(argv[i + 1]))));
        }
        // Before there is a window: a computer that is only reached through SSH has no screen.
        if (qstrcmp(argv[i], "--version") == 0) {
            QCoreApplication app(argc, argv);
            QCoreApplication::setOrganizationName("ShutterSpeedLabs");
            QCoreApplication::setApplicationName("PicAnnotate");
            WorkPlace::stayHere();
            return tellVersion();
        }
        if (qstrcmp(argv[i], "--get-cuda") == 0) {
            QCoreApplication app(argc, argv);
            QCoreApplication::setOrganizationName("ShutterSpeedLabs");
            QCoreApplication::setApplicationName("PicAnnotate");
            return getCuda();
        }
        // For a window on another computer (see remote/helper.h): SSH starts the second one,
        // which passes everything on to the first.
        const QByteArray wish(argv[i]);
        if (wish == "--helper" || wish == "--helper-connect" || wish == "--helper-stop" || wish == "--helper-forget") {
            QCoreApplication app(argc, argv);
            QCoreApplication::setOrganizationName("ShutterSpeedLabs");
            QCoreApplication::setApplicationName("PicAnnotate");
            QCoreApplication::setApplicationVersion(Branding::version());
            if (wish == "--helper-connect")
                return runRelay();
            if (wish == "--helper-stop")
                return runHelperStop();
            if (wish == "--helper-forget")
                return runHelperForget(app.arguments().contains(QStringLiteral("everything")));
            GpuTrials::instance().setCommand(QCoreApplication::applicationFilePath(), {}, 120000);
            return leave(runHelper());
        }
        if (qstrcmp(argv[i], "--get-model") == 0) {
            QCoreApplication app(argc, argv);
            QCoreApplication::setOrganizationName("ShutterSpeedLabs");
            QCoreApplication::setApplicationName("PicAnnotate");
            return getModels(app.arguments().mid(i + 1));
        }
    }
    if (bridge) {
        QCoreApplication app(argc, argv);
        QCoreApplication::setOrganizationName("ShutterSpeedLabs");
        QCoreApplication::setApplicationName("PicAnnotate");
        McpBridge link;
        link.start();
        return QCoreApplication::exec();
    }
    if (headless) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
#ifdef Q_OS_WIN
        // The offscreen platform has no fonts of its own; labels need some.
        if (qEnvironmentVariableIsEmpty("QT_QPA_FONTDIR"))
            qputenv("QT_QPA_FONTDIR", qgetenv("SystemRoot") + "\\Fonts");
#endif
    }

    QApplication a(argc, argv);

    // QSettings keys off these, and the main window stores its panel layout there.
    QApplication::setOrganizationName("ShutterSpeedLabs");
    QApplication::setApplicationName("PicAnnotate");
    QApplication::setApplicationVersion(Branding::version());
    // Every window and dialog, and the taskbar button, take this icon.
    QApplication::setWindowIcon(Branding::appIcon());

    // Paths such as "workstation:/home/anna/images" work from here on.
    RemoteDisk::install();
    // Only the program itself can try a card; a test would start its tests again.
    GpuTrials::instance().setCommand(QCoreApplication::applicationFilePath(), {}, 120000);

    // Before any widget exists, so nothing is created with the default palette.
    Theme::apply(a);

    QTranslator translator;
    const QStringList uiLanguages = QLocale::system().uiLanguages();
    for (const QString &locale : uiLanguages) {
        const QString baseName = "PicAnnotate_" + QLocale(locale).name();
        if (translator.load(":/i18n/" + baseName)) {
            a.installTranslator(&translator);
            break;
        }
    }
    return leave(headless ? serve() : show(a));
}
