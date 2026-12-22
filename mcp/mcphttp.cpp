#include "mcphttp.h"

#include "mcpaccess.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

namespace {

const char *reasonFor(int status)
{
    switch (status) {
    case 200: return "OK";
    case 202: return "Accepted";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 411: return "Length Required";
    case 413: return "Content Too Large";
    case 415: return "Unsupported Media Type";
    case 431: return "Request Header Fields Too Large";
    default: return "Error";
    }
}

bool isThisPc(const QString &host)
{
    return host == QLatin1String("localhost") || host == QLatin1String("127.0.0.1")
           || host == QLatin1String("::1") || host == QLatin1String("[::1]");
}

} // namespace

// One client connection: reads a request, answers it, then reads the next.
class McpHttpConnection : public QObject
{
public:
    McpHttpConnection(McpHttp *http, QTcpSocket *socket)
        : QObject(http), m_http(http), m_socket(socket), m_timer(new QTimer(this))
    {
        m_socket->setParent(this);
        m_socket->setReadBufferSize(McpHttp::kMaxBodyBytes + McpHttp::kMaxHeaderBytes);
        m_http->m_connections.insert(this);
        m_timer->setSingleShot(true);
        // A request that dribbles in, or a connection nobody uses, is dropped.
        connect(m_timer, &QTimer::timeout, m_socket, &QTcpSocket::abort);
        connect(m_socket, &QTcpSocket::readyRead, this, [this] { read(); });
        connect(m_socket, &QTcpSocket::disconnected, this, &QObject::deleteLater);
        m_timer->start(kRequestTimeoutMs);
    }
    ~McpHttpConnection() override { m_http->m_connections.remove(this); }

private:
    static constexpr int kRequestTimeoutMs = 30000;
    static constexpr int kIdleTimeoutMs = 300000;

    void read()
    {
        if (m_closing) {
            m_socket->readAll();
            return;
        }
        m_buffer += m_socket->readAll();
        process();
    }

    void process()
    {
        // The next request waits until the current one has been answered.
        while (!m_answering && !m_closing) {
            if (m_bodyBytes < 0) {
                const qsizetype end = m_buffer.indexOf("\r\n\r\n");
                if (end < 0) {
                    if (m_buffer.size() > McpHttp::kMaxHeaderBytes)
                        refuse(431, "Headers too large");
                    return;
                }
                if (end > McpHttp::kMaxHeaderBytes) {
                    refuse(431, "Headers too large");
                    return;
                }
                const QByteArray head = m_buffer.left(end);
                m_buffer.remove(0, end + 4);
                if (!m_timer->isActive() || m_idle) {
                    m_idle = false;
                    m_timer->start(kRequestTimeoutMs);
                }
                if (!acceptHead(head))
                    return;
            }
            if (m_buffer.size() < m_bodyBytes)
                return;
            const QByteArray body = m_buffer.left(m_bodyBytes);
            m_buffer.remove(0, m_bodyBytes);
            m_bodyBytes = -1;
            m_timer->stop();
            answer(body);
        }
    }

    bool acceptHead(const QByteArray &head)
    {
        const QList<QByteArray> lines = head.split('\n');
        const QList<QByteArray> request = lines.first().trimmed().split(' ');
        if (request.size() != 3 || !request.at(2).startsWith("HTTP/1."))
            return refuse(400, "Not an HTTP/1.1 request");
        m_keepAlive = request.at(2) == "HTTP/1.1";
        m_headers.clear();
        for (int i = 1; i < lines.size(); ++i) {
            const QByteArray line = lines.at(i).trimmed();
            const qsizetype colon = line.indexOf(':');
            if (colon <= 0)
                return refuse(400, "Malformed header");
            const QByteArray name = line.left(colon).toLower();
            // Two values for one of these would let two readers disagree.
            if (m_headers.contains(name)
                && (name == "content-length" || name == "host" || name == "authorization"))
                return refuse(400, "Repeated header");
            m_headers.insert(name, line.mid(colon + 1).trimmed());
        }
        if (m_headers.value("connection").toLower().contains("close"))
            m_keepAlive = false;

        // A web page can make a browser send requests here, and with DNS
        // rebinding can even look like this PC, but it cannot hide its Origin
        // or the host name it used.
        if (m_headers.contains("origin")) {
            const QUrl origin(QString::fromLatin1(m_headers.value("origin")));
            if (!isThisPc(origin.host()))
                return refuse(403, "Requests from web pages are not accepted");
        }
        if (!m_http->m_network) {
            const QUrl host(QStringLiteral("http://") + QString::fromLatin1(m_headers.value("host")));
            if (!isThisPc(host.host()))
                return refuse(403, "Unknown host name");
        }

        const QByteArray path = request.at(1).split('?').first();
        if (path != "/mcp")
            return refuse(404, "The MCP address ends in /mcp");

        const QByteArray authorization = m_headers.value("authorization");
        if (!authorization.toLower().startsWith("bearer ")
            || !McpAccess::keyMatches(authorization.mid(7).trimmed()))
            return refuse(401, "Send the access key as \"Authorization: Bearer <key>\". It is in "
                               "PicAnnotate under AI > Agents (MCP).");

        if (request.at(0) != "POST")
            return refuse(405, "Use POST");
        if (m_headers.contains("transfer-encoding"))
            return refuse(411, "Send Content-Length, not chunks");
        bool ok = false;
        const qint64 length = m_headers.value("content-length").toLongLong(&ok);
        if (!ok || length < 0)
            return refuse(411, "Content-Length is required");
        if (length > McpHttp::kMaxBodyBytes)
            return refuse(413, "Request too large");
        if (!m_headers.value("content-type").toLower().startsWith("application/json"))
            return refuse(415, "Content-Type must be application/json");
        if (m_headers.value("expect").toLower() == "100-continue")
            m_socket->write("HTTP/1.1 100 Continue\r\n\r\n");
        m_bodyBytes = length;
        return true;
    }

