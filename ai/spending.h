#ifndef SPENDING_H
#define SPENDING_H

#include "chatserver.h"

#include <QHash>
#include <QObject>
#include <QPointer>

#include <functional>

// What a run at a service on the internet has cost so far, and where it stops to ask. Every request
// goes through ChatServer, and so does this: whatever kind of run it is, it cannot go past the limit
// by more than the answers that are on their way.
//
// Only what a service tells is known: what it charged, or its prices. Used on the window's thread.
class Spending : public QObject
{
    Q_OBJECT
public:
    static Spending &instance();

    static double usualLimit();             // in US dollars, 2 at first; 0: none
    static void setUsualLimit(double dollars);

    // A new run: nothing is spent yet. `models` with their prices, as far as they are known.
    void begin(double limit, const QVector<ChatServer::Model> &models);

    double spent() const { return m_spent; }
    double limit() const { return m_limit; }
    // Whether every answer until now had a price.
    bool isKnown() const { return m_unknown == 0; }

    // By ChatServer. `later` is called when the user goes on, `never` when not.
    void add(const ChatServer::Answer &answer, const QString &model);
    bool mustWait() const { return m_asked || m_stopped; }
    void wait(QObject *asker, const std::function<void()> &later, const std::function<void(const QString &why)> &never);

    // The answer to reached(): another limit's worth, or the end.
    void goOn();
    void stop();

signals:
    void changed(double spent);
    void reached(double spent, double limit);

private:
    struct Waiting
    {
        QPointer<QObject> asker;
        std::function<void()> later;
        std::function<void(const QString &)> never;
    };
    QString said() const;

    QHash<QString, ChatServer::Model> m_models;
    QVector<Waiting> m_waiting;
    double m_spent = 0.0;
    double m_limit = 0.0;
    double m_next = 0.0;        // where it asks the next time
    int m_unknown = 0;
    bool m_asked = false;
    bool m_stopped = false;
};

#endif // SPENDING_H
