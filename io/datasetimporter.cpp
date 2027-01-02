#include "datasetimporter.h"

#include "framenames.h"

#include "../core/project.h"

#include <QFileInfo>
#include <QHash>
#include <QPair>
#include <QSet>

#include <algorithm>

#include <cmath>
#include <memory>

namespace {

QString groupOf(const AnnoShape &shape)
{
    return shape.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString();
}

// How many images of a dataset are among the frames of the open source. A whole relative path
// identifies an image; a bare file name does when only one frame has it, which is how labels
// find images that were moved into other folders.
int countMatches(const FrameNames &names, const ImportedDataset &dataset)
{
    int matches = 0;
    for (auto it = dataset.byFileName.constBegin(); it != dataset.byFileName.constEnd(); ++it)
        matches += names.find(it.key()) >= 0 ? 1 : 0;
    return matches;
}

// Maps the dataset's label ids onto the project's, creating classes by name so
// re-importing into an existing project does not duplicate the label list.
QHash<int, int> mergeSchema(Project &project, const ImportedDataset &dataset)
{
    LabelSchema &target = project.labelSchema();

    // Templates first: ensureClass() only adopts a template id that resolves.
    for (const KeypointTemplate &tmpl : dataset.schema.keypointTemplates())
        target.addKeypointTemplate(tmpl);

    QSet<QString> had;
    for (const LabelClass &label : target.classes())
        had.insert(label.name);
    QHash<int, int> labelIdMap;
    for (const LabelClass &imported : dataset.schema.classes()) {
        const int mappedId = target.ensureClass(imported.name, imported.allowedTypes,
                                                imported.keypointTemplateId);
        labelIdMap.insert(imported.id, mappedId);
        if (dataset.ownColours && !had.contains(imported.name))
            target.setClassColor(mappedId, imported.color);
        // Fields that the project's class does not have yet.
        QVector<ClassField> fields = target.findClass(mappedId)->fields;
        const qsizetype before = fields.size();
        for (const ClassField &field : imported.fields) {
            if (!target.findClass(mappedId)->field(field.name))
                fields.append(field);
        }
        if (fields.size() > before)
            target.setClassFields(mappedId, fields);
    }
    return labelIdMap;
}

} // namespace

