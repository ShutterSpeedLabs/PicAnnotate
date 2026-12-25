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
    connect(m_server, &QTcpServer::newConnection, this, &HelperWeb::onConnection);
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
            one.socket->write("HTTP/1.1 502 Bad Gateway\r\nContent-Type: text/plain; charset=utf-8\r\nConnection: close\r\nContent-Length: " + QByteArray::number(why.size()) + "\r\n\r\n" + why);
            one.socket->disconnectFromHost();
            return;
        }
        one.open = true;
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

void HelperWeb::close()
{
    m_server->close();
    const QList<qint64> all = m_streams.keys();
    for (qint64 stream : all)
        drop(stream);
    m_session.clear();
}

void HelperWeb::onConnection()
{
    while (QTcpSocket *socket = m_server->nextPendingConnection()) {
        const qint64 stream = m_next++;
        m_streams[stream].socket = socket;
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
    it->asked = true;
    m_helper->tell(m_session, {{"event", "web.open"}, {"stream", stream}, {"host", match.captured(1).toLower()}, {"port", match.captured(2).toInt()}});
}

void HelperWeb::drop(qint64 stream)
{
    if (QTcpSocket *socket = m_streams.take(stream).socket) {
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
}
