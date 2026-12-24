#ifndef WORKPLACE_H
#define WORKPLACE_H

#include "remotelink.h"

#include "../ai/inferencetypes.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>

class QThread;

// Where heavy work is done: on this computer, or on another one of the user's own.
//
// The window chooses; the classes that run a model ask here when they load it. Models that
// are loaded already stay where they are until they are loaded again, which changed() makes
// their owners do.
class WorkPlace : public QObject
{
    Q_OBJECT
public:
    static WorkPlace &instance();
    ~WorkPlace() override;

    // ---- from any thread ----------------------------------------------------------
    // The id of the other computer; empty: this one.
    static QString computerId();
    static bool isAway() { return !computerId().isEmpty(); }
    // For a program that is no window: a helper, or the trial of a card. Whatever the
    // user has chosen for the window, this one works on this computer.
    static void stayHere();
    // The connection to the chosen computer; null when work is done here.
    static RemoteLink *link();
    // That to any of them, for a training or a server there. Made when it is first asked for.
    static RemoteLink *linkTo(const QString &id);
    // The models that can be used there without being sent first.
    static QSet<QString> modelsThere();
    // What the helper there has said of its computer; empty before it was connected.
    static QJsonObject about();
    // What models run on there. The processor as long as that is not known.
    static ExecutionProvider provider();

    // ---- for the window ------------------------------------------------------------
    // Remembered for the next start.
    void setComputer(const QString &id);
    QString name() const;               // "This computer", or that of the other one
    // Asks again which models are there.
    void lookForModels();
    // Takes in what the user has changed: address, name, or that it is gone.
    void computersChanged();
    // What goes on there, for the status bar: "Sending SAM 2.1 to Workstation: 43 %". Empty
    // when it is over. Any thread.
    void say(const QString &text);
    // Ends every connection. Before the program ends.
    void shutDown();

signals:
    void changed();                     // another place was chosen
    void stateChanged();                // the connection to the chosen one came or went
    void modelsChanged();
    void progress(const QString &text);

private:
    WorkPlace();
    RemoteLink *make(const QString &id);

    QThread *m_thread = nullptr;
    mutable QMutex m_mutex;
    QString m_id;
    QHash<QString, RemoteLink *> m_links;
    QSet<QString> m_models;
    bool m_down = false;
};

#endif // WORKPLACE_H
