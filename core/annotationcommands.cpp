#include "annotationcommands.h"

#include <algorithm>
#include <utility>
#include "annotationcontroller.h"
#include "project.h"

AddShapeCommand::AddShapeCommand(AnnotationController *controller, Project *project,
                                 int frameIndex, const AnnoShape &shape)
    : QUndoCommand(QStringLiteral("Add %1").arg(shapeTypeToString(shape.type())))
    , m_controller(controller)
    , m_project(project)
    , m_frameIndex(frameIndex)
    , m_shape(shape)
{
}

void AddShapeCommand::redo()
{
    FrameAnnotations &frame = m_project->annotationsAt(m_frameIndex);
    m_insertedAt = frame.shapes().size();
    frame.addShape(m_shape);
    m_controller->notifyFrameChanged(m_frameIndex);
}

void AddShapeCommand::undo()
{
    if (m_insertedAt >= 0)
        m_project->annotationsAt(m_frameIndex).removeShapeAt(m_insertedAt);
    m_controller->notifyFrameChanged(m_frameIndex);
}

RemoveShapeCommand::RemoveShapeCommand(AnnotationController *controller, Project *project,
                                       int frameIndex, int shapeIndex)
    : QUndoCommand(QStringLiteral("Delete shape"))
    , m_controller(controller)
    , m_project(project)
    , m_frameIndex(frameIndex)
    , m_shapeIndex(shapeIndex)
{
    if (const AnnoShape *existing = project->annotationsAt(frameIndex).shapeAt(shapeIndex)) {
        m_shape = *existing;
        m_links = project->annotationsAt(frameIndex).links();
        m_valid = true;
        setText(QStringLiteral("Delete %1").arg(shapeTypeToString(m_shape.type())));
    }
}

void RemoveShapeCommand::redo()
{
    m_project->annotationsAt(m_frameIndex).removeShapeAt(m_shapeIndex);
    m_controller->notifyFrameChanged(m_frameIndex);
}

void RemoveShapeCommand::undo()
{
    m_project->annotationsAt(m_frameIndex).insertShape(m_shapeIndex, m_shape);
    m_project->annotationsAt(m_frameIndex).setLinks(m_links);
    m_controller->notifyFrameChanged(m_frameIndex);
}

ReplaceShapeCommand::ReplaceShapeCommand(AnnotationController *controller, Project *project,
                                         int frameIndex, int shapeIndex,
                                         const AnnoShape &before, const AnnoShape &after,
                                         const QString &text)
    : QUndoCommand(text)
    , m_controller(controller)
    , m_project(project)
    , m_frameIndex(frameIndex)
    , m_shapeIndex(shapeIndex)
    , m_before(before)
    , m_after(after)
{
}

void ReplaceShapeCommand::redo()
{
    m_project->annotationsAt(m_frameIndex).replaceShapeAt(m_shapeIndex, m_after);
    m_controller->notifyFrameChanged(m_frameIndex);
}

void ReplaceShapeCommand::undo()
{
    m_project->annotationsAt(m_frameIndex).replaceShapeAt(m_shapeIndex, m_before);
    m_controller->notifyFrameChanged(m_frameIndex);
}

SetMediaTextsCommand::SetMediaTextsCommand(AnnotationController *controller, Project *project,
                                           const MediaTexts &after, const QString &text)
    : QUndoCommand(text)
    , m_controller(controller)
    , m_project(project)
    , m_before(project->mediaTexts())
    , m_after(after)
{
}

void SetMediaTextsCommand::redo()
{
    m_project->setMediaTexts(m_after);
    m_controller->notifyMediaTextsChanged();
}

void SetMediaTextsCommand::undo()
{
    m_project->setMediaTexts(m_before);
    m_controller->notifyMediaTextsChanged();
}

SetFrameAnnotationsCommand::SetFrameAnnotationsCommand(AnnotationController *controller,
                                                       Project *project, int frameIndex,
                                                       const FrameAnnotations &before,
                                                       const FrameAnnotations &after,
                                                       const QString &text)
    : QUndoCommand(text)
    , m_controller(controller)
    , m_project(project)
    , m_frameIndex(frameIndex)
    , m_before(before)
    , m_after(after)
{
}

void SetFrameAnnotationsCommand::redo()
{
    m_project->setAnnotations(m_frameIndex, m_after);
    m_controller->notifyFrameChanged(m_frameIndex);
}

void SetFrameAnnotationsCommand::undo()
{
    m_project->setAnnotations(m_frameIndex, m_before);
    m_controller->notifyFrameChanged(m_frameIndex);
}

