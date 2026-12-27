#ifndef AUTOTRACKRUN_H
#define AUTOTRACKRUN_H

#include "modelspec.h"
#include "predictionstore.h"

#include "../trackers/detectionlinker.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QStringList>

class AnnotationController;
class AutoAnnotator;
class PredictionController;
class Project;

// Finds the objects of a video and their tracks without a hand on them: the detector
// looks at every frame, DetectionLinker links what it found, and each object becomes a
// track with few keyframes. All of them are one undo step.
class AutoTrackRun : public QObject
{
    Q_OBJECT
public:
    struct Settings
    {
        ModelTask task = ModelTask::Detection;   // or TextDetection
        QStringList phrases;                     // for TextDetection
        QStringList onlyClasses;                 // names of the model's classes; empty: all
        int from = 0;                            // frames, both included
        int to = 0;
        float score = 0.5f;                      // what counts as a sure box
        double leastSeconds = 0.3;               // shorter ones are left out
        double tolerance = 0.08;                 // of a keyframed box, as a part of its size
        int every = 1;                           // looks at one frame in so many; what lies between is followed
        // Set: the tracks go there as predictions, to be accepted, and not into the project.
        PredictionStore *suggestTo = nullptr;
        QHash<QString, QString> names;           // what the model calls something -> what it is to be called
    };

    AutoTrackRun(Project *project, AnnotationController *annotations, PredictionController *predictions,
                 QObject *parent = nullptr);

    bool isRunning() const { return m_running; }
    bool start(const Settings &settings, QString *error);
    // What was found so far is dropped.
    void cancel();
    void abort();

signals:
    void started(int frames);
    void progress(int done, int total, int boxes);
    // `known` objects have a track already and were left out.
    void finished(int tracks, int known, const QString &error);

private:
    void onDetected(int frames, int boxes, const QString &error);
    int addTracks(int *known);
    void suggestTrack(const DetectionLinker::Object &object, int number);

    Project *m_project;
    AnnotationController *m_annotations;
    PredictionController *m_predictions;
    PredictionStore m_found;    // apart from the predictions on the screen
    AutoAnnotator *m_detector;
    Settings m_settings;
    bool m_running = false;
};

#endif // AUTOTRACKRUN_H
