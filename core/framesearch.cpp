#include "framesearch.h"

#include "project.h"

#include <QSet>

#include <algorithm>

namespace FrameSearch {

int nextUnannotated(const Project &project, int from, int step)
{
    if (step == 0)
        return -1;
    const int count = project.frameCount();
    for (int frame = from + step; frame >= 0 && frame < count; frame += step) {
        const FrameAnnotations &annotations = project.annotationsAt(frame);
        if (annotations.isDone() || annotations.boxesComplete()
            || annotations.hasContent() || annotations.isLeftOut())
            continue;
        if (project.tracks().tracksOnFrame(frame).isEmpty())
            return frame;
    }
    return -1;
}

QVector<int> allKeyframes(const Project &project)
{
    QVector<int> frames;
    for (const AnnoTrack &track : project.tracks().tracks()) {
        for (int frame : track.keyframeFrames())
            frames.append(frame);
    }
    std::sort(frames.begin(), frames.end());
    frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
    return frames;
}

int nextKeyframe(const Project &project, int from, int step)
{
    const QVector<int> frames = allKeyframes(project);
    if (step > 0) {
        const auto it = std::upper_bound(frames.begin(), frames.end(), from);
        return it == frames.end() ? -1 : *it;
    }
    if (step < 0) {
        const auto it = std::lower_bound(frames.begin(), frames.end(), from);
        return it == frames.begin() ? -1 : *(it - 1);
    }
    return -1;
}

QVector<int> framesWithOwnShapes(const Project &project)
{
    QVector<int> frames;
    const QMap<int, FrameAnnotations> &stored = project.storedFrames();
    for (auto it = stored.constBegin(); it != stored.constEnd(); ++it) {
        if (!it.value().shapes().isEmpty())
            frames.append(it.key());
    }
    return frames;   // QMap iterates in key order
}

namespace {

// The first of these after `from`, or the first of all.
int after(const QVector<int> &frames, int from)
{
    for (int frame : frames) {
        if (frame > from)
            return frame;
    }
    return frames.isEmpty() ? -1 : frames.first();
}

} // namespace

bool hasDoneFrames(const Project &project)
{
    const QMap<int, FrameAnnotations> &stored = project.storedFrames();
    return std::any_of(stored.begin(), stored.end(),
                       [](const FrameAnnotations &frame) { return frame.status() == ReviewStatus::Completed; });
}

bool isWaitingForReview(const Project &project, int frame, bool onlyDone)
{
    if (frame < 0)
        return false;
    const FrameAnnotations &annotations = project.annotationsAt(frame);
    if (annotations.isLeftOut())
        return false;
    switch (annotations.status()) {
    case ReviewStatus::Completed:
        return true;
    case ReviewStatus::Checked:
    case ReviewStatus::NeedsFix:
    case ReviewStatus::Skipped:
        return false;
    case ReviewStatus::Unlabeled:
    case ReviewStatus::InProgress:
        break;
    }
    return !onlyDone && (annotations.hasContent() || !project.tracks().tracksOnFrame(frame).isEmpty());
}

QVector<int> waitingForReview(const Project &project, bool onlyDone)
{
    QSet<int> frames;
    const QList<int> stored = project.storedFrames().keys();
    for (int frame : stored)
        frames.insert(frame);
    if (!onlyDone) {
        // Frames that show tracks only have nothing of their own stored.
        for (int frame : project.tracks().coveredFrames())
            frames.insert(frame);
    }
    QVector<int> waiting;
    for (int frame : std::as_const(frames)) {
        if (isWaitingForReview(project, frame, onlyDone))
            waiting.append(frame);
    }
    std::sort(waiting.begin(), waiting.end());
    return waiting;
}

int nextToReview(const Project &project, int from, bool onlyDone)
{
    return after(waitingForReview(project, onlyDone), from);
}

int nextWithStatus(const Project &project, int from, ReviewStatus status)
{
    const QList<int> frames = project.framesWithStatus(status);
    return after(QVector<int>(frames.begin(), frames.end()), from);
}

} // namespace FrameSearch
