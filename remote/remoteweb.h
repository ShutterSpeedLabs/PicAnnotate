#ifndef REMOTEWEB_H
#define REMOTEWEB_H

#include "remotelink.h"

#include <QHash>
#include <QObject>
#include <QString>

#include <functional>
#include <utility>

class QTcpSocket;

// This computer's part in giving another one the internet while missing programs are fetched
// there (see HelperWeb). Only while it is allowed, and only to the places that these programs
// come from: the other computer must not get anywhere else through here.
class RemoteWeb : public QObject
{
    Q_OBJECT
public:
    // For one connection; from any thread. Every connection begins with "no", which has to be
    // said as well: a program there would wait for an answer.
    static void allow(RemoteLink *link, bool allowed);
    static bool isKnown(const QString &host);

    // For tests: where a connection goes in truth.
    static std::function<std::pair<QString, quint16>(const QString &host)> s_instead;
    static qint64 s_sent;      // through all of them so far

private:
    struct Stream
    {
        QTcpSocket *socket = nullptr;
        qint64 ahead = 0;      // sent, and not yet passed on there
    };
    explicit RemoteWeb(RemoteLink *link);
    void onSaid(const QJsonObject &head, const QVector<QByteArray> &parts);
    void open(qint64 stream, const QString &host, int port);
    void pump(qint64 stream);
    void drop(qint64 stream);

    RemoteLink *m_link;
    bool m_allowed = false;
    QHash<qint64, Stream> m_streams;
};

#endif // REMOTEWEB_H
