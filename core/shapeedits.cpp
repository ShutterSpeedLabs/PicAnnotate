#include "shapeedits.h"

#include <QCoreApplication>
#include <QHash>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <limits>

namespace ShapeEdits {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("ShapeEdits", text);
}

double cross(const QPointF &a, const QPointF &b)
{
    return a.x() * b.y() - a.y() * b.x();
}

double length(const QPointF &p)
{
    return std::hypot(p.x(), p.y());
}

double areaOf(const Ring &ring)
{
    double twice = 0.0;
    for (qsizetype i = 0; i < ring.size(); ++i)
        twice += cross(ring.at(i), ring.at((i + 1) % ring.size()));
    return std::abs(twice) / 2.0;
}

double overlap(const QRectF &a, const QRectF &b)
{
    const QRectF both = a.intersected(b);
    const double shared = both.width() * both.height();
    const double all = a.width() * a.height() + b.width() * b.height() - shared;
    return all > 0.0 ? shared / all : 0.0;
}

// Where a line crosses an outline.
struct Crossing
{
    qsizetype part = 0;       // of the line
    double alongPart = 0.0;
    qsizetype edge = 0;       // of the outline
    double alongEdge = 0.0;
    QPointF place;
};

QVector<Crossing> crossings(const Ring &ring, const QVector<QPointF> &line)
{
    QVector<Crossing> found;
    for (qsizetype s = 0; s + 1 < line.size(); ++s) {
        const QPointF p = line.at(s);
        const QPointF r = line.at(s + 1) - p;
        for (qsizetype e = 0; e < ring.size(); ++e) {
            const QPointF q = ring.at(e);
            const QPointF d = ring.at((e + 1) % ring.size()) - q;
            const double turn = cross(r, d);
            if (std::abs(turn) < 1e-12)
                continue;
            const double t = cross(q - p, d) / turn;
            const double u = cross(q - p, r) / turn;
            // The end of one edge is the start of the next, and must not count twice.
            if (t >= 0.0 && t <= 1.0 && u >= 0.0 && u < 1.0)
                found.append({s, t, e, u, p + t * r});
        }
    }
    std::sort(found.begin(), found.end(), [](const Crossing &a, const Crossing &b) {
        return a.part != b.part ? a.part < b.part : a.alongPart < b.alongPart;
    });
    return found;
}

const AnnoShape *shapeOf(const ProjectAnnotationState &state, int frame, const QString &ref)
{
    const auto stored = state.frames.constFind(frame);
    return stored == state.frames.constEnd() ? nullptr : stored->shapeAt(stored->indexOfShapeId(ref));
}

int freeTrackId(const ProjectAnnotationState &state)
{
    int id = state.tracks.nextTrackId();
    for (const FrameAnnotations &frame : state.frames) {
        for (const AnnoShape &shape : frame.shapes())
            id = std::max(id, shape.trackId() + 1);
    }
    return id;
}

// Everything from `frame` on, with a keyframe at `frame` itself; the track keeps the rest,
// and ends where the other begins.
AnnoTrack takeFrom(AnnoTrack *track, int frame, int newId)
{
    AnnoTrack rest(newId, track->labelId(), track->type());
    rest.setLocked(track->isLocked());
    const std::optional<AnnoShape> here = track->shapeAt(frame);
    const std::optional<AnnoShape> before = track->shapeAt(frame - 1);
    const bool occluded = track->isOccludedAt(frame);
    const bool occludedBefore = track->isOccludedAt(frame - 1);
    if (here)
        rest.setKeyframe(frame, *here, false, occluded);
    for (int key : track->keyframeFrames()) {
        if (key < frame)
            continue;
        const TrackKeyframe one = track->keyframe(key);
        if (key > frame || !here)
            rest.setKeyframe(key, one.shape, one.outside, one.occluded);
    }
    track->truncateFrom(frame);
    if (before) {
        if (!track->hasKeyframeAt(frame - 1))
            track->setKeyframe(frame - 1, *before, false, occludedBefore);
    }
    return rest;
}

// The track goes on as `rest`; out of sight in between, when that begins later.
void goOnAs(AnnoTrack *track, const AnnoTrack &rest)
{
    const int last = track->lastFrame();
    if (last >= 0 && last + 1 < rest.firstFrame() && track->isLiveAt(last))
        track->setKeyframe(last + 1, track->keyframe(last).shape, true);
    for (int key : rest.keyframeFrames()) {
        const TrackKeyframe one = rest.keyframe(key);
        track->setKeyframe(key, one.shape, one.outside, one.occluded);
    }
}

} // namespace

