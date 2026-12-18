#include "vlmformat.h"

#include "frameexporter.h"
#include "vlmrecords.h"
#include "vlmsyntax.h"

#include "../core/project.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>

#include <random>

namespace {

const char *const kSplitFiles[] = {"train.jsonl", "val.jsonl", "test.jsonl"};

QString scriptResourceDir(VlmFormat::Model model)
{
    return model == VlmFormat::Model::PaliGemma ? QStringLiteral(":/vlm/paligemma")
                                                 : QStringLiteral(":/vlm/gemma4");
}

// Copies the starter training files for the model into `outputDir`.
bool writeTrainingFiles(VlmFormat::Model model, const QString &outputDir, QStringList *written,
                        QString *error)
{
    QDirIterator it(scriptResourceDir(model), QDir::Files);
    bool any = false;
    while (it.hasNext()) {
        const QString source = it.next();
        const QString target = QDir(outputDir).filePath(QFileInfo(source).fileName());
        QFile in(source);
        QSaveFile out(target);
        if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly)
            || out.write(in.readAll()) < 0 || !out.commit()) {
            if (error)
                *error = QStringLiteral("Could not write %1").arg(target);
            return false;
        }
        written->append(target);
        any = true;
    }
    if (!any && error)
        *error = QStringLiteral("This build has no training script for the model.");
    return any;
}

} // namespace

VlmFormat::VlmFormat(Model model)
    : m_model(model)
{
}

QString VlmFormat::id() const
{
    return m_model == Model::PaliGemma ? QStringLiteral("paligemma") : QStringLiteral("gemma4");
}

QString VlmFormat::displayName() const
{
    return m_model == Model::PaliGemma ? QStringLiteral("PaliGemma (JSONL)")
                                        : QStringLiteral("Gemma 4 (chat JSONL)");
}

QString VlmFormat::description() const
{
    return m_model == Model::PaliGemma
               ? QStringLiteral("Fine-tuning data for PaliGemma / PaliGemma 2: image, prefix "
                                "(\"detect car ; bus\", \"caption en\" ...) and suffix with "
                                "<loc> and <seg> tokens. Boxes, masks, keypoints, captions, "
                                "Q&A and OCR.")
               : QStringLiteral("Fine-tuning data for Gemma 4: chat messages with the image and "
                                "a prompt, answered with text or JSON boxes on a 0-1000 grid. "
                                "Boxes, outlines, keypoints, captions, Q&A and OCR.");
}

QSet<DatasetTask> VlmFormat::supportedTasks() const
{
    // One export covers every task; the dialog's own record choices apply.
    return {DatasetTask::Detection, DatasetTask::Segmentation, DatasetTask::Keypoints};
}

IoReport VlmFormat::importDataset(const ImportOptions &, ImportedDataset *) const
{
    IoReport report;
    report.fail(QStringLiteral("%1 is an export-only format.").arg(displayName()));
    return report;
}

QStringList VlmFormat::filesReplacedByExport(const Project &project,
                                             const ExportOptions &options) const
{
    QStringList files;
    const QDir root(options.outputDir);
    if (options.outputDir.isEmpty() || !root.exists())
        return files;
    for (const char *name : kSplitFiles) {
        const QString path = root.filePath(QString::fromLatin1(name));
        if (QFileInfo::exists(path))
            files.append(path);
    }
    if (options.copyImages) {
        // Images an earlier export copied in, never the project's own frames.
        QSet<QString> sourceFiles;
        for (int i = 0; i < project.frameCount(); ++i) {
            const QString path = project.framePath(i);
            if (!path.isEmpty())
                sourceFiles.insert(QFileInfo(path).canonicalFilePath());
        }
        QDirIterator it(root.filePath(QStringLiteral("images")), QDir::Files);
        while (it.hasNext()) {
            const QString path = it.next();
            if (!sourceFiles.contains(QFileInfo(path).canonicalFilePath()))
                files.append(path);
        }
    }
    return files;
}

