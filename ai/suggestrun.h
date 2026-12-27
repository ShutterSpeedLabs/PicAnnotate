#ifndef SUGGESTRUN_H
#define SUGGESTRUN_H

#include "autotrackrun.h"
#include "draftwriter.h"
#include "modelspec.h"
#include "predictionstore.h"
#include "vlmfinder.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QStringList>

class AnnotationController;
class AutoAnnotator;
class PredictionController;
class Project;

// Suggests every kind of label for many images, one kind after the other: boxes or outlines
// from a detector, a model that finds what is written, or one that sees; tracks in a video;
// the words on the image; captions and questions; classes of the images.
//
// It goes through the images in batches and finishes each, so that it can pause at any time
// and go on later. Nothing that it writes counts as a label until the user accepts it.
class SuggestRun : public QObject
{
    Q_OBJECT
public:
    enum class Finder {
        Detector,       // knows its own classes, mostly 80 everyday ones; the quickest
        ByText,         // finds what is written
        Seeing          // the vision-language model
    };

    struct Plan
    {
        // ---- objects
        bool objects = true;
        bool outlines = false;             // not with Seeing: it gives boxes
        bool tracks = false;               // a video, or images that are the frames of one
        Finder finder = Finder::Detector;
        QStringList classes;
        float score = 0.35f;
        // ---- texts
        bool words = false;
        bool captions = false;
        int questions = 0;
        QStringList languages{QStringLiteral("en")};
        // ---- the image as a whole
        QStringList imageClasses;
        bool onlyOneClass = false;

        QString about;
        ChatServer::Settings server;       // for texts, classes of images, and Seeing

        bool needsServer() const { return captions || questions > 0 || !imageClasses.isEmpty() || (objects && finder == Finder::Seeing); }
        bool isEmpty() const { return !objects && !words && !captions && questions == 0 && imageClasses.isEmpty(); }
    };

    struct Summary
    {
        int images = 0;                    // finished
        int objects = 0;
        int tracks = 0;
        int texts = 0;
        int classified = 0;
        QStringList problems;
        QString error;                     // why it ended early
        bool paused = false;
    };

    SuggestRun(Project *project, AnnotationController *annotations, PredictionStore *store, PredictionController *predictions, QObject *parent = nullptr);
    ~SuggestRun() override;

    // The finder that suits these classes and the models that are here.
    struct Advice
    {
        Finder finder = Finder::Seeing;
        QString why;
    };
    static Advice adviceFor(const QStringList &classes);
    // What a detector calls these, "pedestrian" -> "person"; without those it does not know.
    static QHash<QString, QString> knownAs(const QStringList &classes, const QStringList &known);

    // With tracks `frames` is a stretch: its first and last frame count.
    bool start(const QList<int> &frames, const Plan &plan, QString *error);
    // Ends after what is being looked at. What is finished stays, and left() is the rest.
    void pause();
    void abort();
    bool isRunning() const { return m_running; }
    QList<int> left() const { return m_left; }
    const Summary &summary() const { return m_summary; }
    const Plan &plan() const { return m_plan; }
    // Classes that images got; they are shown before they are taken.
    const QHash<int, QStringList> &imageClasses() const { return m_imageClasses; }

    static constexpr int kBatch = 20;

signals:
    // `what` is being done to image `done` + 1 of `total`.
    void progress(const QString &what, int done, int total);
    void finished();

private:
    enum class Step { Objects, Texts, Classes };
    void nextBatch();
    void nextStep();
    void takeObjects(const QString &error);
    void end(const QString &error);
    void say(const QString &what, int within);

    Project *m_project;
    PredictionStore *m_store;
    PredictionStore m_found;               // of the finder, before it is sorted
    AutoAnnotator *m_annotator;
    AutoTrackRun *m_tracker;
    VlmFindRun *m_seeing;
    DraftWriter *m_writer;

    Plan m_plan;
    Summary m_summary;
    QHash<QString, QString> m_names;       // the detector's -> the user's
    QHash<int, QStringList> m_imageClasses;
    QList<int> m_left, m_batch;
    QList<Step> m_steps;
    Step m_step = Step::Objects;
    int m_total = 0;
    int m_failedBatches = 0;
    bool m_running = false;
    bool m_pausing = false;
};

#endif // SUGGESTRUN_H
