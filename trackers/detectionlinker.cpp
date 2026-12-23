#include "detectionlinker.h"

#include <QHash>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace {

using DetectionLinker::Box;

double overlap(const QRectF &a, const QRectF &b)
{
    const double w = std::min(a.right(), b.right()) - std::max(a.left(), b.left());
    const double h = std::min(a.bottom(), b.bottom()) - std::max(a.top(), b.top());
    if (w <= 0.0 || h <= 0.0)
        return 0.0;
    return w * h / (a.width() * a.height() + b.width() * b.height() - w * h);
}

// Where something is and how fast it moves, from uncertain measurements: a Kalman
// filter of one coordinate.
struct Coordinate
{
    double at = 0.0, speed = 0.0;
    double pp = 0.0, ps = 0.0, ss = 0.0;   // uncertainty of place, both, speed

    void begin(double value, double size)
    {
        at = value;
        pp = std::pow(size / 10.0, 2);
        ss = std::pow(size / 16.0, 2);
    }
    void predict(double size)
    {
        at += speed;
        pp += 2.0 * ps + ss + std::pow(size / 20.0, 2);
        ps += ss;
        ss += std::pow(size / 160.0, 2);
    }
    void correct(double value, double noise)
    {
        const double total = pp + noise * noise;
        const double gainAt = pp / total, gainSpeed = ps / total, off = value - at;
        at += gainAt * off;
        speed += gainSpeed * off;
        ss -= gainSpeed * ps;
        ps -= gainAt * ps;
        pp -= gainAt * pp;
    }
};

// Middle and size of a box, each followed on its own.
struct Motion
{
    std::array<Coordinate, 4> values;

    static std::array<double, 4> parts(const QRectF &r) { return {r.center().x(), r.center().y(), r.width(), r.height()}; }
    static double scale(const QRectF &r) { return std::max(4.0, std::sqrt(r.width() * r.height())); }
    void begin(const QRectF &r)
    {
        const auto p = parts(r);
        for (int i = 0; i < 4; ++i)
            values[size_t(i)].begin(p[size_t(i)], scale(r));
    }
    void predict()
    {
        const double size = scale(rect());
        for (Coordinate &value : values)
            value.predict(size);
    }
    void correct(const QRectF &r, float score)
    {
        // An unsure box says less about where the object is.
        const double noise = scale(r) / 20.0 * (1.0 + 2.0 * (1.0 - std::clamp(double(score), 0.0, 1.0)));
        const auto p = parts(r);
        for (int i = 0; i < 4; ++i)
            values[size_t(i)].correct(p[size_t(i)], noise);
    }
    QRectF rect() const
    {
        const double w = std::max(1.0, values[2].at), h = std::max(1.0, values[3].at);
        return QRectF(values[0].at - w / 2.0, values[1].at - h / 2.0, w, h);
    }
};

struct Track
{
    Motion motion;
    QVector<DetectionLinker::Step> steps;
    QHash<QString, double> votes;
    int missing = 0;      // frames since its last box
    bool confirmed = false;

    QString className() const
    {
        QString best;
        double most = -1.0;
        for (auto it = votes.cbegin(); it != votes.cend(); ++it) {
            if (it.value() > most || (it.value() == most && it.key() < best)) {
                most = it.value();
                best = it.key();
            }
        }
        return best;
    }
};

} // namespace

QVector<QPair<int, int>> DetectionLinker::assign(const QVector<QVector<double>> &costs, double most)
{
    QVector<QPair<int, int>> pairs;
    const int rows = int(costs.size()), columns = rows ? int(costs.first().size()) : 0;
    if (columns == 0)
        return pairs;
    // The Hungarian method with potentials, on a square of which the part outside the
    // table costs as much as not pairing at all.
    const int n = std::max(rows, columns);
    const auto cost = [&](int r, int c) { return r < rows && c < columns ? std::min(costs.at(r).at(c), most) : most; };
    constexpr double kInfinite = std::numeric_limits<double>::infinity();
    std::vector<double> u(size_t(n) + 1, 0.0), v(size_t(n) + 1, 0.0);
    std::vector<int> row(size_t(n) + 1, 0), way(size_t(n) + 1, 0);
    for (int r = 1; r <= n; ++r) {
        row[0] = r;
        int column = 0;
        std::vector<double> least(size_t(n) + 1, kInfinite);
        std::vector<char> used(size_t(n) + 1, 0);
        do {
            used[size_t(column)] = 1;
            const int current = row[size_t(column)];
            double delta = kInfinite;
            int next = 0;
            for (int c = 1; c <= n; ++c) {
                if (used[size_t(c)])
                    continue;
                const double reduced = cost(current - 1, c - 1) - u[size_t(current)] - v[size_t(c)];
                if (reduced < least[size_t(c)]) {
                    least[size_t(c)] = reduced;
                    way[size_t(c)] = column;
                }
                if (least[size_t(c)] < delta) {
                    delta = least[size_t(c)];
                    next = c;
                }
            }
            for (int c = 0; c <= n; ++c) {
                if (used[size_t(c)]) {
                    u[size_t(row[size_t(c)])] += delta;
                    v[size_t(c)] -= delta;
                } else {
                    least[size_t(c)] -= delta;
                }
            }
            column = next;
        } while (row[size_t(column)] != 0);
        do {
            const int before = way[size_t(column)];
            row[size_t(column)] = row[size_t(before)];
            column = before;
        } while (column != 0);
    }
    for (int c = 1; c <= columns; ++c) {
        const int r = row[size_t(c)];
        if (r >= 1 && r <= rows && costs.at(r - 1).at(c - 1) < most)
            pairs.append({r - 1, c - 1});
    }
    std::sort(pairs.begin(), pairs.end());
    return pairs;
}

