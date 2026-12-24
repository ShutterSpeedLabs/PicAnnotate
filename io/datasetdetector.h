#ifndef DATASETDETECTOR_H
#define DATASETDETECTOR_H

#include "datasetformat.h"
#include "folderscan.h"

#include <QString>
#include <QVector>

#include <memory>

// Works out what datasets a folder holds.
namespace DatasetDetector {

struct Result
{
    std::shared_ptr<const FolderScan> scan;   // null when cancelled
    // The likeliest first. "Images only" is always among them when there are
    // images, last unless the folders hold nothing but numbered videos.
    QVector<DatasetSource> sources;

    // Whether there are labels to load, as opposed to images alone.
    bool hasLabels() const;
};

// Looks through the folder and everything below it. When there are images but no
// labels, also looks for labels beside or above the folder that belong to them,
// going up `levels` folders at most. Reads names and the beginnings of files, not
// whole datasets.
Result detect(const QString &folder, const FolderScan::Progress &progress = {}, int levels = 3);

// The options for reading one of the sources.
ImportOptions optionsFor(const Result &result, const DatasetSource &source,
                         const QString &imageVersion = QString());

} // namespace DatasetDetector

#endif // DATASETDETECTOR_H
