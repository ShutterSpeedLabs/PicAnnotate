#ifndef REMOTETRAINING_H
#define REMOTETRAINING_H

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

class QTimer;

// A training on another computer, as if it were in a folder here.
//
// The dataset goes there first; of files that were sent before, only the fingerprint. While
// it is at work, its log and errors are written into the output folder of this computer, and
// when it is over the finished model is fetched into it. TrainRun reads that folder in the
// same way as for a training here.
//
// The training goes on there without this program and without a connection. All that has to
// be known to find it again is in the output folder, in train_run.json.
class RemoteTraining : public QObject
{
    Q_OBJECT
public:
    struct Setup
    {
        QString data;               // the folder that is learnt from
        QString script;             // its file in there
        QString output;             // where the results go, on this computer
        QStringList arguments;
        bool detectors = false;     // which of the two Pythons there
        bool goOn = false;          // with what is there already
    };

    explicit RemoteTraining(QObject *parent = nullptr);
    ~RemoteTraining() override;

    // `record` is what train_run.json holds: "computer", "job", "stage" ...
    static QJsonObject recordIn(const QString &output);
    static bool isRecord(const QJsonObject &record) { return !record[QStringLiteral("computer")].toString().isEmpty(); }

    // Comes back at once; the sending is done meanwhile.
    void start(const QString &computer, const Setup &setup);
    void attach(const QString &output, const QJsonObject &record);
    void askToStop();
    void kill();

    // Until the results are here.
    bool isRunning() const { return m_running; }
    // Something to show instead of what the libraries there say: how far the sending is, or
    // that the other computer cannot be reached. Mostly empty.
    QString status() const { return m_status; }
    // Why it could not be started, or its results not be fetched.
    QString problem() const { return m_problem; }

    // How often it is asked how far it is.
    static int s_askMs;
    // For tests: the line breaks before the answer to "begin" is here.
    static bool s_loseAnswer;

signals:
    void changed();

private:
    struct Shared;                  // with the thread that sends or fetches

    void ask();
    void onLook(const QJsonObject &data, const QByteArray &log, const QByteArray &errors);
    void fetch(const QJsonObject &files);
    void write(const QByteArray &log);
    void remember(const QString &stage);
    void end(const QString &problem);
    void say(const QString &status);

    QString m_output;
    QJsonObject m_record;
    QTimer *m_timer;
    std::shared_ptr<Shared> m_shared;
    bool m_running = false;
    bool m_sending = false;         // the thread that begins it is still at work
    bool m_asking = false;
    qint64 m_read = 0;              // of the log there
    // From the line on that says it is over: that is told when the results are here.
    QByteArray m_held;
    bool m_over = false;
    QString m_status;
    QString m_problem;
};

#endif // REMOTETRAINING_H
