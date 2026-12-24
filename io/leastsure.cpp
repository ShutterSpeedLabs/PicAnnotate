#include "leastsure.h"

#include "../core/project.h"

#include <QFileInfo>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kSpread = 300;       // so many are chosen with an eye on each other
constexpr int kLookedAt = 4000;    // from the least sure of all

double overlap(const QRectF &a, const QRectF &b)
{
    const QRectF both = a.intersected(b);
    if (both.width() <= 0.0 || both.height() <= 0.0)
        return 0.0;
    const double shared = both.width() * both.height();
    return shared / (a.width() * a.height() + b.width() * b.height() - shared);
}

} // namespace

double LeastSure::ofImage(const Project &project, const QVector<DetectionScores::Found> &found, double threshold, QString *why)
{
    const double t = std::clamp(threshold, 0.05, 0.95);
    const auto name = [&project](const DetectionScores::Found &one) {
        const LabelClass *label = project.labelSchema().findClass(one.labelId);
        return QStringLiteral("%1 %2").arg(label ? label->name : QStringLiteral("?")).arg(one.score, 0, 'f', 2);
    };
    struct Doubt
    {
        double size;
        QString text;
    };
    QVector<Doubt> doubts;
    for (qsizetype i = 0; i < found.size(); ++i) {
        const DetectionScores::Found &one = found.at(i);
        const double sure = one.score >= t ? (one.score - t) / (1.0 - t) : (t - one.score) / t;
        Doubt doubt{std::pow(1.0 - std::min(1.0, sure), 2.0), name(one)};
        for (qsizetype k = 0; k < found.size(); ++k) {
            const DetectionScores::Found &other = found.at(k);
            if (k == i || other.labelId == one.labelId || other.score > one.score || one.score < 0.3 * t || overlap(one.box, other.box) < 0.6)
                continue;
            const double close = other.score / std::max(1e-6, one.score);
            if (close * close > doubt.size)
                doubt = {close * close, QObject::tr("%1 or %2").arg(name(one), name(other))};
        }
        doubts.append(doubt);
    }
    if (doubts.isEmpty())
        return 0.0;
    std::sort(doubts.begin(), doubts.end(), [](const Doubt &a, const Doubt &b) { return a.size > b.size; });
    double sum = 0.0;
    for (qsizetype i = 0; i < std::min<qsizetype>(5, doubts.size()); ++i)
        sum += doubts.at(i).size;
    if (why)
        *why = doubts.first().text;
    return 0.6 * doubts.first().size + 0.4 * sum / 5.0;
}

QVector<LeastSure::Image> LeastSure::order(const Project &project, const QVector<DetectionScores::Found> &found, const QList<int> &frames,
                                           double threshold, const std::function<double(int, int)> &alike)
{
    QHash<int, QVector<DetectionScores::Found>> on;
    for (const DetectionScores::Found &one : found)
        on[one.frame].append(one);
    QVector<Image> images;
    images.reserve(frames.size());
    for (int frame : frames) {
        Image image;
        image.frame = frame;
        const auto there = on.constFind(frame);
        if (there != on.constEnd())
            image.unsure = ofImage(project, *there, threshold, &image.why);
        images.append(image);
    }
    std::stable_sort(images.begin(), images.end(), [](const Image &a, const Image &b) { return a.unsure > b.unsure; });

    const auto near = [&](int a, int b) {
        if (alike)
            return std::clamp(alike(a, b), 0.0, 1.0);
        // Only frames of one video or images of one folder are neighbours.
        if (!project.isVideoSource() && QFileInfo(project.frameLabel(a)).path() != QFileInfo(project.frameLabel(b)).path())
            return 0.0;
        return std::exp(-std::abs(a - b) / 8.0);
    };
    const qsizetype pool = std::min<qsizetype>(kLookedAt, images.size());
    const qsizetype wanted = std::min<qsizetype>(kSpread, pool);
    QVector<double> closest(pool, 0.0);
    QVector<bool> taken(pool, false);
    QVector<Image> out;
    out.reserve(images.size());
    for (qsizetype n = 0; n < wanted; ++n) {
        qsizetype best = -1;
        double most = -1.0;
        for (qsizetype i = 0; i < pool; ++i) {
            const double value = images.at(i).unsure * (1.0 - 0.9 * closest.at(i));
            if (!taken.at(i) && value > most) {
                most = value;
                best = i;
            }
        }
        taken[best] = true;
        out.append(images.at(best));
        for (qsizetype i = 0; i < pool; ++i) {
            if (!taken.at(i))
                closest[i] = std::max(closest.at(i), near(images.at(best).frame, images.at(i).frame));
        }
    }
    for (qsizetype i = 0; i < images.size(); ++i) {
        if (i >= pool || !taken.at(i))
            out.append(images.at(i));
    }
    return out;
}
