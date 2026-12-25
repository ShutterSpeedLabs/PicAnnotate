#include "relay.h"

#include "helper.h"
#include "helperfiles.h"
#include "wire.h"

#include "../ai/trainrun.h"


#include <QFileInfo>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLocalSocket>
#include <QProcess>
#include <QSemaphore>
#include <QStandardPaths>
#include <QThread>

#include <atomic>
#include <cstdio>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

// So much may wait for the helper to take it; then no more is read from the connection.
constexpr int kMostWaiting = 32;          // pieces of 64 KB
constexpr int kPiece = 65536;

#ifdef Q_OS_WIN
const QString kTask = QStringLiteral("PicAnnotate helper");
QString s_why;      // what kept the task from being started
#endif

qint64 readSome(char *to)
{
#ifdef Q_OS_WIN
    DWORD got = 0;
    return ReadFile(GetStdHandle(STD_INPUT_HANDLE), to, kPiece, &got, nullptr) ? qint64(got) : -1;
#else
    return ::read(0, to, kPiece);
#endif
}

bool writeAll(const QByteArray &bytes)
{
    qsizetype sent = 0;
    while (sent < bytes.size()) {
#ifdef Q_OS_WIN
        DWORD wrote = 0;
        if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), bytes.constData() + sent, DWORD(std::min<qsizetype>(bytes.size() - sent, 1 << 20)), &wrote, nullptr) || wrote == 0)
            return false;
#else
        const ssize_t wrote = ::write(1, bytes.constData() + sent, size_t(bytes.size() - sent));
        if (wrote <= 0)
            return false;
#endif
        sent += qsizetype(wrote);
    }
    return true;
}

// The helper has to outlive this connection, and to run where the graphics card is.
void startHelper(bool lastTry)
{
    // The tests put nothing into this computer's list of tasks.
    lastTry = lastTry || qEnvironmentVariableIsSet("PICANNOTATE_TEST_PLAIN_HELPER");
    const QString self = QCoreApplication::applicationFilePath();
    const QStringList arguments{QStringLiteral("--helper")};
#if defined(Q_OS_WIN)
    // Windows ends whatever a connection has started together with the connection. A task
    // that belongs to the person at the screen is no part of it, and runs in their session.
    if (!lastTry) {
        const QString tasks = QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("System32/schtasks.exe"));
        QProcess task;
        task.start(QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("System32/whoami.exe")), QStringList());
        task.waitForFinished(5000);
        const QString person = QString::fromLocal8Bit(task.readAllStandardOutput()).trimmed();
        // As a file: a task that is described in the command line ends after three days, or
        // when a laptop runs on its battery, and a training with it.
        const QString text = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">"
                                            "<Principals><Principal id=\"Author\"><UserId>%1</UserId><LogonType>InteractiveToken</LogonType><RunLevel>LeastPrivilege</RunLevel></Principal></Principals>"
                                            "<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
                                            "<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><AllowStartOnDemand>true</AllowStartOnDemand><ExecutionTimeLimit>PT0S</ExecutionTimeLimit>"
                                            "<Priority>5</Priority></Settings><Actions Context=\"Author\"><Exec><Command>%2</Command><Arguments>--helper</Arguments></Exec></Actions></Task>\r\n")
                                 .arg(person.toHtmlEscaped(), QDir::toNativeSeparators(self).toHtmlEscaped());
        // An ordinary file: Qt keeps a temporary one open, and schtasks cannot read it then.
        QFile file(QDir::temp().filePath(QStringLiteral("picannotate-helper-%1.xml").arg(QCoreApplication::applicationPid())));
        if (file.open(QIODevice::WriteOnly)) {
            file.write("\xff\xfe", 2);
            file.write(reinterpret_cast<const char *>(text.utf16()), text.size() * 2);
            file.close();
            task.start(tasks, {QStringLiteral("/Create"), QStringLiteral("/F"), QStringLiteral("/TN"), kTask, QStringLiteral("/XML"), QDir::toNativeSeparators(file.fileName())});
            task.waitForFinished(10000);
            if (task.exitCode() != 0)
                s_why = QString::fromLocal8Bit(task.readAllStandardError()).simplified();
            file.remove();
        }
        task.start(tasks, {QStringLiteral("/Run"), QStringLiteral("/TN"), kTask});
        task.waitForFinished(10000);
        if (task.exitCode() != 0 && s_why.isEmpty())
            s_why = QString::fromLocal8Bit(task.readAllStandardError()).simplified();
        return;
    }
    // Nobody is logged in there. Without a session there may be no graphics card, but the
    // processor works.
    QProcess process;
    process.setProgram(self);
    process.setArguments(arguments);
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_BREAKAWAY_FROM_JOB | DETACHED_PROCESS;
        args->inheritHandles = false;
    });
    // The window can then say why models may not run on the graphics card.
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("PICANNOTATE_HELPER_WHY"), s_why.isEmpty() ? QStringLiteral("nobody is logged in at the screen") : s_why);
    process.setProcessEnvironment(environment);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    if (process.startDetached())
        return;
    // Not everything that is started from may be left like that.
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= DETACHED_PROCESS;
        args->inheritHandles = false;
    });
    process.startDetached();
