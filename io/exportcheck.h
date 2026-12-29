#ifndef EXPORTCHECK_H
#define EXPORTCHECK_H

#include "datasetformat.h"

#include <functional>

class Project;

// Looks at what an export has written: reads the folder back, as another program would, and says
// for each class how many objects the project has and how many of them arrived.
namespace ExportCheck {

struct Line
{
    QString name;
    int project = 0;        // objects on the images that were exported; one in several pieces is one
    int written = 0;        // and in the files
    bool isWhole = false;   // a class of whole images, and these are images
};

struct Result
{
    bool ok = false;            // it could be read back
    QString error;              // why not
    QVector<Line> lines;        // the classes of the project, then those that only the files have
    int images = 0;             // that were to be written
    int imagesWritten = 0;      // that have labels, or are listed, in the files
    bool isSame() const;
    QString text() const;       // one or two sentences about it
};

// `changed`: the export changed classes, sizes or the number of images on the way. Then the two
// numbers need not be the same, and that alone is no mistake.
Result look(const Project &project, const IDatasetFormat &format, const ExportOptions &options, bool changed,
            const std::function<bool(int done, int total)> &progress = {});

} // namespace ExportCheck

#endif // EXPORTCHECK_H
