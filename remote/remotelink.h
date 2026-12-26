#ifndef REMOTELINK_H
#define REMOTELINK_H

#include "remotecomputer.h"
#include "wire.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QMutex>
#include <QObject>
#include <QStringList>
#include <QVector>
#include <QWaitCondition>

#include <functional>
#include <memory>

class QProcess;
class QTimer;

// What came back from the other computer.
struct RemoteAnswer
{
    bool ok = false;
    // Which kind of failure, for the code that asked: "gone" when the connection broke,
    // "unknown" when the helper there does not have the thing (any more).
    QString code;
    QString error;           // for people
    QJsonObject data;
    QVector<QByteArray> parts;
};

// How long a transfer waits for a line that broke: by the clock, as a try may take a moment or half
// a minute, and anew whenever something has arrived.
class RemotePatience
{
public:
    // Whether to try once more after this answer.
    bool lasts(const RemoteAnswer &answer);
    void arrived() { m_since.invalidate(); }
    static bool isOfTheLine(const RemoteAnswer &answer);

    static int s_ms;

private:
    QElapsedTimer m_since;
};

// The connection to the helper on one other computer, through the system's own ssh.
//
// One connection carries everything: ssh on Windows cannot share one between several of its
// programs, and each new one would take a second. Lives on a thread of its own, so that a
// slow line never holds up a window; call() may be used from every other thread.
class RemoteLink : public QObject
{
    Q_OBJECT
public:
    enum class State { Off, Connecting, Ready, Failed };

    explicit RemoteLink(const RemoteComputer &computer);
    ~RemoteLink() override;

    // ---- from any thread ----------------------------------------------------------
    RemoteComputer computer() const;
    void setComputer(const RemoteComputer &computer);    // used from the next connection on
    State state() const;
    QString problem() const;           // why it Failed
    QString problemCode() const;       // "stranger", "key", "unreachable", "missing", "version", ...
    // Whether waiting may help: a line that broke, not a key that is refused.
    bool mayComeBack() const;
    QJsonObject about() const;         // what the helper said about its computer

    void connectNow();
    void disconnectNow();
    // For good: the program ends. Whoever waits for an answer gets one at once.
    void retire();

    // Asks and waits; connects first where that is needed. Not from a window's thread,
    // which would stand still meanwhile.
    RemoteAnswer call(const QJsonObject &request, const QVector<QByteArray> &parts = {}, int timeoutMs = 300000);
    // The same in two steps, to have several questions under way: a large file would
    // otherwise wait for the way there and back after every piece.
    class Pending;
    // `connect` false: without a connection it fails at once, instead of waiting for one.
    std::shared_ptr<Pending> begin(const QJsonObject &request, const QVector<QByteArray> &parts = {}, int timeoutMs = 300000, bool connect = true);
    RemoteAnswer finish(const std::shared_ptr<Pending> &pending);
    static bool isThere(const std::shared_ptr<Pending> &pending);     // finish() would not wait
    // Asks, and tells `done` on the thread of `context`, unless that is gone by then.
    void ask(const QJsonObject &request, const QVector<QByteArray> &parts, QObject *context,
             const std::function<void(const RemoteAnswer &)> &done, int timeoutMs = 60000);
    // Without an answer: bytes of a tunnel.
    void tell(const QJsonObject &message, const QVector<QByteArray> &parts = {});

    // What ssh says when it fails, as something to act on. Sets `code`.
    static QString explain(const QString &said, const RemoteComputer &computer, QString *code);

    // For tests: what is started instead of ssh; program and arguments.
    static std::function<QStringList(const RemoteComputer &)> s_instead;

signals:
    void stateChanged();       // or something in about()
    // Something the helper says by itself.
    void said(const QJsonObject &message, const QVector<QByteArray> &parts);

private:
    struct Waiting
    {
        std::function<void(const RemoteAnswer &)> done;
        qint64 until = 0;
    };

    void open();
    void close(State state, const QString &code, const QString &problem);
    void setState(State state, const QString &code = {}, const QString &problem = {});
    bool mayComeBackLocked() const;
    void onOutput();
    void onMessage(const RemoteMessage &message);
    void post(const QJsonObject &request, const QVector<QByteArray> &parts, const std::function<void(const RemoteAnswer &)> &done, int timeoutMs);
    void send(const QJsonObject &head, const QVector<QByteArray> &parts);
    void look();                       // for those that wait too long

    mutable QMutex m_mutex;            // for what other threads read
    QWaitCondition m_settled;          // Ready or Failed
    RemoteComputer m_computer;
    State m_state = State::Off;
    bool m_retired = false;
    QString m_problem, m_problemCode;
    QJsonObject m_about;

    QProcess *m_process = nullptr;
    QTimer *m_timer = nullptr;
    RemoteWire m_wire;
    QByteArray m_before;               // until the greeting
    QByteArray m_errors;
    bool m_greeted = false;
    qint64 m_started = 0;
    quint64 m_next = 1;
    QHash<quint64, Waiting> m_waiting;
};

#endif // REMOTELINK_H
