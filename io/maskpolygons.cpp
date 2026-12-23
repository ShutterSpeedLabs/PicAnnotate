#include "maskpolygons.h"

#include <opencv2/imgproc.hpp>

#include <limits>
#include <vector>

namespace {

using Ring = QVector<QPointF>;

std::vector<std::vector<cv::Point>> tracedContours(const QByteArray &mask, int width, int height,
                                                   int mode, std::vector<cv::Vec4i> *hierarchy)
{
    const cv::Mat image(height, width, CV_8U, const_cast<char *>(mask.constData()));
    cv::Mat doubled;
    cv::resize(image, doubled, cv::Size(width * 2, height * 2), 0, 0, cv::INTER_NEAREST);
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(doubled, contours, *hierarchy, mode, cv::CHAIN_APPROX_SIMPLE);
    return contours;
}

// A contour of the doubled mask as a ring along pixel edges. Empty when nothing
// with an area is left.
//
// Outlines run along pixel edges, not through pixel centres: a contour through
// the centres of the boundary pixels sits half a pixel inside the region on
// every side, so a 10x10 block came back as a 9x9 polygon. Traced on the mask at
// twice the size, a boundary point at even u is the left (or top) half of pixel
// u/2, so its edge is at u/2; at odd u it is the right half, with its edge at
// (u+1)/2. Around a hole the same rule gives the hole's own edge. Doubling keeps
// a one-pixel gap between two regions open, where marking pixel corners would
// close it.
Ring edgeRing(const std::vector<cv::Point> &contour)
{
    std::vector<cv::Point2f> edges;
    edges.reserve(contour.size());
    for (const cv::Point &p : contour) {
        const cv::Point2f edge(float((p.x + 1) / 2), float((p.y + 1) / 2));
        if (edges.empty() || edges.back() != edge)
            edges.push_back(edge);
    }
    if (edges.size() > 1 && edges.front() == edges.back())
        edges.pop_back();
    if (edges.size() < 3)
        return {};
    std::vector<cv::Point2f> simplified;
    cv::approxPolyDP(edges, simplified, 0.75, true);
    if (simplified.size() < 3)
        return {};
    Ring ring;
    ring.reserve(int(simplified.size()));
    for (const cv::Point2f &p : simplified)
        ring.append(QPointF(p.x, p.y));
    return ring;
}

double areaOf(const Ring &ring)
{
    double twice = 0.0;
    for (int i = 0; i < ring.size(); ++i) {
        const QPointF &a = ring.at(i);
        const QPointF &b = ring.at((i + 1) % ring.size());
        twice += a.x() * b.y() - b.x() * a.y();
    }
    return std::abs(twice) / 2.0;
}

// Runs from the ring's point nearest to the hole into it, round it, and back.
void joinHole(Ring *ring, const Ring &hole)
{
    int from = 0;
    int to = 0;
    double best = std::numeric_limits<double>::max();
    for (int i = 0; i < ring->size(); ++i) {
        for (int j = 0; j < hole.size(); ++j) {
            const QPointF d = ring->at(i) - hole.at(j);
            const double distance = d.x() * d.x() + d.y() * d.y();
            if (distance < best) {
                best = distance;
                from = i;
                to = j;
            }
        }
    }
    Ring joined = ring->mid(0, from + 1);
    joined.reserve(ring->size() + hole.size() + 2);
    for (int k = 0; k <= hole.size(); ++k)
        joined.append(hole.at((to + k) % hole.size()));
    joined += ring->mid(from);
    *ring = joined;
}

} // namespace

namespace MaskPolygons {

QVector<QVector<QPointF>> outerRings(const QByteArray &mask, int width, int height)
{
    std::vector<cv::Vec4i> hierarchy;
    QVector<Ring> rings;
    for (const std::vector<cv::Point> &contour :
         tracedContours(mask, width, height, cv::RETR_EXTERNAL, &hierarchy)) {
        const Ring ring = edgeRing(contour);
        if (!ring.isEmpty())
            rings.append(ring);
    }
    return rings;
}

QVector<QVector<QPointF>> ringsWithHoles(const QByteArray &mask, int width, int height,
                                         double minArea, int *dropped)
{
    std::vector<cv::Vec4i> hierarchy;   // next, previous, first child, parent
    const std::vector<std::vector<cv::Point>> contours =
        tracedContours(mask, width, height, cv::RETR_CCOMP, &hierarchy);
    QVector<Ring> rings;
    for (size_t i = 0; i < contours.size(); ++i) {
        if (hierarchy[i][3] >= 0)
            continue;   // a hole; taken with its region
        Ring ring = edgeRing(contours[i]);
        if (ring.isEmpty() || areaOf(ring) < minArea) {
            if (dropped)
                ++*dropped;
            continue;
        }
        for (int child = hierarchy[i][2]; child >= 0; child = hierarchy[child][0]) {
            const Ring hole = edgeRing(contours[child]);
            if (!hole.isEmpty() && areaOf(hole) >= minArea)
                joinHole(&ring, hole);
        }
        rings.append(ring);
    }
    return rings;
}

} // namespace MaskPolygons
