#ifndef TRACKTIMELINE_H
#define TRACKTIMELINE_H

#include "annoshape.h"

#include <QList>
#include <QMap>
#include <QString>

#include <optional>

class QJsonArray;
class QJsonObject;

// One annotated frame of a track. Frames between keyframes are interpolated on
// read, so a long shot needs only the frames where the object actually changed
// direction — the same model Label Studio's video `sequence` and CVAT's tracks
// use.
struct TrackKeyframe
{
    AnnoShape shape;

    // The object is absent from this frame until the next keyframe. This is how
    // a gap is expressed inside a track (the object left and came back) without
    // splitting it into two tracks.
    bool outside = false;

    // Present but hidden. Exported as visibility information rather than as an
    // absence.
    bool occluded = false;

    QJsonObject toJson() const;
    static TrackKeyframe fromJson(const QJsonObject &obj);
};

// A single tracked object across time.
//
// Liveness: a track exists on [firstFrame(), lastFrame()] only. It deliberately
// does not persist past its last keyframe — leaving a stale box on every
// remaining frame of a long video silently poisons an export.
class AnnoTrack
{
public:
    AnnoTrack() = default;
    AnnoTrack(int id, int labelId, ShapeType type);

    int id() const { return m_id; }
    // What its shapes are called on every frame: AnnoShape::ref().
    QString ref() const { return QStringLiteral("track:%1").arg(m_id); }

    int labelId() const { return m_labelId; }
    void setLabelId(int labelId);

    ShapeType type() const { return m_type; }

    // A locked track's shapes cannot be dragged or deleted on any frame.
    bool isLocked() const { return m_locked; }
    void setLocked(bool locked) { m_locked = locked; }

    const QMap<int, TrackKeyframe> &keyframes() const { return m_keyframes; }
    QList<int> keyframeFrames() const;
    int keyframeCount() const { return m_keyframes.size(); }

    bool isEmpty() const { return m_keyframes.isEmpty(); }
    bool hasKeyframeAt(int frame) const { return m_keyframes.contains(frame); }
    TrackKeyframe keyframe(int frame) const { return m_keyframes.value(frame); }
    int firstFrame() const;
    int lastFrame() const;
    bool spans(int frame) const;

    // Nearest keyframe at or before / strictly after `frame`, or -1.
    int keyframeAtOrBefore(int frame) const;
    int keyframeAfter(int frame) const;

    void setKeyframe(int frame, const AnnoShape &shape, bool outside = false, bool occluded = false);
    bool removeKeyframe(int frame);

    // Ends the track at `frame`: drops every keyframe from there on.
    void truncateFrom(int frame);

    bool setOutside(int frame, bool outside);
    bool setOccluded(int frame, bool occluded);
    // A person decided what this keyframe says: tracking does not write over it.
    bool setOwn(int frame);

    // Resolved geometry for a frame, interpolating between keyframes. Returns
    // nothing when the track is not live there (before it starts, after it ends,
    // or inside an `outside` gap).
    std::optional<AnnoShape> shapeAt(int frame) const;

    // Whether shapeAt(frame) would return a shape, without building it.
    bool isLiveAt(int frame) const;

    // Whether it is hidden there: that holds from a keyframe until the next, so a new
    // keyframe in between or after the last has to say it as well.
    bool isOccludedAt(int frame) const;

    // The frames the track is live on, as [first, end) runs in order. Computed
    // from the keyframes alone, so a track spanning 100k frames costs as much
    // as its keyframe count, not its length.
    QVector<QPair<int, int>> liveRuns() const;
    int liveFrameCount() const;

    QJsonObject toJson() const;
    static AnnoTrack fromJson(const QJsonObject &obj);

private:
    int m_id = -1;
    int m_labelId = -1;
    ShapeType m_type = ShapeType::Rect;
    bool m_locked = false;
    QMap<int, TrackKeyframe> m_keyframes;
};

class TrackTimeline
{
public:
    const QMap<int, AnnoTrack> &tracks() const { return m_tracks; }
    bool isEmpty() const { return m_tracks.isEmpty(); }
    int trackCount() const { return m_tracks.size(); }

    int createTrack(int labelId, ShapeType type);
    void insertTrack(const AnnoTrack &track);
    bool removeTrack(int trackId);
    void clear();

    AnnoTrack *track(int trackId);
    const AnnoTrack *track(int trackId) const;

    QList<int> trackIds() const;

    // Track ids live on the same frame that carries them, so a shape's trackId
    // must be unique across the whole project.
    int nextTrackId() const;
    // No new track gets this one: a track that is not here now has it.
    void reserveId(int trackId) { m_nextId = qMax(m_nextId, trackId + 1); }

    // Ids of tracks live on this frame, ascending — the order the resolver uses.
    QList<int> tracksOnFrame(int frame) const;

    // Every frame touched by any track, for exporters deciding what to write.
    QList<int> coveredFrames() const;

    // Sum over tracks of the frames each is live on.
    int liveShapeCount() const;

    QJsonArray toJson() const;
    static TrackTimeline fromJson(const QJsonArray &array);

private:
    QMap<int, AnnoTrack> m_tracks;
    int m_nextId = 0;
};

#endif // TRACKTIMELINE_H