    void answer(const QByteArray &body)
    {
        QJsonParseError parse;
        const QJsonDocument document = QJsonDocument::fromJson(body, &parse);
        if (!document.isObject()) {
            const auto reply = McpServer::errorReply(
                QJsonValue(), -32700, QStringLiteral("The body must be one JSON object: %1")
                                          .arg(parse.errorString()), 400);
            respond(reply.httpStatus, QJsonDocument(reply.message).toJson(QJsonDocument::Compact));
            return;
        }
        m_answering = true;
        QPointer<McpHttpConnection> self(this);
        m_http->m_server->handle(document.object(), &m_headers, [self](const McpServer::Reply &reply) {
            if (!self)
                return;   // the client went away meanwhile
            self->m_answering = false;
            self->respond(reply.httpStatus,
                          reply.message.isEmpty()
                              ? QByteArray()
                              : QJsonDocument(reply.message).toJson(QJsonDocument::Compact));
            // Queued: this may be running inside process() already.
            QMetaObject::invokeMethod(self, [self] { if (self) self->process(); },
                                      Qt::QueuedConnection);
        });
    }

    // Ends the connection after answering, as what follows cannot be trusted.
    bool refuse(int status, const char *text)
    {
        m_keepAlive = false;
        const auto reply = McpServer::errorReply(QJsonValue(), -32600, QString::fromLatin1(text),
                                                 status);
        respond(status, QJsonDocument(reply.message).toJson(QJsonDocument::Compact));
        return false;
    }

    void respond(int status, const QByteArray &body)
    {
        QByteArray out = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reasonFor(status) + "\r\n";
        if (!body.isEmpty())
            out += "Content-Type: application/json\r\n";
        if (status == 401)
            out += "WWW-Authenticate: Bearer\r\n";
        if (status == 405)
            out += "Allow: POST\r\n";
        out += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
        out += "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n";
        out += m_keepAlive ? "Connection: keep-alive\r\n\r\n" : "Connection: close\r\n\r\n";
        m_socket->write(out);
        m_socket->write(body);
        if (m_keepAlive) {
            m_idle = true;
            m_timer->start(kIdleTimeoutMs);
        } else {
            m_closing = true;
            m_buffer.clear();
            m_socket->disconnectFromHost();
        }
    }

    McpHttp *m_http;
    QTcpSocket *m_socket;
    QTimer *m_timer;
    QByteArray m_buffer;
    McpServer::Headers m_headers;
    qint64 m_bodyBytes = -1;   // -1 while reading headers
    bool m_keepAlive = true;
    bool m_answering = false;
    bool m_closing = false;
    bool m_idle = false;
};

McpHttp::McpHttp(McpServer *server, QObject *parent)
    : QObject(parent), m_server(server), m_tcp(new QTcpServer(this))
{
    connect(m_tcp, &QTcpServer::newConnection, this, &McpHttp::onNewConnection);
}

McpHttp::~McpHttp()
{
    stop();
}

bool McpHttp::start(quint16 port, bool network, QString *error)
{
    stop();
    m_network = network;
    if (m_tcp->listen(network ? QHostAddress(QHostAddress::Any)
                              : QHostAddress(QHostAddress::LocalHost), port))
        return true;
    if (error)
        *error = QCoreApplication::translate("McpHttp", "Port %1 could not be opened: %2")
                     .arg(port).arg(m_tcp->errorString());
    return false;
}

void McpHttp::stop()
{
    m_tcp->close();
    const QSet<QObject *> open = m_connections;   // each removes itself
    qDeleteAll(open);
}

bool McpHttp::isRunning() const { return m_tcp->isListening(); }
quint16 McpHttp::port() const { return m_tcp->serverPort(); }

void McpHttp::onNewConnection()
{
    while (QTcpSocket *socket = m_tcp->nextPendingConnection()) {
        if (m_connections.size() >= kMaxConnections) {
            socket->abort();
            socket->deleteLater();
            continue;
        }
        new McpHttpConnection(this, socket);
    }
}
