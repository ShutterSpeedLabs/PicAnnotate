#include "remotetunnel.h"

#include "workplace.h"

#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>

namespace {

const QString kEnd = QStringLiteral(".picannotate.local");

} // namespace

QUrl RemoteTunnel::urlFor(const QString &computerId, int port, const QString &path)
{
    QUrl url;
    url.setScheme(QStringLiteral("http"));
    url.setHost(computerId + kEnd);
    url.setPort(port);
    url.setPath(path);
    return url;
}

bool RemoteTunnel::isTunnelled(const QUrl &url)
{
    return url.host().endsWith(kEnd, Qt::CaseInsensitive);
}

QString RemoteTunnel::computerOf(const QUrl &url)
{
    return isTunnelled(url) ? url.host().chopped(kEnd.size()).toLower() : QString();
}

QUrl RemoteTunnel::reach(const QUrl &url)
{
    if (!isTunnelled(url))
        return url;
    RemoteLink *link = WorkPlace::linkTo(computerOf(url));
    if (!link)
        return QUrl();
    const int port = url.port(80);
    quint16 here = 0;
    const auto listen = [link, port, &here] {
        // One for each connection; it lives and dies with it.
        auto *tunnel = link->findChild<RemoteTunnel *>(QStringLiteral("tunnel"), Qt::FindDirectChildrenOnly);
        if (!tunnel)
            tunnel = new RemoteTunnel(link);
        here = tunnel->listenFor(port);
    };
    if (QThread::currentThread() == link->thread())
        listen();
    else
        QMetaObject::invokeMethod(link, listen, Qt::BlockingQueuedConnection);
    if (here == 0)
        return QUrl();
    QUrl out = url;
    out.setHost(QStringLiteral("127.0.0.1"));
    out.setPort(here);
    return out;
}

RemoteTunnel::RemoteTunnel(RemoteLink *link)
    : QObject(link)
    , m_link(link)
{
    setObjectName(QStringLiteral("tunnel"));
    connect(link, &RemoteLink::said, this, [this](const QJsonObject &head, const QVector<QByteArray> &parts) {
        const QString event = head[QStringLiteral("event")].toString();
        QTcpSocket *socket = m_sockets.value(head[QStringLiteral("stream")].toInteger());
        if (!socket)
            return;
        if (event == QLatin1String("tcp.data"))
            socket->write(parts.value(0));
        else if (event == QLatin1String("tcp.close"))
            socket->disconnectFromHost();
    });
    connect(link, &RemoteLink::stateChanged, this, [this] {
        if (m_link->state() == RemoteLink::State::Ready || m_link->state() == RemoteLink::State::Connecting)
            return;
        const QHash<qint64, QTcpSocket *> sockets = m_sockets;
        for (QTcpSocket *socket : sockets)
            socket->abort();
    });
}

quint16 RemoteTunnel::listenFor(int port)
{
    QTcpServer *&server = m_servers[port];
    if (!server) {
        server = new QTcpServer(this);
        connect(server, &QTcpServer::newConnection, this, [this, server = server, port] { onConnection(server, port); });
    }
    if (!server->isListening() && !server->listen(QHostAddress::LocalHost))
        return 0;
    return server->serverPort();
}

void RemoteTunnel::onConnection(QTcpServer *server, int port)
{
    while (QTcpSocket *socket = server->nextPendingConnection()) {
        const qint64 stream = m_next++;
        m_sockets.insert(stream, socket);
        // Its first bytes come before the other side has said yes, and the line itself may
        // have to be opened first: they wait here.
        m_early.insert(stream, QByteArray());
        m_link->ask({{"op", "tcp.open"}, {"stream", stream}, {"port", port}}, {}, socket, [this, socket, stream](const RemoteAnswer &answer) {
            const QByteArray early = m_early.take(stream);
            if (answer.ok) {
                if (!early.isEmpty())
                    m_link->tell({{"op", "tcp.data"}, {"stream", stream}}, {early});
            } else {
                // What a browser or a chat program would show instead of silence.
                const QByteArray why = answer.error.toUtf8();
                socket->write("HTTP/1.1 502 Bad Gateway\r\nContent-Type: text/plain; charset=utf-8\r\nConnection: close\r\nContent-Length: " + QByteArray::number(why.size()) + "\r\n\r\n" + why);
                socket->disconnectFromHost();
            }
        }, 60000);
        const auto pass = [this, socket, stream] {
            const QByteArray bytes = socket->readAll();
            if (m_early.contains(stream))
                m_early[stream] += bytes;
            else if (!bytes.isEmpty())
                m_link->tell({{"op", "tcp.data"}, {"stream", stream}}, {bytes});
        };
        connect(socket, &QTcpSocket::readyRead, this, pass);
        connect(socket, &QTcpSocket::disconnected, this, [this, socket, stream] {
            m_early.remove(stream);
            if (m_sockets.remove(stream) > 0)
                m_link->tell({{"op", "tcp.close"}, {"stream", stream}});
            socket->deleteLater();
        });
        pass();
    }
}
