#include "annotationcontroller.h"
#include "annotationcommands.h"
#include "project.h"

#include <QAction>
#include <QUndoStack>

#include <utility>

namespace {
// Bounds how much history is retained. A long tracking run pushes one command
// per frame, so an unlimited stack grows without end over a session. Must be set
// while the stack is empty.
constexpr int kUndoLimit = 500;

// What a shape of one image says itself, a track keeps with its keyframe.
bool isHidden(const AnnoShape &shape)
{
    return shape.attributes().value(QLatin1String(kOccludedAttribute)).toBool();
}
} // namespace

AnnotationController::AnnotationController(Project *project, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_undoStack(new QUndoStack(this))
{
    m_undoStack->setUndoLimit(kUndoLimit);
}

void AnnotationController::beginCompound(const QString &text)
{
    if (m_compoundDepth++ == 0)
        m_undoStack->beginMacro(text);
}

void AnnotationController::endCompound()
{
    if (m_compoundDepth == 0)
        return;
    if (--m_compoundDepth == 0)
        m_undoStack->endMacro();
}

QAction *AnnotationController::createUndoAction(QObject *parent) const
{
    QAction *action = m_undoStack->createUndoAction(parent, QStringLiteral("Undo"));
    action->setShortcut(QKeySequence::Undo);
    return action;
}

QAction *AnnotationController::createRedoAction(QObject *parent) const
{
    QAction *action = m_undoStack->createRedoAction(parent, QStringLiteral("Redo"));
    action->setShortcut(QKeySequence::Redo);
    return action;
}

void AnnotationController::addShape(int frameIndex, const AnnoShape &shape)
{
    if (frameIndex < 0)
        return;
    m_undoStack->push(new AddShapeCommand(this, m_project, frameIndex, shape));
}

void AnnotationController::setFrameAnnotations(int frameIndex, const FrameAnnotations &annotations,
                                               const QString &commandText)
{
    if (frameIndex < 0)
        return;
    m_undoStack->push(new SetFrameAnnotationsCommand(this, m_project, frameIndex,
                                                     m_project->annotationsAt(frameIndex),
                                                     annotations, commandText));
}

void AnnotationController::recordProjectStateChange(const ProjectAnnotationState &before,
                                                    const ProjectAnnotationState &after,
                                                    const QString &text)
{
    m_undoStack->push(new ProjectStateCommand(this, m_project, before, after, text));
}

void AnnotationController::setMediaTexts(const MediaTexts &media, const QString &commandText)
{
    if (media != std::as_const(*m_project).mediaTexts())
        m_undoStack->push(new SetMediaTextsCommand(this, m_project, media, commandText));
}

void AnnotationController::clearFrame(int frameIndex)
{
    if (frameIndex < 0)
        return;

    const bool hasFrameShapes = m_project->annotationsAt(frameIndex).hasContent();
    const QList<int> tracksHere = m_project->tracks().tracksOnFrame(frameIndex);
    if (!hasFrameShapes && tracksHere.isEmpty())
        return;

    m_undoStack->beginMacro(QStringLiteral("Clear frame annotations"));

    if (hasFrameShapes) {
        FrameAnnotations cleared;
        cleared.keepSortingOf(m_project->annotationsAt(frameIndex));
        setFrameAnnotations(frameIndex, cleared, QStringLiteral("Clear frame shapes"));
    }

    // Clearing a frame must not silently delete whole tracks: mark them absent
    // from this frame onwards instead, which is what an annotator means.
    for (int trackId : tracksHere)
        setTrackOutside(trackId, frameIndex, true);

    m_undoStack->endMacro();
}

int AnnotationController::convertBoxPolygonsToRects()
{
    // Gather first, so a project with nothing to convert gets no empty undo step.
    int converted = 0;
    QList<QPair<int, FrameAnnotations>> changes;
    const QList<int> frames = m_project->storedFrames().keys();
    for (int frame : frames) {
        FrameAnnotations updated = std::as_const(*m_project).annotationsAt(frame);
        int here = 0;
        for (int i = 0; i < updated.shapes().size(); ++i) {
            if (const std::optional<AnnoShape> box = updated.shapes().at(i).asBoxIfRectangular()) {
                updated.replaceShapeAt(i, *box);
                ++here;
            }
        }
        if (here > 0) {
            changes.append({frame, updated});
            converted += here;
        }
    }
    if (changes.isEmpty())
        return 0;

    m_undoStack->beginMacro(QStringLiteral("Convert box-shaped polygons to boxes"));
    for (const QPair<int, FrameAnnotations> &change : changes)
        setFrameAnnotations(change.first, change.second, QStringLiteral("Convert polygons to boxes"));
    m_undoStack->endMacro();
    return converted;
}

int AnnotationController::markAllBoxesComplete()
{
    const ProjectAnnotationState before = m_project->annotationState();
    ProjectAnnotationState after = before;
    int marked = 0;
    for (int frame : m_project->annotatedFrameIndices()) {
        const FrameAnnotations &stored = std::as_const(*m_project).annotationsAt(frame);
        if (stored.boxesComplete() || m_project->resolvedShapes(frame).isEmpty())
            continue;
        after.frames[frame].setBoxesComplete(true);
        ++marked;
    }
    if (marked > 0) {
        m_project->restoreAnnotationState(after);
        recordProjectStateChange(before, after, QStringLiteral("Mark all boxes complete"));
        notifyTracksChanged();   // the command itself only repaints when undone or redone
    }
    return marked;
}

void AnnotationController::clearAll()
{
    const QList<int> indices = m_project->annotatedFrameIndices();
    const QList<int> trackIds = m_project->tracks().trackIds();
    if (indices.isEmpty() && trackIds.isEmpty())
        return;

    m_undoStack->beginMacro(QStringLiteral("Clear all annotations"));
    for (int index : indices) {
        if (!m_project->annotationsAt(index).hasContent())
            continue;
        FrameAnnotations cleared;
        cleared.keepSortingOf(m_project->annotationsAt(index));
        setFrameAnnotations(index, cleared, QStringLiteral("Clear frame shapes"));
    }
    for (int trackId : trackIds)
        deleteTrack(trackId);
    m_undoStack->endMacro();
}

void AnnotationController::editShape(int frameIndex, int shapeIndex, const AnnoShape &shape,
                                     const QString &commandText)
{
    const ShapeTarget target = m_project->shapeTargetAt(frameIndex, shapeIndex);
    if (!target.isValid())
        return;

    if (target.isTrackShape()) {
        // Editing anywhere on a track pins the result as a keyframe there, and
        // a box a person corrected is theirs, whatever produced it before.
        AnnoShape edited = shape;
        edited.setSource(ShapeSource::Manual);
        setTrackKeyframe(target.trackId, frameIndex, edited,
                         commandText.isEmpty() ? QStringLiteral("Set keyframe") : commandText);
        return;
    }

    const AnnoShape *existing =
        m_project->annotationsAt(frameIndex).shapeAt(target.frameShapeIndex);
    if (!existing)
        return;

    const QString text = commandText.isEmpty() ? QStringLiteral("Edit shape") : commandText;
    m_undoStack->push(new ReplaceShapeCommand(this, m_project, frameIndex, target.frameShapeIndex,
                                              *existing, shape, text));
}

void AnnotationController::deleteShape(int frameIndex, int shapeIndex)
{
    const ShapeTarget target = m_project->shapeTargetAt(frameIndex, shapeIndex);
    if (!target.isValid())
        return;

    if (target.isTrackShape()) {
        const AnnoTrack *track = m_project->tracks().track(target.trackId);
        if (!track)
            return;

        // On a keyframe, delete just that keyframe. On an interpolated frame
        // there is nothing of its own to delete: hide the object from here to
        // the next keyframe, which is what removing one box means. Ending the
        // track would throw away every later keyframe, possibly hundreds of
        // frames of work, for one press of Delete. Ending a track stays an
        // explicit action in the Tracking panel.
        if (track->hasKeyframeAt(frameIndex) && track->keyframeCount() > 1)
            removeTrackKeyframe(target.trackId, frameIndex);
        else if (!track->hasKeyframeAt(frameIndex) && track->keyframeAfter(frameIndex) >= 0)
            setTrackOutside(target.trackId, frameIndex, true);
        else
            endTrackAt(target.trackId, frameIndex);
        return;
    }

    auto *command = new RemoveShapeCommand(this, m_project, frameIndex, target.frameShapeIndex);
    if (!command->isValid()) {
        delete command;
        return;
    }
    m_undoStack->push(command);
}

void AnnotationController::pushTrackState(int trackId, const AnnoTrack &track,
                                          const QString &commandText)
{
    m_undoStack->push(new SetTrackCommand(this, m_project, trackId, track, commandText));
}

int AnnotationController::startTrack(int frameIndex, const AnnoShape &shape, ShapeType type)
{
    if (frameIndex < 0)
        return -1;

    // Project::nextTrackId() spans both the timeline and any track ids carried by
    // plain frame shapes — an imported COCO dataset puts track_id on frame shapes,
    // and allocating from the timeline alone would hand out an id already in use.
    const int trackId = m_project->nextTrackId();
    AnnoTrack track(trackId, shape.labelId(), type);
    track.setKeyframe(frameIndex, shape, false, isHidden(shape));
    pushTrackState(trackId, track, QStringLiteral("Start track %1").arg(trackId));
    return trackId;
}

void AnnotationController::setTrackKeyframe(int trackId, int frameIndex, const AnnoShape &shape,
                                            const QString &commandText)
{
    // Deliberately the granular command rather than a whole-track snapshot: this
    // is the one track edit that runs in a loop.
    auto *command = new SetTrackKeyframeCommand(
        this, m_project, trackId, frameIndex, shape,
        commandText.isEmpty() ? QStringLiteral("Set keyframe") : commandText);

    if (!command->isValid()) {
        delete command;
        return;
    }
    m_undoStack->push(command);
}

void AnnotationController::changeKeyframes(const KeyframeChanges &changes, const QString &commandText)
{
    auto *command = new ChangeKeyframesCommand(this, m_project, changes, commandText);
    if (!command->isValid()) {
        delete command;
        return;
    }
    m_undoStack->push(command);
}

void AnnotationController::removeTrackKeyframe(int trackId, int frameIndex)
{
    const AnnoTrack *existing = m_project->tracks().track(trackId);
    if (!existing || !existing->hasKeyframeAt(frameIndex))
        return;

    AnnoTrack updated = *existing;
    updated.removeKeyframe(frameIndex);
    pushTrackState(trackId, updated, QStringLiteral("Delete keyframe"));
}

void AnnotationController::endTrackAt(int trackId, int frameIndex)
{
    const AnnoTrack *existing = m_project->tracks().track(trackId);
    if (!existing)
        return;

    AnnoTrack updated = *existing;
    updated.truncateFrom(frameIndex);
    pushTrackState(trackId, updated, QStringLiteral("End track at frame %1").arg(frameIndex));
}

void AnnotationController::setTrackOutside(int trackId, int frameIndex, bool outside)
{
    const AnnoTrack *existing = m_project->tracks().track(trackId);
    if (!existing)
        return;

    AnnoTrack updated = *existing;
    if (!updated.hasKeyframeAt(frameIndex)) {
        // Needs a keyframe to carry the flag; seed it from what is shown there.
        const std::optional<AnnoShape> resolved = existing->shapeAt(frameIndex);
        if (!resolved)
            return;
        updated.setKeyframe(frameIndex, *resolved, false, existing->isOccludedAt(frameIndex));
    }
    updated.setOutside(frameIndex, outside);
    updated.setOwn(frameIndex);

    pushTrackState(trackId, updated,
                   outside ? QStringLiteral("Mark track absent") : QStringLiteral("Mark track present"));
}

void AnnotationController::setTrackOccluded(int trackId, int frameIndex, bool occluded)
{
    const AnnoTrack *existing = m_project->tracks().track(trackId);
    if (!existing)
        return;

    AnnoTrack updated = *existing;
    if (!updated.hasKeyframeAt(frameIndex)) {
        const std::optional<AnnoShape> resolved = existing->shapeAt(frameIndex);
        if (!resolved)
            return;
        updated.setKeyframe(frameIndex, *resolved);
    }
    updated.setOccluded(frameIndex, occluded);
    updated.setOwn(frameIndex);

    pushTrackState(trackId, updated, QStringLiteral("Toggle occluded"));
}

void AnnotationController::setTrackLabel(int trackId, int labelId)
{
    const AnnoTrack *existing = m_project->tracks().track(trackId);
    if (!existing || existing->labelId() == labelId)
        return;

    AnnoTrack updated = *existing;
    updated.setLabelId(labelId);
    pushTrackState(trackId, updated, QStringLiteral("Change track label"));
}

void AnnotationController::setTrackAttribute(int trackId, const QString &name, const QVariant &value)
{
    const AnnoTrack *existing = m_project->tracks().track(trackId);
    if (!existing)
        return;
    AnnoTrack updated = *existing;
    bool changed = false;
    const QMap<int, TrackKeyframe> &keyframes = existing->keyframes();
    for (auto it = keyframes.begin(); it != keyframes.end(); ++it) {
        AnnoShape shape = it->shape;
        QVariantMap attributes = shape.attributes();
        if (value.isValid())
            attributes.insert(name, value);
        else
            attributes.remove(name);
        if (attributes == shape.attributes())
            continue;
        shape.setAttributes(attributes);
        updated.setKeyframe(it.key(), shape, it->outside, it->occluded);
        changed = true;
    }
    if (changed)
        pushTrackState(trackId, updated, QStringLiteral("Set %1").arg(name));
}

void AnnotationController::setTrackLocked(int trackId, bool locked)
{
    const AnnoTrack *existing = m_project->tracks().track(trackId);
    if (!existing || existing->isLocked() == locked)
        return;

    AnnoTrack updated = *existing;
    updated.setLocked(locked);
    pushTrackState(trackId, updated, locked ? QStringLiteral("Lock track")
                                            : QStringLiteral("Unlock track"));
}

void AnnotationController::deleteTrack(int trackId)
{
    if (!m_project->tracks().track(trackId))
        return;

    // An empty track is removed outright by SetTrackCommand.
    pushTrackState(trackId, AnnoTrack(), QStringLiteral("Delete track %1").arg(trackId));
}

int AnnotationController::promoteToTrack(int frameIndex, int shapeIndex)
{
    const ShapeTarget target = m_project->shapeTargetAt(frameIndex, shapeIndex);
    if (target.isTrackShape())
        return target.trackId;
    if (!target.isFrameShape())
        return -1;

    const AnnoShape *existing =
        m_project->annotationsAt(frameIndex).shapeAt(target.frameShapeIndex);
    if (!existing)
        return -1;

    const AnnoShape shape = *existing;
    // Spans the timeline and frame-shape track ids; see startTrack().
    const int trackId = m_project->nextTrackId();

    const QVector<ShapeLink> links = m_project->annotationsAt(frameIndex).links();

    // One undo step: the frame shape leaves and the track appears together.
    m_undoStack->beginMacro(QStringLiteral("Convert shape to track"));

    auto *removal = new RemoveShapeCommand(this, m_project, frameIndex, target.frameShapeIndex);
    if (removal->isValid())
        m_undoStack->push(removal);
    else
        delete removal;

    AnnoTrack track(trackId, shape.labelId(), shape.type());
    track.setKeyframe(frameIndex, shape, false, isHidden(shape));
    pushTrackState(trackId, track, QStringLiteral("Start track %1").arg(trackId));

    // What it was linked with belongs to it as before.
    FrameAnnotations linked = std::as_const(*m_project).annotationsAt(frameIndex);
    linked.setLinks(links);
    if (linked.relink({{shape.ref(), track.ref()}}))
        setFrameAnnotations(frameIndex, linked, QStringLiteral("Keep links"));

    m_undoStack->endMacro();
    return trackId;
}

AnnotationController::LabelUsage AnnotationController::labelUsage(int labelId) const
{
    LabelUsage usage;
    if (labelId < 0)
        return usage;

    // Stored frames only. Asking for every index through the non-const
    // annotationsAt() also created an entry, and read the image header, for
    // every frame of the source.
    const QMap<int, FrameAnnotations> &frames = m_project->storedFrames();
    for (auto it = frames.constBegin(); it != frames.constEnd(); ++it) {
        int onThisFrame = 0;
        for (const AnnoShape &shape : it.value().shapes()) {
            if (shape.labelId() == labelId)
                ++onThisFrame;
        }
        if (onThisFrame > 0) {
            usage.frameShapes += onThisFrame;
            ++usage.frames;
        }
    }

    for (int trackId : m_project->tracks().trackIds()) {
        const AnnoTrack *track = m_project->tracks().track(trackId);
        if (track && track->labelId() == labelId)
            ++usage.tracks;
    }
    return usage;
}

void AnnotationController::changeLabelClass(const LabelClass &wanted)
{
    const LabelClass *existing = std::as_const(*m_project).labelSchema().findClass(wanted.id);
    if (!existing || existing->toJson() == wanted.toJson())
        return;

    const LabelClass before = *existing;
    LabelClass only = before;
    only.name = wanted.name;
    QString text = QStringLiteral("Edit class");
    if (only.toJson() == wanted.toJson()) {
        text = QStringLiteral("Rename class");
    } else {
        only = before;
        only.color = wanted.color;
        if (only.toJson() == wanted.toJson())
            text = QStringLiteral("Change class color");
    }
    m_undoStack->push(new ChangeLabelClassCommand(this, m_project, before, wanted, text));
}

void AnnotationController::removeLabelClass(int labelId)
{
    if (!m_project->labelSchema().findClass(labelId))
        return;

    beginCompound(QStringLiteral("Remove label class"));

    // Shapes are removed from the highest index down: each push executes
    // immediately, so removing low indices first would invalidate the ones above.
    // Stored frames only (see labelUsage). The keys are copied first because
    // each removal can drop an emptied frame from the map.
    const QList<int> storedFrames = m_project->storedFrames().keys();
    for (int frame : storedFrames) {
        const QVector<AnnoShape> shapes =
            std::as_const(*m_project).annotationsAt(frame).shapes();
        for (int i = shapes.size() - 1; i >= 0; --i) {
            if (shapes.at(i).labelId() != labelId)
                continue;

            auto *command = new RemoveShapeCommand(this, m_project, frame, i);
            if (command->isValid())
                m_undoStack->push(command);
            else
                delete command;
        }
    }

    for (int trackId : m_project->tracks().trackIds()) {
        const AnnoTrack *track = m_project->tracks().track(trackId);
        if (track && track->labelId() == labelId)
            deleteTrack(trackId);
    }

    auto *schemaCommand = new RemoveLabelClassCommand(this, m_project, labelId,
                                                      QStringLiteral("Remove label class"));
    if (schemaCommand->isValid())
        m_undoStack->push(schemaCommand);
    else
        delete schemaCommand;

    endCompound();
}

void AnnotationController::notifyFrameChanged(int frameIndex)
{
    emit frameAnnotationsChanged(frameIndex);
}

void AnnotationController::notifyMediaTextsChanged()
{
    emit mediaTextsChanged();
}

void AnnotationController::notifyLabelSchemaChanged()
{
    emit labelSchemaChanged();
}

void AnnotationController::notifyTracksChanged()
{
    emit tracksChanged();
}

void AnnotationController::clearHistory()
{
    m_undoStack->clear();
}