#elif defined(Q_OS_MACOS)
    if (!lastTry) {
        const QString path = QDir::homePath() + QStringLiteral("/Library/Application Support/PicAnnotate/helper.plist");
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        if (file.open(QIODevice::WriteOnly)) {
            file.write(QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                                      "<plist version=\"1.0\"><dict><key>Label</key><string>com.shutterspeedlabs.picannotate.helper</string>"
                                      "<key>ProgramArguments</key><array><string>%1</string><string>--helper</string></array>"
                                      "<key>ProcessType</key><string>Interactive</string><key>AbandonProcessGroup</key><true/></dict></plist>\n").arg(self.toHtmlEscaped()).toUtf8());
            file.close();
        }
        const QString place = QStringLiteral("gui/%1").arg(getuid());
        QProcess control;
        control.start(QStringLiteral("launchctl"), {QStringLiteral("bootout"), place + QStringLiteral("/com.shutterspeedlabs.picannotate.helper")});
        control.waitForFinished(5000);
        control.start(QStringLiteral("launchctl"), {QStringLiteral("bootstrap"), place, path});
        control.waitForFinished(5000);
        control.start(QStringLiteral("launchctl"), {QStringLiteral("kickstart"), place + QStringLiteral("/com.shutterspeedlabs.picannotate.helper")});
        control.waitForFinished(5000);
        return;
    }
    QProcess::startDetached(self, arguments, QDir::homePath());
#else
    Q_UNUSED(lastTry);
    QProcess process;
    process.setProgram(self);
    process.setArguments(arguments);
    process.setWorkingDirectory(QDir::homePath());
    // Else the connection would stay open for as long as the helper holds its ends.
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.startDetached();    // in a session of its own
#endif
}

bool reach(QLocalSocket *socket, int ms)
{
    QElapsedTimer clock;
    clock.start();
    do {
        socket->connectToServer(RemoteHelper::pipeName());
        if (socket->waitForConnected(500))
            return true;
        QThread::msleep(150);
    } while (clock.elapsed() < ms);
    return false;
}

} // namespace

