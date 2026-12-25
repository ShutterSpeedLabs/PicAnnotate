#include "vlmformat.h"

#include "frameexporter.h"
#include "vlmdataset.h"
#include "vlmsyntax.h"

#include "../core/project.h"
#include "../remote/remotedisk.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

namespace {

const char *const kSplitFiles[] = {"train.jsonl", "val.jsonl", "test.jsonl"};

// The same samples for LLaMA-Factory and ms-swift, and the first one's list of
// datasets.
const char *const kMessageFiles[] = {"messages_train.jsonl", "messages_val.jsonl", "messages_test.jsonl"};
const char kDatasetInfo[] = "dataset_info.json";
const char kDatasetInfoName[] = "picannotate_";
// For the Train window: what the export was made for.
const char kExportInfo[] = "picannotate_export.json";

// Whether dataset_info.json is one of ours, and not a list the user keeps.
bool isOwnDatasetInfo(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject list = QJsonDocument::fromJson(file.readAll()).object();
    for (const QString &name : list.keys()) {
        if (!name.startsWith(QLatin1String(kDatasetInfoName)))
            return false;
    }
    return !list.isEmpty();
}

// Copies the starter training files for the model into `outputDir`.
bool writeTrainingFiles(VlmFormat::Model model, const QString &outputDir, QStringList *written,
                        QString *error)
{
    QStringList sources;
    QStringList dirs{QStringLiteral(":/vlm/") + VlmModels::id(model), QStringLiteral(":/vlm/common")};
    if (VlmModels::isChat(model))
        dirs << QStringLiteral(":/vlm/chat");
    for (const QString &dir : std::as_const(dirs)) {
        QDirIterator it(dir, QDir::Files);
        while (it.hasNext())
            sources << it.next();
    }
    bool any = false;
    for (const QString &source : std::as_const(sources)) {
        const QString target = QDir(outputDir).filePath(QFileInfo(source).fileName());
        QFile in(source);
        SaveFile out(target);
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

// Class names the model's syntax cannot hold are changed, which the report says;
// two classes that end up with one name would be mixed up, so that stops the
// export.
bool checkClassNames(VlmModel model, const LabelSchema &schema, const QSet<int> &inUse, IoReport *report)
{
    QHash<QString, QString> originals;
    for (const LabelClass &label : schema.classes()) {
        if (!inUse.contains(label.id))
            continue;
        // Two classes given the same name for training are meant to be one there.
        const QString name = label.trainingName();
        const QString clean = VlmModels::cleanName(model, name);
        if (clean != name) {
            report->warn(QStringLiteral("The class \"%1\" is written as \"%2\": %3 gives some of its characters "
                                        "a meaning of their own.").arg(name, clean, VlmModels::name(model)));
        }
        const QString other = originals.value(clean, name);
        if (other != name) {
            report->fail(QStringLiteral("The classes \"%1\" and \"%2\" would both be written as "
                                        "\"%3\". Rename one of them.").arg(other, name, clean));
            return false;
        }
        originals.insert(clean, name);
    }
    return true;
}

// Where a sample comes from, so that a trained model's answer to it can be compared
// with the labels again: the scripts copy this beside the answer.
QJsonObject about(const Project &project, const VlmDataset &dataset, VlmModel model, int key,
                  const Vlm::Record &record)
{
    const int frame = dataset.frameOf(key);
    const QRect area = dataset.parts.contains(key) ? dataset.parts.value(key).area
                                                   : QRect(QPoint(0, 0), dataset.content.value(key).imageSize);
    return {{"format", VlmModels::id(model)},
            {"frame", frame + 1},
            {"name", project.frameLabel(frame)},
            {"area", QJsonArray{area.x(), area.y(), area.width(), area.height()}},
            {"classes", QJsonArray::fromStringList(record.classes)}};
}

bool writeWhole(const QString &path, const QByteArray &content, IoReport *report)
{
    SaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) < 0 || !file.commit()) {
        report->fail(QStringLiteral("Could not write %1").arg(path));
        return false;
    }
    report->outputs.append(path);
    return true;
}

} // namespace

