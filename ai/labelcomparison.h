#ifndef LABELCOMPARISON_H
#define LABELCOMPARISON_H

#include "labelmistakes.h"

#include <QColor>

#include <functional>

// Two sets of labels for the same images: two people, or before and after. How far they
// agree, class by class, and every place where they do not.
namespace LabelComparison {

struct ClassAgreement
{
    int labelId = -1;
    QString name;
    QColor color;
    int both = 0;          // the same object, the same class
    int onlyMine = 0;
    int onlyTheirs = 0;
    int otherClass = 0;    // the same object, called something else by the other
    double fits = 0.0;     // how well the boxes of `both` cover each other, on average
    // 1 when everything is the same.
    double agreement() const
    {
        const int all = 2 * both + onlyMine + onlyTheirs + 2 * otherClass;
        return all > 0 ? 2.0 * both / all : 1.0;
    }
};

struct Result
{
    int images = 0;
    int same = 0;                        // images without any difference
    int onlyOne = 0;                     // images that only one of the two has labelled
    QVector<ClassAgreement> classes;
    QVector<QVector<int>> table;         // [mine][theirs] in that order; last: no label there
    // Cohen's kappa of the classes: how far the two agree beyond what chance gives. 1 is
    // perfect, 0 is chance. About objects that both labelled.
    double kappa = 1.0;
    double agreement = 1.0;              // over all classes
    double fits = 0.0;
    QVector<LabelMistake> differences;   // `found` and `theirs` say what the other set has
};

struct Options
{
    double sameObject = 0.5;     // boxes that cover each other this much are one object
    double fitsBadly = 0.75;     // and below this the difference is reported
    bool everyImage = false;     // also those that only one of the two has labelled
    std::function<bool(int done, int total)> progress;
};

// Reads another set of labels for the images of `mine`: a PicAnnotate project, or any
// label file or folder that can be imported. Classes go together by name; what `mine` does
// not have is added to the classes of `theirs`. False with `error` when nothing fits.
bool read(const Project &mine, const QString &path, Project *theirs, QString *error, const std::function<bool(int, int)> &progress = {});

Result compare(const Project &mine, const Project &theirs, const Options &options = {});

} // namespace LabelComparison

#endif // LABELCOMPARISON_H
