#include "helpertunnels.h"

#include <QHostAddress>
#include <QTcpSocket>

HelperTunnels::HelperTunnels(RemoteHelper *helper)
    : QObject(helper)
    , m_helper(helper)
{
    const auto keyOf = [](const HelperCallPtr &call) { return Key(call->session(), call->head()[QStringLiteral("stream")].toInteger()); };
    helper->handle(QStringLiteral("tcp.open"), [this, keyOf](const HelperCallPtr &call) {
        const Key key = keyOf(call);
        const int port = call->head()[QStringLiteral("port")].toInt();
        if (port < 1 || port > 65535 || m_sockets.contains(key)) {
            call->refuse(QStringLiteral("port"), RemoteHelper::tr("There is no such port."));
            return;
        }
        auto *socket = new QTcpSocket(this);
        m_sockets.insert(key, socket);
        connect(socket, &QTcpSocket::connected, this, [call] { call->answer(); });
        connect(socket, &QTcpSocket::readyRead, this, [this, key, socket] {
            m_helper->tell(key.first, {{"event", "tcp.data"}, {"stream", key.second}}, {socket->readAll()});
        });
        connect(socket, &QTcpSocket::disconnected, this, [this, key, socket] {
            if (const QByteArray last = socket->readAll(); !last.isEmpty())
                m_helper->tell(key.first, {{"event", "tcp.data"}, {"stream", key.second}}, {last});
            m_helper->tell(key.first, {{"event", "tcp.close"}, {"stream", key.second}});
            drop(key);
        });
        connect(socket, &QTcpSocket::errorOccurred, this, [this, call, key, socket, port] {
            if (socket->state() == QAbstractSocket::ConnectedState || !m_sockets.contains(key))
                return;
            call->refuse(QStringLiteral("port"), RemoteHelper::tr("No server answers at port %1 of that computer.").arg(port));
            drop(key);
        });
        socket->connectToHost(QHostAddress(QHostAddress::LocalHost), quint16(port));
    });
    helper->handle(QStringLiteral("tcp.data"), [this, keyOf](const HelperCallPtr &call) {
        if (QTcpSocket *socket = m_sockets.value(keyOf(call)))
            socket->write(call->part(0));
    });
    helper->handle(QStringLiteral("tcp.close"), [this, keyOf](const HelperCallPtr &call) {
        if (QTcpSocket *socket = m_sockets.value(keyOf(call)))
            socket->disconnectFromHost();
    });
    connect(helper, &RemoteHelper::sessionClosed, this, [this](QObject *session) {
        const QList<Key> keys = m_sockets.keys();
        for (const Key &key : keys) {
            if (key.first == session)
                drop(key);
        }
    });
}

void HelperTunnels::drop(const Key &key)
{
    if (QTcpSocket *socket = m_sockets.take(key)) {
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
}
