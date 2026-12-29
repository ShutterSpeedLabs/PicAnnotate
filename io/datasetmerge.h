#ifndef DATASETMERGE_H
#define DATASETMERGE_H

#include <QHash>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class Project;

// Several datasets or projects as one: their images in one folder, one list of classes,
// and one project with all labels. What goes in stays as it is.
namespace DatasetMerge {

struct Source
{
    QString path;                       // a project file, or a dataset's folder or label file
    QString name;                       // short; goes before its images where names clash
    QStringList classes;                // that it has
    int images = 0;
    int objects = 0;
    QString imagesAt;                   // their folder, or the video
    QStringList imageNames;             // as they are called from there; they may lie elsewhere
    int levelsAbove = 3;                // for a dataset: how far up its labels are looked for
    QMap<QString, QString> rename;      // its class, and what that is called afterwards; an
                                        // empty name leaves its objects out
};

// Which images are there twice.
enum class Doubles {
    Keep,          // both stay
    KeepFirst,     // the later one goes, with its labels
    JoinLabels     // the later one goes; labels that the first does not have are taken over
};

struct Options
{
    Doubles doubles = Doubles::JoinLabels;
    bool onlyLabelled = false;
    bool link = false;                  // hard links instead of copies, where the disk can
    std::function<bool(const QString &what, int done, int total)> progress;
};

struct Result
{
    bool ok = false;
    QString error;                      // empty as well when it was stopped
    int images = 0;
    int objects = 0;
    int doubled = 0;
    QStringList notes;
};

// Opens it to see what is in it. Only `levelsAbove` of the source counts before.
bool look(const QString &path, Source *source, QString *error);

// Suggests which classes are the same: "Car", "car" and "cars" become the first of them.
void suggestNames(QVector<Source> *sources);

// Classes that only some of the sources have, in words. Objects of such a class are most likely on
// the images of the others too, without a label: a model would learn that they are nothing.
QStringList labelledInPart(const QVector<Source> &sources);

// Writes images/ into `folder`, which must be empty or not there, and fills `out`.
Result merge(const QVector<Source> &sources, const QString &folder, const Options &options, Project *out);

} // namespace DatasetMerge

#endif // DATASETMERGE_H
