#include "frameexporter.h"
#include "datasetformat.h"

#include "../core/fileio.h"
#include "../remote/remotedisk.h"
#include "../core/project.h"

#include <QFile>
#include <QFileInfo>
#include <QImage>

#include <algorithm>

namespace FrameExporter {

QString imageFileName(const Project &project, int index)
{
    const QString sourceFile = project.framePath(index);
    if (!sourceFile.isEmpty())
        return QFileInfo(sourceFile).fileName();

    // Video frames have no file of their own, so mint a stable, sortable name.
    return QStringLiteral("frame_%1.png").arg(index, 6, 10, QChar('0'));
}

bool writeFrameImage(const Project &project, int index, const QString &destPath, QString *error)
{
    const QString sourceFile = project.framePath(index);

    if (!sourceFile.isEmpty()) {
        if (QFileInfo(sourceFile).canonicalFilePath() == QFileInfo(destPath).canonicalFilePath())
            return true;
        if (QFile::exists(destPath))
            QFile::remove(destPath);
        const bool together = RemoteDisk::computerOf(sourceFile) == RemoteDisk::computerOf(destPath);
        if (project.imagesAreTemporary() && together && QFile::rename(sourceFile, destPath))
            return true;
        if (FileIO::copyFile(sourceFile, destPath))
            return true;
        if (error)
            *error = QStringLiteral("Could not copy %1").arg(sourceFile);
        return false;
    }

    const QImage frame = project.frameAt(index);
    if (frame.isNull()) {
        if (error)
            *error = QStringLiteral("Frame %1 could not be decoded").arg(index);
        return false;
    }

    if (!frame.save(destPath)) {
        if (error)
            *error = QStringLiteral("Could not write %1").arg(destPath);
        return false;
    }
    return true;
}

QList<int> framesToExport(const Project &project, const ExportOptions &options)
{
    const int step = std::max(1, options.everyNth);
    const auto isKeptBack = [&](int frame) {
        const FrameAnnotations &stored = project.annotationsAt(frame);
        const ReviewStatus status = stored.status();
        return stored.isLeftOut() || (options.leaveOutNeedsFix && status == ReviewStatus::NeedsFix)
               || (options.onlyChecked && status != ReviewStatus::Checked);
    };
    if (options.emptyFrames == ExportOptions::EmptyFrames::All) {
        QList<int> all;
        const int count = project.frameCount();
        all.reserve(count / step + 1);
        for (int i = 0; i < count; i += step) {
            if (!isKeptBack(i))
                all.append(i);
        }
        return all;
    }

    // A caption alone puts a frame in a caption dataset, but in a detection one
    // it would be an image without objects, which nobody said it is.
    QSet<int> chosen;
    for (int frame : project.annotatedFrameIndices()) {
        const bool hasShapes = !project.annotationsAt(frame).shapes().isEmpty()
                               || !project.tracks().tracksOnFrame(frame).isEmpty();
        if (hasShapes || options.includeTextFrames)
            chosen.insert(frame);
    }
    if (options.emptyFrames == ExportOptions::EmptyFrames::ReviewedOnly) {
        for (int frame : project.framesWithBoxesComplete())
            chosen.insert(frame);
    }

    chosen.removeIf([&](int frame) { return frame % step != 0 || isKeptBack(frame); });
    QList<int> frames(chosen.begin(), chosen.end());
    std::sort(frames.begin(), frames.end());
    return frames;
}

QString splitName(Split split)
{
    switch (split) {
    case Split::Val:
        return QStringLiteral("val");
    case Split::Test:
        return QStringLiteral("test");
    case Split::Train:
        break;
    }
    return QStringLiteral("train");
}

QString NameAllocator::claim(const QString &folder, const QString &fileName)
{
    QSet<QString> &used = m_used[folder];
    const QFileInfo info(fileName);
    const QString stem = info.completeBaseName();
    const QString suffix = info.suffix();

    QString candidateStem = stem;
    for (int n = 1; used.contains(candidateStem.toLower()); ++n)
        candidateStem = QStringLiteral("%1_%2").arg(stem).arg(n);

    used.insert(candidateStem.toLower());
    if (candidateStem == stem)
        return fileName;

    ++m_renamed;
    return suffix.isEmpty() ? candidateStem : candidateStem + QLatin1Char('.') + suffix;
}

} // namespace FrameExporter
