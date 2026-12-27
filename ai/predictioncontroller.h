#ifndef PREDICTIONCONTROLLER_H
#define PREDICTIONCONTROLLER_H

#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

struct Prediction;
class AnnotationController;
class PredictionStore;
class Project;

// Turns predictions into annotations.
//
// The one place that crossing happens, for the same reason AnnotationController
// is the one place annotations are mutated: accepting a batch has to be a single
// undo step, and mapping a model's class name onto a project class has to work
// identically whether it was triggered from the panel, from a keyboard shortcut,
// or from the dataset wizard's unattended pass.
class PredictionController : public QObject
{
    Q_OBJECT
public:
    struct Options
    {
        // Create a LabelClass for a model class the schema has no match for.
        // With this off, predictions whose class is unknown are left alone
        // rather than accepted as unlabelled shapes.
        bool createMissingClasses = true;

        // Prefer a segmentation model's polygon over its bounding box. Turning
        // it off downgrades masks to boxes, which is what a detection-only
        // dataset wants.
        bool preferPolygons = true;
    };

    PredictionController(Project *project, AnnotationController *annotations,
                         PredictionStore *store, QObject *parent = nullptr);

    Options &options() { return m_options; }
    const Options &options() const { return m_options; }

    // Accepts one visible prediction. False when the id is unknown, the
    // prediction is below the threshold, its class could not be resolved, or it has other
    // key points than the class.
    bool acceptOne(int frame, const QString &id);

    // Accepts every *visible* prediction on a frame as one undo step. Returns
    // how many were taken; anything skipped stays in the store.
    int acceptFrame(int frame);

    // Accepts every visible prediction on every frame, as one undo step.
    int acceptAll();

    // Why the last of these left predictions where they are, for the user; mostly empty.
    QString whyLeft() const { return m_whyLeft.join(QStringLiteral("\n\n")); }

    void rejectOne(int frame, const QString &id);
    void rejectFrame(int frame);
    void rejectAll();

    // Project class matching a model's class name, creating it when allowed.
    // -1 when there is no match and creation is off.
    int resolveLabelId(const QString &modelClassName);

signals:
    // `accepted` shapes were added; `skipped` predictions could not be resolved.
    void accepted(int accepted, int skipped);

private:
    // Shared by all three accept entry points. Assumes the caller has opened a
    // compound undo step when more than one frame is involved.
    int acceptFrameInternal(int frame);
    // Puts it on the image and takes it out of the store. When not, whyLeft() knows why.
    bool take(int frame, const Prediction &prediction);
    // All predictions of the same object on the frames of a video, as one track.
    bool takeTrack(const Prediction &prediction);
    void rejectTrack(const QString &track);
    // A class without key points gets those of the model. One with a different number of its
    // own keeps them: labels would be drawn and exported with other names. False then.
    bool pointsFit(const Prediction &prediction, int labelId);
    // Whether labels of the class are skeletons already, on an image or in a track.
    bool hasSkeletons(int labelId) const;
    void beginAccept();
    void noteLeft(const QString &why);

    Project *m_project;
    AnnotationController *m_annotations;
    PredictionStore *m_store;
    Options m_options;
    QStringList m_whyLeft;
    QSet<int> m_skeletonClasses;   // found by hasSkeletons() while accepting
};

#endif // PREDICTIONCONTROLLER_H
