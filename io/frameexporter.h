#ifndef FRAMEEXPORTER_H
#define FRAMEEXPORTER_H

#include "../core/datasetsplit.h"

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QVector>

class Project;
struct ExportOptions;

// Frame-to-file plumbing shared by the dataset writers: which frames to emit,
// what to call their image files, and how to get those images onto disk.
namespace FrameExporter {

// Image file name a frame should have inside an exported dataset. Folder sources
// keep their original name; video frames get a zero-padded PNG name.
QString imageFileName(const Project &project, int index);

// Copies (folder source) or encodes (video source) the frame image to destPath.
bool writeFrameImage(const Project &project, int index, const QString &destPath, QString *error);

// Frames the export should cover, in ascending order: those with shapes, those
// with text when options.includeTextFrames asks for them, and the frames without
// shapes that options.emptyFrames lets in.
QList<int> framesToExport(const Project &project, const ExportOptions &options);

using Split = DatasetPart;        // see splitplanner.h for who gets which
QString splitName(Split split);   // "train", "val", "test"

// Hands out image file names that are unique within a folder. Two frames can
// share a name (a.jpg and a.png share the label a.txt; frames from different
// folders can share a.jpg), and the second would silently overwrite the first.
class NameAllocator
{
public:
    // `fileName` itself when its stem is free in `folder`, else stem_1.ext,
    // stem_2.ext, ... Stems compare case-insensitively, as Windows does.
    QString claim(const QString &folder, const QString &fileName);
    int renamedCount() const { return m_renamed; }

private:
    QHash<QString, QSet<QString>> m_used;
    int m_renamed = 0;
};

} // namespace FrameExporter

#endif // FRAMEEXPORTER_H