QVector<DetectionLinker::Object> DetectionLinker::link(const QMap<int, QVector<Box>> &frames, const Options &options)
{
    QVector<Track> living, done;
    QMap<int, QVector<char>> taken;   // by frame: which boxes belong to an object
    for (auto it = frames.cbegin(); it != frames.cend(); ++it)
        taken.insert(it.key(), QVector<char>(it->size(), 0));
    if (frames.isEmpty())
        return {};

    const auto addTo = [&](Track &track, int frame, int index) {
        const Box &box = frames.value(frame).at(index);
        track.motion.correct(box.rect, box.score);
        track.steps.append({frame, box.rect, box.score});
        track.votes[box.className] += box.score;
        track.missing = 0;
        taken[frame][index] = 1;
    };

    const int first = frames.firstKey(), last = frames.lastKey();
    for (int frame = first; frame <= last; ++frame) {
        const QVector<Box> boxes = frames.value(frame);
        for (Track &track : living) {
            track.motion.predict();
            ++track.missing;
        }
        // Pairs the given tracks with the boxes of a range of scores that are left.
        const auto pair = [&](const QVector<int> &tracks, float from, float to, double leastOverlap, bool weighScore) {
            QVector<int> free;
            for (int i = 0; i < boxes.size(); ++i) {
                if (!taken.value(frame).at(i) && boxes.at(i).score >= from && boxes.at(i).score < to)
                    free.append(i);
            }
            if (tracks.isEmpty() || free.isEmpty())
                return;
            QVector<QVector<double>> costs(tracks.size(), QVector<double>(free.size()));
            for (int t = 0; t < tracks.size(); ++t) {
                const Track &track = living.at(tracks.at(t));
                const QRectF expected = track.motion.rect();
                const QString name = track.className();
                for (int b = 0; b < free.size(); ++b) {
                    const Box &box = boxes.at(free.at(b));
                    double fits = overlap(expected, box.rect);
                    // Detectors waver between car and truck; between car and person not.
                    // Another class may continue an object, but the same one is preferred.
                    if (box.className != name)
                        fits *= 0.7;
                    costs[t][b] = fits < leastOverlap ? 2.0 : 1.0 - (weighScore ? fits * (0.5 + 0.5 * box.score) : fits);
                }
            }
            for (const auto &[t, b] : assign(costs, 1.0))
                addTo(living[tracks.at(t)], frame, free.at(b));
        };
        QVector<int> confirmed, lately, fresh;
        for (int i = 0; i < living.size(); ++i)
            (living.at(i).confirmed ? confirmed : fresh).append(i);
        pair(confirmed, options.sure, 2.0f, 0.2, true);
        for (int i : confirmed) {
            if (living.at(i).missing == 1)   // seen on the frame before, and not on this one yet
                lately.append(i);
        }
        pair(lately, options.unsure, options.sure, 0.45, false);
        pair(fresh, options.sure, 2.0f, 0.3, true);

        for (int i = int(living.size()) - 1; i >= 0; --i) {
            Track &track = living[i];
            if (!track.confirmed && track.missing == 0)
                track.confirmed = true;   // its second box
            if (track.confirmed ? track.missing > options.patience : track.missing > 0) {
                if (track.confirmed)
                    done.append(track);
                living.removeAt(i);
            }
        }
        for (int i = 0; i < boxes.size(); ++i) {
            if (taken.value(frame).at(i) || boxes.at(i).score < options.beginning)
                continue;
            Track track;
            track.motion.begin(boxes.at(i).rect);
            addTo(track, frame, i);
            living.append(track);
        }
    }
    done += living;

    // Back in time from its first sure box: what comes closer is unsure at first.
    std::sort(done.begin(), done.end(), [](const Track &a, const Track &b) { return a.steps.first().frame < b.steps.first().frame; });
    for (Track &track : done) {
        if (track.steps.size() < 2)
            continue;
        Motion back;
        const int from = std::min(int(track.steps.size()) - 1, 9);
        back.begin(track.steps.at(from).rect);
        for (int s = from - 1, frame = track.steps.at(from).frame - 1; s >= 0; --frame) {
            back.predict();
            if (track.steps.at(s).frame == frame) {
                back.correct(track.steps.at(s).rect, track.steps.at(s).score);
                --s;
            }
        }
        int missed = 0;
        for (int frame = track.steps.first().frame - 1; frame >= first && missed < 3; --frame) {
            back.predict();
            const QVector<Box> boxes = frames.value(frame);
            int best = -1;
            double most = 0.45;
            for (int i = 0; i < boxes.size(); ++i) {
                const double fits = overlap(back.rect(), boxes.at(i).rect);
                if (!taken.value(frame).at(i) && boxes.at(i).score >= options.unsure && fits > most) {
                    most = fits;
                    best = i;
                }
            }
            if (best < 0) {
                ++missed;
                continue;
            }
            missed = 0;
            back.correct(boxes.at(best).rect, boxes.at(best).score);
            track.steps.prepend({frame, boxes.at(best).rect, boxes.at(best).score});
            track.votes[boxes.at(best).className] += boxes.at(best).score;
            taken[frame][best] = 1;
        }
    }

    QVector<Object> objects;
    for (const Track &track : std::as_const(done)) {
        if (track.steps.size() < options.leastBoxes)
            continue;
        Object object;
        object.className = track.className();
        object.steps = track.steps;
        for (const Step &step : track.steps)
            object.score += step.score / float(track.steps.size());
        objects.append(object);
    }
    return objects;
}

