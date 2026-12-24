#include "helper.h"

#include "helperimages.h"
#include "helpermodels.h"
#include "helpertraining.h"
#include "helpertunnels.h"

#include "../ai/cudasetup.h"
#include "../ai/gputrials.h"
#include "../ai/graphicscards.h"
#include "../ai/modelmanager.h"
#include "../ai/onnxsession.h"

#include "workplace.h"

#include <QSet>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QSysInfo>
#include <QThread>
#include <QTimer>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

int RemoteHelper::s_idleMs = 30 * 60 * 1000;

// ---- a request ------------------------------------------------------------------------------

HelperCall::HelperCall(QObject *session, const RemoteMessage &message, const std::function<void(const RemoteMessage &)> &send)
    : m_session(session)
    , m_message(message)
    , m_send(send)
{
}

void HelperCall::answer(const QJsonObject &data, const QVector<QByteArray> &parts) const
{
    m_send({{{"answer", m_message.head[QStringLiteral("id")]}, {"data", data}}, parts});
}

void HelperCall::refuse(const QString &code, const QString &error, const QJsonObject &data) const
{
    m_send({{{"answer", m_message.head[QStringLiteral("id")]}, {"code", code}, {"error", error.isEmpty() ? QStringLiteral("It did not work.") : error}, {"data", data}}, {}});
}

// ---- the helper -----------------------------------------------------------------------------

RemoteHelper::RemoteHelper(QObject *parent)
    : QObject(parent)
    , m_server(new QLocalServer(this))
    , m_idle(new QTimer(this))
    , m_images(std::make_unique<HelperImages>(folder() + QStringLiteral("/images")))
{
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_server, &QLocalServer::newConnection, this, &RemoteHelper::onConnection);
    connect(m_idle, &QTimer::timeout, this, &RemoteHelper::look);

    handle(QStringLiteral("hello"), [this](const HelperCallPtr &call) { sayHello(call); });
    handle(QStringLiteral("quit"), [this](const HelperCallPtr &call) {
        // For a newer version, which cannot replace a program that runs.
        if (!m_busy.isEmpty()) {
            call->refuse(QStringLiteral("busy"), tr("A training is at work there. The new version can come when it is over."));
            return;
        }
        call->answer();
        QTimer::singleShot(200, qApp, &QCoreApplication::quit);
    });
    // Once a card has been tried, models run on it: the windows load theirs anew.
    connect(&ModelManager::instance(), &ModelManager::preferredProviderChanged, this, [this](ExecutionProvider provider) {
        const QJsonObject news{{"event", "about"}, {"about", QJsonObject{{"provider", executionProviderToString(provider)}, {"trying", GpuTrials::instance().isRunning()}}}};
        for (auto it = m_sessions.cbegin(); it != m_sessions.cend(); ++it)
            send(it.key(), {news, {}});
    });
    m_models = std::make_unique<HelperModels>(this);
    new HelperTraining(this);
    new HelperTunnels(this);
}

RemoteHelper::~RemoteHelper()
{
    m_models.reset();
}

QString RemoteHelper::pipeName()
{
    // One per user, as for agents (McpPipe).
    const QByteArray user = QDir::homePath().toUtf8() + QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation).toUtf8();
    return QStringLiteral("PicAnnotate-helper-") + QString::fromLatin1(QCryptographicHash::hash(user, QCryptographicHash::Sha256).toHex().left(16));
}

QString RemoteHelper::folder()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/for-others");
}

bool RemoteHelper::start(QString *error)
{
    QLocalSocket probe;
    probe.connectToServer(pipeName());
    if (probe.waitForConnected(300)) {
        *error = QStringLiteral("another helper is at work");
        return false;
    }
    QLocalServer::removeServer(pipeName());
    if (!m_server->listen(pipeName())) {
        *error = m_server->errorString();
        return false;
    }
    m_lastWork = QDateTime::currentMSecsSinceEpoch();
    m_idle->start(std::clamp(s_idleMs / 10, 200, 60000));
    return true;
}

void RemoteHelper::onConnection()
{
    while (QLocalSocket *socket = m_server->nextPendingConnection()) {
        m_sessions.insert(socket, std::make_shared<RemoteWire>());
        connect(socket, &QLocalSocket::readyRead, this, [this, socket] {
            const std::shared_ptr<RemoteWire> wire = m_sessions.value(socket);
            if (!wire)
                return;
            wire->feed(socket->readAll());
            while (const std::optional<RemoteMessage> message = wire->next())
                onMessage(socket, *message);
            if (wire->isBroken())
                socket->abort();
        });
        connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
            if (m_sessions.remove(socket) > 0)
                emit sessionClosed(socket);
            m_lastWork = QDateTime::currentMSecsSinceEpoch();
            socket->deleteLater();
        });
    }
}

void RemoteHelper::send(QLocalSocket *socket, const RemoteMessage &message)
{
    socket->write(RemoteWire::packed(message));
}

