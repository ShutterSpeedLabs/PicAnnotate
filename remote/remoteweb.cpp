#include "remoteweb.h"

#include <QDateTime>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <algorithm>

std::function<std::pair<QString, quint16>(const QString &host)> RemoteWeb::s_instead;
qint64 RemoteWeb::s_sent = 0;
int RemoteWeb::s_lookMs = 5000;
int RemoteWeb::s_beginsMs = 60000;

namespace {

constexpr qint64 kMostAhead = 4 << 20;
constexpr qint64 kPiece = 256 << 10;
constexpr qint64 kUnusedMs = 30 * 60000;        // a terminal that fetches nothing any more
constexpr qint64 kGoneMs = 10 * 60000;          // as long as the other side keeps the way open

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

void RemoteWeb::with(RemoteLink *link, const std::function<void(RemoteWeb *)> &work)
{
    const auto set = [link, work] {
        auto *web = link->findChild<RemoteWeb *>(QStringLiteral("web"), Qt::FindDirectChildrenOnly);
        work(web ? web : new RemoteWeb(link));
    };
    if (QThread::currentThread() == link->thread())
        set();
    else
        QMetaObject::invokeMethod(link, set, Qt::QueuedConnection);
}

void RemoteWeb::allow(RemoteLink *link, bool allowed)
{
    with(link, [allowed](RemoteWeb *web) {
        web->m_terminal = allowed;
        web->changed();
    });
}

void RemoteWeb::whileInstalling(RemoteLink *link, bool on)
{
    with(link, [on](RemoteWeb *web) {
        web->m_installing = on;
        web->m_seen = false;
        web->changed();
    });
}

bool RemoteWeb::isAllowed(RemoteLink *link)
{
    bool allowed = false;
    QMetaObject::invokeMethod(link, [link, &allowed] {
        const auto *web = link->findChild<RemoteWeb *>(QStringLiteral("web"), Qt::FindDirectChildrenOnly);
        allowed = web && web->m_allowed;
    }, QThread::currentThread() == link->thread() ? Qt::DirectConnection : Qt::BlockingQueuedConnection);
    return allowed;
}

RemoteWeb::RemoteWeb(RemoteLink *link)
    : QObject(link)
    , m_link(link)
    , m_who(QUuid::createUuid().toString(QUuid::WithoutBraces))
    , m_timer(new QTimer(this))
{
    setObjectName(QStringLiteral("web"));
    connect(m_timer, &QTimer::timeout, this, &RemoteWeb::look);
    connect(link, &RemoteLink::said, this, &RemoteWeb::onSaid);
    connect(link, &RemoteLink::stateChanged, this, [this] {
        if (m_link->state() == RemoteLink::State::Ready) {
            // Back again: what waits there for its way goes on.
            m_asking = false;
            if (m_allowed)
                look();
            return;
        }
        const QList<qint64> all = m_streams.keys();
        for (qint64 stream : all)
            drop(stream);
    });
}

void RemoteWeb::changed()
{
    const bool now = m_terminal || m_installing;
    const qint64 when = QDateTime::currentMSecsSinceEpoch();
    if (now && !m_allowed.exchange(true)) {
        m_began = m_used = m_heard = when;
        m_asking = false;
        m_timer->start(s_lookMs);
        QTimer::singleShot(std::min(1000, s_lookMs), this, &RemoteWeb::look);
    } else if (now) {
        m_began = when;
    } else {
        m_allowed = false;
        m_timer->stop();
        const QList<qint64> all = m_streams.keys();
        for (qint64 stream : all)
            drop(stream);
    }
}

void RemoteWeb::look()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!m_streams.isEmpty())
        m_used = now;
    if (m_terminal && now - m_used > kUnusedMs)
        m_terminal = false;
    if (now - m_heard > kGoneMs)
        m_terminal = m_installing = false;
    if (!m_terminal && !m_installing) {
        changed();
        return;
    }
    // Asking also connects again; not where a key is refused.
    if (m_asking || (m_link->state() != RemoteLink::State::Ready && !m_link->mayComeBack()))
        return;
    m_asking = true;
    m_link->ask({{"op", "parts.state"}, {"lead", m_who}}, {}, this, [this](const RemoteAnswer &answer) {
        m_asking = false;
        if (!answer.ok || !m_allowed)
            return;
        m_heard = QDateTime::currentMSecsSinceEpoch();
        const bool running = answer.data[QStringLiteral("running")].toBool();
        m_seen = m_seen || running;
        if (!running && (m_seen || m_heard - m_began > s_beginsMs))
            m_installing = false;
        // Another window leads there. That is known only of a way that is there: before the
        // installing has begun nobody does.
        if (running && answer.data[QStringLiteral("led")].toBool() && !answer.data[QStringLiteral("mine")].toBool())
            m_terminal = m_installing = false;
        if (!m_terminal && !m_installing)
            changed();
    }, 15000);
}

void RemoteWeb::onSaid(const QJsonObject &head, const QVector<QByteArray> &parts)
{
    const QString event = head[QStringLiteral("event")].toString();
    if (!event.startsWith(QLatin1String("web.")))
        return;
    const qint64 stream = head[QStringLiteral("stream")].toInteger();
    if (event == QLatin1String("web.open")) {
        m_used = QDateTime::currentMSecsSinceEpoch();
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
