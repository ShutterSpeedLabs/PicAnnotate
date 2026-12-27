#ifndef DATASETLAYOUT_H
#define DATASETLAYOUT_H

#include "customformat.h"
#include "datasetdetector.h"

#include "../core/seriesrule.h"

#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

// How a dataset is to be read that does not say it itself: what its classes are called, which
// of several versions of the images is meant, what an empty label file says, and what a
// recording is. The user calls it a configuration. It is kept under a name, and used again for
// folders that are laid out in the same way.
struct DatasetLayout
{
    QString name;

    // ---- what a folder is recognised by --------------------------------------
    QString format;          // id of the format
    QString labels;          // "annotations/frameIndex_#_#-#-#.txt": a folder, a name, # for numbers
    QStringList versions;    // of the images, as ImportedDataset::versions; empty when there is one

    // ---- how it is read --------------------------------------------------------
    QString version;                       // one of `versions`; empty: as PicAnnotate finds best
    QMap<QString, QString> classNames;     // as found, "class_0" -> "pedestrian"
    bool emptyIsNothing = false;           // an empty label file: nothing is on the image
    SeriesRule series;
    // How the label files are to be read, when they are of a kind of their own.
    std::optional<CustomFormat> custom;
    // Opens a folder that fits exactly without asking.
    bool atOnce = false;
    QStringList classes;     // that it has seen, as found; for telling a new one

    QJsonObject toJson() const;
    // Nothing, and `error` set, when it is no configuration.
    static std::optional<DatasetLayout> fromJson(const QJsonObject &json, QString *error = nullptr);
    bool operator==(const DatasetLayout &other) const;
};

namespace DatasetLayouts {

// How this dataset is laid out, with a name for it that is not taken. `read` is what the
// format's reader made of it.
DatasetLayout describe(const DatasetDetector::Result &found, const DatasetSource &source, const ImportedDataset &read);

// Whether it leaves open what only the user can know: classes without names, or images that
// are there more than once.
bool leavesOpen(const ImportedDataset &read);
// "class_0", "3": what a reader calls a class that has only a number.
bool isNumbered(const QString &className);
// Whether the folder can be opened with it without asking: it fits, and there is nothing in the
// folder that it does not know.
bool fitsExactly(const DatasetLayout &saved, const DatasetLayout &here, const ImportedDataset &read, const IoReport &report);

enum class Fit {
    No,
    Perhaps,   // laid out alike, but in a way that many datasets are, or with other classes too
    Yes
};
Fit fit(const DatasetLayout &saved, const DatasetLayout &here, const LabelSchema &classes);
// The saved one that fits best, or -1. Of several, the one that was saved last.
int best(const QVector<DatasetLayout> &saved, const DatasetLayout &here, const LabelSchema &classes, Fit atLeast = Fit::Yes);

// Names the classes, marks images without objects, and sets what a recording is. Classes that
// get the same name become one. The version of the images is chosen before, by reading them.
void apply(const DatasetLayout &layout, ImportedDataset *dataset);

// ---- where they are kept: a file for each, in the program's own folder -----------------------
QString folder();
QVector<DatasetLayout> all();    // by time, the oldest first
bool save(const DatasetLayout &layout, QString *error);    // replaces the one of the same name
bool remove(const QString &name, QString *error);
bool rename(const QString &from, const QString &to, QString *error);
// Shared as files too.
bool writeFile(const DatasetLayout &layout, const QString &path, QString *error);
std::optional<DatasetLayout> readFile(const QString &path, QString *error);
QString freeName(const QString &wanted);

// A configuration can lie beside the dataset, so that the program knows the folder on any
// computer: "city.dataset.json" beside the folder "city", never in it. One that somebody put
// into the folder is found as well.
QString besideName(const QString &folder);
std::optional<DatasetLayout> besideOf(const QString &folder);

} // namespace DatasetLayouts

#endif // DATASETLAYOUT_H
