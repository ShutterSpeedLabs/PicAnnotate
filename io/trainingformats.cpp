#include "trainingformats.h"

#include "datasetassembler.h"
#include "exportloop.h"
#include "frameexporter.h"
#include "imageobjects.h"
#include "iogeometry.h"
#include "maskpolygons.h"
#include "moreformats.h"
#include "parallelfor.h"
#include "parquetwriter.h"
#include "splitplanner.h"
#include "vlmdataset.h"
#include "vlmrecords.h"

#include "../core/fileio.h"
#include "../core/project.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace {

using Frame = ExportLoop::Frame;
using Parts = SimpleFormat::Parts;

QByteArray line(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n'; }

double rounded(double value) { return std::round(value * 100.0) / 100.0; }

QString partFolder(DatasetPart part) { return FrameExporter::splitName(part); }

// What nobody has accepted yet stays out, as in every export.
QVector<ImageText> checkedTexts(const FrameAnnotations &frame, int *drafts)
{
    QVector<ImageText> out;
    for (const ImageText &text : frame.texts()) {
        if (text.origin.isDraft())
            ++*drafts;
        else if (!text.isEmpty())
            out.append(text);
    }
    return out;
}

void sayDrafts(int drafts, IoReport *report)
{
    if (drafts > 0)
        report->warn(QStringLiteral("%1 text(s) that nobody has accepted yet were left out.").arg(drafts));
}

struct Thing
{
    const LabelClass *label = nullptr;
    const AnnoShape *shape = nullptr;      // the first of its pieces
    QRectF box;
    QVector<QVector<QPointF>> outlines;
    bool crowd = false;
};

QVector<Thing> thingsOf(const Project &project, const Frame &frame, int *skipped)
{
    QVector<Thing> out;
    for (const ImageObject &object : ImageObject::of(frame.shapes)) {
        Thing one;
        one.shape = &object.first();
        one.label = project.labelSchema().findClass(one.shape->labelId());
        one.box = IoGeometry::clampRectToImage(object.box(frame.size), frame.size);
        one.crowd = object.isCrowd();
        if (!one.label || !IoGeometry::isExportableRect(one.box)) {
            ++*skipped;
            continue;
        }
        for (const AnnoShape *piece : object.pieces) {
            if (piece->type() == ShapeType::Polygon && piece->points().size() >= 3)
                one.outlines.append(piece->points());
        }
        out.append(one);
    }
    return out;
}

const auto kHasMore = [](const FrameAnnotations &frame) { return !frame.texts().isEmpty() || !frame.imageClasses().isEmpty(); };

// ---- Hugging Face ----------------------------------------------------------------------------

struct Card
{
    bool objects = false, outlines = false, captions = false, questions = false, classes = false;
};

// Which columns there are is the same for every image.
Card cardOf(const Project &project, const QList<int> &frames)
{
    Card card;
    for (int frame : frames) {
        for (const AnnoShape &shape : project.plainShapes(frame)) {
            card.objects = true;
            card.outlines = card.outlines || shape.type() == ShapeType::Polygon;
        }
        const FrameAnnotations &one = project.annotationsAt(frame);
        card.classes = card.classes || !one.imageClasses().isEmpty();
        for (const ImageText &text : one.texts()) {
            if (text.origin.isDraft())
                continue;
            card.captions = card.captions || text.kind == ImageText::Kind::Caption;
            card.questions = card.questions || text.kind == ImageText::Kind::Question;
        }
    }
    return card;
}

// The row of an image: numbers of classes for Parquet, which notes their names; names else.
QVariantMap rowOf(const Project &project, const Frame &frame, const Card &card, bool numbers, int *drafts, IoReport *report)
{
    QVariantMap row{{"image_id", qlonglong(frame.index)}, {"width", qlonglong(frame.size.width())}, {"height", qlonglong(frame.size.height())}};
    if (card.objects) {
        QVariantList ids, boxes, areas, classes, outlines, crowds;
        for (const Thing &one : thingsOf(project, frame, &report->skipped)) {
            ids << qlonglong(report->shapes++);
            boxes << QVariant(QVariantList{rounded(one.box.x()), rounded(one.box.y()), rounded(one.box.width()), rounded(one.box.height())});
            areas << rounded(one.box.width() * one.box.height());
            classes << (numbers ? QVariant(qlonglong(project.labelSchema().exportIndex(one.label->id))) : QVariant(one.label->name));
            crowds << one.crowd;
            QVariantList rings;
            for (const QVector<QPointF> &ring : one.outlines) {
                QVariantList flat;
                for (const QPointF &p : ring)
                    flat << rounded(p.x()) << rounded(p.y());
                rings << QVariant(flat);
            }
            outlines << QVariant(rings);
        }
        QVariantMap objects{{"id", ids}, {"bbox", boxes}, {"area", areas}, {"category", classes}, {"iscrowd", crowds}};
        if (card.outlines)
            objects.insert("segmentation", outlines);
        row.insert("objects", objects);
        // Only of these it is known that nothing else is on them.
        row.insert("complete", frame.stored->boxesComplete());
    }
    QVariantList captions, questions, answers;
    for (const ImageText &text : checkedTexts(*frame.stored, drafts)) {
        if (text.kind == ImageText::Kind::Caption) {
            captions << text.text;
        } else if (text.kind == ImageText::Kind::Question) {
            questions << text.text;
            answers << text.answer;
        }
    }
    if (card.captions) {
        row.insert("text", captions.value(0));    // the usual name for the one that trains
        row.insert("captions", captions);
    }
    if (card.questions)
        row.insert("qa", QVariantMap{{"question", questions}, {"answer", answers}});
    if (card.classes) {
        QVariantList names;
        for (int id : frame.stored->imageClasses()) {
            if (const LabelClass *label = project.imageClasses().schema.findClass(id))
                names << label->name;
        }
        row.insert("image_classes", names);
        if (project.imageClasses().onlyOne)
            row.insert("label", names.value(0));
    }
    return row;
}

QByteArray readmeFor(const Project &project, const Card &card, bool parquet, const QSet<int> &partsUsed)
{
    QByteArray text = "---\n";
    if (parquet) {
        text += "configs:\n- config_name: default\n  data_files:\n";
        for (int part = 0; part < 3; ++part) {
            if (partsUsed.contains(part)) {
                const QByteArray name = partFolder(DatasetPart(part)).toUtf8();
                text += "  - split: " + (name == "val" ? QByteArray("validation") : name) + "\n    path: data/" + name + "-*.parquet\n";
            }
        }
    }
    QStringList kinds;
    if (card.objects)
        kinds << QStringLiteral("object-detection");
    if (card.outlines)
        kinds << QStringLiteral("image-segmentation");
    if (card.captions)
        kinds << QStringLiteral("image-to-text");
    if (card.questions)
        kinds << QStringLiteral("visual-question-answering");
    if (card.classes)
        kinds << QStringLiteral("image-classification");
    if (!kinds.isEmpty())
        text += "task_categories:\n- " + kinds.join(QStringLiteral("\n- ")).toUtf8() + "\n";
    text += "---\n\n# Dataset\n\nWritten by PicAnnotate. Open it with\n\n```python\nfrom datasets import load_dataset\ndata = load_dataset(\"" + QByteArray(parquet ? "" : "imagefolder\", data_dir=\"") + "PATH_TO_THIS_FOLDER\")\n```\n\n";
    if (card.objects) {
        text += "`objects.bbox` is left, top, width and height in pixels. `complete` says whether every object of the image has its box.\n\nClasses:";
        for (const LabelClass &label : project.labelSchema().classes())
            text += "\n- " + QByteArray::number(project.labelSchema().exportIndex(label.id)) + ": " + label.name.toUtf8();
        text += "\n";
    }
    return text;
}

bool mayHave(const Project &project, const ExportOptions &options, QList<int> *frames, IoReport *report)
{
    if (!ExportLoop::ready(project, options, report))
        return false;
    *frames = framesToExportAnd(project, options, kHasMore);
    if (frames->isEmpty())
        report->fail(QStringLiteral("Nothing to export: no annotated frames."));
    return !frames->isEmpty();
}

Parts pictureFolder()
{
    Parts f;
    f.id = QStringLiteral("hf_folder");
    f.name = QStringLiteral("Hugging Face (picture folder)");
    f.description = QStringLiteral("Images in train, validation and test, each with a metadata.jsonl: boxes, outlines, captions, questions and classes. load_dataset(\"imagefolder\") opens it.");
    f.tasks = {DatasetTask::Detection, DatasetTask::Segmentation, DatasetTask::Classification};
    f.made = {{QStringLiteral("train"), {QStringLiteral("metadata.jsonl")}}, {QStringLiteral("validation"), {QStringLiteral("metadata.jsonl")}}, {QStringLiteral("test"), {QStringLiteral("metadata.jsonl")}}};
    f.write = [](const Project &project, const ExportOptions &options) {
        IoReport report;
        QList<int> frames;
        if (!mayHave(project, options, &frames, &report))
            return report;
        const QDir root(options.outputDir);
        const Card card = cardOf(project, frames);
        QMap<int, QByteArray> rows;
        int drafts = 0;
        const auto folder = [](DatasetPart part) { return part == DatasetPart::Val ? QStringLiteral("validation") : partFolder(part); };
        if (!ExportLoop::run(project, options, frames, &report, [&](const Frame &frame) { return folder(frame.part); }, [&](const Frame &frame) {
                QJsonObject row = QJsonObject::fromVariantMap(rowOf(project, frame, card, false, &drafts, &report));
                row.insert(QStringLiteral("file_name"), frame.fileName);
                rows[int(frame.part)] += line(row);
                return true;
            }))
            return report;
        QSet<int> used;
        for (auto it = rows.constBegin(); it != rows.constEnd(); ++it) {
            used.insert(it.key());
            const QString name = folder(DatasetPart(it.key())) + QStringLiteral("/metadata.jsonl");
            if (!ExportLoop::writeFile(root.filePath(name), it.value(), &report))
                return report;
            report.outputs << name;
        }
        if (!ExportLoop::writeFile(root.filePath(QStringLiteral("README.md")), readmeFor(project, card, false, used), &report))
            return report;
        report.outputs << QStringLiteral("README.md");
        sayDrafts(drafts, &report);
        report.ok = true;
        return report;
    };
    return f;
}

Parts parquet()
{
    Parts f;
    f.id = QStringLiteral("hf_parquet");
    f.name = QStringLiteral("Hugging Face (Parquet)");
    f.description = QStringLiteral("Images and labels together in data/train-*.parquet, as datasets on the Hugging Face hub are kept. load_dataset() opens the folder.");
    f.tasks = {DatasetTask::Detection, DatasetTask::Segmentation, DatasetTask::Classification};
    f.made = {{QStringLiteral("data"), {QStringLiteral("train-*.parquet"), QStringLiteral("val-*.parquet"), QStringLiteral("test-*.parquet")}}};
    f.write = [](const Project &project, const ExportOptions &given) {
        IoReport report;
        // The images go into the file, by way of a folder that is gone afterwards.
        ExportOptions options = given;
        options.copyImages = true;
        QList<int> frames;
        if (!mayHave(project, options, &frames, &report))
            return report;
        const QDir root(options.outputDir);
        const QString passing = QStringLiteral(".passing-through");
        const Card card = cardOf(project, frames);

        using Type = ParquetWriter::Type;
        using Column = ParquetWriter::Column;
        const auto listOf = [](const QString &name, const Column &item) { return Column{name, Type::List, {item}}; };
        const Column real{QString(), Type::Real, {}}, whole{QString(), Type::Whole, {}}, text{QString(), Type::Text, {}}, flag{QString(), Type::Bool, {}};
        QList<Column> columns{{"image", Type::Group, {{"bytes", Type::Bytes, {}}, {"path", Type::Text, {}}}}, {"image_id", Type::Whole, {}}, {"width", Type::Whole, {}}, {"height", Type::Whole, {}}};
        const auto kind = [](const char *name) { return QJsonObject{{"dtype", name}, {"_type", "Value"}}; };
        const auto lists = [](const QJsonValue &feature) { return QJsonObject{{"feature", feature}, {"_type", "List"}}; };
        QJsonObject features{{"image", QJsonObject{{"_type", "Image"}}}, {"image_id", kind("int64")}, {"width", kind("int64")}, {"height", kind("int64")}};
        if (card.objects) {
            const QStringList names = project.labelSchema().exportClassNames();
            QList<Column> inside{listOf("id", whole), listOf("bbox", listOf(QString(), real)), listOf("area", real), listOf("category", whole), listOf("iscrowd", flag)};
            QJsonObject about{{"id", lists(kind("int64"))}, {"bbox", lists(lists(kind("float64")))}, {"area", lists(kind("float64"))},
                              {"category", lists(QJsonObject{{"names", QJsonArray::fromStringList(names)}, {"_type", "ClassLabel"}})}, {"iscrowd", lists(kind("bool"))}};
            if (card.outlines) {
                inside << listOf("segmentation", listOf(QString(), listOf(QString(), real)));
                about.insert("segmentation", lists(lists(lists(kind("float64")))));
            }
            // The library takes the names of the classes only when the fields come in the same order as in
            // the description, which is written by the alphabet.
            std::sort(inside.begin(), inside.end(), [](const Column &a, const Column &b) { return a.name < b.name; });
            columns << Column{"objects", Type::Group, inside} << Column{"complete", Type::Bool, {}};
            features.insert("objects", about);
            features.insert("complete", kind("bool"));
        }
        if (card.captions) {
            columns << Column{"text", Type::Text, {}} << listOf("captions", text);
            features.insert("text", kind("string"));
            features.insert("captions", lists(kind("string")));
        }
        if (card.questions) {
            columns << Column{"qa", Type::Group, {listOf("answer", text), listOf("question", text)}};
            features.insert("qa", QJsonObject{{"question", lists(kind("string"))}, {"answer", lists(kind("string"))}});
        }
        if (card.classes) {
            columns << listOf("image_classes", text);
            features.insert("image_classes", lists(kind("string")));
            if (project.imageClasses().onlyOne) {
                columns << Column{"label", Type::Text, {}};
                features.insert("label", kind("string"));
            }
        }
        const QString note = QString::fromUtf8(QJsonDocument(QJsonObject{{"info", QJsonObject{{"features", features}}}}).toJson(QJsonDocument::Compact));

        std::map<int, std::unique_ptr<ParquetWriter>> files;
        int drafts = 0;
        const bool went = ExportLoop::run(project, options, frames, &report, [&](const Frame &) { return passing; }, [&](const Frame &frame) {
            QString error;
            std::unique_ptr<ParquetWriter> &file = files[int(frame.part)];
            if (!file) {
                const QString name = QStringLiteral("data/%1-00000-of-00001.parquet").arg(partFolder(frame.part));
                FileIO::makePath(root.filePath(QStringLiteral("data")));
                file = std::make_unique<ParquetWriter>(root.filePath(name), columns, QList<QPair<QString, QString>>{{QStringLiteral("huggingface"), note}});
                if (!file->open(&error)) {
                    report.fail(QStringLiteral("Could not write %1: %2").arg(name, error));
                    return false;
                }
                report.outputs << name;
            }
            QFile image(root.filePath(passing + QLatin1Char('/') + frame.fileName));
            if (!image.open(QIODevice::ReadOnly)) {
                report.fail(QStringLiteral("Could not read ") + image.fileName());
                return false;
            }
            const QByteArray encoded = image.readAll();
            image.close();
            image.remove();
            QVariantMap row = rowOf(project, frame, card, true, &drafts, &report);
            row.insert("image", QVariantMap{{"bytes", encoded}, {"path", frame.fileName}});
            if (!file->add(row, &error)) {
                report.fail(QStringLiteral("Could not write the Parquet file: ") + error);
                return false;
            }
            return true;
        });
        QDir(root.filePath(passing)).removeRecursively();
        if (!went)
            return report;
        QSet<int> used;
        for (const auto &[part, file] : files) {
            QString error;
            used.insert(part);
            if (!file->finish(&error)) {
                report.fail(QStringLiteral("Could not write the Parquet file: ") + error);
                return report;
            }
        }
        if (!ExportLoop::writeFile(root.filePath(QStringLiteral("README.md")), readmeFor(project, card, true, used), &report))
            return report;
        report.outputs << QStringLiteral("README.md");
        sayDrafts(drafts, &report);
        report.ok = true;
        return report;
    };
    return f;
}

// ---- chats as LLaVA has them ------------------------------------------------------------------

QString llavaBox(const Vlm::Box &box)
{
    const auto n = [](double v) { return QString::number(std::clamp(v, 0.0, 1.0), 'f', 2); };
    return QStringLiteral("[%1, %2, %3, %4]").arg(n(box.xmin), n(box.ymin), n(box.xmax), n(box.ymax));
}

Parts llava()
{
    Parts f;
    f.id = QStringLiteral("llava");
    f.name = QStringLiteral("Chats with images (LLaVA)");
    f.description = QStringLiteral("One JSON file for each part, with a chat about each image: captions, questions, words, and boxes for phrases as LLaVA writes them. For LLaVA, SmolVLM, Llama Vision and others, "
                                   "with LLaMA-Factory, Unsloth or their own scripts.");
    f.tasks = {DatasetTask::Detection};
    f.made = {{QString(), {QStringLiteral("train.json"), QStringLiteral("val.json"), QStringLiteral("test.json")}}, {QStringLiteral("images"), {}}};
    f.write = [](const Project &project, const ExportOptions &options) {
        IoReport report;
        QList<int> frames;
        if (!mayHave(project, options, &frames, &report))
            return report;
        const QDir root(options.outputDir);
        // It was never taught lists of boxes, outlines or key points.
        ExportOptions asked = options;
        Vlm::Options &wanted = asked.vlm.records;
        wanted.detectAll = wanted.detectPerClass = wanted.segment = wanted.keypoints = false;
        asked.vlm.parts = 0;
        VlmDataset dataset;
        QString nothing;
        if (!buildVlmDataset(project, asked, VlmModel::Qwen, &dataset, &nothing)) {
            report.fail(nothing);
            return report;
        }
        frames = dataset.frames;
        std::sort(frames.begin(), frames.end());
        QMap<int, QJsonArray> lists;
        if (!ExportLoop::run(project, options, frames, &report, [](const Frame &) { return QStringLiteral("images"); }, [&](const Frame &frame) {
                QJsonArray talk;
                for (const Vlm::Record &record : dataset.records.value(frame.index)) {
                    QString asked, said;
                    switch (record.task) {
                    case Vlm::Task::Caption:
                        asked = record.language == QLatin1String("en") ? QStringLiteral("Describe the image.") : QStringLiteral("Describe the image in %1.").arg(languageDisplayName(record.language));
                        said = record.text;
                        break;
                    case Vlm::Task::Question:
                        asked = record.question;
                        said = record.text;
                        break;
                    case Vlm::Task::Ocr:
                        asked = QStringLiteral("What text can be read in the image?");
                        said = record.text;
                        break;
                    case Vlm::Task::Refer:
                        if (record.objects.size() != 1)
                            break;
                        asked = QStringLiteral("Please provide the bounding box coordinate of the region this sentence describes: %1.").arg(record.phrase);
                        said = llavaBox(record.objects.first().box);
                        break;
                    case Vlm::Task::RegionCaption:
                        asked = QStringLiteral("Please provide a short description for this region: %1.").arg(llavaBox(record.region));
                        said = record.text;
                        break;
                    default: break;
                    }
                    if (asked.isEmpty() || said.trimmed().isEmpty())
                        continue;
                    // The place of the image, once and at the beginning.
                    if (talk.isEmpty())
                        asked.prepend(QStringLiteral("<image>\n"));
                    talk.append(QJsonObject{{"from", "human"}, {"value", asked}});
                    talk.append(QJsonObject{{"from", "gpt"}, {"value", said}});
                    ++report.shapes;
                }
                if (!talk.isEmpty())
                    lists[int(frame.part)].append(QJsonObject{{"id", frame.stem}, {"image", QStringLiteral("images/") + frame.fileName}, {"images", QJsonArray{QStringLiteral("images/") + frame.fileName}}, {"conversations", talk}});
                return true;
            }))
            return report;
        if (lists.isEmpty()) {
            report.fail(QStringLiteral("There is nothing to talk about: captions, questions, phrases for shapes, or boxes on images that are complete."));
            return report;
        }
        QJsonObject info;
        for (auto it = lists.constBegin(); it != lists.constEnd(); ++it) {
            const QString name = partFolder(DatasetPart(it.key())) + QStringLiteral(".json");
            if (!ExportLoop::writeFile(root.filePath(name), QJsonDocument(it.value()).toJson(), &report))
                return report;
            report.outputs << name;
            info.insert(QStringLiteral("images_") + partFolder(DatasetPart(it.key())), QJsonObject{{"file_name", name}, {"formatting", "sharegpt"}, {"columns", QJsonObject{{"messages", "conversations"}, {"images", "images"}}}});
        }
        // What LLaMA-Factory looks for.
        if (!ExportLoop::writeFile(root.filePath(QStringLiteral("dataset_info.json")), QJsonDocument(info).toJson(), &report))
            return report;
        report.outputs << QStringLiteral("dataset_info.json");
        sayDrafts(dataset.leftOut.unreviewedTexts, &report);
        report.summary = QStringLiteral("%1 questions with answers").arg(report.shapes);
        report.ok = true;
        return report;
    };
    return f;
}

// ---- grounding -------------------------------------------------------------------------------

Parts grounding()
{
    Parts f;
    f.id = QStringLiteral("odvg");
    f.name = QStringLiteral("Grounding (ODVG)");
    f.description = QStringLiteral("A line for each image with its boxes, by class or by phrase, and label_map.json, to fine-tune Grounding DINO and other models that find what is written.");
    f.tasks = {DatasetTask::Detection};
    f.made = {{QString(), {QStringLiteral("train.jsonl"), QStringLiteral("val.jsonl"), QStringLiteral("test.jsonl"), QStringLiteral("label_map.json")}}, {QStringLiteral("images"), {}}};
    f.write = [](const Project &project, const ExportOptions &options) {
        IoReport report;
        if (!ExportLoop::ready(project, options, &report))
            return report;
        const QList<int> frames = FrameExporter::framesToExport(project, options);
        if (frames.isEmpty()) {
            report.fail(QStringLiteral("Nothing to export: no annotated frames."));
            return report;
        }
        const QDir root(options.outputDir);
        const LabelSchema &schema = project.labelSchema();
        QMap<int, QByteArray> lines;
        int phrases = 0, drafts = 0, crowds = 0;
        if (!ExportLoop::run(project, options, frames, &report, [](const Frame &) { return QStringLiteral("images"); }, [&](const Frame &frame) {
                QJsonArray instances, regions;
                QString caption;
                for (const Thing &one : thingsOf(project, frame, &report.skipped)) {
                    if (one.crowd) {
                        ++crowds;
                        continue;
                    }
                    const QJsonArray box{rounded(one.box.left()), rounded(one.box.top()), rounded(one.box.right()), rounded(one.box.bottom())};
                    instances.append(QJsonObject{{"bbox", box}, {"label", schema.exportIndex(one.label->id)}, {"category", one.label->trainingName().isEmpty() ? one.label->name : one.label->trainingName()}});
                    ++report.shapes;
                    const ShapeText &text = one.shape->text();
                    if (text.isEmpty() || text.kind != ShapeText::Kind::Description)
                        continue;
                    if (text.origin.isDraft()) {
                        ++drafts;
                        continue;
                    }
                    const QString phrase = text.text.simplified();
                    // Each phrase has to be found in the caption again.
                    if (!caption.isEmpty())
                        caption += QStringLiteral(" . ");
                    caption += phrase;
                    regions.append(QJsonObject{{"bbox", box}, {"phrase", phrase}});
                    ++phrases;
                }
                const QJsonObject head{{"filename", frame.fileName}, {"height", frame.size.height()}, {"width", frame.size.width()}};
                QJsonObject byClass = head;
                byClass.insert(QStringLiteral("detection"), QJsonObject{{"instances", instances}});
                lines[int(frame.part)] += line(byClass);
                if (!regions.isEmpty()) {
                    QJsonObject byPhrase = head;
                    byPhrase.insert(QStringLiteral("grounding"), QJsonObject{{"caption", caption + QStringLiteral(" .")}, {"regions", regions}});
                    lines[int(frame.part)] += line(byPhrase);
                }
                return true;
            }))
            return report;
        for (auto it = lines.constBegin(); it != lines.constEnd(); ++it) {
            const QString name = partFolder(DatasetPart(it.key())) + QStringLiteral(".jsonl");
            if (!ExportLoop::writeFile(root.filePath(name), it.value(), &report))
                return report;
            report.outputs << name;
        }
        QJsonObject map;
        for (const LabelClass &label : schema.classes())
            map.insert(QString::number(schema.exportIndex(label.id)), label.trainingName().isEmpty() ? label.name : label.trainingName());
        if (!ExportLoop::writeFile(root.filePath(QStringLiteral("label_map.json")), QJsonDocument(map).toJson(), &report))
            return report;
        report.outputs << QStringLiteral("label_map.json");
        if (phrases > 0)
            report.note(QStringLiteral("%1 phrase(s) for shapes have a line of their own for each image.").arg(phrases));
        if (crowds > 0)
            report.warn(ImageObject::crowdNote(crowds));
        sayDrafts(drafts, &report);
        report.ok = true;
        return report;
    };
    return f;
}

// ---- videos of masks ----------------------------------------------------------------------------

const QString kTrackGroup = QStringLiteral("track ");

// The folder of frames for a folder of masks: Annotations/480p/bus belongs to JPEGImages/480p/bus.
QString framesFor(const FolderScan &scan, const QString &masks)
{
    QStringList parts = masks.split(QLatin1Char('/'));
    for (qsizetype i = parts.size() - 2; i >= 0; --i) {
        if (parts.at(i).compare(QLatin1String("Annotations"), Qt::CaseInsensitive) != 0)
            continue;
        parts[i] = QStringLiteral("JPEGImages");
        const QString frames = parts.join(QLatin1Char('/'));
        return scan.images().contains(frames) ? frames : QString();
    }
    return {};
}

QVector<DatasetSource> findDavis(const FolderScan &scan)
{
    QMap<QString, QStringList> sets;    // by the folder that the videos are in
    QMap<QString, int> counts;
    for (auto it = scan.images().constBegin(); it != scan.images().constEnd(); ++it) {
        if (it->isEmpty() || !it->first().endsWith(QLatin1String(".png"), Qt::CaseInsensitive) || framesFor(scan, it.key()).isEmpty())
            continue;
        const QString above = DatasetPath::folderOf(it.key());
        sets[above].append(it.key());
        counts[above] += int(it->size());
    }
    QVector<DatasetSource> found;
    for (auto it = sets.constBegin(); it != sets.constEnd(); ++it) {
        DatasetSource source;
        source.formatId = QStringLiteral("davis");
        source.name = DatasetPath::describe(it.key());
        source.files = it.value();
        source.labelFileCount = counts.value(it.key());
        source.confidence = 92;
        found.append(source);
    }
    return found;
}

// The number of the object at each point; -1 when it is a photograph.
bool objectNumbers(const QString &path, const QList<QRgb> &colours, QByteArray *numbers, QSize *size)
{
    QImage image(path);
    if (image.isNull())
        return false;
    *size = image.size();
    numbers->resize(qsizetype(image.width()) * image.height());
    if (image.format() == QImage::Format_Mono || image.format() == QImage::Format_MonoLSB)
        image = image.convertToFormat(QImage::Format_Indexed8);
    if (image.format() == QImage::Format_Indexed8 || image.format() == QImage::Format_Grayscale8) {
        for (int y = 0; y < image.height(); ++y)
            std::memcpy(numbers->data() + qsizetype(y) * image.width(), image.constScanLine(y), size_t(image.width()));
    } else {
        image = image.convertToFormat(QImage::Format_RGB32);
        QHash<QRgb, int> known;
        for (int i = 0; i < colours.size(); ++i)
            known.insert(colours.at(i) | 0xff000000, i);
        for (int y = 0; y < image.height(); ++y) {
            const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
            for (int x = 0; x < image.width(); ++x) {
                const auto it = known.constFind(row[x] | 0xff000000);
                if (it == known.constEnd())
                    return false;
                (*numbers)[qsizetype(y) * image.width() + x] = char(it.value());
            }
        }
    }
    return true;
}

// The colours of DAVIS, by the bits of the number; programs go by the numbers.
QList<QRgb> davisColours()
{
    QList<QRgb> colours;
    for (int i = 0; i < 256; ++i) {
        int r = 0, g = 0, b = 0;
        for (int k = 0, c = i; k < 8; ++k, c >>= 3) {
            r |= (c & 1) << (7 - k);
            g |= (c >> 1 & 1) << (7 - k);
            b |= (c >> 2 & 1) << (7 - k);
        }
        colours.append(qRgb(r, g, b));
    }
    return colours;
}

IoReport readDavis(const ImportOptions &given, ImportedDataset *out)
{
    IoReport report;
    if (!given.scan) {
        report.fail(QStringLiteral("Open the folder with File > Open Folder: the videos are found in it."));
        return report;
    }
    const FolderScan &scan = *given.scan;
    DatasetAssembler assembler(given, out, &report);
    assembler.setLabelFolders(given.source.files);
    assembler.namesArePaths();

    // meta.json says what the objects are, here and in YouTube-VOS; DAVIS itself does not.
    QJsonObject about;
    const QString first = given.source.files.value(0);
    for (QString folder = first;; folder = DatasetPath::folderOf(folder)) {
        QFile meta(scan.absolute(DatasetPath::join(folder, QStringLiteral("meta.json"))));
        if (meta.open(QIODevice::ReadOnly)) {
            about = QJsonDocument::fromJson(meta.readAll()).object()[QStringLiteral("videos")].toObject();
            break;
        }
        if (folder.isEmpty())
            break;
    }
    // ImageSets/2017/train.txt has the names of its videos.
    auto parts = std::make_shared<QHash<QString, DatasetPart>>();
    const QMap<QString, QStringList> lists = scan.files(QStringLiteral("txt"));
    for (auto it = lists.constBegin(); it != lists.constEnd(); ++it) {
        if (!it.key().contains(QLatin1String("ImageSets"), Qt::CaseInsensitive))
            continue;
        for (const QString &name : it.value()) {
            const std::optional<DatasetPart> part = DatasetPath::partOf(DatasetPath::stemOf(name));
            QFile list(scan.absolute(DatasetPath::join(it.key(), name)));
            if (!part || !list.open(QIODevice::ReadOnly))
                continue;
            for (const QByteArray &line : list.readAll().split('\n')) {
                if (!line.trimmed().isEmpty() && !line.contains(' '))
                    parts->insert(QString::fromUtf8(line.trimmed()), *part);
            }
        }
    }
    if (!parts->isEmpty()) {
        assembler.setStatedParts([parts](const QString &image) -> std::optional<DatasetPart> {
            const auto it = parts->constFind(DatasetPath::folderOf(image).section(QLatin1Char('/'), -1));
            return it == parts->constEnd() ? std::optional<DatasetPart>() : *it;
        });
    }

    struct Item
    {
        QString mask, image;
        int video = 0;
        QHash<int, int> labels;
        QVector<AnnoShape> shapes;
        QSize size;
        bool read = false;
    };
    QVector<Item> items;
    const int object = out->schema.ensureClass(QStringLiteral("object"));
    bool named = !about.isEmpty();
    for (int video = 0; video < given.source.files.size(); ++video) {
        const QString &folder = given.source.files.at(video);
        const QString frames = framesFor(scan, folder);
        QHash<int, int> labels;
        const QJsonObject objects = about[folder.section(QLatin1Char('/'), -1)][QStringLiteral("objects")].toObject();
        for (auto it = objects.constBegin(); it != objects.constEnd(); ++it) {
            if (const QString name = it.value()[QStringLiteral("category")].toString(); !name.isEmpty())
                labels.insert(it.key().toInt(), out->schema.ensureClass(name));
        }
        QHash<QString, QString> masks;
        for (const QString &name : scan.images().value(folder))
            masks.insert(DatasetPath::stemOf(name), name);
        // The frames without a mask belong to the video as well: YouTube-VOS has one in five labelled.
        for (const QString &name : scan.images().value(frames)) {
            const QString mask = masks.value(DatasetPath::stemOf(name));
            items.append({mask.isEmpty() ? QString() : DatasetPath::join(folder, mask), DatasetPath::join(frames, name), video, labels, {}, {}, false});
        }
    }
    const QList<QRgb> colours = davisColours();
    Item *data = items.data();
    const bool finished = parallelFor(int(items.size()), [&scan, &colours, data, object](int i) {
        Item &item = data[i];
        QByteArray numbers;
        if (item.mask.isEmpty() || !objectNumbers(scan.absolute(item.mask), colours, &numbers, &item.size))
            return;
        item.read = true;
        QMap<int, QByteArray> objects;
        for (qsizetype p = 0; p < numbers.size(); ++p) {
            const int number = uchar(numbers.at(p));
            if (number == 0 || (number == 255 && !item.labels.contains(255) && objects.size() > 0 && !objects.contains(255)))
                continue;    // 255 beside others: neither way
            QByteArray &mask = objects[number];
            if (mask.isEmpty())
                mask.fill(0, numbers.size());
            mask[p] = 1;
        }
        for (auto it = objects.constBegin(); it != objects.constEnd(); ++it) {
            const int track = (item.video + 1) * 1000 + it.key();
            const QVector<QVector<QPointF>> rings = MaskPolygons::ringsWithHoles(it.value(), item.size.width(), item.size.height(), 4.0);
            for (const QVector<QPointF> &ring : rings) {
                AnnoShape shape = AnnoShape::makePolygon(ring, item.labels.value(it.key(), object));
                shape.setTrackId(track);
                if (rings.size() > 1)
                    shape.setAttribute(QLatin1String(ShapeAttribute::kObjectGroup), kTrackGroup + QString::number(track));
                item.shapes.append(shape);
            }
        }
    }, given.progress);
    if (!finished) {
        report.fail(QStringLiteral("Cancelled."));
        return report;
    }
    int unread = 0, pieces = 0;
    // An object that a mask does not have is out of sight there, or in pieces: its track pauses.
    const auto isPiece = [](const AnnoShape &shape) { return shape.attributes().contains(QLatin1String(ShapeAttribute::kObjectGroup)); };
    QHash<int, QSet<int>> tracksOf;    // video -> its tracks
    for (const Item &item : std::as_const(items)) {
        for (const AnnoShape &shape : item.shapes) {
            if (!isPiece(shape))
                tracksOf[item.video].insert(shape.trackId());
        }
    }
    for (const Item &item : std::as_const(items)) {
        DatasetAssembler::Image &image = assembler.add(item.image, DatasetPath::join(DatasetPath::folderOf(item.mask), QString()));
        unread += !item.mask.isEmpty() && !item.read;
        if (!item.read)
            continue;
        image.declaredSize = item.size;
        QSet<int> away = tracksOf.value(item.video);
        for (const AnnoShape &shape : item.shapes) {
            if (!isPiece(shape))
                away.remove(shape.trackId());
            pieces += isPiece(shape);
            named = named && shape.labelId() != object;
            image.content.addShape(shape);
        }
        image.tracksLeave = QVector<int>(away.cbegin(), away.cend());
    }
    if (!assembler.finish())
        return report;
    if (!named)
        report.note(QStringLiteral("The dataset numbers its objects and does not say what they are, so the class is called \"object\"."));
    if (pieces > 0)
        report.note(QStringLiteral("%1 outline(s) are pieces of an object that something hides in part. On those frames they are shapes of their own that belong together, and exports count them to the object's track.").arg(pieces));
    if (unread > 0)
        report.warn(QStringLiteral("%1 mask(s) could not be read.").arg(unread));
    return report;
}

Parts davis()
{
    Parts f;
    f.id = QStringLiteral("davis");
    f.name = QStringLiteral("DAVIS (videos of masks)");
    f.description = QStringLiteral("A folder of frames and one of masks for each video, where every object keeps its number, with meta.json and lists of the videos. To fine-tune SAM 2 and other models that follow objects.");
    f.tasks = {DatasetTask::Segmentation};
    f.detect = findDavis;
    f.read = readDavis;
    f.made = {{QStringLiteral("ImageSets/2017"), {QStringLiteral("*.txt")}}};
    f.write = [](const Project &project, const ExportOptions &options) {
        IoReport report;
        if (!ExportLoop::ready(project, options, &report))
            return report;
        // Of a video that is labelled, the frames between the first and the last with an object belong
        // to it, however little is on them: something has gone out of sight there.
        const auto outlined = [&project](int frame) {
            const QVector<AnnoShape> shapes = project.plainShapes(frame);
            return std::any_of(shapes.cbegin(), shapes.cend(), [](const AnnoShape &one) { return one.type() == ShapeType::Polygon; });
        };
        QList<int> every;
        for (int frame = 0; frame < project.frameCount(); ++frame) {
            if (!project.annotationsAt(frame).isLeftOut())
                every << frame;
        }
        const QVector<RecordingPlace> whole = recordingPlaces(project, every);
        const QList<int> wanted = FrameExporter::framesToExport(project, options);
        const QSet<int> labelled(wanted.cbegin(), wanted.cend());
        QHash<int, QPair<int, int>> spans;    // recording -> its first and last place with an object
        for (int i = 0; i < every.size(); ++i) {
            if (!labelled.contains(every.at(i)) || !outlined(every.at(i)))
                continue;
            const RecordingPlace &place = whole.at(i);
            const auto known = spans.constFind(place.recording);
            const QPair<int, int> before = known == spans.constEnd() ? qMakePair(place.position, place.position) : known.value();
            spans.insert(place.recording, {std::min(before.first, place.position), std::max(before.second, place.position)});
        }
        const int nth = std::max(1, options.everyNth);
        QList<int> frames;
        for (int i = 0; i < every.size(); ++i) {
            const auto span = spans.constFind(whole.at(i).recording);
            if (span != spans.constEnd() && whole.at(i).position >= span->first && whole.at(i).position <= span->second && (whole.at(i).position - span->first) % nth == 0)
                frames << every.at(i);
        }
        if (frames.isEmpty()) {
            report.fail(QStringLiteral("There are no outlines to export. AI > Boxes to Outlines makes them from boxes."));
            return report;
        }
        const QVector<RecordingPlace> places = recordingPlaces(project, frames);
        const QDir root(options.outputDir);
        QHash<int, int> ordinalOf;
        for (int i = 0; i < frames.size(); ++i)
            ordinalOf.insert(frames.at(i), i);

        struct Video
        {
            QString name;
            DatasetPart part = DatasetPart::Train;
            QHash<int, int> numbers;                  // track -> number of the object, from 1
            QMap<int, QPair<QString, QStringList>> objects;   // number -> class, frames
            int loose = 0;
        };
        QHash<int, Video> videos;
        QSet<QString> names;
        int boxes = 0, loose = 0, over = 0;
        // Frames and masks are called by their place in the video, so this copies the images itself.
        ExportOptions passing = options;
        passing.copyImages = false;
        if (!ExportLoop::run(project, passing, frames, &report, [](const Frame &) { return QString(); }, [&](const Frame &frame) {
                const RecordingPlace place = places.at(ordinalOf.value(frame.index));
                Video &video = videos[place.recording];
                if (video.name.isEmpty()) {
                    QString wanted = project.isVideoSource() ? QFileInfo(project.sourcePath()).completeBaseName() : QFileInfo(project.framePath(frame.index)).completeBaseName();
                    wanted.replace(QLatin1Char(' '), QLatin1Char('_'));
                    // "clip_000012" is a frame of "clip".
                    static const QRegularExpression number(QStringLiteral("[-_.]?(?:frame)?[-_.]?\\d+$"), QRegularExpression::CaseInsensitiveOption);
                    if (!project.isVideoSource()) {
                        const QString bare = QString(wanted).remove(number);
                        // Frames that are only numbers: their folder has the name.
                        const QString folder = QFileInfo(project.framePath(frame.index)).absoluteDir().dirName().replace(QLatin1Char(' '), QLatin1Char('_'));
                        if (bare.size() > 1)
                            wanted = bare;
                        else if (!folder.isEmpty())
                            wanted = folder;
                    }
                    video.name = wanted;
                    for (int i = 2; names.contains(video.name.toLower()); ++i)
                        video.name = QStringLiteral("%1_%2").arg(wanted).arg(i);
                    names.insert(video.name.toLower());
                    video.part = frame.part;
                }
                const QString number = QStringLiteral("%1").arg(place.position, 5, 10, QLatin1Char('0'));
                // The large ones first, so that small ones in front of them stay.
                QVector<Thing> things = thingsOf(project, frame, &report.skipped);
                std::stable_sort(things.begin(), things.end(), [](const Thing &a, const Thing &b) {
                    return a.shape->order() != b.shape->order() ? a.shape->order() < b.shape->order() : a.box.width() * a.box.height() > b.box.width() * b.box.height();
                });
                QImage mask(frame.size, QImage::Format_Indexed8);
                mask.setColorTable(davisColours());
                mask.fill(0);
                for (const Thing &one : std::as_const(things)) {
                    if (one.outlines.isEmpty()) {
                        ++boxes;
                        continue;
                    }
                    int track = ImageObject::trackOf(*one.shape);
                    // From a project of an earlier version, which kept the number of the dataset.
                    if (const QString group = one.shape->attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString(); track < 0 && group.startsWith(kTrackGroup))
                        track = group.mid(kTrackGroup.size()).toInt();
                    // Without a track it is an object of this frame alone.
                    const int key = track >= 0 ? track : -1 - frame.index * 1000 - ++video.loose;
                    loose += track < 0;
                    if (!video.numbers.contains(key)) {
                        if (video.numbers.size() >= 254) {
                            ++over;
                            continue;
                        }
                        video.numbers.insert(key, int(video.numbers.size()) + 1);
                    }
                    const int object = video.numbers.value(key);
                    QImage shape(frame.size, QImage::Format_Grayscale8);
                    shape.fill(0);
                    {
                        QPainter painter(&shape);
                        painter.setPen(Qt::NoPen);
                        painter.setBrush(Qt::white);
                        for (const QVector<QPointF> &ring : one.outlines)
                            painter.drawPolygon(QPolygonF(ring), Qt::OddEvenFill);
                    }
                    for (int y = 0; y < shape.height(); ++y) {
                        const uchar *from = shape.constScanLine(y);
                        uchar *to = mask.scanLine(y);
                        for (int x = 0; x < shape.width(); ++x) {
                            if (from[x])
                                to[x] = uchar(object);
                        }
                    }
                    auto &entry = video.objects[object];
                    entry.first = one.label->name;
                    entry.second.append(number);
                    ++report.shapes;
                }
                const QString maskFile = root.filePath(QStringLiteral("Annotations/480p/%1/%2.png").arg(video.name, number));
                if (!FileIO::makePath(QFileInfo(maskFile).path()) || !mask.save(maskFile, "PNG")) {
                    report.fail(QStringLiteral("Could not write ") + maskFile);
                    return false;
                }
                if (options.copyImages) {
                    const QString imageFile = root.filePath(QStringLiteral("JPEGImages/480p/%1/%2.jpg").arg(video.name, number));
                    FileIO::makePath(QFileInfo(imageFile).path());
                    QString error;
                    const bool isJpeg = !project.isVideoSource() && QStringList({"jpg", "jpeg"}).contains(QFileInfo(frame.fileName).suffix().toLower());
                    if (isJpeg ? !FrameExporter::writeFrameImage(project, frame.index, imageFile, &error) : !project.frameAt(frame.index).convertToFormat(QImage::Format_RGB888).save(imageFile, "JPG", 95)) {
                        report.fail(error.isEmpty() ? QStringLiteral("Could not write ") + imageFile : error);
                        return false;
                    }
                }
                return true;
            }))
            return report;
        report.outputs << QStringLiteral("Annotations/480p") << (options.copyImages ? QStringLiteral("JPEGImages/480p") : QStringLiteral("(without images)"));

        QMap<int, QStringList> lists;
        QJsonObject about;
        for (const Video &video : std::as_const(videos)) {
            lists[int(video.part)] << video.name;
            QJsonObject objects;
            for (auto it = video.objects.constBegin(); it != video.objects.constEnd(); ++it)
                objects.insert(QString::number(it.key()), QJsonObject{{"category", it->first}, {"frames", QJsonArray::fromStringList(it->second)}});
            about.insert(video.name, QJsonObject{{"objects", objects}});
        }
        for (auto it = lists.begin(); it != lists.end(); ++it) {
            it->sort();
            const QString name = QStringLiteral("ImageSets/2017/%1.txt").arg(partFolder(DatasetPart(it.key())));
            if (!ExportLoop::writeFile(root.filePath(name), it->join(QLatin1Char('\n')).toUtf8() + '\n', &report))
                return report;
            report.outputs << name;
        }
        if (!ExportLoop::writeFile(root.filePath(QStringLiteral("meta.json")), QJsonDocument(QJsonObject{{"videos", about}}).toJson(), &report))
            return report;
        report.outputs << QStringLiteral("meta.json");
        if (boxes > 0)
            report.warn(QStringLiteral("%1 object(s) have a box but no outline and were left out. AI > Boxes to Outlines makes outlines.").arg(boxes));
        if (loose > 0)
            report.warn(QStringLiteral("%1 outline(s) belong to no track; each counts as an object of one frame.").arg(loose));
        if (over > 0)
            report.warn(QStringLiteral("%1 outline(s) were left out: a mask has room for 254 objects in a video.").arg(over));
        report.ok = true;
        return report;
    };
    return f;
}

} // namespace

QVector<std::shared_ptr<IDatasetFormat>> TrainingFormats::all()
{
    QVector<std::shared_ptr<IDatasetFormat>> formats;
    for (const Parts &parts : {pictureFolder(), parquet(), llava(), grounding(), davis()})
        formats.append(std::make_shared<SimpleFormat>(parts));
    return formats;
}
