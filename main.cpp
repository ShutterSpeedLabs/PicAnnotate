#include "ai/gputrials.h"
#include "ai/graphicscards.h"
#include "ai/modelmanager.h"
#include "ai/onnxsession.h"
#include "mcp/mcphost.h"
#include "mcp/mcpstdio.h"
#include "picannotate.h"
#include "ui/branding.h"
#include "ui/theme.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QLocale>
#include <QSplashScreen>
#include <QTimer>
#include <QTranslator>
#include <QtGlobal>

#include <algorithm>
#include <cstdio>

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
    return 0;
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
    bool bridge = false;
    bool headless = false;
    for (int i = 1; i < argc; ++i) {
        bridge = bridge || qstrcmp(argv[i], "--mcp-stdio") == 0;
        headless = headless || qstrcmp(argv[i], "--mcp-headless") == 0;
        if (qstrcmp(argv[i], "--try-gpu") == 0 && i + 1 < argc) {
            QCoreApplication app(argc, argv);
            QCoreApplication::setOrganizationName("ShutterSpeedLabs");
            QCoreApplication::setApplicationName("PicAnnotate");
            return GpuTrials::run(executionProviderFromString(QString::fromLatin1(argv[i + 1])));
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

    if (a.arguments().contains(QStringLiteral("--version")))
        return tellVersion();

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
    if (headless) {
        PicAnnotate w;
        w.resize(1600, 1000);
        w.show();   // onto nothing, but everything is laid out and can be drawn
        ModelManager::instance().tryGraphicsCards();
        McpHost host(&w, true);
        McpStdio stdio;
        serveStdio(host.server(), &stdio);
        return QApplication::exec();
    }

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
    const int remaining = std::max(0, 900 - int(splashShown.elapsed()));
    QTimer::singleShot(remaining, &splash, [&splash, &w] { splash.finish(&w); });
    return a.exec();
}
