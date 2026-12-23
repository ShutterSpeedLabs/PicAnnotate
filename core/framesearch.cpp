#include "framesearch.h"

#include "project.h"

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
            || annotations.hasContent())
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

bool usesDone(const Project &project)
{
    for (const FrameAnnotations &frame : project.storedFrames()) {
        if (frame.isDone())
            return true;
    }
    return false;
}

bool waits(const Project &project, int frame, const FrameAnnotations &annotations, bool withDone)
{
    if (withDone)
        return annotations.status() == ReviewStatus::Completed;
    return annotations.status() != ReviewStatus::NeedsFix && annotations.status() != ReviewStatus::Skipped
           && (annotations.hasContent() || !project.tracks().tracksOnFrame(frame).isEmpty());
}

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

bool isWaitingForReview(const Project &project, int frame)
{
    return frame >= 0 && waits(project, frame, project.annotationsAt(frame), usesDone(project));
}

QVector<int> waitingForReview(const Project &project)
{
    QVector<int> waiting;
    const bool withDone = usesDone(project);
    const QMap<int, FrameAnnotations> &stored = project.storedFrames();
    for (auto it = stored.begin(); it != stored.end(); ++it) {
        if (waits(project, it.key(), it.value(), withDone))
            waiting.append(it.key());
    }
    return waiting;
}

int nextToReview(const Project &project, int from)
{
    return after(waitingForReview(project), from);
}

int nextWithStatus(const Project &project, int from, ReviewStatus status)
{
    const QList<int> frames = project.framesWithStatus(status);
    return after(QVector<int>(frames.begin(), frames.end()), from);
}

} // namespace FrameSearch
