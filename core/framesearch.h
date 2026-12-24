#ifndef FRAMESEARCH_H
#define FRAMESEARCH_H

#include "frameannotations.h"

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

// ---- checking what is done --------------------------------------------------------

// Whether some frame is marked done and not checked yet. Then those are what a review goes
// through; where nobody marks frames done, it is every frame with something on it. This is
// asked once, when a review begins: the last one that is checked must not change it.
bool hasDoneFrames(const Project &project);
// Whether a frame waits to be checked, by that choice. Shapes of tracks count too.
bool isWaitingForReview(const Project &project, int frame, bool onlyDone);
QVector<int> waitingForReview(const Project &project, bool onlyDone);
// The next one after `from`, and from the start again after the last; -1 when none waits.
int nextToReview(const Project &project, int from, bool onlyDone);
int nextWithStatus(const Project &project, int from, ReviewStatus status);

} // namespace FrameSearch

#endif // FRAMESEARCH_H
