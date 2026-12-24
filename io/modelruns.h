#ifndef MODELRUNS_H
#define MODELRUNS_H

#include "detectionscores.h"

#include "../core/prediction.h"

#include <QDateTime>
#include <QSet>
#include <QStringList>
#include <QVector>

class Project;

// Everything that a model found on the images of a project, also what it was hardly sure
// of: what scores are worked out from, and two models compared with.
struct ModelRun
{
    QString id;                              // set when it is saved
    QString name;                            // the model, or the file it comes from
    QDateTime when;
    QVector<DetectionScores::Found> found;
    QList<int> frames;                       // looked at, also where nothing was found
    QSet<int> known;                         // classes that the model can find; empty for all
    bool outlines = false;

    bool isEmpty() const { return frames.isEmpty(); }
};

// The runs of this project, in the program's cache folder: they are large, and can be made
// again.
namespace ModelRuns {

QVector<ModelRun> list(const Project &project);     // the newest first, without what was found
ModelRun load(const Project &project, const QString &id);
bool save(const Project &project, ModelRun *run);
void remove(const Project &project, const QString &id);

// The predictions that wait in the project, as a run.
ModelRun fromPredictions(const Project &project, const ProjectPredictions &predictions, const QString &name);
QVector<DetectionScores::Found> foundIn(const Project &project, int frame, const QVector<Prediction> &predictions);

} // namespace ModelRuns

#endif // MODELRUNS_H
