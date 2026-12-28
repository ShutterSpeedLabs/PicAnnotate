#ifndef TRAINRUN_H
#define TRAINRUN_H

#include "../io/vlmmodels.h"

#include <QJsonObject>
#include <QObject>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <optional>

class QTimer;
class RemoteTraining;

// A training script at work, as a program of its own: it goes on when PicAnnotate is
// closed, and is found again later. Everything about it is in its output folder:
//
//   train_run.json     how it was started
//   train_log.txt      what it says, with lines for this class that start with @@
//   train_errors.txt   warnings, download progress, and why it failed
class TrainRun : public QObject
{
    Q_OBJECT
public:
    struct Setup
    {
        QString python;          // the interpreter with PyTorch and the rest
        QString script;          // train_<model>.py in the exported folder
        QString output;          // where the trained model goes
        QStringList arguments;   // besides --data, --output and --progress
        bool detectors = false;  // which of the two Pythons, on another computer
    };

    enum class State {
        Nothing,    // none started or found
        Starting,   // loading Python, the model, or downloading it
        Training,
        Scoring,
        Stopping,   // asked to stop, still saving
        Done,
        Stopped,    // by the user; see canContinue()
        Failed
    };

    struct Score
    {
        QString task;
        int samples = 0;
        QString text;            // "precision 0.91, recall 0.88 ..."
    };

    struct Progress
    {
        QString model;
        int trainingSamples = 0;
        int heldOutSamples = 0;
        QString gpu;             // empty: it runs on the processor
        double gpuTotalGb = 0.0;
        double gpuUsedGb = 0.0;
        int step = 0;
        int steps = 0;
        QVector<QPointF> loss;   // step, loss
        int savedStep = 0;       // of the last checkpoint
        int scored = 0;
        int toScore = 0;
        QString answersPath;
        QVector<Score> scores;
        double secondsPerStep = 0.0;
        // Of detectors and of classes of images: how good it was after each epoch, on
        // images that it was not trained on (step, 0 to 1), and what that number is.
        QVector<QPointF> measured;
        QString measure;             // "AP", "accuracy", "F1"
        QJsonObject detectorScores;  // at the end
        QString modelPath;           // model.json of the finished model
    };

    explicit TrainRun(QObject *parent = nullptr);
    ~TrainRun() override;

    bool start(const Setup &setup, QString *error);
    // Shows the run in `output`, whether it is over or still at work. False when none was.
    bool attach(const QString &output);
    // After the step it is at, with everything saved.
    void askToStop();
    // At once. What was not saved is lost.
    void kill();

    State state() const { return m_state; }
    bool isActive() const;
    const Progress &progress() const { return m_progress; }
    QString output() const { return m_output; }
    QString error() const { return m_error; }     // Failed: what went wrong and what to do
    QString log() const { return m_log; }         // the last part of it
    // What the libraries said last: "Downloading model.safetensors: 40%".
    QString latest() const { return m_latest; }
    double secondsLeft() const;                   // -1 when that cannot be told
    // The other computer that it is at work on, by its name; empty for this one.
    QString place() const;

    // ---- the Python environment ------------------------------------------------
    // The one chosen before, or one in the places the setup script puts it. May be empty.
    // Detectors have one of their own: their packages need other versions.
    // While work is done on another computer (see WorkPlace) it is "remote:" and the number
    // of that: start() and examine() then ask there for the Python it has.
    static QString findPython(bool forDetectors = false);
    // The same for this computer, wherever work is done; and only the one that was chosen.
    static QString localPython(bool forDetectors = false);
    static QString chosenPython(bool forDetectors = false);
    // Where they are made: ~/picannotate, or $PICANNOTATE_HOME as for the setup script.
    static QString homeFolder();
    static void rememberPython(const QString &path, bool forDetectors = false);
    // Asks it what is installed: {"python", "torch", "gpu", "gpu_gb", "missing": [...]},
    // or an "error". `done` is called later.
    // `wanted` are the packages that must be there; empty for those of language models.
    static void examine(const QString &python, QObject *context, const std::function<void(const QJsonObject &)> &done,
                        const QStringList &wanted = {});

    // Whether something was saved there that a training can go on from.
    static bool canContinue(const QString &output);
    // The model a train_*.py is for, found in an exported folder; the script's path.
    static std::optional<VlmModel> modelIn(const QString &folder, QString *script);
    // "The card's memory was not enough ..." for the usual errors, else their last lines.
    static QString explain(const QString &errors);

signals:
    void changed();

private:
    void look();
    // Begins with nothing known, on a folder of a training here or on another computer.
    void forget(const QString &output);
    void follow(const QString &output);
    void read(const QString &line);
    void setState(State state);

    // The computer a Python is on, for one of another computer.
    static QString computerOf(const QString &python);

    QTimer *m_timer;
    RemoteTraining *m_there = nullptr;   // while it is on another computer
    QString m_output;
    qint64 m_pid = 0;
    qint64 m_logRead = 0;
    QByteArray m_unfinished;     // a line that was only written in part
    State m_state = State::Nothing;
    Progress m_progress;
    QString m_error;
    QString m_log;
    QString m_latest;
    bool m_asked = false;        // to stop
    double m_firstSeconds = 0.0;
    int m_firstStep = 0;
};

#endif // TRAINRUN_H
