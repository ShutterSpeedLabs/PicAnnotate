#ifndef FOLLOWRUN_H
#define FOLLOWRUN_H

#include "samvideo.h"

#include "../core/annoshape.h"

#include <QList>
#include <QMap>
#include <QMetaType>
#include <QObject>
#include <QStringList>

class AnnotationController;
class Project;
class QThread;

// Where an object is when the following begins.
struct FollowStart
{
    QRectF box;
    QVector<QPointF> outline;   // empty for a box
};
Q_DECLARE_METATYPE(QVector<FollowStart>)
Q_DECLARE_METATYPE(QVector<SamVideo::Outcome>)

class FollowWorker : public QObject
{
    Q_OBJECT
public slots:
    void configure(const SamVideo::Config &config);
    void begin(int frames);
    // With `starts` it is the first frame, and the objects are added on it.
    void look(quint64 requestId, int frame, const cv::Mat &image, const QVector<FollowStart> &starts);
    void release();

signals:
    void configured(bool ok, const QString &error);
    void looked(quint64 requestId, int frame, const QVector<SamVideo::Outcome> &outcomes, const QString &error);

private:
    SamVideo m_sam;
};

// Follows shapes of one frame through the frames after it, or before it, with SamVideo.
// Each becomes a track: with an outline on every frame, or with a box and few keyframes.
// All of it is one undo step. When it is stopped, what was followed by then is kept.
class FollowRun : public QObject
{
    Q_OBJECT
public:
    struct Settings
    {
        int from = 0;             // the frame that the shapes are on
        int to = 0;               // the last one; before `from` to go back in time
        QStringList shapes;       // as LabelMistakes::refOf() names them
        bool outlines = true;     // where the class and the track allow it
        double tolerance = 0.05;  // of a keyframed box, as a part of its size
    };

    FollowRun(Project *project, AnnotationController *annotations, QObject *parent = nullptr);
    ~FollowRun() override;

    // Whether it can be followed: a box or an outline.
    static bool canFollow(const AnnoShape &shape);

    bool isRunning() const { return m_running; }
    bool start(const Settings &settings, QString *error);
    void cancel();
    void abort();
    void release();

    // Milliseconds per frame that the model took the last time, or a guess. Of one object;
    // each further one takes about half as long again.
    static double usualMs(const QString &modelId);

signals:
    void started(int frames);
    // `visible` of the objects were to be seen on the last frame.
    void progress(int done, int total, int visible);
    void finished(int objects, int frames, const QString &error);

private:
    void ensureWorker();
    void sendFrames();
    void onLooked(quint64 requestId, int frame, const QVector<SamVideo::Outcome> &outcomes, const QString &error);
    void stop(const QString &error);
    int apply();

    struct Object
    {
        AnnoShape shape;                          // on the first frame
        QMap<int, SamVideo::Outcome> outcomes;
    };

    Project *m_project;
    AnnotationController *m_annotations;
    QThread *m_thread = nullptr;
    FollowWorker *m_worker = nullptr;
    QString m_loadedKey, m_modelId;

    Settings m_settings;
    QVector<Object> m_objects;
    QList<int> m_queue;
    int m_sent = 0;
    int m_done = 0;
    QList<quint64> m_inFlight;
    quint64 m_nextRequestId = 1;
    qint64 m_startedAt = 0;
    bool m_running = false;
    bool m_cancelled = false;
};

#endif // FOLLOWRUN_H
