#ifndef AUTOANNOTATOR_H
#define AUTOANNOTATOR_H

#include "detector.h"
#include "samsegmenter.h"

#include <QList>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <opencv2/core.hpp>

#include <memory>

class PatientFrames;
class PredictionStore;
class Project;
class QThread;

// cv::Mat is refcounted, so handing one to another thread by value is a cheap
// shallow copy. Safe here because each frame's Mat is freshly decoded and never
// touched again by the sender.
Q_DECLARE_METATYPE(cv::Mat)
Q_DECLARE_METATYPE(Detection)
Q_DECLARE_METATYPE(QVector<Detection>)
Q_DECLARE_METATYPE(DetectorOptions)
Q_DECLARE_METATYPE(ModelSpec)

// Lives on the inference thread and owns the detector, and the SAM that traces what it
// finds when outlines are asked for.
class DetectionWorker : public QObject
{
    Q_OBJECT
public slots:
    // `provider` is an ExecutionProvider.
    void configure(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames,
                   int provider, const SamSegmenter::Config &outlines);
    void detect(quint64 requestId, int frameIndex, const cv::Mat &image, const DetectorOptions &options);
    void detectFile(quint64 requestId, int frameIndex, const QString &path, const DetectorOptions &options);
    void release();

signals:
    void configured(bool ok, const QString &error);
    void detected(quint64 requestId, int frameIndex, const QVector<Detection> &detections,
                  const QString &error);
    void warned(const QString &warning);

private:
    std::unique_ptr<Detector> m_detector;
    QSize m_input;      // what the model sees
    SamSegmenter m_outliner;
};

// Runs the selected detection, segmentation or find-by-text model over one frame or
// many, writing the results into the PredictionStore.
//
// Frames come from the project's cache, which decodes the next ones in the background,
// and two are with the worker at a time: with a fast graphics card reading an image
// takes longer than looking at it, and the card would wait.
class AutoAnnotator : public QObject
{
    Q_OBJECT
public:
    AutoAnnotator(Project *project, PredictionStore *store, QObject *parent = nullptr);
    ~AutoAnnotator() override;

    bool isRunning() const { return m_running; }

    DetectorOptions &detectorOptions() { return m_options; }
    const DetectorOptions &detectorOptions() const { return m_options; }

    // Whether SAM traces the outline of everything that is found as a box.
    bool makesOutlines() const { return m_outlines; }
    void setMakesOutlines(bool outlines) { m_outlines = outlines; }

    // Detection, Segmentation, TextDetection or ExampleDetection. Picks which of the
    // selected models runs.
    ModelTask task() const { return m_task; }
    void setTask(ModelTask task);

    // What a run would do now: the model, how sure it has to be, and what it looks for.
    // The store remembers by this which frames were looked at.
    QString runKey() const;

    // What a person should know about the last run although it went well; mostly empty.
    QString warning() const;
    // Those of the last run that could not be read, in order.
    QList<int> unreadFrames() const;

    // Replaces any predictions the frames already had. Both return false, with
    // a reason, when no usable model is selected.
    bool runOnFrame(int frameIndex, QString *error);
    bool runOnFrames(const QList<int> &frames, QString *error);

    void cancel();

    // Takes the models out of the memory; the next run loads them again.
    void release();

    // Stops now and ignores the frame still being inferred. For when the source
    // changes under a run: that frame's results belong to another image.
    void abort();

signals:
    void started(int totalFrames);
    void progress(int done, int total, int detectionsSoFar);

    // `error` is empty on a clean finish, and set when the run stopped early. Images that
    // could not be read are not among the processed ones; warning() speaks of them.
    void finished(int framesProcessed, int totalDetections, const QString &error);

private slots:
    void onConfigured(bool ok, const QString &error);
    void onDetected(quint64 requestId, int frameIndex, const QVector<Detection> &detections,
                    const QString &error);

private:
    void ensureWorker();
    void sendFrames();
    void stop(const QString &error);

    // Resolves the model selected for the current task and the class names its
    // outputs index into. False, with a reason, when it is unusable.
    bool resolveModel(ModelSpec *spec, QString *path, QStringList *classNames,
                      QString *error) const;

    Project *m_project;
    PredictionStore *m_store;
    PatientFrames *m_frames;

    QThread *m_thread = nullptr;
    DetectionWorker *m_worker = nullptr;

    ModelTask m_task = ModelTask::Detection;
    DetectorOptions m_options;
    bool m_outlines = false;
    bool m_dropOutlines = false;   // the model gives them, and boxes are wanted
    QString m_warning;
    QString m_activeModelId;
    // Model id, file and class list the worker has loaded. A run reuses the
    // loaded graph only when this matches exactly, so replacing the file or
    // re-pinning the model reloads it.
    QString m_activeModelKey;

    QString m_runKey;   // of the run in progress
    QList<int> m_queue;
    int m_sent = 0;     // how many of them went to the worker, or could not be read
    int m_done = 0;     // how many are finished
    int m_detectionCount = 0;
    bool m_running = false;
    bool m_cancelled = false;

    // The requests in flight, in order. A result that is not the first of them is from
    // an aborted run and is dropped.
    QList<quint64> m_inFlight;
    quint64 m_nextRequestId = 1;

    // Set while waiting for configure() to come back, so the first frame is not
    // sent to a worker with no model loaded.
    bool m_awaitingConfigure = false;
};

#endif // AUTOANNOTATOR_H
