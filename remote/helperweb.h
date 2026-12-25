#ifndef HELPERWEB_H
#define HELPERWEB_H

#include "helper.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

class QTcpServer;
class QTcpSocket;

// The internet through the window's computer, for one that has none itself. Programs here
// are given it as an HTTP proxy on this computer; it only passes on encrypted connections
// ("CONNECT"), and the other side decides where to (see RemoteWeb). What is fetched is the
// same, fingerprints and certificates included.
//
// This program itself does not use the proxy, but ports that lead to one place each: with
// Windows' own encryption, Qt's downloads through a proxy stop for good now and then
// (QHttpSocketEngine does not say that there is more to read when a small buffer was full).
class HelperWeb : public QObject
{
    Q_OBJECT
public:
    explicit HelperWeb(RemoteHelper *helper);

    // The port to use, for as long as the connection of `session` lasts; 0 when it cannot be.
    quint16 open(QObject *session);
    // The port that leads to the place of `url`; 0 when it does not, and why.
    quint16 to(const QUrl &url, QString *error);
    void close();

private:
    struct Stream
    {
        QTcpSocket *socket = nullptr;
        QByteArray early;         // until the other side has said yes
        bool asked = false, open = false;
        QString place;            // "host:port" of a port of its own; empty for the proxy
    };
    void onConnection(QTcpServer *server, const QString &place);
    void onBytes(qint64 stream);
    void ask(qint64 stream, const QString &host, int port);
    void drop(qint64 stream);

    RemoteHelper *m_helper;
    QTcpServer *m_server;
    QPointer<QObject> m_session;
    QHash<qint64, Stream> m_streams;
    QHash<QString, QTcpServer *> m_ports;      // by place
    QHash<QString, QString> m_refused;         // place -> why it did not lead there the last time
    qint64 m_next = 1;
};

#endif // HELPERWEB_H
