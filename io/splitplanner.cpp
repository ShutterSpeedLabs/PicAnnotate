#include "splitplanner.h"

#include "datasetformat.h"

#include "../core/naturalorder.h"
#include "../core/project.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <random>

namespace {

// Positions in the list of exported frames.
using Group = QVector<int>;

// Images that follow each other: the frames of a video, or files that share a
// name up to a number at the end.
struct Series
{
    Group members;       // in order
    bool numbered = false;
};

// `photo` tells the changed copies of one photograph: the same number for each of them.
QVector<Series> findSeries(const QStringList &labels, const QStringList &paths, const SeriesRule &rule, QVector<int> *photo)
{
    QVector<Series> all;
    const int n = int(labels.size());
    photo->resize(n);
    std::iota(photo->begin(), photo->end(), 0);

    // The user has said which images belong together.
    if (rule.kind != SeriesRule::Kind::Automatic) {
        QHash<QString, int> known;
        QStringList order;
        for (int i = 0; i < n; ++i) {
            const SeriesRule::Place place = rule.placeOf(QDir::fromNativeSeparators(paths.at(i)));
            order.append(place.order);
            const auto at = known.constFind(place.series);
            if (at == known.constEnd()) {
                known.insert(place.series, int(all.size()));
                all.append({{i}, false});
            } else {
                all[at.value()].members.append(i);
            }
        }
        for (Series &series : all) {
            std::stable_sort(series.members.begin(), series.members.end(),
                             [&](int a, int b) { return NaturalOrder::compare(order.at(a), order.at(b)) < 0; });
            series.numbered = series.members.size() > 1;
        }
        return all;
    }

    static const QRegularExpression pattern(QStringLiteral("^(.*?)(\\d{1,18})$"));
    // "video-7cJxWPFM-frame-000289-AHgt2W4m", "frameIndex_120_2019-11-26_18.32.07": a number
    // that is said to be a frame's counts wherever it stands.
    static const QRegularExpression framed(
        QStringLiteral("^(.*(?:\\b|_)frame[-_ ]?(?:index|idx|number|num|nr|no|id)?[-_ ]?)(\\d{1,18})([-_. ].*)?$"),
        QRegularExpression::CaseInsensitiveOption);
    // Roboflow's name for a changed copy: the old name, its type, and letters by chance.
    static const QRegularExpression copy(QStringLiteral("_(?:jpe?g|png|bmp|webp|tiff?|gif|heic|avif)\\.rf\\.[0-9a-z]+$"),
                                         QRegularExpression::CaseInsensitiveOption);
    QHash<QString, int> byPrefix;
    QHash<QString, int> firstCopy;
    QHash<int, int> seriesOf;           // of a photograph without a number
    QHash<int, qlonglong> numbers;
    // What follows the number names the video when frames have it in common, as a date does.
    // Letters by chance, others for each frame, say nothing.
    QHash<QString, int> endings;
    const auto endingOf = [](const QFileInfo &info, const QString &rest) { return info.path() + QLatin1Char('/') + rest.toLower(); };
    for (const QString &label : labels) {
        const QFileInfo info(label);
        if (const QRegularExpressionMatch match = framed.match(info.completeBaseName()); match.hasMatch() && !match.captured(3).isEmpty())
            ++endings[endingOf(info, match.captured(3))];
    }
    for (int i = 0; i < n; ++i) {
        const QFileInfo info(labels.at(i));
        QString name = info.completeBaseName();
        if (const QRegularExpressionMatch made = copy.match(name); made.hasMatch()) {
            name.truncate(made.capturedStart());
            const QString key = info.path() + QLatin1Char('/') + name.toLower();
            if (!firstCopy.contains(key))
                firstCopy.insert(key, i);
            (*photo)[i] = firstCopy.value(key);
        }
        QRegularExpressionMatch match = framed.match(name);
        QString ending;
        if (match.hasMatch()) {
            if (const QString rest = match.captured(3); endings.value(endingOf(info, rest)) > 1)
                ending = QLatin1Char('*') + rest.toLower();
        } else {
            match = pattern.match(name);
        }
        if (!match.hasMatch()) {
            const int first = photo->at(i);
            if (first == i) {
                seriesOf.insert(i, int(all.size()));
                all.append({{i}, false});
            } else {
                all[seriesOf.value(first)].members.append(i);
            }
            continue;
        }
        numbers.insert(i, match.captured(2).toLongLong());
        const QString prefix = info.path() + QLatin1Char('/') + match.captured(1).toLower() + ending;
        const auto known = byPrefix.constFind(prefix);
        if (known == byPrefix.constEnd()) {
            byPrefix.insert(prefix, int(all.size()));
            all.append({{i}, true});
        } else {
            all[known.value()].members.append(i);
        }
    }
    for (Series &series : all) {
        if (!series.numbered)
            continue;
        std::stable_sort(series.members.begin(), series.members.end(), [&](int a, int b) {
            return numbers.value(a) != numbers.value(b) ? numbers.value(a) < numbers.value(b) : photo->at(a) < photo->at(b);
        });
        series.numbered = series.members.size() > 1;
    }
    return all;
}

QVector<Series> findSeries(const Project &project, const QList<int> &frames, QVector<int> *photo)
{
    if (project.isVideoSource()) {
        photo->resize(frames.size());
        std::iota(photo->begin(), photo->end(), 0);
        return {Series{*photo, true}};
    }
    QStringList labels;
    QStringList paths;
    for (int frame : frames) {
        labels.append(project.frameLabel(frame));
        paths.append(project.framePath(frame));
    }
    return findSeries(labels, paths, project.seriesRule(), photo);
}

class Planner
{
public:
    Planner(const QVector<Series> &series, const QVector<int> &photo, const QVector<std::optional<DatasetPart>> &known,
            int valTarget, int testTarget, quint32 seed, bool mayMove)
        : m_series(series), m_photo(photo), m_known(known), m_mayMove(mayMove), m_seed(seed)
    {
        m_target[int(DatasetPart::Val)] = valTarget;
        m_target[int(DatasetPart::Test)] = testTarget;
        const int smallest = std::min(valTarget > 0 ? valTarget : testTarget,
                                      testTarget > 0 ? testTarget : valTarget);
        // Long runs have few ends, and only at its ends does a held-out run
        // touch images that train. Three runs of a large split still sample
        // more than one stretch of a video.
        m_runLength = std::max({1, smallest / 3, std::min(smallest, 60)});
    }

