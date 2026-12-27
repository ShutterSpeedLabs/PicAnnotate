#include "mcpstdio.h"

#include "mcpaccess.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QProcess>
#include <QThread>
#include <QTimer>

#include <cstdio>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

constexpr qsizetype kMaxLine = 32 * 1024 * 1024;

QByteArray compact(const QJsonObject &message)
{
    return QJsonDocument(message).toJson(QJsonDocument::Compact);
}

// Hands `line` to the server and the answer, if any, to `write`.
template <typename Write>
void dispatchLine(McpServer *server, const QByteArray &line, const Write &write)
{
    if (line.trimmed().isEmpty())
        return;
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(line, &parse);
    if (!document.isObject()) {
        write(compact(McpServer::errorReply(QJsonValue(), -32700,
                          QStringLiteral("Not a JSON object: %1").arg(parse.errorString()), 400)
                          .message));
        return;
    }
    server->handle(document.object(), nullptr, [write](const McpServer::Reply &reply) {
        if (!reply.message.isEmpty())
            write(compact(reply.message));
    });
}

} // namespace

// ---- pipe ------------------------------------------------------------------

McpPipe::McpPipe(McpServer *server, QObject *parent)
    : QObject(parent), m_server(server), m_pipe(new QLocalServer(this))
{
    m_pipe->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_pipe, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *socket = m_pipe->nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            auto buffer = std::make_shared<QByteArray>();
            connect(socket, &QLocalSocket::readyRead, this, [this, socket, buffer] {
                *buffer += socket->readAll();
                if (buffer->size() > kMaxLine) {
                    socket->abort();
                    return;
                }
                QPointer<QLocalSocket> alive(socket);
                qsizetype end;
                while (alive && (end = buffer->indexOf('\n')) >= 0) {
                    const QByteArray line = buffer->left(end);
                    buffer->remove(0, end + 1);
                    dispatchLine(m_server, line, [alive](const QByteArray &answer) {
                        if (alive)
                            alive->write(answer + '\n');
                    });
                }
            });
        }
    });
}

QString McpPipe::name()
{
    // One per user, so two people on one PC never reach each other's window.
    const QByteArray user = QDir::homePath().toUtf8();
    return QStringLiteral("PicAnnotate-mcp-")
           + QString::fromLatin1(QCryptographicHash::hash(user, QCryptographicHash::Sha256)
                                     .toHex().left(16));
}

bool McpPipe::start(QString *error)
{
    if (m_pipe->isListening())
        return true;
    // Another window already answers for this user: agents keep talking to it.
    QLocalSocket probe;
    probe.connectToServer(name());
    if (probe.waitForConnected(200)) {
        if (error)
            *error = QCoreApplication::translate("McpPipe",
                         "Another PicAnnotate window is already connected to agents.");
        return false;
    }
    QLocalServer::removeServer(name());
    if (m_pipe->listen(name()))
        return true;
    if (error)
        *error = m_pipe->errorString();
    return false;
}

void McpPipe::stop()
{
    m_pipe->close();
    const auto sockets = m_pipe->findChildren<QLocalSocket *>();
    for (QLocalSocket *socket : sockets)
        socket->abort();
}

// ---- standard input and output ---------------------------------------------

McpStdio::McpStdio(QObject *parent)
    : QObject(parent)
{
}

McpStdio::~McpStdio()
{
    // The reader is blocked on input that may never come. The process is
    // ending, so it is left to end with it rather than waited for.
    if (m_reader && m_reader->isRunning()) {
        m_reader->disconnect(this);
        m_reader.release();
    }
}

void McpStdio::start()
{
    m_reader.reset(QThread::create([this] {
        QByteArray buffer;
        char chunk[65536];
        for (;;) {
#ifdef Q_OS_WIN
            DWORD got = 0;
            if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), chunk, sizeof(chunk), &got, nullptr)
                || got == 0)
                break;
#else
            const ssize_t got = ::read(0, chunk, sizeof(chunk));
            if (got <= 0)
                break;
#endif
            buffer.append(chunk, qsizetype(got));
            if (buffer.size() > kMaxLine)
                break;
            qsizetype end;
            while ((end = buffer.indexOf('\n')) >= 0) {
                emit line(buffer.left(end));   // queued: the receiver lives on the main thread
                buffer.remove(0, end + 1);
            }
        }
        emit closed();
    }));
    m_reader->start();
}