SetTrackKeyframeCommand::SetTrackKeyframeCommand(AnnotationController *controller, Project *project,
                                                 int trackId, int frameIndex,
                                                 const AnnoShape &shape, const QString &text)
    : QUndoCommand(text)
    , m_controller(controller)
    , m_project(project)
    , m_trackId(trackId)
    , m_frameIndex(frameIndex)
    , m_after(shape)
{
    const AnnoTrack *track = project->tracks().track(trackId);
    if (!track || frameIndex < 0)
        return;

    m_hadKeyframe = track->hasKeyframeAt(frameIndex);
    if (m_hadKeyframe)
        m_before = track->keyframes().value(frameIndex);
    // Flags survive a geometry edit, so nudging a box does not silently mark a hidden
    // object visible again. Hidden also between keyframes, where that holds from the one before.
    m_occluded = m_hadKeyframe ? m_before.occluded : track->isOccludedAt(frameIndex);
    m_valid = true;
}

void SetTrackKeyframeCommand::redo()
{
    AnnoTrack *track = m_project->tracks().track(m_trackId);
    if (!track)
        return;

    track->setKeyframe(m_frameIndex, m_after, m_hadKeyframe && m_before.outside, m_occluded);
    m_controller->notifyTracksChanged();
}

void SetTrackKeyframeCommand::undo()
{
    AnnoTrack *track = m_project->tracks().track(m_trackId);
    if (!track)
        return;

    if (m_hadKeyframe)
        track->setKeyframe(m_frameIndex, m_before.shape, m_before.outside, m_before.occluded);
    else
        track->removeKeyframe(m_frameIndex);
    m_controller->notifyTracksChanged();
}

ChangeKeyframesCommand::ChangeKeyframesCommand(AnnotationController *controller, Project *project, const Changes &changes, const QString &text)
    : QUndoCommand(text)
    , m_controller(controller)
    , m_project(project)
{
    for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
        const AnnoTrack *track = std::as_const(*project).tracks().track(it.key());
        if (!track)
            continue;
        for (auto one = it->cbegin(); one != it->cend(); ++one) {
            if (one.key() < 0 || (!one.value() && !track->hasKeyframeAt(one.key())))
                continue;
            m_after[it.key()].insert(one.key(), one.value());
            m_before[it.key()].insert(one.key(), track->hasKeyframeAt(one.key()) ? std::optional(track->keyframe(one.key())) : std::nullopt);
        }
    }
}

void ChangeKeyframesCommand::apply(const Changes &changes)
{
    for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
        AnnoTrack *track = m_project->tracks().track(it.key());
        if (!track)
            continue;
        for (auto one = it->cbegin(); one != it->cend(); ++one) {
            if (one.value())
                track->setKeyframe(one.key(), one.value()->shape, one.value()->outside, one.value()->occluded);
            else
                track->removeKeyframe(one.key());
        }
    }
    m_controller->notifyTracksChanged();
}

SetTrackCommand::SetTrackCommand(AnnotationController *controller, Project *project,
                                 int trackId, const AnnoTrack &after, const QString &text)
    : QUndoCommand(text)
    , m_controller(controller)
    , m_project(project)
    , m_trackId(trackId)
    , m_after(after)
{
    if (const AnnoTrack *existing = project->tracks().track(trackId)) {
        m_before = *existing;
        m_existedBefore = true;
    }
}

void SetTrackCommand::applyState(const AnnoTrack &track, bool existed)
{
    if (!existed || track.isEmpty())
        m_project->tracks().removeTrack(m_trackId);
    else
        m_project->tracks().insertTrack(track);

    m_controller->notifyTracksChanged();
}

void SetTrackCommand::redo()
{
    m_links.clear();
    const QMap<int, FrameAnnotations> &frames = std::as_const(*m_project).storedFrames();
    for (auto it = frames.lowerBound(m_before.firstFrame()); it != frames.constEnd() && it.key() <= m_before.lastFrame(); ++it) {
        if (!it->links().isEmpty() && !m_after.spans(it.key()))
            m_links.insert(it.key(), it->links());
    }
    const QList<int> linked = m_links.keys();
    for (int frame : linked) {
        if (!m_project->annotationsAt(frame).relink({{m_before.ref(), QString()}}))
            m_links.remove(frame);
    }
    applyState(m_after, true);
    for (auto it = m_links.constBegin(); it != m_links.constEnd(); ++it)
        m_controller->notifyFrameChanged(it.key());
}