namespace DatasetImporter {

bool opensNewSource(const Project &project, const ImportedDataset &dataset)
{
    if (!project.hasSource())
        return true;
    return countMatches(FrameNames(project.fileNames()), dataset) == 0;
}

IoReport apply(Project &project, const ImportedDataset &dataset, bool replaceExisting,
               bool groupTracks, bool openOwnImages)
{
    IoReport report;

    if (dataset.isEmpty() && !openOwnImages) {
        report.fail(QStringLiteral("The dataset contained no annotations to apply."));
        return report;
    }

    // Prefer the source that is already open — the user may have opened the exact
    // folder the dataset describes, and reopening would discard their navigation.
    std::unique_ptr<FrameNames> frameNames;
    if (project.hasSource() && !openOwnImages)
        frameNames = std::make_unique<FrameNames>(project.fileNames());

    const int matchesAgainstCurrent = frameNames ? countMatches(*frameNames, dataset) : 0;

    if (matchesAgainstCurrent == 0) {
        if (dataset.imageDirectory.isEmpty()) {
            report.fail(QStringLiteral("The dataset's images could not be located, and none of its "
                                       "file names match the source you have open. Open the folder "
                                       "holding these images first, then import again."));
            return report;
        }

        QString openError;
        if (!project.openImageList(dataset.imageDirectory, dataset.imageFileNames, &openError)) {
            report.fail(openError);
            return report;
        }
        frameNames = std::make_unique<FrameNames>(project.fileNames());
    } else if (matchesAgainstCurrent < dataset.byFileName.size()) {
        report.warn(QStringLiteral("%1 of %2 annotated images matched the open source; the rest "
                                   "were ignored.")
                        .arg(matchesAgainstCurrent).arg(dataset.byFileName.size()));
    }

    const QHash<int, int> labelIdMap = mergeSchema(project, dataset);

    // The classes of whole images, merged by name in the same way.
    QHash<int, int> imageClassMap;
    {
        ImageClassSet classes = project.imageClasses();
        const bool had = !classes.schema.classes().isEmpty();
        for (const LabelClass &imported : dataset.imageClasses.schema.classes())
            imageClassMap.insert(imported.id, classes.schema.ensureClass(imported.name));
        if (!had)
            classes.onlyOne = dataset.imageClasses.onlyOne;
        else if (!imageClassMap.isEmpty())
            classes.onlyOne = classes.onlyOne && dataset.imageClasses.onlyOne;
        for (const ClassField &field : dataset.imageClasses.fields) {
            if (!classes.field(field.name))
                classes.fields.append(field);
        }
        project.setImageClasses(classes);
    }
    const auto mappedClasses = [&imageClassMap](const FrameAnnotations &frame) {
        QVector<int> classes;
        for (int id : frame.imageClasses()) {
            if (imageClassMap.contains(id))
                classes.append(imageClassMap.value(id));
        }
        return classes;
    };

    // Resolve everything before touching the project: tracks need frame indices,
    // which only exist once file names have been matched, and a track id has to be
    // allocated after the frame shapes are in place.
    QMap<int, FrameAnnotations> resolvedFrames;              // frame -> plain shapes
    QMap<int, QMap<int, AnnoShape>> pendingTracks;           // dataset track id -> frame -> shape
    QSet<int> inPieces;                                      // dataset track ids
    int touchedFrames = 0;

    for (auto it = dataset.byFileName.constBegin(); it != dataset.byFileName.constEnd(); ++it) {
        const int targetIndex = frameNames->find(it.key());
        if (targetIndex < 0) {
            ++report.skipped;
            continue;
        }

        FrameAnnotations &target = resolvedFrames[targetIndex];
        if (it.value().hasImageSize())
            target.setImageSize(it.value().imageSize());
        target.setTexts(it.value().texts());
        target.setTags(it.value().tags());
        target.setFields(it.value().fields());
        target.setImageClasses(mappedClasses(it.value()));
        // Links between tracks would need the numbers that these get here.
        QVector<ShapeLink> links = it.value().links();
        links.removeIf([&it](const ShapeLink &link) { return it.value().indexOfShapeId(link.from) < 0 || it.value().indexOfShapeId(link.to) < 0; });
        target.setLinks(links);
        if (dataset.keepReview) {
            target.setStatus(it.value().status());
            target.setReviewNote(it.value().reviewNote());
            if (it.value().isLeftOut())
                target.setLeftOut(true, it.value().leftOutWhy());
        }
        target.setBoxesComplete(it.value().boxesComplete());
        ++touchedFrames;

        // Objects that are in several pieces here.
        QHash<QPair<int, QString>, int> pieces;
        for (const AnnoShape &shape : it.value().shapes()) {
            if (shape.trackId() >= 0)
                ++pieces[{shape.labelId(), groupOf(shape)}];
        }

        for (AnnoShape shape : it.value().shapes()) {
            const auto mapped = labelIdMap.constFind(shape.labelId());
            if (mapped == labelIdMap.constEnd()) {
                ++report.skipped;
                continue;
            }
            const bool isPiece = shape.trackId() >= 0 && !groupOf(shape).isEmpty() && pieces.value({shape.labelId(), groupOf(shape)}) > 1;
            shape.setLabelId(mapped.value());
            shape.removeAttribute(QLatin1String(ShapeAttribute::kTrackOfPieces));

            // A track has one shape on a frame. The pieces stay on theirs and say whose they are,
            // for now with the number of the dataset; below zero, so that it is no other's.
            if (groupTracks && isPiece) {
                shape.setAttribute(QLatin1String(ShapeAttribute::kTrackOfPieces), -2 - shape.trackId());
                inPieces.insert(shape.trackId());
            } else if (groupTracks && shape.trackId() >= 0) {
                QMap<int, AnnoShape> &frames = pendingTracks[shape.trackId()];
                if (!frames.contains(targetIndex)) {
                    frames.insert(targetIndex, shape);
                    ++report.shapes;
                    continue;
                }
                report.warn(QStringLiteral("Two annotations share track id %1 on one frame; "
                                           "the extra was kept as a plain shape.")
                                .arg(shape.trackId()));
            }

            // A shape that stays per-frame must not keep a track id, or it would
            // collide with the ids handed out to real tracks.
            shape.setTrackId(-1);
            target.addShape(shape);
            ++report.shapes;
        }
    }

    if (touchedFrames == 0 && !openOwnImages) {
        report.fail(QStringLiteral("No imported frame could be matched to a source frame."));
        return report;
    }

    // A dataset normally labels every object of its classes, so its images are
    // complete, unless the project already had classes the dataset knows nothing
    // about. Images from projects of one's own say themselves whether they are.
    const bool onlyThisDataset = !dataset.keepReview && (replaceExisting || project.totalShapeCount() == 0);
    // How the user sorted the images outlives their labels.
    const QMap<int, FrameAnnotations> before = replaceExisting ? project.storedFrames() : QMap<int, FrameAnnotations>();
    if (replaceExisting) {
        project.clearAllAnnotations();
        for (auto it = before.constBegin(); it != before.constEnd(); ++it) {
            if (it->isLeftOut() || !it->tags().isEmpty()) {
                FrameAnnotations sorted;
                sorted.keepSortingOf(it.value());
                project.setAnnotations(it.key(), sorted);
            }
        }
    }

    int updatedShapes = 0;

    for (auto it = resolvedFrames.constBegin(); it != resolvedFrames.constEnd(); ++it) {
        FrameAnnotations merged = replaceExisting ? it.value()
                                                  : project.annotationsAt(it.key());
        if (!replaceExisting) {
            if (it.value().hasImageSize())
                merged.setImageSize(it.value().imageSize());
            for (const AnnoShape &shape : it.value().shapes()) {
                // A shape exported from this project and imported back carries
                // its id; update it in place rather than adding a duplicate.
                const int existing = merged.indexOfShapeId(shape.id());
                if (existing >= 0) {
                    merged.replaceShapeAt(existing, shape);
                    ++updatedShapes;
                } else {
                    merged.addShape(shape);
                }
            }
            QVector<ImageText> texts = merged.texts();
            for (const ImageText &text : it.value().texts()) {
                if (!texts.contains(text))
                    texts.append(text);
            }
            merged.setTexts(texts);
            QVector<int> classes = it.value().imageClasses();
            if (!project.imageClasses().onlyOne || classes.isEmpty())
                classes += merged.imageClasses();
            merged.setImageClasses(classes);
        }
        if (replaceExisting) {
            if (before.contains(it.key()))
                merged.keepSortingOf(before.value(it.key()));
        } else {
            QVariantMap fields = merged.fields();
            fields.insert(it.value().fields());
            merged.setFields(fields);
        }
        merged.setTags(merged.tags() + it.value().tags());

        if (!merged.hasContent() && !merged.hasImageSize())
            continue;

        if (merged.hasContent() && !dataset.keepReview)
            merged.setStatus(ReviewStatus::InProgress);
        project.setAnnotations(it.key(), merged);
        if (merged.hasContent())
            ++report.frames;
    }

    // Frames where a track is known to be out of view, and the frames the dataset
    // says anything about: an object it does not list on one of them is not there.
    QMap<int, QSet<int>> leaving;                            // dataset track id -> frames
    for (const QPair<QString, int> &leave : dataset.tracksLeave) {
        const int frame = frameNames->find(leave.first);
        if (frame >= 0)
            leaving[leave.second].insert(frame);
    }
    QSet<int> labelledFrames;
    for (auto it = dataset.byFileName.constBegin(); it != dataset.byFileName.constEnd(); ++it)
        labelledFrames.insert(frameNames->find(it.key()));

    // Fresh ids, allocated after the frame shapes are stored so nextTrackId()
    // accounts for anything they still carry.
    int nextTrackId = project.nextTrackId();
    QHash<int, int> numberOf;                                // dataset track id -> the project's
    for (auto it = pendingTracks.constBegin(); it != pendingTracks.constEnd(); ++it) {
        const QMap<int, AnnoShape> &frames = it.value();
        if (frames.isEmpty())
            continue;

        const AnnoShape &first = frames.first();
        AnnoTrack track(nextTrackId, first.labelId(), first.type());

        bool mixedTypes = false;
        bool mixedLabels = false;
        for (auto frameIt = frames.constBegin(); frameIt != frames.constEnd(); ++frameIt) {
            if (frameIt.value().type() != first.type()) {
                // A track carries one geometry type; anything else is left as a
                // plain shape on its own frame rather than silently reshaped.
                mixedTypes = true;
                FrameAnnotations extra = project.annotationsAt(frameIt.key());
                AnnoShape loose = frameIt.value();
                loose.setTrackId(-1);
                extra.addShape(loose);
                project.setAnnotations(frameIt.key(), extra);
                continue;
            }
            if (frameIt.value().labelId() != first.labelId())
                mixedLabels = true;
            track.setKeyframe(frameIt.key(), frameIt.value());
        }
        // Between two frames of the track its shape is interpolated, unless the
        // object was out of view there.
        const QList<int> keyframes = track.keyframeFrames();
        for (int k = 0; k + 1 < keyframes.size(); ++k) {
            const QSet<int> gone = leaving.value(it.key());
            for (int frame = keyframes.at(k) + 1; frame < keyframes.at(k + 1); ++frame) {
                if (gone.contains(frame) || labelledFrames.contains(frame)) {
                    track.setKeyframe(frame, *track.shapeAt(keyframes.at(k)), true);
                    break;
                }
            }
        }

        if (mixedTypes) {
            report.warn(QStringLiteral("Track %1 mixed geometry types; only its %2 shapes "
                                       "became keyframes.")
                            .arg(it.key())
                            .arg(shapeTypeToString(first.type())));
        }
        if (mixedLabels) {
            report.warn(QStringLiteral("Track %1 had more than one label; the whole track "
                                       "took the first one.").arg(it.key()));
        }

        if (track.isEmpty())
            continue;

        project.tracks().insertTrack(track);
        numberOf.insert(it.key(), nextTrackId);
        ++nextTrackId;
        ++report.tracks;

        // Frames covered only by a track still count as imported frames.
        for (int frame : track.keyframeFrames()) {
            if (!resolvedFrames.contains(frame) || resolvedFrames.value(frame).shapes().isEmpty())
                ++report.frames;
        }
    }

    if (!inPieces.isEmpty()) {
        QList<int> all(inPieces.cbegin(), inPieces.cend());
        std::sort(all.begin(), all.end());
        for (int id : std::as_const(all)) {
            if (!numberOf.contains(id))
                numberOf.insert(id, nextTrackId++);      // in pieces wherever it is
        }
        project.tracks().reserveId(nextTrackId - 1);
        for (auto it = resolvedFrames.constBegin(); it != resolvedFrames.constEnd(); ++it) {
            FrameAnnotations frame = project.annotationsAt(it.key());
            bool changed = false;
            for (int i = 0; i < frame.shapes().size(); ++i) {
                AnnoShape shape = frame.shapes().at(i);
                const int mark = shape.attributes().value(QLatin1String(ShapeAttribute::kTrackOfPieces), 0).toInt();
                if (mark > -2)
                    continue;
                shape.setAttribute(QLatin1String(ShapeAttribute::kTrackOfPieces), numberOf.value(-2 - mark));
                frame.replaceShapeAt(i, shape);
                changed = true;
            }
            if (changed)
                project.setAnnotations(it.key(), frame);
        }
    }

    if (report.shapes == 0 && report.frames == 0 && !openOwnImages) {
        report.fail(QStringLiteral("Nothing could be applied to the open source."));
        return report;
    }

    if (dataset.series != SeriesRule())
        project.setSeriesRule(dataset.series);

    // The dataset's own train, validation and test parts, for later exports.
    if (!dataset.parts.isEmpty() && project.datasetSplit().isEmpty()) {
        DatasetSplit split;
        const QStringList names = project.fileNames();
        for (int i = 0; i < names.size(); ++i)
            split.frames.insert(i, DatasetPart::Train);
        for (auto it = dataset.parts.constBegin(); it != dataset.parts.constEnd(); ++it) {
            const int frame = frameNames->find(it.key());
            if (frame >= 0)
                split.frames.insert(frame, it.value());
        }
        // To two places, as the export window shows them: asking for the shares
        // shown must not count as asking for others.
        const double n = std::max<double>(1.0, split.frames.size());
        split.val = std::round(split.count(DatasetPart::Val) / n * 100.0) / 100.0;
        split.test = std::round(split.count(DatasetPart::Test) / n * 100.0) / 100.0;
        project.setDatasetSplit(split);
    }

    if (onlyThisDataset && report.shapes > 0) {
        QSet<int> doubtful;    // some of their objects could not be read
        for (const QString &name : dataset.doubtful)
            doubtful.insert(frameNames->find(name));
        for (int frame : project.annotatedFrameIndices()) {
            if (project.resolvedShapes(frame).isEmpty())
                continue;
            if (doubtful.contains(frame))
                continue;
            FrameAnnotations complete = std::as_const(project).annotationsAt(frame);
            complete.setBoxesComplete(true);
            project.setAnnotations(frame, complete);
        }
        report.warn(QStringLiteral("The imported images are marked \"boxes complete\", because a "
                                   "dataset normally labels every object. Untick Annotate > Boxes "
                                   "Complete on images where objects are missing."));
    }
    if (updatedShapes > 0) {
        report.warn(QStringLiteral("%1 shape(s) matched shapes already in the project by id and "
                                   "replaced them.")
                        .arg(updatedShapes));
    }

    report.ok = true;
    return report;
}

} // namespace DatasetImporter