void McpStdio::write(const QByteArray &message)
{
    const QByteArray out = message + '\n';
#ifdef Q_OS_WIN
    const HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
    qsizetype sent = 0;
    while (sent < out.size()) {
        DWORD wrote = 0;
        if (!WriteFile(handle, out.constData() + sent, DWORD(out.size() - sent), &wrote, nullptr)
            || wrote == 0)
            return;
        sent += wrote;
    }
#else
    std::fwrite(out.constData(), 1, size_t(out.size()), stdout);
    std::fflush(stdout);
#endif
}

void serveStdio(McpServer *server, McpStdio *stdio)
{
    QObject::connect(stdio, &McpStdio::line, server, [server, stdio](const QByteArray &message) {
        dispatchLine(server, message, [stdio](const QByteArray &answer) { stdio->write(answer); });
    }, Qt::QueuedConnection);
    // Not quit(): that asks the window first, which would ask about unsaved changes, and nobody is
    // there to answer. The program would stay for ever.
    QObject::connect(stdio, &McpStdio::closed, qApp, [] { QCoreApplication::exit(0); }, Qt::QueuedConnection);
    stdio->start();
}

// ---- bridge ----------------------------------------------------------------

McpBridge::McpBridge(QObject *parent)
    : QObject(parent), m_stdio(new McpStdio(this)), m_socket(new QLocalSocket(this))
{
    connect(m_stdio, &McpStdio::line, this, &McpBridge::onLine, Qt::QueuedConnection);
    connect(m_stdio, &McpStdio::closed, qApp, &QCoreApplication::quit, Qt::QueuedConnection);
    auto buffer = std::make_shared<QByteArray>();
    connect(m_socket, &QLocalSocket::readyRead, this, [this, buffer] {
        *buffer += m_socket->readAll();
        qsizetype end;
        while ((end = buffer->indexOf('\n')) >= 0) {
            m_stdio->write(buffer->left(end));
            buffer->remove(0, end + 1);
        }
    });
    connect(m_socket, &QLocalSocket::connected, this, [this, buffer] {
        buffer->clear();
        m_connecting = false;
        for (const QByteArray &message : std::as_const(m_pending))
            m_socket->write(message + '\n');
        m_pending.clear();
    });
    connect(m_socket, &QLocalSocket::errorOccurred, this, [this] {
        if (!m_connecting)
            return;   // the window closed; the next message opens it again
        if (++m_attempts > 60) {
            failPending(tr("PicAnnotate did not start in time."));
            return;
        }
        QTimer::singleShot(500, this, [this] { m_socket->connectToServer(McpPipe::name()); });
    });
}

void McpBridge::start()
{
    m_stdio->start();
}

void McpBridge::onLine(const QByteArray &message)
{
    if (message.trimmed().isEmpty())
        return;
    if (m_socket->state() == QLocalSocket::ConnectedState) {
        m_socket->write(message + '\n');
        return;
    }
    m_pending.append(message);
    if (!m_connecting)
        connectToWindow();
}

void McpBridge::connectToWindow()
{
    if (!McpAccess::enabled()) {
        failPending(tr("PicAnnotate is not letting agents in. Ask the user to open PicAnnotate, "
                       "choose AI > Agents (MCP), and turn on \"Let agents use PicAnnotate\"."));
        return;
    }
    m_connecting = true;
    m_attempts = 0;
    QLocalSocket probe;
    probe.connectToServer(McpPipe::name());
    if (!probe.waitForConnected(500))
        QProcess::startDetached(QCoreApplication::applicationFilePath(), {});
    probe.abort();
    m_socket->connectToServer(McpPipe::name());
}

void McpBridge::failPending(const QString &reason)
{
    m_connecting = false;
    const QList<QByteArray> pending = std::exchange(m_pending, {});
    for (const QByteArray &message : pending) {
        const QJsonValue id = QJsonDocument::fromJson(message).object().value(QStringLiteral("id"));
        if (id.isString() || id.isDouble())
            m_stdio->write(compact(McpServer::errorReply(id, -32603, reason, 500).message));
    }
}
