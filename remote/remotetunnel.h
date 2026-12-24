#ifndef REMOTETUNNEL_H
#define REMOTETUNNEL_H

#include <QHash>
#include <QObject>
#include <QString>
#include <QUrl>

class QTcpServer;
class QTcpSocket;
class RemoteLink;

// Servers on another computer, such as Ollama, as if they ran on this one.
//
// Their address is written "http://computer-1.picannotate.local:11434/v1": it can be kept in
// the settings, and says which computer is meant. Just before something is sent reach() turns
// it into a port of this computer, from where it goes through the connection. The server
// there does not have to be open to the network.
class RemoteTunnel : public QObject
{
    Q_OBJECT
public:
    static QUrl urlFor(const QString &computerId, int port, const QString &path);
    static bool isTunnelled(const QUrl &url);
    static QString computerOf(const QUrl &url);
    // The address to send to. Any other address comes back as it is; one of a computer that
    // is not in the list any more comes back empty.
    static QUrl reach(const QUrl &url);

private:
    explicit RemoteTunnel(RemoteLink *link);
    quint16 listenFor(int port);
    void onConnection(QTcpServer *server, int port);

    RemoteLink *m_link;
    QHash<int, QTcpServer *> m_servers;      // their port -> ours
    QHash<qint64, QTcpSocket *> m_sockets;
    QHash<qint64, QByteArray> m_early;       // said before the server there has been reached
    qint64 m_next = 1;
};

#endif // REMOTETUNNEL_H
