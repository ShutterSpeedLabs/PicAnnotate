#include "exportloop.h"

#include "frameexporter.h"
#include "splitplanner.h"

#include "../core/project.h"
#include "../remote/remotedisk.h"
#include "../core/fileio.h"

#include <QDir>
#include <QFileInfo>
#include <QSet>

namespace ExportLoop {

bool ready(const Project &project, const ExportOptions &options, IoReport *report)
{
    if (!project.hasSource()) {
        report->fail(QStringLiteral("Open a source before exporting."));
        return false;
    }
    if (options.outputDir.isEmpty()) {
        report->fail(QStringLiteral("No output directory selected."));
        return false;
    }
    if (!options.copyImages && project.isVideoSource()) {
        report->fail(QStringLiteral("A video source has no image files to point at. "
                                    "Enable \"copy images\" to export frames."));
        return false;
    }
    return true;
}

bool run(const Project &project, const ExportOptions &options, const QList<int> &frames,
         IoReport *report, const std::function<QString(const Frame &)> &imageFolder,
         const std::function<bool(const Frame &)> &write)
{
    const QDir root(options.outputDir);
    const SplitPlan plan = planSplit(project, frames, options);
    report->useSplit(plan.record, plan.notes);
    FrameExporter::NameAllocator names;
    QSet<QString> made;
    for (int ordinal = 0; ordinal < frames.size(); ++ordinal) {
        if (!options.keepGoing(ordinal, int(frames.size()))) {
            report->error = QStringLiteral("Export cancelled. Files already written to the output "
                                           "folder were left there.");
            return false;
        }
        Frame frame;
        frame.index = frames.at(ordinal);
        frame.size = project.frameSize(frame.index);
        if (!frame.size.isValid() || frame.size.isEmpty()) {
            report->warn(QStringLiteral("Frame %1 skipped: image size unknown.").arg(frame.index + 1));
            ++report->skipped;
            continue;
        }
        frame.part = plan.parts.at(ordinal);
        frame.shapes = project.plainShapes(frame.index);
        frame.stored = &project.annotationsAt(frame.index);

        const QString folder = imageFolder(frame);
        frame.fileName = names.claim(folder, FrameExporter::imageFileName(project, frame.index));
        frame.stem = QFileInfo(frame.fileName).completeBaseName();
        if (options.copyImages) {
            if (!made.contains(folder)) {
                if (!root.mkpath(folder.isEmpty() ? QStringLiteral(".") : folder)) {
                    report->fail(QStringLiteral("Could not create ") + root.filePath(folder));
                    return false;
                }
                made.insert(folder);
            }
            QString error;
            // Without a folder there must be no stroke either: "/a.png" is the root of the disk
            // on Linux and Mac.
            const QString target = root.filePath(folder.isEmpty() ? frame.fileName : folder + QLatin1Char('/') + frame.fileName);
            if (!FrameExporter::writeFrameImage(project, frame.index, target, &error)) {
                report->warn(error);
                ++report->skipped;
                continue;
            }
        }
        if (!write(frame))
            return false;
        ++report->frames;
    }
    if (names.renamedCount() > 0) {
        report->warn(QStringLiteral("%1 image(s) shared a name with another and were exported with "
                                    "a _N suffix.").arg(names.renamedCount()));
    }
    if (report->frames == 0) {
        report->fail(QStringLiteral("Nothing was written: every frame was skipped."));
        return false;
    }
    return true;
}

bool writeFile(const QString &path, const QByteArray &content, IoReport *report)
{
    FileIO::makePath(QFileInfo(path).absolutePath());
    SaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size() || !file.commit()) {
        report->fail(QStringLiteral("Could not write %1: %2").arg(path, file.errorString()));
        return false;
    }
    return true;
}

QStringList leftovers(const Project &project, const QString &outputDir, const QStringList &folders,
                      const QStringList &filters)
{
    QStringList files;
    if (outputDir.isEmpty() || !QDir(outputDir).exists())
        return files;
    QSet<QString> own;
    for (int i = 0; i < project.frameCount(); ++i) {
        const QString path = project.framePath(i);
        if (!path.isEmpty())
            own.insert(QFileInfo(path).absoluteFilePath().toLower());
    }
    for (const QString &folder : folders) {
        const QDir dir(QDir(outputDir).absoluteFilePath(folder));
        for (const QFileInfo &file : dir.entryInfoList(filters, QDir::Files)) {
            if (!own.contains(file.absoluteFilePath().toLower()))
                files.append(file.absoluteFilePath());
        }
    }
    return files;
}

} // namespace ExportLoop