std::optional<QPair<Ring, Ring>> cutRing(const Ring &ring, const QVector<QPointF> &line)
{
    if (ring.size() < 3 || line.size() < 2)
        return std::nullopt;
    const QVector<Crossing> found = crossings(ring, line);
    if (found.size() < 2)
        return std::nullopt;
    const Crossing in = found.at(0);
    const Crossing out = found.at(1);
    QVector<QPointF> inside{in.place};
    for (qsizetype i = in.part + 1; i <= out.part; ++i)
        inside.append(line.at(i));
    inside.append(out.place);

    // Round the outline from where the line leaves it to where it came in, and the other way.
    const auto round = [&ring](const Crossing &from, const Crossing &to) {
        Ring part;
        const qsizetype n = ring.size();
        qsizetype edge = from.edge;
        if (from.edge == to.edge && to.alongEdge >= from.alongEdge)
            return part;
        do {
            edge = (edge + 1) % n;
            part.append(ring.at(edge));
        } while (edge != to.edge);
        return part;
    };
    Ring first = inside;
    first += round(out, in);
    Ring second = inside;
    std::reverse(second.begin(), second.end());
    second += round(in, out);
    const auto clean = [](Ring *one) {
        Ring kept;
        for (const QPointF &p : std::as_const(*one)) {
            if (kept.isEmpty() || length(p - kept.last()) > 1e-6)
                kept.append(p);
        }
        while (kept.size() > 1 && length(kept.first() - kept.last()) <= 1e-6)
            kept.removeLast();
        *one = kept;
    };
    clean(&first);
    clean(&second);
    if (first.size() < 3 || second.size() < 3 || areaOf(first) < 1.0 || areaOf(second) < 1.0)
        return std::nullopt;
    return QPair<Ring, Ring>(first, second);
}

namespace {

struct Place
{
    qsizetype edge = 0;
    double along = 0.0;
    QPointF at;
    double away = std::numeric_limits<double>::infinity();
};

Place placeOn(const Ring &ring, bool closed, const QPointF &point)
{
    Place best;
    const qsizetype edges = closed && ring.size() > 2 ? ring.size() : ring.size() - 1;
    for (qsizetype e = 0; e < edges; ++e) {
        const QPointF a = ring.at(e);
        const QPointF d = ring.at((e + 1) % ring.size()) - a;
        const double square = d.x() * d.x() + d.y() * d.y();
        const double t = square > 0.0 ? std::clamp(((point.x() - a.x()) * d.x() + (point.y() - a.y()) * d.y()) / square, 0.0, 1.0) : 0.0;
        const QPointF at = a + t * d;
        const double away = length(point - at);
        if (away < best.away)
            best = {e, t, at, away};
    }
    return best;
}

double lengthOf(const QVector<QPointF> &line)
{
    double sum = 0.0;
    for (qsizetype i = 1; i < line.size(); ++i)
        sum += length(line.at(i) - line.at(i - 1));
    return sum;
}

} // namespace

QPointF nearestOn(const Ring &ring, bool closed, const QPointF &point, double *distance)
{
    const Place place = placeOn(ring, closed, point);
    if (distance)
        *distance = place.away;
    return place.at;
}

QVector<QPointF> along(const Ring &ring, bool closed, const QPointF &from, const QPointF &to)
{
    if (ring.size() < 2)
        return {from, to};
    const Place a = placeOn(ring, closed, from);
    const Place b = placeOn(ring, closed, to);
    const qsizetype n = ring.size();
    const auto onwards = [&](const Place &start, const Place &end) {
        QVector<QPointF> line{start.at};
        if (start.edge != end.edge || end.along < start.along) {
            qsizetype edge = start.edge;
            do {
                edge = (edge + 1) % n;
                line.append(ring.at(edge));
            } while (edge != end.edge);
        }
        line.append(end.at);
        return line;
    };
    const auto reversed = [](QVector<QPointF> line) {
        std::reverse(line.begin(), line.end());
        return line;
    };
    if (!closed || n < 3) {
        const bool forward = a.edge < b.edge || (a.edge == b.edge && a.along <= b.along);
        return forward ? onwards(a, b) : reversed(onwards(b, a));
    }
    const QVector<QPointF> one = onwards(a, b);
    const QVector<QPointF> other = reversed(onwards(b, a));
    return lengthOf(one) <= lengthOf(other) ? one : other;
}