IoReport VlmFormat::exportDataset(const Project &project, const ExportOptions &options) const
{
    IoReport report;
    if (!project.hasSource()) {
        report.fail(QStringLiteral("Open a source before exporting."));
        return report;
    }
    if (options.outputDir.isEmpty()) {
        report.fail(QStringLiteral("No output directory selected."));
        return report;
    }
    if (!options.copyImages && project.isVideoSource()) {
        report.fail(QStringLiteral("A video source has no image files to point at. "
                                   "Enable \"copy images\" to export frames."));
        return report;
    }

    // Frames with shapes or text, and (when asked for) frames marked done with
    // nothing on them, as "nothing here" examples.
    ExportOptions frameOptions = options;
    if (frameOptions.emptyFrames == ExportOptions::EmptyFrames::Skip)
        frameOptions.emptyFrames = ExportOptions::EmptyFrames::ReviewedOnly;
    const QList<int> frames = FrameExporter::framesToExport(project, frameOptions);
    if (frames.isEmpty()) {
        report.fail(QStringLiteral("Nothing to export: no frame has shapes or text."));
        return report;
    }

    QDir root(options.outputDir);
    if (!root.mkpath(QStringLiteral("images"))) {
        report.fail(QStringLiteral("Could not create %1").arg(root.filePath(QStringLiteral("images"))));
        return report;
    }
    if (options.replacePreviousExport) {
        int removed = 0;
        for (const QString &path : filesReplacedByExport(project, options))
            removed += QFile::remove(path) ? 1 : 0;
        if (removed > 0)
            report.warn(QStringLiteral("Removed %1 file(s) left by an earlier export.").arg(removed));
    }

    // Every class used anywhere in the export, so "detect all" asks the same
    // question of every image.
    QVector<QVector<AnnoShape>> shapesPerFrame;
    shapesPerFrame.reserve(frames.size());
    for (int frame : frames)
        shapesPerFrame.append(project.resolvedShapes(frame));
    const QStringList classes = Vlm::classesInUse(shapesPerFrame, project.labelSchema());

    const QVector<FrameExporter::Split> splits = FrameExporter::assignSplits(project, frames, options);
    QMap<FrameExporter::Split, QByteArray> lines;
    QMap<FrameExporter::Split, int> counts;

    std::mt19937 rng(options.splitSeed ^ 0x5eedc0deu);
    FrameExporter::NameAllocator names;
    const bool palig = m_model == Model::PaliGemma;
    const Vlm::Options &recordOptions = options.vlm.records;
    int segmentSkipped = 0;
    int samples = 0;

    for (int ordinal = 0; ordinal < frames.size(); ++ordinal) {
        if (!options.keepGoing(ordinal, frames.size())) {
            report.error = QStringLiteral("Export cancelled. Files already written to the output "
                                          "folder were left there.");
            return report;
        }
        const int frame = frames.at(ordinal);
        const QSize size = project.frameSize(frame);
        if (size.isEmpty()) {
            report.warn(QStringLiteral("Frame %1 skipped: image size unknown.").arg(frame + 1));
            ++report.skipped;
            continue;
        }

        const FrameAnnotations &stored = project.annotationsAt(frame);
        const QVector<AnnoShape> &shapes = shapesPerFrame.at(ordinal);
        const bool reviewedEmpty = stored.status() == ReviewStatus::Completed && shapes.isEmpty();
        const QVector<Vlm::Record> records =
            Vlm::recordsForFrame(shapes, stored.texts(), project.labelSchema(), size,
                                 reviewedEmpty, classes, recordOptions, rng);
        if (records.isEmpty())
            continue;

        // The image, once per frame, under a name unique in images/.
        QString imageRef;
        if (options.copyImages) {
            const QString fileName = names.claim(QStringLiteral("images"),
                                                 FrameExporter::imageFileName(project, frame));
            QString error;
            if (!FrameExporter::writeFrameImage(project, frame, root.filePath("images/" + fileName),
                                                &error)) {
                report.warn(error);
                ++report.skipped;
                continue;
            }
            imageRef = QStringLiteral("images/") + fileName;
        } else {
            imageRef = QDir::fromNativeSeparators(project.framePath(frame));
        }

        const FrameExporter::Split split = splits.value(ordinal, FrameExporter::Split::Train);
        for (const Vlm::Record &record : records) {
            QJsonObject sample;
            if (palig) {
                QVector<QVector<int>> segTokens;
                if (record.task == Vlm::Task::Segment) {
                    if (!options.vlm.maskTokenizer) {
                        ++segmentSkipped;
                        continue;
                    }
                    bool ok = true;
                    for (const Vlm::Object &object : record.objects) {
                        const std::optional<QVector<int>> codes = options.vlm.maskTokenizer(
                            Vlm::maskCrop64(object.polygon, object.box, size));
                        if (!codes) {
                            ok = false;
                            break;
                        }
                        segTokens.append(*codes);
                    }
                    if (!ok) {
                        ++segmentSkipped;
                        continue;
                    }
                }
                const std::optional<QString> suffix = PaliGemmaSyntax::suffix(record, segTokens);
                if (!suffix)
                    continue;
                sample["image"] = imageRef;
                sample["prefix"] = PaliGemmaSyntax::prefix(record);
                sample["suffix"] = *suffix;
            } else {
                const QJsonObject user{
                    {"role", "user"},
                    {"content", QJsonArray{QJsonObject{{"type", "image"}, {"image", imageRef}},
                                           QJsonObject{{"type", "text"},
                                                       {"text", Gemma4Syntax::prompt(record)}}}}};
                const QJsonObject assistant{
                    {"role", "assistant"},
                    {"content", QJsonArray{QJsonObject{{"type", "text"},
                                                       {"text", Gemma4Syntax::answer(record)}}}}};
                sample["messages"] = QJsonArray{user, assistant};
                sample["task"] = Gemma4Syntax::taskName(record.task);
            }
            lines[split] += QJsonDocument(sample).toJson(QJsonDocument::Compact);
            lines[split] += '\n';
            ++counts[split];
            ++samples;
        }
        ++report.frames;
        report.shapes += shapes.size();
    }

    if (samples == 0) {
        report.fail(QStringLiteral("No training samples: the chosen record types found nothing "
                                   "to write. Check the record choices in the export dialog."));
        return report;
    }

    for (const FrameExporter::Split split :
         {FrameExporter::Split::Train, FrameExporter::Split::Val, FrameExporter::Split::Test}) {
        if (!lines.contains(split))
            continue;
        const QString path = root.filePath(FrameExporter::splitName(split) + QStringLiteral(".jsonl"));
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(lines.value(split)) < 0 || !file.commit()) {
            report.fail(QStringLiteral("Could not write %1").arg(path));
            return report;
        }
        report.outputs.append(path);
    }

    if (segmentSkipped > 0) {
        report.warn(options.vlm.maskTokenizer
                        ? QStringLiteral("%1 segmentation sample(s) skipped: the mask encoder "
                                         "failed on them.").arg(segmentSkipped)
                        : QStringLiteral("%1 segmentation sample(s) skipped: PaliGemma's \"segment\" "
                                         "answers need its mask encoder. Set it up in AI \u203a "
                                         "Model Manager (\"PaliGemma mask encoder\").")
                              .arg(segmentSkipped));
    }

    if (options.vlm.writeTrainingScript) {
        QString error;
        if (!writeTrainingFiles(m_model, options.outputDir, &report.outputs, &error))
            report.warn(error);
    }

    report.warn(QStringLiteral("%1 training sample(s): %2 train, %3 val, %4 test.")
                    .arg(samples)
                    .arg(counts.value(FrameExporter::Split::Train))
                    .arg(counts.value(FrameExporter::Split::Val))
                    .arg(counts.value(FrameExporter::Split::Test)));
    report.ok = true;
    return report;
}