QVector<DetectionLinker::Keyframe> DetectionLinker::keyframes(const Object &object, double tolerance, int longestGap)
{
    const auto sides = [](const QRectF &r) { return std::array<double, 4>{r.left(), r.top(), r.right(), r.bottom()}; };
    const int count = int(object.steps.size());

    // Each side on the straight line that fits it and its neighbours best.
    QVector<QRectF> smooth(count);
    for (int i = 0; i < count; ++i) {
        const int at = object.steps.at(i).frame;
        std::array<double, 4> value = sides(object.steps.at(i).rect);
        double n = 0, t = 0, tt = 0;
        std::array<double, 4> y{}, ty{};
        for (int k = std::max(0, i - 3); k <= std::min(count - 1, i + 3); ++k) {
            const double when = object.steps.at(k).frame - at;
            if (std::abs(when) > 3.0)
                continue;   // on the other side of a gap
            const double weight = std::max(0.05, double(object.steps.at(k).score));
            const auto side = sides(object.steps.at(k).rect);
            n += weight;
            t += weight * when;
            tt += weight * when * when;
            for (size_t s = 0; s < 4; ++s) {
                y[s] += weight * side[s];
                ty[s] += weight * when * side[s];
            }
        }
        const double spread = n * tt - t * t;
        if (spread > 1e-6) {
            for (size_t s = 0; s < 4; ++s)
                value[s] = (tt * y[s] - t * ty[s]) / spread;
        }
        smooth[i] = QRectF(QPointF(value[0], value[1]), QPointF(value[2], value[3])).normalized();
    }

    QVector<Keyframe> keys;
    // Between two gaps: the two ends, and in between where the line is furthest off.
    const auto cover = [&](int from, int to) {
        QVector<int> chosen{from, to};
        QVector<QPair<int, int>> open{{from, to}};
        while (!open.isEmpty()) {
            const auto [a, b] = open.takeLast();
            const auto start = sides(smooth.at(a)), end = sides(smooth.at(b));
            const double length = object.steps.at(b).frame - object.steps.at(a).frame;
            int worst = -1;
            double most = 1.0;
            for (int i = a + 1; i < b; ++i) {
                const double part = (object.steps.at(i).frame - object.steps.at(a).frame) / length;
                const auto here = sides(smooth.at(i));
                const double allowed = tolerance * std::sqrt(smooth.at(i).width() * smooth.at(i).height()) + 1.0;
                for (size_t s = 0; s < 4; ++s) {
                    const double off = std::abs(start[s] + (end[s] - start[s]) * part - here[s]) / allowed;
                    if (off > most) {
                        most = off;
                        worst = i;
                    }
                }
            }
            if (worst >= 0) {
                chosen.append(worst);
                open.append({a, worst});
                open.append({worst, b});
            }
        }
        std::sort(chosen.begin(), chosen.end());
        chosen.erase(std::unique(chosen.begin(), chosen.end()), chosen.end());
        for (int i : std::as_const(chosen))
            keys.append({object.steps.at(i).frame, smooth.at(i), false});
    };
    int from = 0;
    for (int i = 1; i <= count; ++i) {
        const bool gap = i < count && object.steps.at(i).frame - object.steps.at(i - 1).frame > longestGap;
        if (i < count && !gap)
            continue;
        cover(from, i - 1);
        if (gap)
            keys.append({object.steps.at(i - 1).frame + 1, smooth.at(i - 1), true});
        from = i;
    }
    return keys;
}
