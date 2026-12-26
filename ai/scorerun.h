#ifndef SCORERUN_H
#define SCORERUN_H

#include "modelspec.h"
#include "predictionstore.h"

#include "../io/modelruns.h"

#include <QObject>

class AutoAnnotator;
class Project;

// Has one of the detectors look at images and keeps everything it found, also what it was
// hardly sure of: that is what scores are worked out from. The predictions that wait in
// the project are not touched.
class ScoreRun : public QObject
{
    Q_OBJECT
public:
    struct Settings
    {
        ModelTask task = ModelTask::Detection;   // Segmentation or TextDetection too
        QList<int> frames;                       // empty: all that are labelled
        QString name;                            // empty: that of the model
    };

    explicit ScoreRun(Project *project, QObject *parent = nullptr);

    // With labels, or marked as empty, and not left out.
    static QList<int> framesToScore(const Project &project);

    bool isRunning() const { return m_running; }
    bool start(const Settings &settings, QString *error);
    void cancel();
    void abort();
    // What should be known about the last run although it went well; mostly empty.
    QString warning() const;

signals:
    void started(int frames);
    void progress(int done, int total);
    // Not empty also when it was stopped or something went wrong: what was looked at until then.
    void finished(const ModelRun &run, const QString &error);

private:
    Project *m_project;
    PredictionStore m_found;
    AutoAnnotator *m_detector;
    Settings m_settings;
    QSet<int> m_known;
    bool m_running = false;
    bool m_cancelled = false;
    bool m_aborted = false;
};

#endif // SCORERUN_H
