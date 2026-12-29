#ifndef ANNOTATIONCOMMANDS_H
#define ANNOTATIONCOMMANDS_H

#include "annoshape.h"
#include "frameannotations.h"
#include "labelclass.h"
#include "project.h"
#include "tracktimeline.h"

#include <QUndoCommand>

class AnnotationController;
class Project;

// The shape items emit their change signals once per gesture (on mouse release),
// so every command here is already one user action and none of them merge.

class AddShapeCommand : public QUndoCommand
{
public:
    AddShapeCommand(AnnotationController *controller, Project *project,
                    int frameIndex, const AnnoShape &shape);

    void undo() override;
    void redo() override;

private:
    AnnotationController *m_controller;
    Project *m_project;
    int m_frameIndex;
    AnnoShape m_shape;
    int m_insertedAt = -1;
};

class RemoveShapeCommand : public QUndoCommand
{
public:
    RemoveShapeCommand(AnnotationController *controller, Project *project,
                       int frameIndex, int shapeIndex);

    bool isValid() const { return m_valid; }

    void undo() override;
    void redo() override;

private:
    AnnotationController *m_controller;
    Project *m_project;
    int m_frameIndex;
    int m_shapeIndex;
    AnnoShape m_shape;
    QVector<ShapeLink> m_links;   // go with it, and come back with it
    bool m_valid = false;
};

class ReplaceShapeCommand : public QUndoCommand
{
public:
    ReplaceShapeCommand(AnnotationController *controller, Project *project,
                        int frameIndex, int shapeIndex,
                        const AnnoShape &before, const AnnoShape &after,
                        const QString &text);

    void undo() override;
    void redo() override;

private:
    AnnotationController *m_controller;
    Project *m_project;
    int m_frameIndex;
    int m_shapeIndex;
    AnnoShape m_before;
    AnnoShape m_after;
};

// Chats and timed events, all at once: there are few of them.
class SetMediaTextsCommand : public QUndoCommand
{
public:
    SetMediaTextsCommand(AnnotationController *controller, Project *project, const MediaTexts &after,
                         const QString &text);

    void undo() override;
    void redo() override;

private:
    AnnotationController *m_controller;
    Project *m_project;
    MediaTexts m_before;
    MediaTexts m_after;
};

// Whole-frame swap: used for "clear frame" and for importers that replace a
// frame's contents wholesale.
class SetFrameAnnotationsCommand : public QUndoCommand
{
public:
    SetFrameAnnotationsCommand(AnnotationController *controller, Project *project,
                               int frameIndex, const FrameAnnotations &before,
                               const FrameAnnotations &after, const QString &text);

    void undo() override;
    void redo() override;

private:
    AnnotationController *m_controller;
    Project *m_project;
    int m_frameIndex;
    FrameAnnotations m_before;
    FrameAnnotations m_after;
};

// Sets one keyframe, storing only that keyframe rather than the whole track.
//
// This is the command a tracking run pushes once per frame. A whole-track
// snapshot would make a 500-frame run cost on the order of n^2 keyframe copies,
// since each command would carry a copy of an ever-growing track.
class SetTrackKeyframeCommand : public QUndoCommand
{
public:
    SetTrackKeyframeCommand(AnnotationController *controller, Project *project,
                            int trackId, int frameIndex, const AnnoShape &shape,
                            const QString &text);

    bool isValid() const { return m_valid; }

    void undo() override;
    void redo() override;

private:
    AnnotationController *m_controller;
    Project *m_project;
    int m_trackId;
    int m_frameIndex;
    AnnoShape m_after;
    TrackKeyframe m_before;
    bool m_hadKeyframe = false;
    bool m_occluded = false;
    bool m_valid = false;
};

// Keyframes of several tracks at once, as a run writes them for every frame. Only what changes is
// kept: a snapshot of whole tracks for each of ten thousand frames would fill the memory.
class ChangeKeyframesCommand : public QUndoCommand
{
public:
    using Changes = QMap<int, QMap<int, std::optional<TrackKeyframe>>>;   // track -> frame

    ChangeKeyframesCommand(AnnotationController *controller, Project *project, const Changes &changes, const QString &text);

    bool isValid() const { return !m_after.isEmpty(); }

    void undo() override { apply(m_before); }
    void redo() override { apply(m_after); }

private:
    void apply(const Changes &changes);

    AnnotationController *m_controller;
    Project *m_project;
    Changes m_before, m_after;
};

// Whole-track swap, for the infrequent structural edits — delete a keyframe,
// truncate, toggle outside/occluded, relabel, delete the track. These are single
// user actions rather than loops, so snapshotting the track keeps undo trivially
// correct without the memory cost mattering.
class SetTrackCommand : public QUndoCommand
{
public:
    SetTrackCommand(AnnotationController *controller, Project *project,
                    int trackId, const AnnoTrack &after, const QString &text);

    void undo() override;
    void redo() override;

private:
    void applyState(const AnnoTrack &track, bool existed);

    AnnotationController *m_controller;
    Project *m_project;
    int m_trackId;
    AnnoTrack m_before;
    AnnoTrack m_after;
    bool m_existedBefore = false;
    // Of the frames that it is no longer on: a link with one end means nothing.
    QMap<int, QVector<ShapeLink>> m_links;
};

// Removes a label class from the schema, remembering its position so undo puts it
// back in the same slot. Shapes and tracks using the class are removed by separate
// commands in the same macro, so this one only touches the schema.
class RemoveLabelClassCommand : public QUndoCommand
{
public:
    RemoveLabelClassCommand(AnnotationController *controller, Project *project,
                            int labelId, const QString &text);

    bool isValid() const { return m_valid; }

    void undo() override;
    void redo() override;

private:
    AnnotationController *m_controller;
    Project *m_project;
    LabelClass m_class;
    int m_index = -1;
    bool m_valid = false;
};

// Edits a class: its name, colour, shapes, fields and the like. Only what the edit
// changed is taken back, as classes are also changed without a step of their own.
class ChangeLabelClassCommand : public QUndoCommand
{
public:
    ChangeLabelClassCommand(AnnotationController *controller, Project *project,
                            const LabelClass &before, const LabelClass &after, const QString &text);

    void undo() override;
    void redo() override;

private:
    AnnotationController *m_controller;
    Project *m_project;
    LabelClass m_before;
    LabelClass m_after;
};

// Swaps the whole annotation state of the project. Used for bulk changes made
// outside the other commands (a dataset import merged into the open source), so
// they are still one undo step. The change has already been made when the
// command is pushed, so the first redo() is a no-op.
// Classes and wordings are also edited without a step of their own. Of those it
// only takes back what it changed itself: a class made since then stays, as
// later steps put shapes of it back.
class ProjectStateCommand : public QUndoCommand
{
public:
    ProjectStateCommand(AnnotationController *controller, Project *project,
                        const ProjectAnnotationState &before,
                        const ProjectAnnotationState &after, const QString &text);

    void undo() override;
    void redo() override;

private:
    void apply(const ProjectAnnotationState &from, const ProjectAnnotationState &to);

    AnnotationController *m_controller;
    Project *m_project;
    ProjectAnnotationState m_before;
    ProjectAnnotationState m_after;
    bool m_applied = true;
};

#endif // ANNOTATIONCOMMANDS_H
