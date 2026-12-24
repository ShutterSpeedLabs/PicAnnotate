#ifndef SCREENEXPORT_H
#define SCREENEXPORT_H

#include "../core/screens.h"
#include "datasetformat.h"

#include <QString>
#include <QVector>

#include <functional>

class Project;

// What was answered on screens, and questions with several answers, to files and from them.
namespace ScreenExport {

// One line for each image or stretch: JSON lines, or a table when the name ends in .csv.
IoReport saveAnswers(const Project &project, const Screen &screen, const QString &file);

// Reads questions with several answers: JSON, JSON lines or CSV. The columns are found by
// their names: image, prompt or question, then "answers", or "chosen" and "rejected", or one
// column for each model. `missing`: how many are about images that are not in the project.
QVector<Comparison> readComparisons(const Project &project, const QString &file, int *missing, QString *error);

struct TrlOptions
{
    QString folder;
    double validation = 0.1;         // share; the project's own split comes first
    bool copyImages = true;
    std::function<bool(int, int)> progress;
};
// For training by preference with TRL: each decided question as a chosen and a rejected
// answer, of more than two answers the best one against each other one. With a script that
// shows how to load and train.
IoReport saveForTrl(const Project &project, const TrlOptions &options);

} // namespace ScreenExport

#endif // SCREENEXPORT_H
