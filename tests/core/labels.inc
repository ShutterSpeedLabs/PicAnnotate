// Labels that must not be lost or appear by themselves: tracks that are cut, joined and
// swapped, undo, files with missing images, and the numbers of classes.
#include "core/annotationcommands.h"
#include "core/datasetchange.h"
#include "core/shapeedits.h"

namespace {

// Tracks in a state of their own, and where a track's box is on a frame: -1 when it is not there.
struct TrackBench
{
    ProjectAnnotationState state;

    static AnnoShape box(double x) { return AnnoShape::makeRect(QRectF(x, 50, 20, 20), 0); }
    AnnoTrack &add(int id, const QMap<int, double> &boxes)
    {
        AnnoTrack track(id, 0, ShapeType::Rect);
        for (auto it = boxes.constBegin(); it != boxes.constEnd(); ++it)
            track.setKeyframe(it.key(), box(it.value()));
        state.tracks.insertTrack(track);
        return *state.tracks.track(id);
    }
    double left(int id, int frame) const
    {
        const AnnoTrack *track = state.tracks.track(id);
        const std::optional<AnnoShape> shape = track ? track->shapeAt(frame) : std::nullopt;
        return shape ? shape->rect().left() : -1.0;
    }
    bool hidden(int id, int frame) const
    {
        const AnnoTrack *track = state.tracks.track(id);
        return track && track->isOccludedAt(frame);
    }
};

} // namespace

static void testJoinAndSwapWithGaps()
{
    std::printf("-- joining and swapping tracks that come and go\n");
    QString why;
    // One is there on 0-40 and 60-100, the other on 45-55: together they are all of it.
    TrackBench bench;
    bench.add(1, {{0, 0.0}, {40, 400.0}, {60, 600.0}, {100, 1000.0}});
    bench.state.tracks.track(1)->setKeyframe(41, TrackBench::box(410), true);
    bench.add(2, {{45, 450.0}, {55, 550.0}});
    CHECK(ShapeEdits::joinTracks(&bench.state, 2, 1, &why) && bench.state.tracks.trackCount() == 1);
    bool same = true;
    for (int f = 0; f <= 100; ++f) {
        const bool there = f <= 40 || (f >= 45 && f <= 55) || f >= 60;
        same = same && std::fabs(bench.left(1, f) - (there ? 10.0 * f : -1.0)) < 1e-6;
    }
    CHECK(same);

    // Where the second goes on at once, the last boxes of the first stay where they were.
    TrackBench direct;
    direct.add(1, {{0, 0.0}, {20, 0.0}});
    direct.state.tracks.track(1)->setOutside(20, true);
    direct.add(2, {{20, 300.0}, {30, 300.0}});
    CHECK(ShapeEdits::joinTracks(&direct.state, 1, 2, &why));
    CHECK(direct.left(1, 19) == 0.0 && direct.left(1, 10) == 0.0 && direct.left(1, 20) == 300.0 && direct.left(1, 30) == 300.0);

    // Swapped on a frame where the second has not come yet: nobody is there until it does.
    TrackBench swap;
    swap.add(1, {{0, 0.0}, {20, 200.0}});
    swap.add(2, {{30, 500.0}, {40, 500.0}});
    CHECK(ShapeEdits::swapTracks(&swap.state, 1, 2, 10, &why));
    CHECK(swap.left(1, 9) == 90.0 && swap.left(1, 10) == -1.0 && swap.left(1, 29) == -1.0 && swap.left(1, 30) == 500.0 && swap.left(1, 40) == 500.0);
    CHECK(swap.left(2, 9) == -1.0 && swap.left(2, 10) == 100.0 && swap.left(2, 20) == 200.0 && swap.left(2, 21) == -1.0);
    // And one that had ended long before stays away until it is there again.
    TrackBench ended;
    ended.add(1, {{0, 0.0}, {5, 50.0}});
    ended.add(2, {{0, 500.0}, {20, 500.0}});
    CHECK(ShapeEdits::swapTracks(&ended.state, 1, 2, 10, &why));
    CHECK(ended.left(1, 5) == 50.0 && ended.left(1, 6) == -1.0 && ended.left(1, 9) == -1.0 && ended.left(1, 10) == 500.0 && ended.left(2, 9) == 500.0
          && ended.left(2, 10) == -1.0);

    // Cut where it gets hidden, only the part from there on is.
    TrackBench cut;
    cut.add(1, {{0, 0.0}, {10, 100.0}, {20, 200.0}}).setOccluded(10, true);
    const int rest = ShapeEdits::splitTrack(&cut.state, 1, 10, &why);
    CHECK(rest > 0 && !cut.hidden(1, 9) && !cut.hidden(1, 5) && cut.hidden(rest, 10) && cut.hidden(rest, 15));
}
