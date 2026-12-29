#ifndef PREDICTIONSTORE_H
#define PREDICTIONSTORE_H

#include "../core/prediction.h"

#include <QList>
#include <QMap>
#include <QObject>
#include <QVector>

// Model output for the whole project, held apart from the annotations.
//
// The separation is the point: predictions are drawn differently, filtered by a
// confidence threshold, and thrown away wholesale without touching the undo
// stack. Once accepted they leave here and become annotations, which is the only
// path by which a model can affect the saved project.
//
// Kept in the project file, in a section of its own (ProjectPredictions), when the user's
// settings say so: a run over ten thousand images takes a night.
class PredictionStore : public QObject
{
    Q_OBJECT
public:
    explicit PredictionStore(QObject *parent = nullptr);

    // Replaces whatever this frame had. Assigns ids to entries that arrive
    // without one.
    void setFramePredictions(int frame, const QVector<Prediction> &predictions);

    // Everything on a frame, ignoring the threshold. Accept-all uses this only
    // via visiblePredictions() — accepting something the user cannot see would
    // be a nasty surprise.
    QVector<Prediction> allPredictions(int frame) const;

    // Everything on a frame scoring at or above the current threshold.
    QVector<Prediction> visiblePredictions(int frame) const;

    // Nothing when no prediction on that frame has the id.
    const Prediction *prediction(int frame, const QString &id) const;

    bool remove(int frame, const QString &id);
    void clearFrame(int frame);
    void clearAll();

    // `by` is AutoAnnotator::runKey(): the model and how it was asked.
    void noteLookedAt(int frame, const QString &by);
    QSet<int> lookedAt(const QString &by) const;

    // What goes into the project file, and back from it. Cheap: the containers share.
    ProjectPredictions everything() const { return {m_byFrame, m_lookedAt}; }
    void restore(const ProjectPredictions &saved);

    // Whether something changed since the project was opened or saved.
    bool isModified() const { return m_modified; }
    void setSaved();

    bool isEmpty() const { return m_byFrame.isEmpty(); }
    int totalCount() const { return m_total; }
    int visibleCount(int frame) const;
    int totalVisibleCount() const { return m_visible; }
    QList<int> frames() const { return m_byFrame.keys(); }

    // Predictions below this score are hidden and cannot be accepted. Applies
    // across the whole project, so raising it after a batch run prunes
    // everything at once.
    double scoreThreshold() const { return m_scoreThreshold; }
    void setScoreThreshold(double threshold);

signals:
    void framePredictionsChanged(int frame);
    void scoreThresholdChanged(double threshold);

    // Everything went away at once — cheaper for listeners than one signal per
    // frame after a batch run over a long video.
    void storeCleared();
    void storeRestored();

    // Once, when the first thing changes after a save.
    void modifiedChanged();

private:
    void markModified();
    // Kept along, not counted anew: a run asks after every image, and a million boxes are many.
    void count(const QVector<Prediction> &predictions, int sign);
    void countAll();
    int m_total = 0, m_visible = 0;

    QMap<int, QVector<Prediction>> m_byFrame;
    QMap<QString, QSet<int>> m_lookedAt;
    bool m_modified = false;
    double m_scoreThreshold = 0.25;
    int m_nextId = 0;
};

#endif // PREDICTIONSTORE_H