void tieAnew(QVector<AnnoShape> *copies, const QVector<AnnoShape> &there)
{
    for (const char *name : {ShapeAttribute::kObjectGroup, kTogetherAttribute}) {
        const QLatin1String key(name);
        const auto tieOf = [key](const AnnoShape &shape) { return shape.attributes().value(key).toString(); };
        QSet<QString> taken;
        int free = 1;
        for (const AnnoShape &shape : there) {
            taken.insert(tieOf(shape));
            free = std::max(free, tieOf(shape).toInt() + 1);
        }
        for (const AnnoShape &copy : std::as_const(*copies))
            free = std::max(free, tieOf(copy).toInt() + 1);
        QHash<QString, int> anew;
        for (AnnoShape &copy : *copies) {
            const QString tie = tieOf(copy);
            if (tie.isEmpty() || !taken.contains(tie))
                continue;
            if (!anew.contains(tie))
                anew.insert(tie, free++);
            const int number = anew.value(tie);
            // Beside the one it was copied from, it is another object.
            copy.removeAttribute(QLatin1String(ShapeAttribute::kTrackOfPieces));
            copy.setAttribute(key, name == kTogetherAttribute ? QVariant(number) : QVariant(QString::number(number)));
        }
    }
}

int copyAhead(ProjectAnnotationState *state, int frame, const QStringList &refs, int count, int frameCount)
{
    int made = 0;
    QVector<AnnoShape> shapes;
    for (const QString &ref : refs) {
        if (const AnnoShape *shape = shapeOf(*state, frame, ref))
            shapes.append(*shape);
    }
    const bool tied = std::any_of(shapes.cbegin(), shapes.cend(), [](const AnnoShape &shape) {
        return shape.attributes().contains(QLatin1String(ShapeAttribute::kObjectGroup)) || shape.attributes().contains(QLatin1String(kTogetherAttribute));
    });
    const int step = count < 0 ? -1 : 1;
    for (int i = 1; i <= std::abs(count) && !shapes.isEmpty(); ++i) {
        const int target = frame + i * step;
        if (target < 0 || target >= frameCount)
            break;
        FrameAnnotations &there = state->frames[target];
        // What the copies meet there. Parts of the same object that an earlier copy left are not
        // among it: those that are added now join them.
        QVector<AnnoShape> strangers = there.shapes();
        if (tied) {
            for (const AnnoTrack &track : state->tracks.tracks()) {
                if (const std::optional<AnnoShape> shape = track.shapeAt(target))
                    strangers.append(*shape);
            }
        }
        QVector<AnnoShape> copies;
        for (const AnnoShape &shape : std::as_const(shapes)) {
            // Done twice, it should not lie there twice.
            const auto same = [&](const AnnoShape &one) {
                return one.labelId() == shape.labelId() && one.type() == shape.type() && one.points() == shape.points();
            };
            strangers.removeIf(same);
            if (std::any_of(there.shapes().begin(), there.shapes().end(), same) || std::any_of(copies.cbegin(), copies.cend(), same))
                continue;
            AnnoShape copy = shape;
            copy.setId(QUuid::createUuid().toString(QUuid::WithoutBraces));
            copies.append(copy);
        }
        tieAnew(&copies, strangers);
        for (const AnnoShape &copy : std::as_const(copies))
            there.addShape(copy);
        made += int(copies.size());
        if (there.status() == ReviewStatus::Unlabeled && there.hasContent())
            there.setStatus(ReviewStatus::InProgress);
    }
    return made;
}

int splitTrack(ProjectAnnotationState *state, int trackId, int frame, QString *why)
{
    AnnoTrack *track = state->tracks.track(trackId);
    if (!track || frame <= track->firstFrame() || frame > track->lastFrame()) {
        if (why)
            *why = tr("A track can only be cut in its middle: go to the first image that belongs to the second object.");
        return -1;
    }
    const int id = freeTrackId(*state);
    const AnnoTrack rest = takeFrom(track, frame, id);
    if (rest.isEmpty() || track->isEmpty()) {
        if (why)
            *why = tr("There is nothing on one of the two sides.");
        return -1;
    }
    state->relink({{track->ref(), rest.ref()}}, frame);
    state->tracks.insertTrack(rest);
    return id;
}

