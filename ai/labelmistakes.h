#ifndef LABELMISTAKES_H
#define LABELMISTAKES_H

#include "modelspec.h"
#include "predictionstore.h"

#include <QObject>
#include <QSet>
#include <QStringList>
#include <QVector>

#include <functional>

class AutoAnnotator;
class Project;

// A place where a model sees something else than the label says. Often the model is
// wrong; sorted by how sure it is, the first ones are mostly mistakes in the labels.
struct LabelMistake
{
    enum class Kind {
        Missing,        // an object without a label
        OtherClass,     // a label of another class than what the model sees there
        Loose,          // a box that does not fit the object
        NothingThere    // a label where the model sees nothing of its class
    };

    Kind kind = Kind::Missing;
    int frame = -1;
    QString shape;       // the label in question, see LabelMistakes::refOf(); empty for Missing
    int labelId = -1;    // its class; for Missing the class that the object would get
    Prediction found;    // what the model sees; without a box for NothingThere
    AnnoShape theirs;    // the other label itself, when two sets of labels are compared
    double likely = 0.0; // 0 to 1, for the order

    // The same place in another run has the same key.
    QString key() const;
};

namespace LabelMistakes {

struct Options
{
    float sure = 0.6f;           // what the model must be at least to object
    int leastSide = 16;          // pixels; labels smaller than this are not doubted
};

// The id of a shape, or "track:N" for one that a track shows.
QString refOf(const AnnoShape &shape);

// Compares what is labelled on a frame with what a model found there. `labelOf` gives
// the class of the project that a model's class name means, or -1; `known` are the
// classes of the project that the model could have found. An object in pieces is one; its box is
// the whole one of its dataset where it has that, for which `imageSize` is needed.
QVector<LabelMistake> onFrame(int frame, const QVector<AnnoShape> &shapes, const QVector<Prediction> &found,
                              const std::function<int(const QString &)> &labelOf, const QSet<int> &known,
                              const Options &options, const QSize &imageSize = QSize());

} // namespace LabelMistakes

// Has a detector look at the images that are labelled and compares.
class LabelMistakeRun : public QObject
{
    Q_OBJECT
public:
    struct Settings
    {
        ModelTask task = ModelTask::Detection;   // or TextDetection, by the names of the classes
        QList<int> frames;                       // empty: every frame that has labels or is marked done
        LabelMistakes::Options options;
    };

    explicit LabelMistakeRun(Project *project, QObject *parent = nullptr);

    bool isRunning() const { return m_running; }
    // The frames that would be looked at when no others are named: what is not labelled
    // yet cannot be labelled wrongly.
    static QList<int> labelledFrames(const Project &project);
    // The classes of the project that the selected model of `task` can find.
    static QSet<int> knownClasses(const Project &project, ModelTask task);

    bool start(const Settings &settings, QString *error);
    // What was compared by then is reported.
    void cancel();
    void abort();

signals:
    void started(int frames);
    void progress(int done, int total);
    // The likeliest first.
    void finished(const QVector<LabelMistake> &mistakes, const QString &error);

private:
    void compare(int frame);

    Project *m_project;
    PredictionStore m_found;    // apart from the predictions on the screen
    AutoAnnotator *m_detector;
    Settings m_settings;
    QSet<int> m_known;
    QVector<LabelMistake> m_mistakes;
    bool m_running = false;
    bool m_cancelled = false;
};

#endif // LABELMISTAKES_H
