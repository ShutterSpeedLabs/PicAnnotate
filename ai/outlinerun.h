#ifndef OUTLINERUN_H
#define OUTLINERUN_H

#include "samsegmenter.h"

#include <QList>
#include <QMap>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QVector>

class AnnotationController;
class PatientFrames;
class Project;
class QThread;

// What SAM made of one box; empty where it found no outline that fits it.
struct TracedOutline
{
    QVector<QPointF> polygon;
    float score = 0.0f;
};
Q_DECLARE_METATYPE(QVector<TracedOutline>)

class OutlineWorker : public QObject
{
    Q_OBJECT
public slots:
    void configure(const SamSegmenter::Config &config);
    void trace(quint64 requestId, const cv::Mat &image, const QVector<QRectF> &boxes);
    void release();

signals:
    void configured(bool ok, const QString &error);
    void traced(quint64 requestId, const QVector<TracedOutline> &outlines, const QString &error);

private:
    SamSegmenter m_segmenter;
};

// Turns boxes that are there already into outlines, with SAM: on one image or on all.
// Class, id, text, attributes and object number stay as they are. Everything is changed
// at the end, as one undo step; when the run is stopped, what is done by then is kept.
//
// Left as they are: locked boxes, boxes of classes that may not be drawn as polygons,
// boxes of tracks (their keyframes are interpolated, which outlines cannot be), and
// those where SAM's outline does not fit the box.
class OutlineRun : public QObject
{
    Q_OBJECT
public:
    OutlineRun(Project *project, AnnotationController *annotations, QObject *parent = nullptr);
    ~OutlineRun() override;

    // Which boxes a run would take. Empty classes or ids: all.
    struct Selection
    {
        QList<int> frames;
        QSet<int> classes;
        QStringList ids;
    };
    static QMap<int, QStringList> boxesFor(const Project &project, const Selection &selection);

    bool isRunning() const { return m_running; }
    bool start(const Selection &selection, QString *error);
    void cancel();
    // Another source was opened: nothing is changed any more.
    void abort();
    // How many images of the last run could not be read, in words; mostly empty.
    QString warning() const;

signals:
    void started(int frames);
    void progress(int done, int total, int outlined);
    void finished(int outlined, int left, const QString &error);

private:
    void onConfigured(bool ok, const QString &error);
    void onTraced(quint64 requestId, const QVector<TracedOutline> &outlines, const QString &error);
    void sendNext();
    void stop(const QString &error);
    int apply();

    struct Box { QString id; QRectF rect; };

    Project *m_project;
    AnnotationController *m_annotations;
    PatientFrames *m_frames;
    QThread *m_thread = nullptr;
    OutlineWorker *m_worker = nullptr;
    QString m_loadedKey;

    QMap<int, QStringList> m_wanted;
    QList<int> m_queue;
    int m_done = 0;
    int m_total = 0;     // boxes
    int m_outlined = 0;
    QVector<Box> m_boxes;   // of the frame that is with the worker
    QMap<int, QVector<QPair<Box, TracedOutline>>> m_results;
    quint64 m_requestId = 0;
    quint64 m_nextRequestId = 1;
    bool m_running = false;
    bool m_cancelled = false;
};

#endif // OUTLINERUN_H