void RemoteHelper::tell(QObject *session, const QJsonObject &head, const QVector<QByteArray> &parts)
{
    auto *socket = qobject_cast<QLocalSocket *>(session);
    if (socket && m_sessions.contains(socket))
        send(socket, {head, parts});
}

void RemoteHelper::onMessage(QLocalSocket *socket, const RemoteMessage &message)
{
    m_lastWork = QDateTime::currentMSecsSinceEpoch();
    const QPointer<QLocalSocket> alive(socket);
    const auto call = std::make_shared<HelperCall>(socket, message, [this, alive](const RemoteMessage &answer) {
        // Models answer from their own thread.
        const auto deliver = [this, alive, answer] {
            if (alive && m_sessions.contains(alive.data()))
                send(alive.data(), answer);
        };
        if (QThread::currentThread() == thread())
            deliver();
        else
            QMetaObject::invokeMethod(this, deliver, Qt::QueuedConnection);
    });
    const Handler handler = m_handlers.value(call->text("op"));
    if (handler)
        handler(call);
    else if (message.head.contains(QStringLiteral("id")))
        call->refuse(QStringLiteral("op"), tr("The PicAnnotate there does not know how to do that. Update it in AI > Computers."));
}

void RemoteHelper::setBusy(const QString &what, bool busy)
{
    if (busy)
        m_busy.insert(what);
    else
        m_busy.remove(what);
    m_lastWork = QDateTime::currentMSecsSinceEpoch();
}

void RemoteHelper::look()
{
    if (m_sessions.isEmpty() && m_busy.isEmpty() && QDateTime::currentMSecsSinceEpoch() - m_lastWork > s_idleMs)
        QCoreApplication::quit();
}

void RemoteHelper::sayHello(const HelperCallPtr &call)
{
    QJsonArray cards;
    for (const GraphicsCard &card : GraphicsCards::list())
        cards.append(card.name);
    const ExecutionProvider provider = ModelManager::instance().preferredProvider();
    QDir().mkpath(folder());
    const QStorageInfo disk(folder());
    QJsonObject about{{"protocol", RemoteWire::kProtocol},
                      {"version", QStringLiteral(APP_VERSION)},
                      {"computer", QSysInfo::machineHostName()},
                      {"system", QSysInfo::prettyProductName()},
                      {"cards", cards},
                      {"provider", executionProviderToString(provider)},
                      {"trying", GpuTrials::instance().isRunning()},
                      {"folder", folder()},
                      {"disk_free_gb", double(disk.bytesAvailable()) / 1e9}};
#ifdef Q_OS_WIN
    // 0 is where services run, without a screen and mostly without a graphics card.
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    about.insert(QStringLiteral("session"), int(session));
#endif
    // How much faster the card is, for guesses of how long something takes.
    if (const GpuTrial trial = GpuTrials::result(provider); provider != ExecutionProvider::Cpu && trial.cardMs > 0.0 && trial.processorMs > 0.0)
        about.insert(QStringLiteral("card_share"), trial.cardMs / trial.processorMs);
    // An NVIDIA card is faster with a download that nobody has made there yet.
    about.insert(QStringLiteral("cuda"), OnnxSession::availableProviders().contains(ExecutionProvider::Cuda) ? QStringLiteral("there")
                                         : CudaSetup::obstacle().isEmpty()                                   ? QStringLiteral("lacking")
                                                                                                             : QStringLiteral("no"));
    // The memory of an NVIDIA card, from the driver's own program. Not every computer has it.
    const QString smi = QStandardPaths::findExecutable(QStringLiteral("nvidia-smi"));
    if (smi.isEmpty()) {
        call->answer(about);
        return;
    }
    auto *process = new QProcess(this);
    const auto done = std::make_shared<bool>(false);
    const auto finish = [process, call, about, done]() mutable {
        if (std::exchange(*done, true))
            return;
        const QStringList rows = QString::fromUtf8(process->readAllStandardOutput()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        if (const QStringList cells = rows.value(0).split(QLatin1Char(',')); cells.size() == 3) {
            about.insert(QStringLiteral("card"), cells.at(0).trimmed());
            about.insert(QStringLiteral("memory_gb"), cells.at(1).trimmed().toDouble() / 1024.0);
            about.insert(QStringLiteral("memory_used_gb"), cells.at(2).trimmed().toDouble() / 1024.0);
        }
        call->answer(about);
        process->deleteLater();
    };
    connect(process, &QProcess::finished, this, finish);
    connect(process, &QProcess::errorOccurred, this, finish);
    QTimer::singleShot(4000, process, [process] { process->kill(); });
    process->start(smi, {QStringLiteral("--query-gpu=name,memory.total,memory.used"), QStringLiteral("--format=csv,noheader,nounits")});
}

int runHelper()
{
    WorkPlace::stayHere();
    RemoteHelper helper;
    QString error;
    if (!helper.start(&error)) {
        std::fprintf(stderr, "%s\n", qPrintable(error));
        return 3;
    }
    // Trying a card takes some seconds; until then models run on the processor.
    ModelManager::instance().tryGraphicsCards();
    return QCoreApplication::exec();
}
