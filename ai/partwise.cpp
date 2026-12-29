#include "partwise.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr double kOverlap = 0.2;        // of a part, with the next one
constexpr double kEnough = 1.5;         // times what the model sees: below that parts bring nothing

double area(const QRectF &box)
{
    return std::max(0.0, box.width()) * std::max(0.0, box.height());
}

void move(Detection *one, const QPointF &by)
{
    one->box.translate(by);
    if (one->isTurned())
        one->turned.translate(by);
    for (QPointF &point : one->polygon)
        point += by;
    for (QPointF &point : one->keypoints)
        point += by;
}

} // namespace

QVector<QRect> Partwise::partsOf(const QSize &image, const QSize &input)
{
    const int side = std::max({input.width(), input.height(), 320});
    const auto count = [side](int length) { return length <= kEnough * side ? 1 : std::clamp(int(std::lround(length / (2.0 * side))), 2, 3); };
    const int across = count(image.width()), down = count(image.height());
    if (across * down < 2)
        return {};
    // n parts of this length, each a fifth over the next one, fill the whole length.
    const auto lengthOf = [](int whole, int n) { return int(std::ceil(whole / (n - (n - 1) * kOverlap))); };
    const int width = lengthOf(image.width(), across), height = lengthOf(image.height(), down);
    QVector<QRect> parts;
    for (int y = 0; y < down; ++y) {
        for (int x = 0; x < across; ++x) {
            const int left = across == 1 ? 0 : int(std::lround(double(x) * (image.width() - width) / (across - 1)));
            const int top = down == 1 ? 0 : int(std::lround(double(y) * (image.height() - height) / (down - 1)));
            parts.append(QRect(left, top, width, height) & QRect(QPoint(0, 0), image));
        }
    }
    return parts;
}

QVector<Detection> Partwise::merged(QVector<Found> found, int most)
{
    // Whole ones first: a piece of an object may look surer than all of it.
    std::stable_sort(found.begin(), found.end(), [](const Found &a, const Found &b) {
        return a.cut != b.cut ? !a.cut : a.detection.score > b.detection.score;
    });
    QVector<Found> kept;
    for (const Found &one : std::as_const(found)) {
        const double own = area(one.detection.box);
        const bool known = std::any_of(kept.cbegin(), kept.cend(), [&](const Found &other) {
            if (other.detection.classIndex != one.detection.classIndex)
                return false;
            const double shared = area(one.detection.box & other.detection.box);
            const double theirs = area(other.detection.box);
            if (shared > 0.5 * (own + theirs - shared))
                return true;
            // A piece of one that is there. Two people of whom one stands before the other are no
            // such thing: neither of them ends at the edge of a part.
            return one.cut && shared > 0.7 * std::min(own, theirs);
        });
        if (!known)
            kept.append(one);
    }
    std::stable_sort(kept.begin(), kept.end(), [](const Found &a, const Found &b) { return a.detection.score > b.detection.score; });
    QVector<Detection> all;
    for (const Found &one : std::as_const(kept)) {
        if (all.size() < most)
            all.append(one.detection);
    }
    return all;
}

QVector<Detection> Partwise::detect(Detector *detector, const QSize &input, const cv::Mat &image, const DetectorOptions &options, QString *error)
{
    const QVector<Detection> whole = detector->detect(image, options, error);
    const QSize size(image.cols, image.rows);
    const QVector<QRect> parts = partsOf(size, input);
    if (parts.isEmpty() || (error && !error->isEmpty()))
        return whole;
    QVector<Found> found;
    for (const Detection &one : whole)
        found.append({one, false});
    for (const QRect &part : parts) {
        const cv::Mat piece = image(cv::Rect(part.x(), part.y(), part.width(), part.height())).clone();
        for (Detection one : detector->detect(piece, options, error)) {
            constexpr double kEdge = 2.0;
            const bool cut = (part.left() > 0 && one.box.left() < kEdge) || (part.top() > 0 && one.box.top() < kEdge)
                             || (part.x() + part.width() < size.width() && one.box.right() > part.width() - kEdge)
                             || (part.y() + part.height() < size.height() && one.box.bottom() > part.height() - kEdge);
            move(&one, part.topLeft());
            found.append({one, cut});
        }
        if (error && !error->isEmpty())
            return {};
    }
    return merged(std::move(found), options.maxDetections);
}