    // Whole: a series is never shared between parts. Returns whether the parts
    // came out near the sizes asked for.
    bool run(bool whole)
    {
        m_whole = whole;
        m_parts = m_known;
        for (int &n : m_count)
            n = 0;
        for (const std::optional<DatasetPart> &part : std::as_const(m_parts)) {
            if (part)
                ++m_count[int(*part)];
        }
        m_rng.seed(m_seed);
        QVector<Group> free;
        for (const Series &series : m_series) {
            const Group left = unplaced(series);
            if (left.isEmpty())
                continue;
            if (whole && left.size() == series.members.size()) {
                free.append(left);
                continue;
            }
            const std::optional<DatasetPart> part = onlyPart(series);
            if (whole && part)
                place(left, *part);
            else
                cutRuns(series, &free);   // shared already, or has to be
        }
        shuffle(&free);

        if (m_mayMove) {
            for (const DatasetPart part : {DatasetPart::Test, DatasetPart::Val})
                moveBetween(part, DatasetPart::Train, count(part) - target(part), whole);
        }
        distribute(free);
        if (m_mayMove) {
            for (const DatasetPart part : {DatasetPart::Test, DatasetPart::Val})
                moveBetween(DatasetPart::Train, part, target(part) - count(part), whole);
        }

        for (const DatasetPart part : {DatasetPart::Test, DatasetPart::Val}) {
            const int wanted = target(part);
            const int got = count(part);
            if (wanted > 0 && (got == 0 || std::abs(got - wanted) > std::max(1, wanted / 2)))
                return false;
        }
        return count(DatasetPart::Train) > 0;
    }

    QVector<DatasetPart> parts() const
    {
        QVector<DatasetPart> out;
        out.reserve(m_parts.size());
        for (const std::optional<DatasetPart> &part : m_parts)
            out.append(part.value_or(DatasetPart::Train));
        return out;
    }

private:
    int target(DatasetPart part) const { return m_target[int(part)]; }
    int count(DatasetPart part) const { return m_count[int(part)]; }

