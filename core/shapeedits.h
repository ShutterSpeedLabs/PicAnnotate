#ifndef SHAPEEDITS_H
#define SHAPEEDITS_H

#include "annoshape.h"
#include "project.h"

#include <QStringList>
#include <QVector>

#include <optional>

// Changes to shapes and tracks that are more than moving points. They work on a copy of
// the project's state, which the caller makes one step to undo; each says why it cannot
// be done when it cannot.
namespace ShapeEdits {

using Ring = QVector<QPointF>;

// An outline cut by a line that crosses it: what lies on its one side, and on the other.
// Nothing when the line does not go through it from one side to the other.
std::optional<QPair<Ring, Ring>> cutRing(const Ring &ring, const QVector<QPointF> &line);

// The line that follows an outline from one of its places to another, the shorter way
// round, both places included: for drawing beside a neighbour without a gap.
QVector<QPointF> along(const Ring &ring, bool closed, const QPointF &from, const QPointF &to);
// The place on an outline nearest to a point, and how far it is.
QPointF nearestOn(const Ring &ring, bool closed, const QPointF &point, double *distance);

// Copies are objects of their own: where the number that ties the parts of one of them together
// is used on its new image already (`there`: what that shows now), they get a free one.
void tieAnew(QVector<AnnoShape> *copies, const QVector<AnnoShape> &there);
// Copies shapes of `frame` (AnnoShape::ref()) to the `count` frames after it, or before it
// when `count` is negative. How many copies were made; tracks are left out, as they are
// there already.
int copyAhead(ProjectAnnotationState *state, int frame, const QStringList &refs, int count, int frameCount);

// ---- tracks -------------------------------------------------------------------------------

// What the track shows from `frame` on becomes a track of its own; its number, or -1.
int splitTrack(ProjectAnnotationState *state, int trackId, int frame, QString *why = nullptr);
// The later track goes on in the earlier one. Not where both are there at the same time.
bool joinTracks(ProjectAnnotationState *state, int a, int b, QString *why = nullptr);
// From `frame` on each goes on as the other: for two objects that passed each other.
bool swapTracks(ProjectAnnotationState *state, int a, int b, int frame, QString *why = nullptr);
// Shapes of single frames become one track; one shape on each frame. Its number, or -1.
int gather(ProjectAnnotationState *state, const QVector<QPair<int, QString>> &shapes, QString *why = nullptr);
// The shapes that go on from this one on the frames after it: of the same class, not on a
// track, each the one that overlaps the last the most.
QVector<QPair<int, QString>> following(const ProjectAnnotationState &state, int frame, const QString &ref, int frameCount, int mostGap = 3);

// ---- together --------------------------------------------------------------------------------

// Gives shapes of a frame a group number of their own, or takes it away.
int group(ProjectAnnotationState *state, int frame, const QStringList &refs);
void ungroup(ProjectAnnotationState *state, int frame, const QStringList &refs);

} // namespace ShapeEdits

#endif // SHAPEEDITS_H
