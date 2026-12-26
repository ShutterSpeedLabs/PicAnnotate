#ifndef GPUTRIALS_H
#define GPUTRIALS_H

#include "inferencetypes.h"

#include <QDateTime>
#include <QObject>
#include <QProcess>
#include <QStringList>

// What came of running the built-in models on the graphics card.
struct GpuTrial
{
    enum class State {
        NotTried,      // or a card or its driver has changed since
        Interrupted,   // it began and never ended: the program or the computer went down
        Works,
        Slower,        // right, but not clearly faster than the processor
        Failed
    };

    State state = State::NotTried;
    QString reason;              // for Failed
    double processorMs = 0.0;    // for the same models, all of them once
    double cardMs = 0.0;
    QDateTime when;

    bool usable() const { return state == State::Works || state == State::Slower; }
};

// Tries graphics cards before the program relies on them.
//
// A driver can answer with wrong numbers, end the process, or freeze the screen for
// every program. So a card is tried in a process of its own, with the processor's
// results beside it and a time limit, and what came of it is kept until the card or
// its driver changes.
class GpuTrials : public QObject
{
    Q_OBJECT

public:
    static GpuTrials &instance();

    static GpuTrial result(ExecutionProvider provider);
    static void record(ExecutionProvider provider, const GpuTrial &trial);
    static void forget(ExecutionProvider provider);
    static QString describe(ExecutionProvider provider, const GpuTrial &trial);

    // Tries `provider` beside the program. finished() tells when it is done.
    void start(ExecutionProvider provider);
    // The ones not tried yet, unless something speaks against it (GraphicsCards::risk).
    void startWhereWanted();
    bool isRunning() const { return m_process != nullptr; }
    ExecutionProvider running() const { return m_running; }
    // The program ends: so does the trial, which says nothing about the card then. What was
    // known before counts, and one that was never tried is tried at the next start.
    void giveUp();

    // The other process: tries `provider`, prints one line of JSON, returns 0.
    static int run(ExecutionProvider provider);
    // Reads that line; a trial that ended any other way has failed.
    static GpuTrial fromOutput(const QByteArray &output, bool crashed);

    // What to start for it, and how long to wait. Nothing is tried before this is set.
    void setCommand(const QString &program, const QStringList &arguments, int limitMs);

signals:
    void started(ExecutionProvider provider);
    void finished(ExecutionProvider provider);

private:
    GpuTrials() = default;
    void next();
    void done(const GpuTrial &trial);

    QProcess *m_process = nullptr;
    ExecutionProvider m_running = ExecutionProvider::Cpu;
    GpuTrial m_before;           // what was known about it until now
    QList<ExecutionProvider> m_waiting;
    QString m_program;
    QStringList m_arguments;
    int m_limitMs = 120000;
};

#endif // GPUTRIALS_H