    void place(const Group &group, DatasetPart part)
    {
        for (int position : group) {
            if (m_parts.at(position))
                --m_count[int(*m_parts.at(position))];
            m_parts[position] = part;
            ++m_count[int(part)];
        }
    }

    Group unplaced(const Series &series) const
    {
        Group left;
        for (int position : series.members) {
            if (!m_parts.at(position))
                left.append(position);
        }
        return left;
    }

    // The part every placed member is in; nothing when none is placed or they
    // are shared between parts.
    std::optional<DatasetPart> onlyPart(const Series &series) const
    {
        std::optional<DatasetPart> found;
        for (int position : series.members) {
            const std::optional<DatasetPart> part = m_parts.at(position);
            if (!part)
                continue;
            if (found && *found != *part)
                return std::nullopt;
            found = part;
        }
        return found;
    }

    // Cuts what is not placed yet into runs. A short stretch beside an image
    // that has its part already joins it: splitting off a few neighbours of a
    // training image as validation is just the leak this avoids.
    void cutRuns(const Series &series, QVector<Group> *free)
    {
        Group run;
        std::optional<DatasetPart> before;
        int last = -1;
        const auto close = [&](std::optional<DatasetPart> after) {
            if (run.isEmpty())
                return;
            const std::optional<DatasetPart> beside = before ? before : after;
            if (beside && run.size() * 2 < m_runLength)
                place(run, *beside);
            else
                free->append(run);
            run.clear();
        };
        for (int position : series.members) {
            const bool again = last >= 0 && m_photo.at(position) == m_photo.at(last);   // of the photograph before it
            last = position;
            if (const std::optional<DatasetPart> part = m_parts.at(position)) {
                close(part);
                before = part;
                continue;
            }
            if (again && run.isEmpty() && before) {
                place({position}, *before);
                continue;
            }
            if (run.size() >= m_runLength && !again) {
                free->append(run);
                run.clear();
                before.reset();
            }
            run.append(position);
        }
        close(std::nullopt);
    }

    // Fills the held-out parts with groups that fit, then tops each up with the
    // smallest group left if at least half of it is still wanted. The rest
    // trains.
    void distribute(const QVector<Group> &groups)
    {
        const auto lacking = [this](DatasetPart part) { return target(part) - count(part); };
        QVector<Group> left;
        for (const Group &group : groups) {
            const DatasetPart most = lacking(DatasetPart::Test) >= lacking(DatasetPart::Val)
                                         ? DatasetPart::Test : DatasetPart::Val;
            const DatasetPart other = most == DatasetPart::Test ? DatasetPart::Val
                                                                : DatasetPart::Test;
            if (group.size() <= lacking(most))
                place(group, most);
            else if (group.size() <= lacking(other))
                place(group, other);
            else
                left.append(group);
        }
        for (const DatasetPart part : {DatasetPart::Test, DatasetPart::Val})
            topUp(&left, part, lacking(part));
        for (const Group &group : std::as_const(left))
            place(group, DatasetPart::Train);
    }

    void topUp(QVector<Group> *groups, DatasetPart part, int wanted)
    {
        int best = -1;
        // Copies of one photograph are never cut apart, so for a part that would get nothing
        // the smallest group may be larger than was asked for.
        const bool any = !m_whole && wanted > 0 && count(part) == 0 && groups->size() > 1;
        for (int i = 0; i < groups->size(); ++i) {
            if ((any || groups->at(i).size() <= wanted * 2)
                && (best < 0 || groups->at(i).size() < groups->at(best).size())) {
                best = i;
            }
        }
        if (best >= 0)
            place(groups->takeAt(best), part);
    }

