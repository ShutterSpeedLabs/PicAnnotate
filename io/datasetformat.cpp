#include "datasetformat.h"

#include "frameexporter.h"

#include "../core/project.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>

QString datasetTaskToString(DatasetTask task)
{
    switch (task) {
    case DatasetTask::OrientedDetection:
        return "obb";
    case DatasetTask::Segmentation:
        return "segmentation";
    case DatasetTask::Keypoints:
        return "keypoints";
    case DatasetTask::Classification:
        return "classification";
    case DatasetTask::Detection:
    default:
        return "detection";
    }
}

IoReport IDatasetFormat::exportDataset(const Project &, const ExportOptions &) const
{
    IoReport report;
    report.fail(QStringLiteral("%1 can only be imported.").arg(displayName()));
    return report;
}

QList<int> framesToExportAnd(const Project &project, const ExportOptions &options, const std::function<bool(const FrameAnnotations &)> &also)
{
    const QList<int> usual = FrameExporter::framesToExport(project, options);
    const QSet<int> known(usual.begin(), usual.end());
    ExportOptions wider = options;
    wider.includeTextFrames = true;
    QList<int> frames = FrameExporter::framesToExport(project, wider);
    frames.removeIf([&](int frame) { return !known.contains(frame) && !also(project.annotationsAt(frame)); });
    return frames;
}

QMap<int, QString> originalsIn(const Project &project, const QStringList &folders)
{
    // One folder can be written in several ways. One that is not there yet holds no images.
    QHash<QString, QString> real;
    const auto place = [&real](const QString &folder) {
        auto it = real.find(folder);
        if (it == real.end())
            it = real.insert(folder, QFileInfo(folder).canonicalFilePath().toLower());
        return it.value();
    };
    QSet<QString> wanted;
    for (const QString &folder : folders)
        wanted.insert(place(folder));
    wanted.remove(QString());
    QMap<int, QString> found;
    for (int frame = 0; !wanted.isEmpty() && frame < project.frameCount(); ++frame) {
        const QString path = project.framePath(frame);
        const QString file = path.isEmpty() ? QString() : QFileInfo(path).canonicalFilePath();
        if (!file.isEmpty() && wanted.contains(place(QFileInfo(file).path())))
            found.insert(frame, file);
    }
    return found;
}

bool mayHoldLabels(const Project &project, const ExportOptions &options, const QStringList &folders, IoReport *report)
{
    QStringList full;
    for (const QString &folder : folders)
        full << QDir(options.outputDir).filePath(folder);
    const QMap<int, QString> originals = originalsIn(project, full);
    if (originals.isEmpty())
        return true;
    report->fail(QStringLiteral("The images of this project are in %1, where this format puts its pictures of labels. They would replace "
                                "your images. Choose another folder.").arg(QDir::toNativeSeparators(QFileInfo(originals.first()).path())));
    return false;
}

bool hasImageClasses(const FrameAnnotations &frame)
{
    return !frame.imageClasses().isEmpty();
}

QString datasetTaskDisplayName(DatasetTask task)
{
    switch (task) {
    case DatasetTask::OrientedDetection:
        return QStringLiteral("Oriented detection (rotated boxes)");
    case DatasetTask::Segmentation:
        return QStringLiteral("Instance segmentation (polygons)");
    case DatasetTask::Keypoints:
        return QStringLiteral("Keypoints / pose (skeletons)");
    case DatasetTask::Classification:
        return QStringLiteral("Classification (whole images)");
    case DatasetTask::Detection:
    default:
        return QStringLiteral("Object detection (boxes)");
    }
}

void IoReport::warn(const QString &message)
{
    // A malformed dataset can produce one warning per annotation, which is
    // useless in a dialog. Keep the first N and count the rest.
    if (warnings.size() < kMaxWarnings) {
        if (!warnings.contains(message))
            warnings.append(message);
        return;
    }

    if (warnings.size() == kMaxWarnings)
        warnings.append(QStringLiteral("... further warnings suppressed."));
}

void IoReport::fail(const QString &message)
{
    ok = false;
    error = message;
}

void IoReport::useSplit(const DatasetSplit &used, const QStringList &notes)
{
    split = used;
    for (const QString &note : notes)
        warn(note);
}

QString IoReport::toText() const
{
    if (!ok)
        return error.isEmpty() ? QStringLiteral("Operation failed.") : error;

    QStringList lines;
    if (!summary.isEmpty())
        lines << summary << QString();
    lines << QStringLiteral("Frames: %1").arg(frames);
    lines << QStringLiteral("Shapes: %1").arg(shapes);
    if (tracks > 0)
        lines << QStringLiteral("Tracks: %1").arg(tracks);
    if (skipped > 0)
        lines << QStringLiteral("Skipped: %1").arg(skipped);

    if (!outputs.isEmpty()) {
        lines << QString();
        lines << QStringLiteral("Wrote:");
        for (const QString &output : outputs)
            lines << QStringLiteral("  %1").arg(output);
    }

    if (!notes.isEmpty()) {
        lines << QString();
        lines << QStringLiteral("Notes:");
        for (const QString &one : notes)
            lines << QStringLiteral("  - %1").arg(one);
    }

    if (!warnings.isEmpty()) {
        lines << QString();
        lines << QStringLiteral("Warnings:");
        for (const QString &warning : warnings)
            lines << QStringLiteral("  - %1").arg(warning);
    }

    return lines.join('\n');
}
