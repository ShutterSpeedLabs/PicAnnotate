#ifndef LIVETRACK_H
#define LIVETRACK_H

#include "samvideo.h"

#include "../core/annoshape.h"
#include "../core/tracktimeline.h"
#include "../trackers/objecttracker.h"

#include <QElapsedTimer>
#include <QMarginsF>
#include <QMetaType>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <map>
#include <memory>

class AnnotationController;
class AutoAnnotator;
class PredictionStore;
class Project;
class QThread;

// One object that is asked for on a frame. A fresh one is told where it is there; the others
// are looked for.
struct LiveAsk
{
    int object = 0;
    bool fresh = false;
    QRectF box;
    QVector<QPointF> outline;   // of a fresh one, where it has one
};
Q_DECLARE_METATYPE(QVector<LiveAsk>)

// Lives on a thread of its own and owns the models: SAM, or one simple tracker per object.
class LiveTrackWorker : public QObject
{
    Q_OBJECT
public slots:
    // Without `config.modelId` it is the simple tracker, whose files are the other two.
    void configure(const SamVideo::Config &config, const QString &backbone, const QString &neckhead);
    void begin(int frames);
    // Without an image it is about the frame that was looked at last.
    void look(quint64 requestId, const cv::Mat &image, const QVector<LiveAsk> &asks);
    void forget(int object);
    void release();

signals:
    void configured(bool ok, const QString &error);
    void looked(quint64 requestId, const QVector<SamVideo::Outcome> &outcomes, const QString &error);

private:
    bool ask(const LiveAsk &one, SamVideo::Outcome *outcome, QString *error);

    bool m_simple = false;
    SamVideo m_sam;
    std::map<int, int> m_places;                                // object -> its number with SAM
    QString m_backbone, m_neckhead;
    std::map<int, std::unique_ptr<ObjectTracker>> m_trackers;   // object -> its tracker
    cv::Mat m_image;
};

// Goes through a video while the user watches. What is marked on the first frame is found on
// the next, from there on the one after, and so on. The user pauses, corrects, draws what is
// new, and goes on: everything on that frame is followed from there, as it is then.
//
// What a person drew or corrected on a later frame is never written over: the run takes it as it
// is and goes on from it. What tracking wrote there before is replaced, frame by frame.
//
// Each stretch between two pauses is one undo step.
class LiveTrackRun : public QObject
{
    Q_OBJECT
public:
    struct Settings
    {
        QString model;              // empty: what suits the computer; kSimple; or the id of a model
        int step = 1;               // tracks one frame in so many; those between are filled in
        int waitMs = 0;             // how long each frame stays to be seen
        bool pauseWhenLost = true;
        bool pauseWhenNew = true;
        int lookForNew = 10;        // on one tracked frame in so many
        int pauseEvery = 100;       // frames; 0: never

        static Settings load();
        void save() const;
    };
    static constexpr char kSimple[] = "simple";

    enum class State { Idle, Loading, Running, Paused };
    enum class Why { User, Lost, Unsure, New, Every, End, Problem };
    Q_ENUM(Why)

    LiveTrackRun(Project *project, AnnotationController *annotations, PredictionStore *suggestions, QObject *parent = nullptr);
    ~LiveTrackRun() override;

    // Whether it can be followed: a box or an outline that is not locked. The simple tracker
    // knows boxes only.
    static bool canFollow(const AnnoShape &shape, bool simple);
    // What "automatic" means now; empty when no model is here.
    static QString modelFor(const Settings &settings);
    // Where the simple tracker finds its two files.
    void setSimpleModel(const QString &backbone, const QString &neckhead);

    State state() const { return m_state; }
    bool isActive() const { return m_state != State::Idle; }
    // Frames are being tracked, and nothing may be edited.
    bool isRunning() const { return m_state == State::Loading || m_state == State::Running; }

    const Settings &settings() const { return m_settings; }
    // Counts at once, also in the middle of a run; another model does from the next Go On.
    void setSettings(const Settings &settings);

