#ifndef HELPERTUNNELS_H
#define HELPERTUNNELS_H

#include "helper.h"

#include <QHash>
#include <QObject>
#include <QPair>

class QTcpSocket;

// Passes on what a window on another computer says to a server on this one, such as Ollama,
// and what that answers. The server needs to listen on this computer only. Nothing but this
// computer itself can be reached.
class HelperTunnels : public QObject
{
    Q_OBJECT
public:
    explicit HelperTunnels(RemoteHelper *helper);

private:
    using Key = QPair<QObject *, qint64>;    // who asked, and their number for it
    void drop(const Key &key);

    RemoteHelper *m_helper;
    QHash<Key, QTcpSocket *> m_sockets;
};

#endif // HELPERTUNNELS_H
