#include "helperweb.h"

#include <QHostAddress>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTcpSocket>

HelperWeb::HelperWeb(RemoteHelper *helper)
    : QObject(helper)
    , m_helper(helper)
    , m_server(new QTcpServer(this))
{
    connect(m_server, &QTcpServer::newConnection, this, [this] { onConnection(m_server, {}); });
    const auto mine = [this](const HelperCallPtr &call) {
        const qint64 stream = call->head()[QStringLiteral("stream")].toInteger();
        return call->session() == m_session && m_streams.contains(stream) ? stream : qint64(0);
    };
    helper->handle(QStringLiteral("web.ready"), [this, mine](const HelperCallPtr &call) {
        const qint64 stream = mine(call);
        if (stream == 0)
            return;
        Stream &one = m_streams[stream];
        if (!call->head()[QStringLiteral("ok")].toBool()) {
            const QByteArray why = call->text("error").toUtf8();
            if (!one.place.isEmpty()) {
                // An encrypted connection is expected here: a text would only confuse.
                m_refused.insert(one.place, call->text("error"));
                one.socket->disconnectFromHost();
                return;
            }
            one.socket->write("HTTP/1.1 502 Bad Gateway\r\nContent-Type: text/plain; charset=utf-8\r\nConnection: close\r\nContent-Length: " + QByteArray::number(why.size()) + "\r\n\r\n" + why);
            one.socket->disconnectFromHost();
            return;
        }
        one.open = true;
        if (one.place.isEmpty())
            one.socket->write("HTTP/1.1 200 Connection established\r\n\r\n");
        if (const QByteArray early = std::exchange(one.early, {}); !early.isEmpty())
            m_helper->tell(m_session, {{"event", "web.data"}, {"stream", stream}}, {early});
    });
    helper->handle(QStringLiteral("web.data"), [this, mine](const HelperCallPtr &call) {
        if (const qint64 stream = mine(call))
            m_streams[stream].socket->write(call->part(0));
    });
    helper->handle(QStringLiteral("web.close"), [this, mine](const HelperCallPtr &call) {
        if (const qint64 stream = mine(call))
            m_streams[stream].socket->disconnectFromHost();     // after what is still to be written
    });
    connect(helper, &RemoteHelper::sessionClosed, this, [this](QObject *session) {
        if (session == m_session)
            close();
    });
}

quint16 HelperWeb::open(QObject *session)
{
    if (session != m_session)
        close();
    m_session = session;
    if (!m_server->isListening() && !m_server->listen(QHostAddress::LocalHost))
        return 0;
    return m_server->serverPort();
}

quint16 HelperWeb::to(const QUrl &url, QString *error)
{
    const QString place = url.host() + QLatin1Char(':') + QString::number(url.port(443));
    if (!m_session) {
        *error = tr("The connection to the window has ended, and with it the internet through it.");
        return 0;
    }
    // Once: the next time it may lead there again.
    if (const QString why = m_refused.take(place); !why.isEmpty()) {
        *error = why;
        return 0;
    }
    QTcpServer *&server = m_ports[place];
    if (!server) {
        server = new QTcpServer(this);
        connect(server, &QTcpServer::newConnection, this, [this, one = server, place] { onConnection(one, place); });
    }
    if (!server->isListening() && !server->listen(QHostAddress::LocalHost)) {
        *error = server->errorString();
        return 0;
    }
    return server->serverPort();
}

void HelperWeb::close()
{
    m_server->close();
    for (QTcpServer *server : std::as_const(m_ports))
        server->deleteLater();
    m_ports.clear();
    m_refused.clear();
    const QList<qint64> all = m_streams.keys();
    for (qint64 stream : all)
        drop(stream);
    m_session.clear();
}

void HelperWeb::onConnection(QTcpServer *server, const QString &place)
{
    while (QTcpSocket *socket = server->nextPendingConnection()) {
        const qint64 stream = m_next++;
        socket->setParent(this);       // its server may go first
        m_streams[stream].socket = socket;
        m_streams[stream].place = place;
        connect(socket, &QTcpSocket::readyRead, this, [this, stream] { onBytes(stream); });
        // The other side sends more only when this much has gone on: a slow program here must
        // not fill the memory of either.
        connect(socket, &QTcpSocket::bytesWritten, this, [this, stream](qint64 bytes) {
            if (m_streams.value(stream).open)
                m_helper->tell(m_session, {{"event", "web.got"}, {"stream", stream}, {"bytes", bytes}});
        });
        connect(socket, &QTcpSocket::disconnected, this, [this, stream] {
            if (m_streams.value(stream).asked)
                m_helper->tell(m_session, {{"event", "web.close"}, {"stream", stream}});
            drop(stream);
        });
        if (!place.isEmpty())
            ask(stream, place.section(QLatin1Char(':'), 0, -2), place.section(QLatin1Char(':'), -1).toInt());
        onBytes(stream);
    }
}

void HelperWeb::onBytes(qint64 stream)
{
    const auto it = m_streams.find(stream);
    if (it == m_streams.end())
        return;
    if (it->open) {
        if (const QByteArray bytes = it->socket->readAll(); !bytes.isEmpty())
            m_helper->tell(m_session, {{"event", "web.data"}, {"stream", stream}}, {bytes});
        return;
    }
    it->early += it->socket->readAll();
    if (it->asked)
        return;
    const qsizetype end = it->early.indexOf("\r\n\r\n");
    if (end < 0) {
        if (it->early.size() > 16384)
            it->socket->abort();
        return;
    }
    static const QRegularExpression wanted(QStringLiteral("^CONNECT ([A-Za-z0-9.-]{1,253}):(\\d{1,5}) HTTP/1\\.[01]"));
    const QRegularExpressionMatch match = wanted.match(QString::fromLatin1(it->early.left(end)));
    if (!match.hasMatch()) {
        it->socket->write("HTTP/1.1 405 Method Not Allowed\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
        it->socket->disconnectFromHost();
        return;
    }
    it->early.remove(0, end + 4);
    ask(stream, match.captured(1).toLower(), match.captured(2).toInt());
}

void HelperWeb::ask(qint64 stream, const QString &host, int port)
{
    m_streams[stream].asked = true;
    m_helper->tell(m_session, {{"event", "web.open"}, {"stream", stream}, {"host", host}, {"port", port}});
}

void HelperWeb::drop(qint64 stream)
{
    if (QTcpSocket *socket = m_streams.take(stream).socket) {
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
}