    // From the current frame on, with everything on it; also goes on after a pause.
    // `only` names shapes by LabelMistakes::refOf(); empty: all.
    bool start(const QStringList &only, QString *error);
    // After the frame that is being looked at.
    void pause();
    // Ends it at once. What was tracked stays; a frame that is being looked at is dropped.
    void stop();
    // At once, when the source changes.
    void abort();
    // Frees the memory of the models.
    void release();

    // The objects that are not seen on this frame, by their tracks.
    QList<int> lostTracks() const;
    // The user says that one has left: it is not looked for any more.
    void hasLeft(int trackId);
    // Puts its last box or outline on this frame, to be moved to where it is.
    void placeHere(int trackId);

signals:
    void stateChanged();
    // A frame was tracked and is the current one now.
    void frameAdvanced(int frame);
    void paused(LiveTrackRun::Why why, const QString &text);
    // For the line in the panel.
    void said(const QString &text);
    void finished(int objects, int frames, const QString &error);

private:
    struct Object
    {
        int track = -1;
        AnnoShape shape;        // where it was seen last
        bool lost = false;
        bool unsure = false;
        // How much wider the user's box is than what the model sees of the object, on each side,
        // and how large that was. A box with a margin keeps it: around something of ten pixels a
        // tight box is another box.
        QMarginsF margin;
        double size = 0.0;
        // How sure the model usually is of this one: 0.9 of a person, 0.5 of a drone of ten pixels.
        double usual = 0.0;
    };
    static void noteMargin(Object *object, const SamVideo::Outcome &seen);
public:
    // Whether the model guesses: below half of what is usual, and in any case below a half. Once it
    // does, it has to be clearly surer before that is over. `usual` follows what was seen.
    static bool isGuess(double sure, bool before, double *usual);
private:

    void ensureWorker();
    bool gather(const QStringList &only, QString *error);
    void setState(State state);
    void send(int frame, const cv::Mat &image, const QVector<LiveAsk> &asks);
    void advance();
    void onLooked(quint64 requestId, const QVector<SamVideo::Outcome> &outcomes, const QString &error);
    void write(int frame, const QVector<SamVideo::Outcome> &outcomes);
    void afterFrame();
    void lookForNew();
    void onNewLookedFor(const QString &error);
    void settleSuggestions();
    void waitThenGoOn();
    void holdHere(Why why, const QString &text);
    void finish(const QString &error);
    void openStep();
    void closeStep();
    // The next frame with a decision of the user about one of the objects, or -1.
    int nextOwnFrame(int after) const;
    AnnoShape moved(const Object &object, const SamVideo::Outcome &outcome) const;
    QString nameOf(int trackId) const;

    Project *m_project;
    AnnotationController *m_annotations;
    PredictionStore *m_suggestions;     // those on the screen
    std::unique_ptr<PredictionStore> m_found;
    AutoAnnotator *m_detector;
    QThread *m_thread = nullptr;
    LiveTrackWorker *m_worker = nullptr;
    QString m_loadedKey;
    QString m_backbone, m_neckhead;

    Settings m_settings;
    State m_state = State::Idle;
    std::map<int, Object> m_objects;
    int m_nextObject = 0;
    QVector<LiveAsk> m_asks;            // those in flight
    int m_target = -1;                  // the frame that they are about
    int m_looked = -1;                  // the frame that the models have seen last
    int m_frames = 0;                   // tracked since the beginning
    int m_sincePause = 0;
    int m_sinceSearch = 0;
    bool m_pauseWanted = false;
    bool m_stepOpen = false;
    bool m_detectorWorks = true;
    quint64 m_request = 0;
    QTimer m_wait;
    QElapsedTimer m_shown;
    QString m_pendingLost;
    Why m_pendingWhy = Why::User;

    struct Refused { QRectF box; QString name; };
    QVector<Refused> m_refused;         // new objects that the user did not want
    QMap<QString, Refused> m_offered;   // id of the suggestion -> what it was
    int m_offeredOn = -1;
};

#endif // LIVETRACK_H