bool joinTracks(ProjectAnnotationState *state, int a, int b, QString *why)
{
    const auto refuse = [why](const QString &text) {
        if (why)
            *why = text;
        return false;
    };
    AnnoTrack *first = state->tracks.track(a);
    AnnoTrack *second = state->tracks.track(b);
    if (!first || !second || a == b)
        return refuse(tr("Choose two tracks."));
    if (second->firstFrame() < first->firstFrame())
        std::swap(first, second);
    if (first->type() != second->type())
        return refuse(tr("The one is a %1 and the other a %2.").arg(shapeTypeToString(first->type()), shapeTypeToString(second->type())));
    // A track that has ended may still have its last keyframe where the other begins.
    for (int frame = second->firstFrame(); frame <= first->lastFrame(); ++frame) {
        if (first->isLiveAt(frame) && second->isLiveAt(frame)) {
            return refuse(tr("Both are there on image %1, so they are two objects. Cut one of them there first.").arg(frame + 1));
        }
    }
    // Each may be there again after the other, so only what the other shows takes its place.
    AnnoTrack joined(first->id(), first->labelId(), first->type());
    joined.setLocked(first->isLocked());
    const QPair<const AnnoTrack *, const AnnoTrack *> ways[] = {{first, second}, {second, first}};
    for (const auto &[one, other] : ways) {
        for (int key : one->keyframeFrames()) {
            const TrackKeyframe here = one->keyframe(key);
            if (!here.outside)
                joined.setKeyframe(key, here.shape, false, here.occluded);
        }
    }
    const int end = joined.lastFrame();
    for (const auto &[one, other] : ways) {
        for (int key : one->keyframeFrames()) {
            const TrackKeyframe here = one->keyframe(key);
            if (here.outside && !other->isLiveAt(key) && (!joined.hasKeyframeAt(key) || one->isLiveAt(key - 1)))
                joined.setKeyframe(key, here.shape, true, here.occluded);
        }
        for (const QPair<int, int> &run : one->liveRuns()) {
            const int last = run.second - 1;
            const std::optional<AnnoShape> shape = one->shapeAt(last);
            if (!shape)
                continue;
            // Where the other goes on directly, it must not be drawn towards that one's place.
            if (other->isLiveAt(run.second) && !joined.hasKeyframeAt(last))
                joined.setKeyframe(last, *shape, false, one->isOccludedAt(last));
            // Else it is out of sight until one of them is there again.
            else if (last < end && !joined.hasKeyframeAt(run.second))
                joined.setKeyframe(run.second, *shape, true);
        }
    }
    const int gone = second->id();
    state->relink({{second->ref(), joined.ref()}});
    state->tracks.insertTrack(joined);
    state->tracks.removeTrack(gone);
    return true;
}

bool swapTracks(ProjectAnnotationState *state, int a, int b, int frame, QString *why)
{
    AnnoTrack *first = state->tracks.track(a);
    AnnoTrack *second = state->tracks.track(b);
    if (!first || !second || a == b) {
        if (why)
            *why = tr("Choose two tracks.");
        return false;
    }
    if (first->type() != second->type()) {
        if (why)
            *why = tr("The one is a %1 and the other a %2.").arg(shapeTypeToString(first->type()), shapeTypeToString(second->type()));
        return false;
    }
    if (frame > first->lastFrame() && frame > second->lastFrame()) {
        if (why)
            *why = tr("Both tracks end before this image.");
        return false;
    }
    const AnnoTrack restOfFirst = takeFrom(first, frame, b);
    const AnnoTrack restOfSecond = takeFrom(second, frame, a);
    goOnAs(first, restOfSecond);
    goOnAs(second, restOfFirst);
    state->relink({{first->ref(), second->ref()}, {second->ref(), first->ref()}}, frame);
    if (first->isEmpty())
        state->tracks.removeTrack(a);
    if (second->isEmpty())
        state->tracks.removeTrack(b);
    return true;
}