void SetTrackCommand::undo()
{
    for (auto it = m_links.constBegin(); it != m_links.constEnd(); ++it)
        m_project->annotationsAt(it.key()).setLinks(it.value());
    applyState(m_before, m_existedBefore);
    for (auto it = m_links.constBegin(); it != m_links.constEnd(); ++it)
        m_controller->notifyFrameChanged(it.key());
}

RemoveLabelClassCommand::RemoveLabelClassCommand(AnnotationController *controller, Project *project,
                                                 int labelId, const QString &text)
    : QUndoCommand(text)
    , m_controller(controller)
    , m_project(project)
{
    const LabelClass *existing = project->labelSchema().findClass(labelId);
    if (!existing)
        return;

    m_class = *existing;
    m_index = project->labelSchema().classIndex(labelId);
    m_valid = true;
}

void RemoveLabelClassCommand::redo()
{
    m_project->labelSchema().removeClass(m_class.id);
    m_controller->notifyLabelSchemaChanged();
}

void RemoveLabelClassCommand::undo()
{
    m_project->labelSchema().insertClassAt(m_index, m_class);
    m_controller->notifyLabelSchemaChanged();
}

ChangeLabelClassCommand::ChangeLabelClassCommand(AnnotationController *controller, Project *project,
                                                 const LabelClass &before, const LabelClass &after,
                                                 const QString &text)
    : QUndoCommand(text)
    , m_controller(controller)
    , m_project(project)
    , m_before(before)
    , m_after(after)
{
}

void ChangeLabelClassCommand::redo()
{
    m_project->labelSchema().stepClass(m_before, m_after);
    m_controller->notifyLabelSchemaChanged();
}

void ChangeLabelClassCommand::undo()
{
    m_project->labelSchema().stepClass(m_after, m_before);
    m_controller->notifyLabelSchemaChanged();
}

namespace {

// As LabelSchema::afterStep(), with what images can have besides classes.
ImageClassSet afterStep(const ImageClassSet &now, const ImageClassSet &from, const ImageClassSet &to)
{
    ImageClassSet result = now;
    result.schema = now.schema.afterStep(from.schema, to.schema);
    if (from.onlyOne != to.onlyOne)
        result.onlyOne = to.onlyOne;
    if (now.fields == from.fields) {
        result.fields = to.fields;
        return result;
    }
    result.fields.removeIf([&](const ClassField &one) { return from.field(one.name) && !to.field(one.name); });
    for (const ClassField &wanted : to.fields) {
        const ClassField *was = from.field(wanted.name);
        if (was && *was == wanted)
            continue;
        const auto here = std::find_if(result.fields.begin(), result.fields.end(),
                                       [&wanted](const ClassField &one) { return one.name.compare(wanted.name, Qt::CaseInsensitive) == 0; });
        if (here != result.fields.end())
            *here = wanted;
        else
            result.fields.append(wanted);
    }
    return result;
}

} // namespace

ProjectStateCommand::ProjectStateCommand(AnnotationController *controller, Project *project,
                                         const ProjectAnnotationState &before,
                                         const ProjectAnnotationState &after,
                                         const QString &text)
    : QUndoCommand(text)
    , m_controller(controller)
    , m_project(project)
    , m_before(before)
    , m_after(after)
{
}

void ProjectStateCommand::redo()
{
    if (m_applied) {
        m_applied = false;
        return;
    }
    apply(m_before, m_after);
}

void ProjectStateCommand::undo()
{
    apply(m_after, m_before);
}

void ProjectStateCommand::apply(const ProjectAnnotationState &from, const ProjectAnnotationState &to)
{
    const ProjectAnnotationState now = m_project->annotationState();
    // Every frame either side touched may look different now.
    QList<int> frames = now.frames.keys();
    frames.append(to.frames.keys());

    ProjectAnnotationState state = to;
    state.schema = now.schema.afterStep(from.schema, to.schema);
    state.imageClasses = afterStep(now.imageClasses, from.imageClasses, to.imageClasses);
    if (from.wordings == to.wordings)
        state.wordings = now.wordings;
    m_project->restoreAnnotationState(state);
    // Exactly these, also the number that the next class exports with.
    m_project->setLabelSchema(state.schema);
    m_project->setImageClasses(state.imageClasses);

    m_controller->notifyLabelSchemaChanged();
    m_controller->notifyMediaTextsChanged();
    m_controller->notifyTracksChanged();
    std::sort(frames.begin(), frames.end());
    frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
    for (int frame : frames)
        m_controller->notifyFrameChanged(frame);
}
