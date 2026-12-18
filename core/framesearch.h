#ifndef FRAMESEARCH_H
#define FRAMESEARCH_H

#include <QVector>

class Project;

// Finding frames by what is on them, for navigation and the timeline.
namespace FrameSearch {

// The nearest frame after `from` (step +1) or before it (step -1) that has no
// shapes at all, own or tracked, and is not marked done. -1 when none.
int nextUnannotated(const Project &project, int from, int step);

// The nearest track keyframe after (step +1) or before (step -1) `from`, over
// every track. -1 when none.
int nextKeyframe(const Project &project, int from, int step);

// Frames with shapes of their own, ascending.
QVector<int> framesWithOwnShapes(const Project &project);

// Every track's keyframes, ascending, without duplicates.
QVector<int> allKeyframes(const Project &project);

} // namespace FrameSearch

#endif // FRAMESEARCH_H