int gather(ProjectAnnotationState *state, const QVector<QPair<int, QString>> &shapes, QString *why)
{
    const auto refuse = [why](const QString &text) {
        if (why)
            *why = text;
        return -1;
    };
    QMap<int, AnnoShape> byFrame;
    for (const auto &[frame, ref] : shapes) {
        const AnnoShape *shape = shapeOf(*state, frame, ref);
        if (!shape)
            continue;
        if (byFrame.contains(frame))
            return refuse(tr("There are two shapes of image %1 among them; a track shows one object.").arg(frame + 1));
        byFrame.insert(frame, *shape);
    }
    if (byFrame.size() < 2)
        return refuse(tr("A track needs the same object on two images at least."));
    const AnnoShape &first = byFrame.first();
    AnnoTrack track(freeTrackId(*state), first.labelId(), first.type());
    int before = -1;
    for (auto it = byFrame.constBegin(); it != byFrame.constEnd(); ++it) {
        if (it->type() != first.type())
            return refuse(tr("Shapes of different kinds cannot be one track."));
        // It was not seen in between, rather than having moved evenly.
        if (before >= 0 && it.key() - before > 10)
            track.setKeyframe(before + 1, byFrame.value(before), true);
        track.setKeyframe(it.key(), it.value(), false, it->attributes().value(QLatin1String(kOccludedAttribute)).toBool());
        before = it.key();
    }
    for (const auto &[frame, ref] : shapes) {
        const auto stored = state->frames.find(frame);
        if (stored != state->frames.end())
            stored->removeShapeAt(stored->indexOfShapeId(ref));
    }
    state->tracks.insertTrack(track);
    return track.id();
}

QVector<QPair<int, QString>> following(const ProjectAnnotationState &state, int frame, const QString &ref, int frameCount, int mostGap)
{
    QVector<QPair<int, QString>> chain;
    const AnnoShape *last = shapeOf(state, frame, ref);
    if (!last)
        return chain;
    chain.append({frame, ref});
    int gap = 0;
    for (int next = frame + 1; next < frameCount && gap <= mostGap; ++next) {
        const AnnoShape *best = nullptr;
        double most = 0.1;
        const auto stored = state.frames.constFind(next);
        if (stored != state.frames.constEnd()) {
            for (const AnnoShape &shape : stored->shapes()) {
                const double shared = overlap(shape.boundingRect(), last->boundingRect());
                if (shape.labelId() == last->labelId() && shape.type() == last->type() && shared > most) {
                    most = shared;
                    best = &shape;
                }
            }
        }
        if (!best) {
            ++gap;
            continue;
        }
        gap = 0;
        chain.append({next, best->id()});
        last = best;
    }
    return chain;
}

namespace {

// Every shape on a frame that is named, also those of tracks, which keep it on all of
// their keyframes.
void setAttribute(ProjectAnnotationState *state, int frame, const QStringList &refs, const char *name, const QVariant &value)
{
    const auto changed = [&](AnnoShape shape) {
        QVariantMap attributes = shape.attributes();
        if (value.isValid())
            attributes.insert(QLatin1String(name), value);
        else
            attributes.remove(QLatin1String(name));
        shape.setAttributes(attributes);
        return shape;
    };
    for (const QString &ref : refs) {
        if (ref.startsWith(QLatin1String("track:"))) {
            AnnoTrack *track = state->tracks.track(ref.mid(6).toInt());
            if (!track)
                continue;
            for (int key : track->keyframeFrames()) {
                const TrackKeyframe one = track->keyframe(key);
                track->setKeyframe(key, changed(one.shape), one.outside, one.occluded);
            }
        } else if (const auto stored = state->frames.find(frame); stored != state->frames.end()) {
            const int index = stored->indexOfShapeId(ref);
            if (index >= 0)
                stored->replaceShapeAt(index, changed(stored->shapes().at(index)));
        }
    }
}

} // namespace

int group(ProjectAnnotationState *state, int frame, const QStringList &refs)
{
    // Free on this frame and on every track, as tracks take theirs along.
    int number = 1;
    const auto see = [&number](const AnnoShape &shape) {
        number = std::max(number, shape.attributes().value(QLatin1String(kTogetherAttribute)).toInt() + 1);
    };
    const QVector<AnnoShape> here = state->frames.value(frame).shapes();
    for (const AnnoShape &shape : here)
        see(shape);
    for (const AnnoTrack &track : state->tracks.tracks()) {
        for (int key : track.keyframeFrames())
            see(track.keyframe(key).shape);
    }
    setAttribute(state, frame, refs, kTogetherAttribute, number);
    return number;
}

void ungroup(ProjectAnnotationState *state, int frame, const QStringList &refs)
{
    setAttribute(state, frame, refs, kTogetherAttribute, QVariant());
}

} // namespace ShapeEdits
