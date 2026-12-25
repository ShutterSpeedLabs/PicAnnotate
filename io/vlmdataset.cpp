#include "vlmdataset.h"

#include "datasetformat.h"
#include "frameexporter.h"
#include "imageparts.h"

#include "../core/project.h"

#include <random>

namespace {

// What a record asks, so that a question made from the boxes is not added to an
// image where somebody wrote the same one, perhaps with another answer.
QString asked(const Vlm::Record &record)
{
    const QString what = record.task == Vlm::Task::Question ? record.question : record.phrase;
    return record.language + QLatin1Char('|') + what.simplified().toLower();
}

} // namespace

QStringList leftOutText(const Vlm::LeftOut &out, VlmModel model)
{
    QStringList lines;
    if (out.incompleteFrames > 0) {
        lines << QStringLiteral("%1 image(s) have shapes but are not marked \"boxes complete\", so "
                                "only their text and phrases were written: a list of objects from "
                                "them could teach the model that the missing ones are not there. "
                                "Mark finished images with Annotate > Boxes Complete.")
                     .arg(out.incompleteFrames);
    }
    if (out.unreviewedTexts > 0) {
        lines << QStringLiteral("%1 text(s) written by a model were left out because nobody has "
                                "accepted them yet.").arg(out.unreviewedTexts);
    }
    if (out.mixedOutlines > 0) {
        lines << QStringLiteral("%1 segmentation sample(s) left out: on those images some objects "
                                "of the class have an outline and others only a box.")
                     .arg(out.mixedOutlines);
    }
    if (out.mixedPoints > 0) {
        lines << QStringLiteral("%1 keypoint sample(s) left out: on those images some objects of "
                                "the class have keypoints and others do not.").arg(out.mixedPoints);
    }
    if (out.crowds > 0) {
        lines << QStringLiteral("%1 list(s) of objects left out because a crowd region covers part "
                                "of the class.").arg(out.crowds);
    }
    if (!out.phrasesLikeClasses.isEmpty()) {
        lines << QStringLiteral("Phrases that are the same as a class name were left out (%1): the "
                                "question would be the same as for the whole class, with another "
                                "answer.").arg(out.phrasesLikeClasses.join(QStringLiteral(", ")));
    }
    if (out.noOutlines > 0) {
        lines << QStringLiteral("%1 outline sample(s) left out: %2 has no way of its own to write an outline. The "
                                "polygons are still used as boxes.").arg(out.noOutlines).arg(VlmModels::name(model));
    }
    if (out.noKeypoints > 0) {
        lines << QStringLiteral("%1 keypoint sample(s) left out: %2 has no way of its own to write keypoints.")
                     .arg(out.noKeypoints).arg(VlmModels::name(model));
    }
    if (out.otherLanguages > 0) {
        lines << QStringLiteral("%1 sample(s) in other languages left out: %2 knows only English.")
                     .arg(out.otherLanguages).arg(VlmModels::name(model));
    }
    return lines;
}

QStringList leftOutText(const Vlm::TalkReport &report, VlmModel model)
{
    QStringList lines;
    if (report.otherModel > 0) {
        lines << QStringLiteral("%1 chat(s) and event(s) left out: %2 takes one image and one question at a time. Choose Qwen, "
                                "Gemma 4 or InternVL for them.").arg(report.otherModel).arg(VlmModels::name(model));
    }
    if (report.noRate > 0) {
        lines << QStringLiteral("%1 clip(s) and event(s) left out: say how many images of this folder make a second, in the "
                                "Clips and Chats panel.").arg(report.noRate);
    }
    if (report.tooLong > 0)
        lines << QStringLiteral("%1 event(s) left out, as they last longer than the clips.").arg(report.tooLong);
    if (report.unreviewed > 0) {
        lines << QStringLiteral("%1 chat(s) and event(s) written by a model were left out because nobody has accepted them "
                                "yet.").arg(report.unreviewed);
    }
    if (report.listsLeftOut) {
        lines << QStringLiteral("The events are not marked as complete, so nothing asks for a list of all that happens, or "
                                "for something that does not.");
    }
    if (report.sharedClips > 0) {
        lines << QStringLiteral("%1 clip(s) show frames that clips in another part (training, validation or test) show too, "
                                "because what happens in the video follows too closely to be kept apart. Scores will look "
                                "better than on a video the model has never seen.").arg(report.sharedClips);
    }
    return lines;
}

