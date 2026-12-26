#ifndef REMOTEWEB_H
#define REMOTEWEB_H

#include "remotelink.h"

#include <QHash>
#include <QObject>
#include <QString>

#include <atomic>
#include <functional>
#include <utility>

class QTcpSocket;
class QTimer;

// This computer's part in giving another one the internet while missing programs are fetched
// there (see HelperWeb). Only while it is allowed, and only to the places that these programs
// come from: the other computer must not get anywhere else through here.
//
// It is allowed for an installation that a person has asked for, not for a window: closing that
// changes nothing, and after a break of the line this side offers its way again by itself.
class RemoteWeb : public QObject
{
    Q_OBJECT
public:
    // For one connection; from any thread. Every connection begins with "no", which has to be
    // said as well: a program there would wait for an answer.
    // This is for a terminal, of which nobody knows when it is done: until it is taken back, or
    // nothing was fetched for half an hour.
    static void allow(RemoteLink *link, bool allowed);
    // For what the helper there installs. Ends by itself with it.
    static void whileInstalling(RemoteLink *link, bool on = true);
    static int s_lookMs;       // how often it looks whether that is still going on
    static int s_beginsMs;     // after that it should have begun there
    static bool isKnown(const QString &host);

    // For tests: where a connection goes in truth.
    static std::function<std::pair<QString, quint16>(const QString &host)> s_instead;
    static qint64 s_sent;      // through all of them so far
    static bool isAllowed(RemoteLink *link);

private:
    struct Stream
    {
        QTcpSocket *socket = nullptr;
        qint64 ahead = 0;      // sent, and not yet passed on there
    };
    explicit RemoteWeb(RemoteLink *link);
    static void with(RemoteLink *link, const std::function<void(RemoteWeb *)> &work);
    void changed();            // one of the two reasons came or went
    void look();
    void onSaid(const QJsonObject &head, const QVector<QByteArray> &parts);
    void open(qint64 stream, const QString &host, int port);
    void pump(qint64 stream);
    void drop(qint64 stream);

    RemoteLink *m_link;
    std::atomic_bool m_allowed{false};
    bool m_terminal = false, m_installing = false;      // why it is
    bool m_seen = false;       // the installing, by the helper's own word
    bool m_asking = false;
    qint64 m_began = 0, m_used = 0, m_heard = 0;
    QString m_who;             // so that the helper knows this side again
    QTimer *m_timer;
    QHash<qint64, Stream> m_streams;
};

#endif // REMOTEWEB_H