VlmFormat::VlmFormat(Model model)
    : m_model(model)
{
}

QString VlmFormat::id() const
{
    return VlmModels::id(m_model);
}

QString VlmFormat::displayName() const
{
    switch (m_model) {
    case Model::PaliGemma:
        return QStringLiteral("PaliGemma (JSONL)");
    case Model::Gemma4:
        return QStringLiteral("Gemma 4 (chat JSONL)");
    case Model::Qwen:
        return QStringLiteral("Qwen3-VL and newer (chat JSONL)");
    case Model::InternVl:
        return QStringLiteral("InternVL 3 and 3.5 (chat JSONL)");
    case Model::Florence2:
        return QStringLiteral("Florence-2 (JSONL)");
    }
    return QString();
}

QString VlmFormat::description() const
{
    switch (m_model) {
    case Model::PaliGemma:
        return QStringLiteral("Fine-tuning data for PaliGemma / PaliGemma 2: image, prefix "
                              "(\"detect car ; bus\", \"caption en\" ...) and suffix with "
                              "<loc> and <seg> tokens. Boxes, masks, keypoints, captions, "
                              "Q&A and OCR.");
    case Model::Gemma4:
        return QStringLiteral("Fine-tuning data for Gemma 4: chat messages with the image and "
                              "a prompt, answered with text or JSON boxes on a 0-1000 grid. "
                              "Boxes, outlines, keypoints, captions, Q&A and OCR.");
    case Model::Qwen:
        return QStringLiteral("Fine-tuning data for Qwen3-VL, Qwen3.5 and later: chat messages in "
                              "Qwen's own wording, answered with text or its bbox_2d JSON. Boxes, "
                              "keypoints, captions, Q&A and OCR; no outlines. Not for Qwen2.5-VL, "
                              "which counts in pixels.");
    case Model::InternVl:
        return QStringLiteral("Fine-tuning data for InternVL 3 and 3.5: chat messages, answered with "
                              "text or <ref> and <box> tags on a 0-1000 grid. Boxes, captions, Q&A "
                              "and OCR; no outlines or keypoints.");
    case Model::Florence2:
        return QStringLiteral("Fine-tuning data for Florence-2, a small and fast model: task tokens "
                              "(<OD>, <CAPTION> ...) and answers with location tokens. Boxes, "
                              "outlines, captions, Q&A and OCR; English only, no keypoints.");
    }
    return QString();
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
    for (const char *name : kMessageFiles) {
        if (QFileInfo::exists(root.filePath(QString::fromLatin1(name))))
            files.append(root.filePath(QString::fromLatin1(name)));
    }
    if (isOwnDatasetInfo(root.filePath(QLatin1String(kDatasetInfo))))
        files.append(root.filePath(QLatin1String(kDatasetInfo)));
    if (QFileInfo::exists(root.filePath(QLatin1String(kExportInfo))))
        files.append(root.filePath(QLatin1String(kExportInfo)));
    if (options.copyImages || options.vlm.parts > 1) {
        // Images an earlier export copied in, never the project's own frames.
        FrameExporter::OwnImages own(project);
        QDirIterator it(root.filePath(QStringLiteral("images")), QDir::Files);
        while (it.hasNext()) {
            const QString path = it.next();
            if (!own.contains(path))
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

    VlmDataset dataset;
    QString nothing;
    const bool built = buildVlmDataset(project, options, m_model, &dataset, &nothing);
    for (int frame : std::as_const(dataset.withoutSize)) {
        report.warn(QStringLiteral("Frame %1 skipped: image size unknown.").arg(frame + 1));
        ++report.skipped;
    }
    const bool palig = m_model == Model::PaliGemma;
    const bool chat = VlmModels::isChat(m_model);
    const bool others = options.vlm.otherTrainers && hasOtherTrainers(m_model);
    if (!checkClassNames(m_model, project.labelSchema(), dataset.labelsInUse, &report))
        return report;
    if (!built) {
        report.fail(nothing);
        return report;
    }
    const QList<int> &frames = dataset.frames;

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
            report.note(QStringLiteral("Removed %1 file(s) left by an earlier export.").arg(removed));
    }

    const SplitPlan &plan = dataset.plan;
    QMap<FrameExporter::Split, QByteArray> lines;
    QMap<FrameExporter::Split, QByteArray> messageLines;   // for the other trainers
    QMap<FrameExporter::Split, int> counts;

    FrameExporter::NameAllocator names;
    int segmentSkipped = 0;
    int wordsSkipped = 0;
    int samples = 0;
    int partsWritten = 0;
    QMap<int, QString> writtenImages;   // whole frames, which chats and clips use too
    const bool hasClips = std::any_of(dataset.talks.begin(), dataset.talks.end(), [](const Vlm::Talk &talk) { return talk.clip; });
    const int steps = int(frames.size() + dataset.talks.size());
    int openFrame = -1;     // the image whose parts are being written
    QImage openImage;

    for (int ordinal = 0; ordinal < frames.size(); ++ordinal) {
        if (!options.keepGoing(ordinal, steps)) {
            report.error = QStringLiteral("Export cancelled. Files already written to the output "
                                          "folder were left there.");
            return report;
        }
        const int frame = frames.at(ordinal);
        const auto part = dataset.parts.constFind(frame);
        const bool isPart = part != dataset.parts.constEnd();
        const Vlm::Frame &here = *dataset.content.constFind(frame);
        const QVector<Vlm::Record> records = dataset.records.value(frame);

        // The image, once per frame, under a name unique in images/.
        QString imageRef;
        if (isPart) {
            if (openFrame != part->frame) {
                openFrame = part->frame;
                openImage = project.frameAt(openFrame);
            }
            const QFileInfo whole(FrameExporter::imageFileName(project, part->frame));
            const bool lossless = whole.suffix().compare(QLatin1String("png"), Qt::CaseInsensitive) == 0;
            const QString fileName = names.claim(
                QStringLiteral("images"), QStringLiteral("%1_part%2.%3").arg(whole.completeBaseName())
                                              .arg(part->number).arg(lossless ? QStringLiteral("png") : QStringLiteral("jpg")));
            const QString path = root.filePath("images/" + fileName);
            QString error;
            if (!FrameExporter::makeRoom(project, path, &error)) {
                report.fail(error);
                return report;
            }
            if (openImage.isNull() || !openImage.copy(part->area).save(path, nullptr, lossless ? -1 : 95)) {
                report.warn(QStringLiteral("A part of frame %1 could not be written.").arg(part->frame + 1));
                continue;
            }
            imageRef = QStringLiteral("images/") + fileName;
        } else if (options.copyImages) {
            const QString fileName = names.claim(QStringLiteral("images"),
                                                 FrameExporter::imageFileName(project, frame));
            QString error;
            if (!FrameExporter::writeFrameImage(project, frame, root.filePath("images/" + fileName),
                                                &error)) {
                if (error == FrameExporter::ownImagesText()) {
                    report.fail(error);
                    return report;
                }
                report.warn(error);
                ++report.skipped;
                continue;
            }
            imageRef = QStringLiteral("images/") + fileName;
        } else {
            imageRef = QDir::fromNativeSeparators(project.framePath(frame));
        }

        if (!isPart)
            writtenImages.insert(frame, imageRef);

        const FrameExporter::Split split = plan.parts.value(ordinal, FrameExporter::Split::Train);
        // With one class, "all classes" and "this class" are the same question.
        QSet<QByteArray> written;
        for (const Vlm::Record &record : records) {
            QVector<QVector<int>> segTokens;
            if (palig && (record.task == Vlm::Task::Segment || record.task == Vlm::Task::ReferSegment)) {
                bool ok = bool(options.vlm.maskTokenizer);
                for (const Vlm::Object &object : record.objects) {
                    if (!ok)
                        break;
                    const std::optional<QVector<int>> codes = options.vlm.maskTokenizer(
                        Vlm::maskCrop64(object.outlines, object.box, here.imageSize));
                    ok = codes.has_value();
                    if (ok)
                        segTokens.append(*codes);
                }
                if (!ok) {
                    ++segmentSkipped;
                    continue;
                }
            }
            const std::optional<VlmModels::Sample> out = VlmModels::write(m_model, record, segTokens);
            if (!out) {
                wordsSkipped += record.task == Vlm::Task::RegionText ? 1 : 0;
                continue;
            }
            QJsonObject sample;
            if (chat) {
                const auto text = [](const QString &t) { return QJsonObject{{"type", "text"}, {"text", t}}; };
                QJsonArray messages{
                    QJsonObject{{"role", "user"},
                                {"content", QJsonArray{QJsonObject{{"type", "image"}, {"image", imageRef}},
                                                       text(out->prompt)}}},
                    QJsonObject{{"role", "assistant"}, {"content", QJsonArray{text(out->answer)}}}};
                if (!out->system.isEmpty()) {
                    messages.prepend(QJsonObject{{"role", "system"},
                                                 {"content", QJsonArray{text(out->system)}}});
                }
                sample["messages"] = messages;
            } else {
                sample["image"] = imageRef;
                sample["prefix"] = out->prompt;
                sample["suffix"] = out->answer;
            }
            const QByteArray content = QJsonDocument(sample).toJson(QJsonDocument::Compact);
            if (written.contains(content))
                continue;
            written.insert(content);
            sample["task"] = Vlm::taskName(record);   // for the scores of the training script
            sample["about"] = about(project, dataset, m_model, frame, record);
            lines[split] += QJsonDocument(sample).toJson(QJsonDocument::Compact);
            lines[split] += '\n';
            if (others) {
                // There the image is the word <image> in the text, so no other text
                // may hold it.
                const auto plain = [](QString t) {
                    t.replace(QLatin1String("<image>"), QLatin1String("(image)"));
                    return t.replace(QLatin1String("<video>"), QLatin1String("(video)"));
                };
                QJsonObject row{
                    {"messages", QJsonArray{QJsonObject{{"role", "user"},
                                                        {"content", QStringLiteral("<image>") + plain(out->prompt)}},
                                            QJsonObject{{"role", "assistant"}, {"content", plain(out->answer)}}}},
                    {"images", QJsonArray{imageRef}}};
                if (hasClips)
                    row["videos"] = QJsonArray();   // every row needs the same columns
                messageLines[split] += QJsonDocument(row).toJson(QJsonDocument::Compact);
                messageLines[split] += '\n';
            }
            ++counts[split];
            ++samples;
        }
        if (isPart) {
            ++partsWritten;
        } else {
            ++report.frames;
            report.shapes += here.shapes.size();
        }
    }

    // ---- chats about several images and clips, and timed events ---------------------------
    int talksWritten = 0;
    for (int t = 0; t < dataset.talks.size(); ++t) {
        if (!options.keepGoing(int(frames.size()) + t, steps)) {
            report.error = QStringLiteral("Export cancelled. Files already written to the output "
                                          "folder were left there.");
            return report;
        }
        const Vlm::Talk &talk = dataset.talks.at(t);
        QJsonArray images;
        for (int frame : talk.frames) {
            QString imageRef = writtenImages.value(frame);
            if (imageRef.isEmpty() && options.copyImages) {
                // Frames of a clip are many and need no exact pixels.
                QString name = FrameExporter::imageFileName(project, frame);
                const bool fromVideo = project.isVideoSource();
                if (fromVideo)
                    name = QFileInfo(name).completeBaseName() + QStringLiteral(".jpg");
                name = names.claim(QStringLiteral("images"), name);
                const QString path = root.filePath("images/" + name);
                QString error;
                const bool written = fromVideo ? FrameExporter::makeRoom(project, path, &error) && project.frameAt(frame).save(path, nullptr, 92)
                                               : FrameExporter::writeFrameImage(project, frame, path, &error);
                if (error == FrameExporter::ownImagesText()) {
                    report.fail(error);
                    return report;
                }
                if (written)
                    imageRef = QStringLiteral("images/") + name;
            } else if (imageRef.isEmpty()) {
                imageRef = QDir::fromNativeSeparators(project.framePath(frame));
            }
            if (imageRef.isEmpty())
                break;
            writtenImages.insert(frame, imageRef);
            images.append(imageRef);
        }
        if (images.size() != talk.frames.size()) {
            report.warn(QStringLiteral("A chat about frame %1 and others was left out: an image could not be written.")
                            .arg(talk.frames.first() + 1));
            continue;
        }

        const auto text = [](const QString &words) { return QJsonObject{{"type", "text"}, {"text", words}}; };
        QJsonArray messages;
        QJsonArray plainMessages;
        for (const auto &[question, answer] : talk.turns) {
            QJsonArray content;
            QString marks;
            if (messages.isEmpty() && talk.clip) {
                content.append(QJsonObject{{"type", "video"}, {"frames", images}, {"rate", talk.rate}});
                marks = QStringLiteral("<video>");
            } else if (messages.isEmpty()) {
                for (const QJsonValue &image : std::as_const(images)) {
                    content.append(QJsonObject{{"type", "image"}, {"image", image}});
                    marks += QStringLiteral("<image>");
                }
            }
            content.append(text(question));
            messages.append(QJsonObject{{"role", "user"}, {"content", content}});
            messages.append(QJsonObject{{"role", "assistant"}, {"content", QJsonArray{text(answer)}}});
            plainMessages.append(QJsonObject{{"role", "user"}, {"content", marks + question}});
            plainMessages.append(QJsonObject{{"role", "assistant"}, {"content", answer}});
        }
        const QJsonObject from{{"format", VlmModels::id(m_model)}, {"frame", talk.frames.first() + 1},
                               {"name", project.frameLabel(talk.frames.first())}};
        lines[talk.part] += QJsonDocument(QJsonObject{{"messages", messages}, {"task", talk.task}, {"about", from}})
                                .toJson(QJsonDocument::Compact);
        lines[talk.part] += '\n';
        if (others) {
            QJsonObject row{{"messages", plainMessages}, {"images", talk.clip ? QJsonArray() : images}};
            if (hasClips)
                row["videos"] = talk.clip ? QJsonArray{images} : QJsonArray();
            messageLines[talk.part] += QJsonDocument(row).toJson(QJsonDocument::Compact);
            messageLines[talk.part] += '\n';
        }
        ++counts[talk.part];
        ++samples;
        ++talksWritten;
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
        const QString name = FrameExporter::splitName(split) + QStringLiteral(".jsonl");
        if (!writeWhole(root.filePath(name), lines.value(split), &report))
            return report;
    }

    if (others) {
        QJsonObject info;
        for (const FrameExporter::Split split :
             {FrameExporter::Split::Train, FrameExporter::Split::Val, FrameExporter::Split::Test}) {
            if (!messageLines.contains(split))
                continue;
            const QString name = QString::fromLatin1(kMessageFiles[int(split)]);
            if (!writeWhole(root.filePath(name), messageLines.value(split), &report))
                return report;
            info[QLatin1String(kDatasetInfoName) + FrameExporter::splitName(split)] = QJsonObject{
                {"file_name", name},
                {"formatting", "sharegpt"},
                {"columns", hasClips ? QJsonObject{{"messages", "messages"}, {"images", "images"}, {"videos", "videos"}}
                                     : QJsonObject{{"messages", "messages"}, {"images", "images"}}},
                {"tags", QJsonObject{{"role_tag", "role"}, {"content_tag", "content"}, {"user_tag", "user"},
                                     {"assistant_tag", "assistant"}}}};
        }
        const QString path = root.filePath(QLatin1String(kDatasetInfo));
        if (QFileInfo::exists(path) && !isOwnDatasetInfo(path)) {
            report.warn(QStringLiteral("dataset_info.json was there already and is not from PicAnnotate, so it was left "
                                       "as it is. LLaMA-Factory needs the entries from README.md added to it."));
        } else if (!writeWhole(path, QJsonDocument(info).toJson(), &report)) {
            return report;
        }
    }

    const QJsonObject made{{"model", VlmModels::id(m_model)},
                           {"image_size", options.vlm.imageSize},
                           {"parts", options.vlm.parts},
                           {"images", report.frames},
                           {"samples", samples}};
    if (!writeWhole(root.filePath(QLatin1String(kExportInfo)), QJsonDocument(made).toJson(), &report))
        return report;

    if (segmentSkipped > 0) {
        report.warn(options.vlm.maskTokenizer
                        ? QStringLiteral("%1 segmentation sample(s) skipped: the mask encoder "
                                         "failed on them.").arg(segmentSkipped)
                        : QStringLiteral("%1 segmentation sample(s) skipped: PaliGemma's \"segment\" "
                                         "answers need its mask encoder. Set it up in AI \u203a "
                                         "Model Manager (\"PaliGemma mask encoder\").")
                              .arg(segmentSkipped));
    }

    if (wordsSkipped > 0) {
        report.warn(QStringLiteral("%1 \"read text\" sample(s) skipped: their words hold %2, which %3's answers "
                                   "cannot contain.")
                        .arg(QString::number(wordsSkipped),
                             palig ? QStringLiteral("; < or >") : QStringLiteral("< or >"), VlmModels::name(m_model)));
    }
    for (const QString &line : leftOutText(dataset.leftOut, m_model) + leftOutText(dataset.talkReport, m_model))
        report.warn(line);
    if (talksWritten > 0) {
        report.note(QStringLiteral("%1 sample(s) are chats about several images or clips, or about timed events.")
                        .arg(talksWritten));
    }
    if (dataset.fromBoxes.questions + dataset.fromBoxes.phrases > 0) {
        report.note(QStringLiteral("%1 question(s) and %2 phrase(s) were made from the boxes.")
                        .arg(dataset.fromBoxes.questions).arg(dataset.fromBoxes.phrases));
    }
    for (auto it = dataset.fromBoxes.unnamed.constBegin(); it != dataset.fromBoxes.unnamed.constEnd(); ++it) {
        report.warn(QStringLiteral("No questions in %1 about these classes, as they have no name in it: %2.")
                        .arg(languageDisplayName(it.key()), it->join(QStringLiteral(", "))));
    }
    if (partsWritten > 0) {
        report.note(QStringLiteral("%1 part(s) of images were written as images of their own, where objects are too small to "
                                   "see in the whole. Cut the images in the same way when you use the model.")
                        .arg(partsWritten));
    }
    if (dataset.cutObjects > 0) {
        report.note(QStringLiteral("%1 list(s) of objects left out of the parts, as the edge cuts an object of that class.")
                        .arg(dataset.cutObjects));
    }
    if (!options.hasSplits()) {
        report.warn(QStringLiteral("No validation part was asked for, so the training script has "
                                   "nothing to score."));
    }
    report.useSplit(plan.record, plan.notes);

    if (options.vlm.writeTrainingScript) {
        QString error;
        if (!writeTrainingFiles(m_model, options.outputDir, &report.outputs, &error))
            report.warn(error);
    }

    QStringList sources;
    if (report.frames > 0 || talksWritten == 0)
        sources.append(QStringLiteral("%1 image(s)").arg(report.frames));
    if (partsWritten > 0)
        sources.append(QStringLiteral("%1 part(s) of them").arg(partsWritten));
    if (talksWritten > 0)
        sources.append(QStringLiteral("%1 chat(s) and questions about events").arg(talksWritten));
    report.summary = QStringLiteral("%1 sample(s) written from %2: %3 to train on, %4 for validation, %5 for testing.")
                         .arg(samples)
                         .arg(sources.join(QStringLiteral(" and ")))
                         .arg(counts.value(FrameExporter::Split::Train))
                         .arg(counts.value(FrameExporter::Split::Val))
                         .arg(counts.value(FrameExporter::Split::Test));
    report.ok = true;
    return report;
}
