#ifndef LEASTSURE_H
#define LEASTSURE_H

#include "detectionscores.h"

#include <QHash>
#include <QList>
#include <QString>
#include <QVector>

#include <functional>

class Project;

// Which images a model would learn the most from: those where it does not know what it
// sees. Labelling these helps more than labelling what it can do already.
namespace LeastSure {

struct Image
{
    int frame = -1;
    double unsure = 0.0;    // 0 to 1
    QString why;            // "car 0.48", "bicycle 0.51 or person 0.47"
};

// `threshold` is where the model is as likely right as wrong; the closer a score is to it,
// the less sure. Two classes for one object count as well.
double ofImage(const Project &project, const QVector<DetectionScores::Found> &found, double threshold, QString *why = nullptr);

// The least sure first. An image much like one that is already in the list goes further
// down: a hundred neighbours in a video teach hardly more than one of them. `alike` gives
// how alike two images are, from 0 to 1; without it neighbours in the source count.
QVector<Image> order(const Project &project, const QVector<DetectionScores::Found> &found, const QList<int> &frames, double threshold,
                     const std::function<double(int, int)> &alike = {});

} // namespace LeastSure

#endif // LEASTSURE_H