bool buildVlmDataset(const Project &project, const ExportOptions &options, VlmModel model, VlmDataset *out,
                     QString *error)
{
    // Frames with shapes or text, and those known to hold no objects, as
    // "nothing here" examples. A frame that is empty for want of work has
    // nothing to say, so options.emptyFrames does not apply.
    ExportOptions frameOptions = options;
    frameOptions.emptyFrames = ExportOptions::EmptyFrames::ReviewedOnly;
    frameOptions.includeTextFrames = true;
    const QList<int> candidates = FrameExporter::framesToExport(project, frameOptions);
    const MediaTexts &media = project.mediaTexts();
    if (candidates.isEmpty() && media.conversations.isEmpty() && media.events.isEmpty()) {
        *error = QStringLiteral("Nothing to export: no frame has shapes or text.");
        return false;
    }

    // Every class used anywhere in the export, so "detect all" asks the same
    // question of every image.
    QVector<QVector<AnnoShape>> shapesPerFrame;
    for (int frame : candidates) {
        const FrameAnnotations &stored = project.annotationsAt(frame);
        Vlm::Frame &here = out->content[frame];
        here.shapes = project.plainShapes(frame);
        here.texts = stored.texts();
        here.imageSize = project.frameSize(frame);
        here.boxesComplete = stored.boxesComplete();
        shapesPerFrame.append(here.shapes);
        for (const AnnoShape &shape : std::as_const(here.shapes))
            out->labelsInUse.insert(shape.labelId());
        if (here.imageSize.isEmpty())
            out->withoutSize.append(frame);
    }
    const LabelSchema &schema = project.labelSchema();
    out->classes = Vlm::classesInUse(shapesPerFrame, schema);

    // The frames that have a sample to give. Only these are divided into
    // training and validation; counting the others would leave validation with
    // fewer samples than was asked for.
    Vlm::Options recordOptions = options.vlm.records;
    QStringList &languages = recordOptions.fromBoxes.languages;
    languages.removeIf([model](const QString &language) { return !VlmModels::knows(model, language); });
    if (languages.isEmpty())
        languages << QStringLiteral("en");
    const bool ask = recordOptions.fromBoxes.any() && !out->classes.boxed.isEmpty();
    // A project that keeps its split gets the same questions in every export too,
    // whatever seed a new split would have.
    const DatasetSplit &kept = project.datasetSplit();
    const quint32 seed = kept.isEmpty() || options.newSplit ? options.splitSeed : kept.seed;
    std::mt19937 rng(seed ^ 0x5eedc0deu);
    for (int frame : candidates) {
        const Vlm::Frame &here = *out->content.constFind(frame);
        QVector<Vlm::Record> records =
            Vlm::recordsForFrame(here, schema, out->classes, recordOptions, rng, &out->leftOut);
        records.removeIf([&](const Vlm::Record &record) {
            const bool can = VlmModels::canDo(model, record.task);
            if (!can)
                ++(record.task == Vlm::Task::Keypoints ? out->leftOut.noKeypoints : out->leftOut.noOutlines);
            else if (!VlmModels::knows(model, record.language))
                ++out->leftOut.otherLanguages;
            return !can || !VlmModels::knows(model, record.language);
        });
        if (!records.isEmpty())
            out->records.insert(frame, records);
        if (!records.isEmpty() || (ask && here.boxesComplete && !here.imageSize.isEmpty()))
            out->frames.append(frame);
    }
    out->plan = planSplit(project, out->frames, options);

    // Every part balanced by itself: a validation part with twice as many "yes"
    // as "no" would flatter a model that always says yes.
    if (ask) {
        for (const DatasetPart part : {DatasetPart::Train, DatasetPart::Val, DatasetPart::Test}) {
            QList<int> frames;
            for (int i = 0; i < out->frames.size(); ++i) {
                if (out->plan.parts.value(i, DatasetPart::Train) == part)
                    frames.append(out->frames.at(i));
            }
            const QMap<int, QVector<Vlm::Record>> made = Vlm::recordsFromBoxes(
                out->content, frames, schema, out->classes, recordOptions.fromBoxes, project.questionWordings(),
                seed * 3u + quint32(part), &out->fromBoxes);
            for (auto it = made.constBegin(); it != made.constEnd(); ++it) {
                QVector<Vlm::Record> &records = out->records[it.key()];
                QSet<QString> known;
                for (const Vlm::Record &record : std::as_const(records)) {
                    if (record.task == Vlm::Task::Question || record.task == Vlm::Task::Refer)
                        known.insert(asked(record));
                }
                for (const Vlm::Record &record : it.value()) {
                    if (!known.contains(asked(record)))
                        records.append(record);
                    known.insert(asked(record));
                }
            }
        }
    }

    // Parts of the images where something is too small to see in the whole. They are
    // in the same part of the dataset as their image, and only about its objects.
    if (options.vlm.parts > 1) {
        const int size = options.vlm.imageSize > 0 ? options.vlm.imageSize : VlmModels::defaultImageSize(model);
        Vlm::Options objects = recordOptions;
        objects.captions = objects.questions = objects.ocr = objects.regionCaptions = false;
        objects.fromBoxes.perImage = 0;
        Vlm::LeftOut leftOutOfParts;
        int next = project.frameCount();
        const QList<int> whole = out->frames;
        for (int i = 0; i < whole.size(); ++i) {
            const int frame = whole.at(i);
            const Vlm::Frame here = out->content.value(frame);
            if (!here.boxesComplete || here.imageSize.isEmpty())
                continue;
            const ImageParts::Cut cut = ImageParts::cutFor(here, model, size, options.vlm.parts);
            int number = 0;
            for (const QRect &area : cut.areas) {
                const Vlm::Frame part = ImageParts::inside(here, area);
                QVector<Vlm::Record> records =
                    Vlm::recordsForFrame(part, schema, out->classes, objects, rng, &leftOutOfParts);
                records.removeIf([model](const Vlm::Record &record) { return !VlmModels::canDo(model, record.task); });
                if (records.isEmpty())
                    continue;
                out->parts.insert(next, {frame, area, ++number});
                out->content.insert(next, part);
                out->records.insert(next, records);
                out->frames.append(next);
                out->plan.parts.append(out->plan.parts.value(i, DatasetPart::Train));
                ++next;
            }
            if (number > 0)
                out->seenInParts.insert(frame, cut.seen);
        }
        out->cutObjects = leftOutOfParts.crowds;
    }

    QMap<int, DatasetPart> parts;
    for (int i = 0; i < out->frames.size(); ++i) {
        if (!out->parts.contains(out->frames.at(i)))
            parts.insert(out->frames.at(i), out->plan.parts.value(i, DatasetPart::Train));
    }
    Vlm::TalkOptions talks = options.vlm.talks;
    talks.unreviewed = recordOptions.unreviewedText;
    out->talks = Vlm::talksOf(project, talks, model, parts, options.valSplit, options.testSplit, seed, &out->talkReport);

    for (int i = int(out->frames.size()) - 1; i >= 0; --i) {
        if (out->records.value(out->frames.at(i)).isEmpty()) {
            out->records.remove(out->frames.at(i));
            out->frames.removeAt(i);
            out->plan.parts.removeAt(i);
        }
    }
    if (out->frames.isEmpty() && out->talks.isEmpty()) {
        QStringList why = leftOutText(out->leftOut, model) + leftOutText(out->talkReport, model);
        if (why.isEmpty())
            why << QStringLiteral("The chosen kinds of sample found nothing in this project.");
        *error = QStringLiteral("There are no training samples to write.\n\n") + why.join(QStringLiteral("\n\n"));
        return false;
    }
    return true;
}