    // Moves about `wanted` images, in whole series or runs, from one part to
    // another. Used only when the user asks for other fractions than before.
    void moveBetween(DatasetPart from, DatasetPart to, int wanted, bool whole)
    {
        if (wanted <= 0)
            return;
        QVector<Group> groups;
        for (const Series &series : m_series) {
            Group run;
            int last = -1;
            for (int position : series.members) {
                const bool belongs = m_parts.at(position) == from;
                const bool again = last >= 0 && m_photo.at(position) == m_photo.at(last);
                last = position;
                if (!run.isEmpty() && !whole && (!belongs || (run.size() >= m_runLength && !again))) {
                    groups.append(run);
                    run.clear();
                }
                if (belongs)
                    run.append(position);
            }
            if (!run.isEmpty())
                groups.append(run);
        }
        shuffle(&groups);
        QVector<Group> left;
        for (const Group &group : std::as_const(groups)) {
            if (group.size() <= wanted) {
                place(group, to);
                wanted -= int(group.size());
            } else {
                left.append(group);
            }
        }
        topUp(&left, to, wanted);
    }

    // Fisher-Yates over mt19937, whose sequence the standard fixes;
    // std::shuffle's algorithm is left to each library.
    void shuffle(QVector<Group> *groups)
    {
        for (int i = int(groups->size()) - 1; i > 0; --i)
            std::swap((*groups)[i], (*groups)[int(m_rng() % quint32(i + 1))]);
    }

    const QVector<Series> &m_series;
    const QVector<int> &m_photo;
    QVector<std::optional<DatasetPart>> m_known;
    QVector<std::optional<DatasetPart>> m_parts;
    int m_target[3] = {0, 0, 0};   // indexed by DatasetPart
    int m_count[3] = {0, 0, 0};
    int m_runLength = 1;
    bool m_mayMove = false;
    bool m_whole = true;
    quint32 m_seed = 0;
    std::mt19937 m_rng;
};

// How evenly the classes are spread over the parts.
class ClassShares
{
public:
    ClassShares(const Project &project, const QList<int> &frames)
        : m_project(project)
    {
        for (int frame : frames) {
            QHash<int, int> here;
            for (const AnnoShape &shape : project.resolvedShapes(frame))
                ++here[shape.labelId()];
            // Those of whole images beside them, as numbers of their own.
            for (int id : project.annotationsAt(frame).imageClasses())
                ++here[-2 - id];
            for (auto it = here.constBegin(); it != here.constEnd(); ++it)
                m_total[it.key()] += it.value();
            m_counts.append(here);
        }
    }

    double unevenness(const QVector<DatasetPart> &parts) const
    {
        double sum = 0.0;
        for (DatasetPart part : {DatasetPart::Val, DatasetPart::Test}) {
            const QHash<int, int> held = countIn(parts, part);
            const auto images = std::count(parts.cbegin(), parts.cend(), part);
            if (images == 0)
                continue;
            const double share = double(images) / double(parts.size());
            // Rare classes count as much as common ones; one that is missing counts double.
            for (auto it = m_total.constBegin(); it != m_total.constEnd(); ++it) {
                const double wanted = share * it.value();
                const double there = held.value(it.key());
                sum += std::abs(there - wanted) / std::max(1.0, wanted) + (there == 0 && it.value() >= 2 ? 1.0 : 0.0);
            }
        }
        return sum;
    }

    // Names of the classes that no validation image shows.
    QStringList missing(const QVector<DatasetPart> &parts) const
    {
        QStringList names;
        const QHash<int, int> held = countIn(parts, DatasetPart::Val);
        if (!parts.contains(DatasetPart::Val))
            return names;
        for (auto it = m_total.constBegin(); it != m_total.constEnd(); ++it) {
            if (held.contains(it.key()))
                continue;
            const LabelClass *label = it.key() <= -2 ? m_project.imageClasses().schema.findClass(-2 - it.key()) : m_project.labelSchema().findClass(it.key());
            if (label)
                names << label->name;
        }
        names.sort();
        return names;
    }

private:
    QHash<int, int> countIn(const QVector<DatasetPart> &parts, DatasetPart part) const
    {
        QHash<int, int> out;
        for (int i = 0; i < parts.size(); ++i) {
            if (parts.at(i) != part)
                continue;
            for (auto it = m_counts.at(i).constBegin(); it != m_counts.at(i).constEnd(); ++it)
                out[it.key()] += it.value();
        }
        return out;
    }

