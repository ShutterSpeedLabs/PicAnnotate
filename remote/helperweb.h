#ifndef HELPERWEB_H
#define HELPERWEB_H

#include "helper.h"

#include <QHash>
#include <QObject>
#include <QPointer>

class QTcpServer;
class QTcpSocket;

// The internet through the window's computer, for one that has none itself. Programs here
// are given it as an HTTP proxy on this computer; it only passes on encrypted connections
// ("CONNECT"), and the other side decides where to (see RemoteWeb). What is fetched is the
// same, fingerprints and certificates included.
class HelperWeb : public QObject
{
    Q_OBJECT
public:
    explicit HelperWeb(RemoteHelper *helper);

    // The port to use, for as long as the connection of `session` lasts; 0 when it cannot be.
    quint16 open(QObject *session);
    void close();

private:
    struct Stream
    {
        QTcpSocket *socket = nullptr;
        QByteArray early;         // until the other side has said yes
        bool asked = false, open = false;
    };
    void onConnection();
    void onBytes(qint64 stream);
    void drop(qint64 stream);

    RemoteHelper *m_helper;
    QTcpServer *m_server;
    QPointer<QObject> m_session;
    QHash<qint64, Stream> m_streams;
    qint64 m_next = 1;
};

#endif // HELPERWEB_H