int runRelay()
{
    QLocalSocket socket;
    if (!reach(&socket, 1)) {
        startHelper(false);
        if (!reach(&socket, 12000)) {
            startHelper(true);
            if (!reach(&socket, 12000)) {
                writeAll("\nPICANNOTATE-PROBLEM PicAnnotate could not be started on the other computer. Try to start it there by hand once.\n");
                return 4;
            }
        }
    }
    writeAll(RemoteWire::greeting());

    // Reading blocks, so it has a thread. It waits when the helper is slower than the line.
    QSemaphore room(kMostWaiting);
    std::atomic_int held{0};
    std::atomic_bool over{false};
    QObject here;
    QThread *reader = QThread::create([&] {
        QByteArray piece(kPiece, Qt::Uninitialized);
        for (;;) {
            const qint64 got = readSome(piece.data());
            if (got <= 0)
                break;
            room.acquire();
            if (over)
                return;
            ++held;
            const QByteArray some = piece.left(got);
            QMetaObject::invokeMethod(&here, [&, some] { socket.write(some); }, Qt::QueuedConnection);
        }
        QMetaObject::invokeMethod(qApp, &QCoreApplication::quit, Qt::QueuedConnection);
    });
    qint64 written = 0;
    QObject::connect(&socket, &QLocalSocket::bytesWritten, &here, [&](qint64 bytes) {
        // Pieces are often much smaller than they may be: when all is out, all have room again.
        if (socket.bytesToWrite() == 0) {
            written = 0;
            room.release(held.exchange(0));
            return;
        }
        for (written += bytes; written >= kPiece && held > 0; written -= kPiece) {
            --held;
            room.release();
        }
    });
    QObject::connect(&socket, &QLocalSocket::readyRead, &here, [&] {
        if (!writeAll(socket.readAll()))
            QCoreApplication::quit();
    });
    QObject::connect(&socket, &QLocalSocket::disconnected, qApp, &QCoreApplication::quit);
    reader->start();
    if (socket.bytesAvailable() > 0)
        writeAll(socket.readAll());
    const int result = QCoreApplication::exec();
    over = true;
    room.release();
    std::fflush(nullptr);
    // The reader may be blocked for ever: the process ends without it.
#ifdef Q_OS_WIN
    TerminateProcess(GetCurrentProcess(), UINT(result));
#else
    _exit(result);
#endif
    return result;
}

// Asks a helper that is at work to end, and waits until it has. False: it must not.
static bool stopHelper(bool forget)
{
    QLocalSocket socket;
    socket.connectToServer(RemoteHelper::pipeName());
    if (!socket.waitForConnected(500))
        return true;    // none is at work
    socket.write(RemoteWire::packed({{{"op", "quit"}, {"id", 1}, {"forget", forget}}, {}}));
    RemoteWire wire;
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < 15000 && socket.state() == QLocalSocket::ConnectedState) {
        socket.waitForReadyRead(500);
        wire.feed(socket.readAll());
        while (const auto message = wire.next()) {
            if (message->head.contains(QStringLiteral("error"))) {
                writeAll("\nPICANNOTATE-PROBLEM " + message->head[QStringLiteral("error")].toString().toUtf8() + "\n");
                return false;
            }
        }
    }
    // The pipe goes before the program does.
    for (int i = 0; i < 40; ++i) {
        QLocalSocket probe;
        probe.connectToServer(RemoteHelper::pipeName());
        if (!probe.waitForConnected(100))
            return true;
        probe.abort();
        QThread::msleep(250);
    }
    writeAll("\nPICANNOTATE-PROBLEM PicAnnotate does not end on the other computer.\n");
    return false;
}

int runHelperStop()
{
    return stopHelper(false) ? 0 : 5;
}

int runHelperForget(bool everything)
{
    if (!stopHelper(true))
        return 5;
    if (everything) {
        // Only what came through a helper: the models and the Python of a PicAnnotate that is
        // used on this computer itself stay.
        for (const QString &path : HelperFiles::brought()) {
            QFile::remove(path);
            QDir().rmdir(QFileInfo(path).absolutePath());    // only when it is empty
        }
        for (const char *own : {"training-env", "detector-env", "python"}) {
            QDir made(TrainRun::homeFolder() + QLatin1Char('/') + QLatin1String(own));
            if (made.exists(QStringLiteral("made-by-helper.txt")))
                made.removeRecursively();
        }
    }
    QDir(RemoteHelper::folder()).removeRecursively();
#if defined(Q_OS_WIN)
    // It says so when there is none, which nobody needs to read.
    QProcess task;
    task.start(QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("System32/schtasks.exe")),
               {QStringLiteral("/Delete"), QStringLiteral("/F"), QStringLiteral("/TN"), kTask});
    task.waitForFinished(10000);
#elif defined(Q_OS_MACOS)
    QProcess control;
    control.start(QStringLiteral("launchctl"), {QStringLiteral("bootout"), QStringLiteral("gui/%1/com.shutterspeedlabs.picannotate.helper").arg(getuid())});
    control.waitForFinished(10000);
    QFile::remove(QDir::homePath() + QStringLiteral("/Library/Application Support/PicAnnotate/helper.plist"));
#endif
    return 0;
}