    const Project &m_project;
    QVector<QHash<int, int>> m_counts;
    QHash<int, int> m_total;
};

} // namespace

SplitPlan planSplit(const Project &project, const QList<int> &frames, const ExportOptions &options)
{
    // Images that a model has made only train: what a model scores on them says nothing
    // about real ones.
    if (options.hasSplits()) {
        const auto isMade = [&project](int frame) { return project.annotationsAt(frame).hasTag(QStringLiteral("AI-made")); };
        QList<int> real;
        std::copy_if(frames.cbegin(), frames.cend(), std::back_inserter(real), [&isMade](int frame) { return !isMade(frame); });
        if (real.size() < frames.size()) {
            const SplitPlan inner = planSplit(project, real, options);
            SplitPlan plan = inner;
            plan.parts.clear();
            qsizetype at = 0;
            for (int frame : frames) {
                plan.parts.append(isMade(frame) ? DatasetPart::Train : inner.parts.at(at++));
                if (isMade(frame))
                    plan.record.frames.insert(frame, DatasetPart::Train);
            }
            plan.notes << QStringLiteral("%1 image(s) made by AI are used for training only.").arg(frames.size() - real.size());
            return plan;
        }
    }
    const DatasetSplit &stored = project.datasetSplit();
    const int n = int(frames.size());
    SplitPlan plan;
    plan.parts = QVector<DatasetPart>(n, DatasetPart::Train);
    plan.record = stored;

    if (n == 0 || !options.hasSplits()) {
        int held = 0;
        for (int frame : frames)
            held += stored.frames.value(frame, DatasetPart::Train) != DatasetPart::Train ? 1 : 0;
        if (held > 0) {
            plan.notes << QStringLiteral("%1 image(s) that earlier exports held out are in training "
                                         "this time, because no validation or test part was asked "
                                         "for.").arg(held);
        }
        return plan;
    }

    const double val = qBound(0.0, options.valSplit, 1.0);
    const double test = qBound(0.0, options.testSplit, 1.0);
    const auto targetFor = [n](double fraction) {
        if (fraction <= 0.0)
            return 0;
        // A part that was asked for gets at least one image once there are a few.
        return qMax(n >= 3 ? 1 : 0, static_cast<int>(std::lround(n * fraction)));
    };
    // Never hold everything out: at least one image stays in training.
    const int testTarget = qMin(targetFor(test), n - 1);
    const int valTarget = qMin(targetFor(val), n - 1 - testTarget);

    const bool repeat = !stored.isEmpty() && !options.newSplit;
    const bool sameFractions = qFuzzyCompare(1.0 + stored.val, 1.0 + val)
                               && qFuzzyCompare(1.0 + stored.test, 1.0 + test);
    quint32 seed = repeat ? stored.seed : options.splitSeed;
    // Of a number of tries, this far apart, the most even one was taken: the stored seed
    // need not be the one it began with.
    constexpr quint32 kNextTry = 7919;
    constexpr quint32 kTries = 60;
    const auto beganWith = [&stored](quint32 by) {
        return stored.seed >= by && (stored.seed - by) % kNextTry == 0 && (stored.seed - by) / kNextTry < kTries;
    };
    if (options.newSplit && !stored.isEmpty()) {
        // The same seed would only give the old split back. Without a wish it goes on from
        // the last one, or pressing the button again and again would show the same two.
        if (seed == 0)
            seed = stored.seed % kNextTry + 1;
        else if (beganWith(seed))
            ++seed;
    }

    QVector<std::optional<DatasetPart>> known(n);
    if (repeat) {
        for (int i = 0; i < n; ++i) {
            const auto it = stored.frames.constFind(frames.at(i));
            if (it != stored.frames.constEnd())
                known[i] = it.value();
        }
    }

    QVector<int> photo;
    const QVector<Series> series = findSeries(project, frames, &photo);
    const auto divided = [&](quint32 by) {
        Planner planner(series, photo, known, valTarget, testTarget, by, repeat && !sameFractions);
        if (!planner.run(true))
            planner.run(false);
        return planner.parts();
    };
    plan.parts = divided(seed);
    if (!repeat && options.keepClassShares) {
        // By chance a rare class may be missing in validation. Of a number of ways to divide
        // them, each of which keeps videos together, the one with the most even shares.
        const ClassShares shares(project, frames);
        const auto isTheOldOne = [&](const QVector<DatasetPart> &parts) {
            if (stored.isEmpty())
                return false;
            for (int i = 0; i < n; ++i) {
                const auto it = stored.frames.constFind(frames.at(i));
                if (it == stored.frames.constEnd() || it.value() != parts.at(i))
                    return false;
            }
            return true;
        };
        double best = isTheOldOne(plan.parts) ? std::numeric_limits<double>::max() : shares.unevenness(plan.parts);
        const quint32 first = seed;
        for (quint32 more = 1; more < kTries && best > 0.0; ++more) {
            const QVector<DatasetPart> other = divided(first + more * kNextTry);
            const double uneven = shares.unevenness(other);
            if (uneven < best - 1e-9 && !isTheOldOne(other)) {
                best = uneven;
                plan.parts = other;
                seed = first + more * kNextTry;
            }
        }
        if (const QStringList missing = shares.missing(plan.parts); !missing.isEmpty())
            plan.notes << QStringLiteral("No validation image shows %1: there are too few of them. Their scores will say nothing.")
                              .arg(missing.mid(0, 8).join(QStringLiteral(", ")));
    }

    if (!repeat)
        plan.record = DatasetSplit();
    plan.record.seed = seed;
    plan.record.val = val;
    plan.record.test = test;
    int moved = 0;
    for (int i = 0; i < n; ++i) {
        const auto before = stored.frames.constFind(frames.at(i));
        moved += before != stored.frames.constEnd() && before.value() != plan.parts.at(i) ? 1 : 0;
        plan.record.frames.insert(frames.at(i), plan.parts.at(i));
    }
    if (moved > 0) {
        plan.notes << QStringLiteral("%1 image(s) changed between training, validation and test. "
                                     "Scores from earlier exports can no longer be compared with "
                                     "new ones.").arg(moved);
    }

    // Only where they were divided earlier, as that stays as it is.
    QSet<int> apart;
    for (int i = 0; i < n; ++i) {
        if (plan.parts.at(i) != plan.parts.at(photo.at(i)))
            apart.insert(photo.at(i));
    }
    if (!apart.isEmpty()) {
        plan.notes << QStringLiteral("%1 photograph(s) are there in several changed copies, as Roboflow makes them, and these are "
                                     "divided between training and validation or test. Scores will look better than they are. "
                                     "\"Divide the images afresh\" keeps the copies together.").arg(apart.size());
    }

    int shared = 0;
    for (const Series &one : series) {
        if (!one.numbered)
            continue;
        const DatasetPart first = plan.parts.at(one.members.first());
        shared += std::any_of(one.members.begin(), one.members.end(), [&](int position) {
            return plan.parts.at(position) != first;
        }) ? 1 : 0;
    }
    if (shared > 0) {
        plan.notes << (project.isVideoSource()
                           ? QStringLiteral("Training and validation images come from the same "
                                            "video, so scores will look better than on a video the "
                                            "model has never seen. Hold out images from other "
                                            "videos to measure that.")
                           : QStringLiteral("%1 numbered image series, such as frames of one video, "
                                            "had to be shared between training and validation or "
                                            "test, because there are too few series to hold out "
                                            "whole ones. Scores will look better than on a new "
                                            "video.").arg(shared));
    }
    return plan;
}

int recordingsIn(const QStringList &names)
{
    QVector<int> photo;
    return int(findSeries(names, names, SeriesRule(), &photo).size());
}

QVector<RecordingPlace> recordingPlaces(const Project &project, const QList<int> &frames)
{
    QVector<int> photo;
    const QVector<Series> all = findSeries(project, frames, &photo);
    QVector<RecordingPlace> places(frames.size(), {-1, 0});
    int next = 0;
    for (const Series &series : all) {
        for (int i = 0; i < series.members.size(); ++i)
            places[series.members.at(i)] = {next, i};
        next += series.members.isEmpty() ? 0 : 1;
    }
    for (RecordingPlace &place : places) {
        if (place.recording < 0)
            place = {next++, 0};
    }
    return places;
}
