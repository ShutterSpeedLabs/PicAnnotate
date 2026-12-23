#ifndef EXPORTLOOP_H
#define EXPORTLOOP_H

#include "datasetformat.h"

#include <QSize>
#include <QString>
#include <QStringList>

#include <functional>

// The frame-by-frame half of an export, the same for every format that writes
// something per image: which frames, their split, the image files with their
// names, progress and cancelling.
namespace ExportLoop {

struct Frame
{
    int index = -1;
    QSize size;
    DatasetPart part = DatasetPart::Train;
    QString fileName;             // the image's name in the dataset, unique in its folder
    QString stem;                 // the same without its extension
    QVector<AnnoShape> shapes;    // tracks included
    const FrameAnnotations *stored = nullptr;
};

// `imageFolder` gives the folder, relative to the output folder, for the images
// of a frame. `write` writes the labels and returns false, having failed the
// report, to stop. Only `frames` are exported. Returns whether it ran to the end;
// the report then holds the split and the number of frames.
bool run(const Project &project, const ExportOptions &options, const QList<int> &frames,
         IoReport *report, const std::function<QString(const Frame &)> &imageFolder,
         const std::function<bool(const Frame &)> &write);

// Checks what every export needs: a source, an output folder, and images to
// write when the source is a video.
bool ready(const Project &project, const ExportOptions &options, IoReport *report);

// Writes a file as a whole or not at all, making its folder. Fails the report.
bool writeFile(const QString &path, const QByteArray &content, IoReport *report);

// Files matching the filters in the folders, which an earlier export may have
// left; never one of the project's own images.
QStringList leftovers(const Project &project, const QString &outputDir, const QStringList &folders,
                      const QStringList &filters);

} // namespace ExportLoop

#endif // EXPORTLOOP_H
