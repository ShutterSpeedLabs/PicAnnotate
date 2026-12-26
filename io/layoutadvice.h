#ifndef LAYOUTADVICE_H
#define LAYOUTADVICE_H

#include "datasetdetector.h"

#include "../core/seriesrule.h"

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

// Works out from what people have written how a dataset is to be read: from a readme that lies
// in it, or from a sentence of the user. By rules, which read the usual ways of writing it down
// and never make anything up; ai/smalltalker.h reads what they do not.
namespace LayoutAdvice {

// "0 pedestrian, 1 cyclist", "tree: 0", a table, a list in Python or YAML: numbers and names.
// `anyNumbers`: also "3 is cyclist" alone, as somebody says it of a dataset that is known. In a
// readme, where many numbers mean something else, they have to count from 0 or 1.
QMap<int, QString> classNamesIn(const QString &text, bool anyNumbers = false);

// What a small model wrote, one "number = name" to a line, as far as `text` bears it out: a
// name that is not in the text was made up.
QMap<int, QString> checkedAnswer(const QString &answer, const QString &text);

// The files in a dataset's folder that may explain it, the likeliest first: readme.txt,
// classes.txt, about.md ... Small ones only, and no label files.
QStringList textFilesIn(const FolderScan &scan, const DatasetSource &source);

// What the user says in a sentence or two.
struct Wish
{
    QMap<int, QString> classNames;
    QString version;                        // one of those offered
    std::optional<bool> emptyIsNothing;
    std::optional<SeriesRule> series;
    bool isEmpty() const { return classNames.isEmpty() && version.isEmpty() && !emptyIsNothing && !series; }
};
// `labelFolder`: what the folder of the label files is called, for the version ".", the images
// that lie there. `recordings`: the choices there are (see recordingChoices()).
struct SeriesChoice;
Wish understood(const QString &words, const QStringList &versions, const QString &labelFolder, const QVector<SeriesChoice> &recordings);

// The ways in which these images can be put together to recordings, each with how many that
// makes and an example. The first is what PicAnnotate sees in the names.
struct SeriesChoice
{
    SeriesRule rule;
    int recordings = 0;
    QString example;    // the folder's name, or the name with the counting number in it as #
};
QVector<SeriesChoice> recordingChoices(const ImportedDataset &dataset);

} // namespace LayoutAdvice

#endif // LAYOUTADVICE_H
