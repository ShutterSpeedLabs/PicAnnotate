#include "remoteweb.h"

#include <QTcpSocket>
#include <QThread>

#include <algorithm>

std::function<std::pair<QString, quint16>(const QString &host)> RemoteWeb::s_instead;
qint64 RemoteWeb::s_sent = 0;

namespace {

constexpr qint64 kMostAhead = 4 << 20;
constexpr qint64 kPiece = 256 << 10;

} // namespace

bool RemoteWeb::isKnown(const QString &host)
{
    // Where Python, PyTorch, CUDA and Ollama come from, and where those lead on to.
    static const char *const known[] = {"pypi.org", "pythonhosted.org", "pytorch.org", "github.com", "githubusercontent.com", "ollama.com"};
    return std::any_of(std::begin(known), std::end(known), [&host](const char *one) {
        const QLatin1String name(one);
        return host == name || (host.endsWith(name) && host.at(host.size() - name.size() - 1) == QLatin1Char('.'));
    });
}

void RemoteWeb::allow(RemoteLink *link, bool allowed)
{
    const auto set = [link, allowed] {
        auto *web = link->findChild<RemoteWeb *>(QStringLiteral("web"), Qt::FindDirectChildrenOnly);
        if (!web && !allowed)
            return;
        if (!web)
            web = new RemoteWeb(link);
        web->m_allowed = allowed;
        if (!allowed) {
            const QList<qint64> all = web->m_streams.keys();
            for (qint64 stream : all)
                web->drop(stream);
        }
    };
    if (QThread::currentThread() == link->thread())
        set();
    else
        QMetaObject::invokeMethod(link, set, Qt::QueuedConnection);
}

RemoteWeb::RemoteWeb(RemoteLink *link)
    : QObject(link)
    , m_link(link)
{
    setObjectName(QStringLiteral("web"));
    connect(link, &RemoteLink::said, this, &RemoteWeb::onSaid);
    connect(link, &RemoteLink::stateChanged, this, [this] {
        if (m_link->state() == RemoteLink::State::Ready)
            return;
        const QList<qint64> all = m_streams.keys();
        for (qint64 stream : all)
            drop(stream);
    });
}

void RemoteWeb::onSaid(const QJsonObject &head, const QVector<QByteArray> &parts)
{
    const QString event = head[QStringLiteral("event")].toString();
    if (!event.startsWith(QLatin1String("web.")))
        return;
    const qint64 stream = head[QStringLiteral("stream")].toInteger();
    if (event == QLatin1String("web.open")) {
        open(stream, head[QStringLiteral("host")].toString(), head[QStringLiteral("port")].toInt());
        return;
    }
    const auto it = m_streams.find(stream);
    if (it == m_streams.end())
        return;
    if (event == QLatin1String("web.data")) {
        it->socket->write(parts.value(0));
    } else if (event == QLatin1String("web.got")) {
        it->ahead = std::max<qint64>(0, it->ahead - head[QStringLiteral("bytes")].toInteger());
        pump(stream);
    } else if (event == QLatin1String("web.close")) {
        drop(stream);
    }
}

void RemoteWeb::open(qint64 stream, const QString &host, int port)
{
    if (!m_allowed || !isKnown(host) || port != 443) {
        m_link->tell({{"op", "web.ready"}, {"stream", stream}, {"ok", false}, {"error", tr("PicAnnotate does not lead to %1.").arg(host)}});
        return;
    }
    auto *socket = new QTcpSocket(this);
    // No more of it waits here than goes on there.
    socket->setReadBufferSize(kMostAhead);
    m_streams[stream].socket = socket;
    connect(socket, &QTcpSocket::connected, this, [this, stream] { m_link->tell({{"op", "web.ready"}, {"stream", stream}, {"ok", true}}); });
    connect(socket, &QTcpSocket::readyRead, this, [this, stream] { pump(stream); });
    connect(socket, &QTcpSocket::disconnected, this, [this, stream] { pump(stream); });
    connect(socket, &QTcpSocket::errorOccurred, this, [this, stream, socket, host](QAbstractSocket::SocketError error) {
        // The end of a connection is no error; what has come is still passed on.
        if (error == QAbstractSocket::RemoteHostClosedError || !m_streams.contains(stream))
            return;
        if (m_streams.value(stream).ahead == 0 && socket->state() != QAbstractSocket::ConnectedState)
            m_link->tell({{"op", "web.ready"}, {"stream", stream}, {"ok", false}, {"error", tr("%1 cannot be reached from this computer either: %2").arg(host, socket->errorString())}});
        else
            m_link->tell({{"op", "web.close"}, {"stream", stream}});
        drop(stream);
    });
    const std::pair<QString, quint16> to = s_instead ? s_instead(host) : std::pair<QString, quint16>(host, quint16(port));
    socket->connectToHost(to.first, to.second);
}

void RemoteWeb::pump(qint64 stream)
{
    const auto it = m_streams.find(stream);
    if (it == m_streams.end())
        return;
    while (it->ahead < kMostAhead && it->socket->bytesAvailable() > 0) {
        const QByteArray bytes = it->socket->read(kPiece);
        it->ahead += bytes.size();
        s_sent += bytes.size();
        m_link->tell({{"op", "web.data"}, {"stream", stream}}, {bytes});
    }
    if (it->socket->state() == QAbstractSocket::UnconnectedState && it->socket->bytesAvailable() == 0) {
        m_link->tell({{"op", "web.close"}, {"stream", stream}});
        drop(stream);
    }
}

void RemoteWeb::drop(qint64 stream)
{
    if (QTcpSocket *socket = m_streams.take(stream).socket) {
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
}
