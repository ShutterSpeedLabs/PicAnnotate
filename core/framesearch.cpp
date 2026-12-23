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
        if (annotations.status() == ReviewStatus::Completed || annotations.boxesComplete()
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

} // namespace FrameSearch
