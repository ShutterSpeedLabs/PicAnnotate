#include "maskpaint.h"

#include "maskpolygons.h"

#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

using MaskPaint::Rings;

QRectF boundsOf(const Rings &rings)
{
    QRectF bounds;
    for (const QVector<QPointF> &ring : rings)
        bounds = bounds.isNull() ? QPolygonF(ring).boundingRect() : bounds.united(QPolygonF(ring).boundingRect());
    return bounds;
}

double areaOfRing(const QVector<QPointF> &ring)
{
    double twice = 0.0;
    for (int i = 0; i < ring.size(); ++i) {
        const QPointF &a = ring.at(i);
        const QPointF &b = ring.at((i + 1) % ring.size());
        twice += a.x() * b.y() - b.x() * a.y();
    }
    return std::abs(twice) / 2.0;
}

// A part of the image as a mask, each pixel divided into `scale` times `scale`.
class Mask
{
public:
    Mask(const QRectF &around, const QSize &image)
    {
        const QRect whole(QPoint(0, 0), image);
        m_area = around.adjusted(-2, -2, 2, 2).toAlignedRect().intersected(whole);
        if (m_area.isEmpty())
            return;
        const int longest = std::max(m_area.width(), m_area.height());
        m_scale = longest <= 256 ? 4 : longest <= 1024 ? 2 : 1;
        m_mask = QImage(m_area.size() * m_scale, QImage::Format_Grayscale8);
        m_mask.fill(0);
    }

    bool isEmpty() const { return m_mask.isNull(); }
    // What is on it now, to tell afterwards whether anything has changed.
    QImage picture() const { return m_mask.copy(); }

    void fill(const Rings &rings, bool on)
    {
        QPainter painter(&m_mask);
        prepare(&painter);
        painter.setPen(Qt::NoPen);
        painter.setBrush(on ? Qt::white : Qt::black);
        for (const QVector<QPointF> &ring : rings)
            painter.drawPolygon(ring.constData(), int(ring.size()), Qt::OddEvenFill);
    }

    void stroke(const QVector<QPointF> &path, double radius, bool on)
    {
        QPainter painter(&m_mask);
        prepare(&painter);
        const QColor colour = on ? Qt::white : Qt::black;
        painter.setPen(Qt::NoPen);
        painter.setBrush(colour);
        // The ends, and all there is of a dot.
        painter.drawEllipse(path.first(), radius, radius);
        painter.drawEllipse(path.last(), radius, radius);
        if (path.size() < 2)
            return;
        painter.setPen(QPen(colour, radius * 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPolyline(path.constData(), int(path.size()));
    }

    Rings rings(bool withHoles = true) const
    {
        QByteArray bits(qsizetype(m_mask.width()) * m_mask.height(), 0);
        for (int y = 0; y < m_mask.height(); ++y) {
            const uchar *line = m_mask.constScanLine(y);
            char *out = bits.data() + qsizetype(y) * m_mask.width();
            for (int x = 0; x < m_mask.width(); ++x)
                out[x] = line[x] > 127 ? 1 : 0;
        }
        // Crumbs that a stroke leaves are dropped: nobody means a part of two pixels.
        const double least = 4.0 * m_scale * m_scale;
        Rings rings = withHoles ? MaskPolygons::ringsWithHoles(bits, m_mask.width(), m_mask.height(), least)
                                : MaskPolygons::outerRings(bits, m_mask.width(), m_mask.height());
        for (QVector<QPointF> &ring : rings) {
            // The steps from pixel to pixel are of the mask and not of what was painted.
            ring = MaskPaint::simplified(ring, std::max(1.1, 0.35 * m_scale));
            for (QPointF &point : ring)
                point = point / m_scale + QPointF(m_area.topLeft());
        }
        rings.removeIf([](const QVector<QPointF> &ring) { return areaOfRing(ring) < 1.0; });
        std::stable_sort(rings.begin(), rings.end(),
                         [](const auto &a, const auto &b) { return areaOfRing(a) > areaOfRing(b); });
        return rings;
    }

private:
    void prepare(QPainter *painter) const
    {
        painter->setRenderHint(QPainter::Antialiasing, false);
        painter->scale(m_scale, m_scale);
        painter->translate(-m_area.topLeft());
    }

    QRect m_area;
    int m_scale = 1;
    QImage m_mask;
};

double distanceTo(const QPointF &p, const QPointF &a, const QPointF &b)
{
    const QPointF along = b - a;
    const double length = QPointF::dotProduct(along, along);
    const double t = length > 0.0 ? std::clamp(QPointF::dotProduct(p - a, along) / length, 0.0, 1.0) : 0.0;
    const QPointF off = p - (a + along * t);
    return std::hypot(off.x(), off.y());
}

} // namespace

namespace MaskPaint {

double areaOf(const Rings &region)
{
    double sum = 0.0;
    for (const QVector<QPointF> &ring : region)
        sum += areaOfRing(ring);
    return sum;
}

Rings combined(const Rings &region, const Rings &other, Combine how, const QSize &image)
{
    QRectF around = boundsOf(region);
    if (how == Combine::Add && !other.isEmpty())
        around = around.isNull() ? boundsOf(other) : around.united(boundsOf(other));
    Mask mask(around, image);
    if (mask.isEmpty())
        return {};
    mask.fill(region, true);
    mask.fill(other, how == Combine::Add);
    return mask.rings();
}

Rings painted(const Rings &region, const QVector<QPointF> &path, double radius, bool erase, const QSize &image)
{
    if (path.isEmpty() || radius <= 0.0)
        return region;
    const QRectF stroke = QPolygonF(path).boundingRect().adjusted(-radius, -radius, radius, radius);
    // Parts that the stroke does not reach stay exactly as they are. Each time an outline
    // goes through a mask it loses a little.
    Rings reached, apart;
    for (const QVector<QPointF> &ring : region)
        (stroke.adjusted(-2, -2, 2, 2).intersects(QPolygonF(ring).boundingRect()) ? reached : apart).append(ring);
    if (erase && reached.isEmpty())
        return region;
    const QRectF bounds = boundsOf(reached);
    Mask mask(erase ? bounds : bounds.isNull() ? stroke : bounds.united(stroke), image);
    if (mask.isEmpty())
        return region;
    mask.fill(reached, true);
    const QImage before = mask.picture();
    mask.stroke(path, radius, !erase);
    if (mask.picture() == before)
        return region;
    Rings rings = mask.rings() + apart;
    std::stable_sort(rings.begin(), rings.end(), [](const auto &a, const auto &b) { return areaOfRing(a) > areaOfRing(b); });
    return rings;
}

Rings filled(const Rings &region, const QSize &image)
{
    Mask mask(boundsOf(region), image);
    if (mask.isEmpty())
        return {};
    mask.fill(region, true);
    return mask.rings(false);
}

QVector<QPointF> simplified(const QVector<QPointF> &ring, double tolerance)
{
    if (ring.size() < 5 || tolerance <= 0.0)
        return ring;
    // Points that a slit runs through twice stay where they are, or it would open.
    const int count = int(ring.size());
    std::vector<bool> keep(size_t(count), false);
    int fixed = 0;
    for (int i = 0; i < count; ++i) {
        for (int j = i + 1; j < count; ++j) {
            if (ring.at(i) == ring.at(j)) {
                keep[size_t(i)] = keep[size_t(j)] = true;
                ++fixed;
            }
        }
    }
    if (fixed == 0) {
        // Two points that are far apart to begin with.
        int away = 0;
        double farthest = -1.0;
        for (int i = 1; i < count; ++i) {
            const QPointF d = ring.at(i) - ring.first();
            if (std::hypot(d.x(), d.y()) > farthest) {
                farthest = std::hypot(d.x(), d.y());
                away = i;
            }
        }
        keep[0] = keep[size_t(away)] = true;
    }
    std::vector<int> anchors;
    for (int i = 0; i < count; ++i) {
        if (keep[size_t(i)])
            anchors.push_back(i);
    }
    // Between each two of them, after Douglas and Peucker.
    std::vector<std::pair<int, int>> open;
    for (size_t i = 0; i < anchors.size(); ++i)
        open.emplace_back(anchors[i], i + 1 < anchors.size() ? anchors[i + 1] : anchors[0] + count);
    while (!open.empty()) {
        const auto [from, to] = open.back();
        open.pop_back();
        int worst = -1;
        double off = tolerance;
        for (int i = from + 1; i < to; ++i) {
            const double distance = distanceTo(ring.at(i % count), ring.at(from % count), ring.at(to % count));
            if (distance > off) {
                off = distance;
                worst = i;
            }
        }
        if (worst < 0)
            continue;
        keep[size_t(worst % count)] = true;
        open.emplace_back(from, worst);
        open.emplace_back(worst, to);
    }
    QVector<QPointF> out;
    for (int i = 0; i < count; ++i) {
        if (keep[size_t(i)])
            out.append(ring.at(i));
    }
    // Never less than an area, however coarse.
    return out.size() >= 3 && areaOfRing(out) >= 1.0 ? out : ring;
}

Rings alike(const QImage &image, const QPoint &seed, int tolerance)
{
    if (!image.rect().contains(seed))
        return {};
    const QImage pixels = image.convertToFormat(QImage::Format_RGB32);
    const int width = pixels.width(), height = pixels.height();
    // The colour of a few pixels together: a single one may be noise.
    int red = 0, green = 0, blue = 0, count = 0;
    for (int y = std::max(0, seed.y() - 1); y <= std::min(height - 1, seed.y() + 1); ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(pixels.constScanLine(y));
        for (int x = std::max(0, seed.x() - 1); x <= std::min(width - 1, seed.x() + 1); ++x) {
            red += qRed(line[x]);
            green += qGreen(line[x]);
            blue += qBlue(line[x]);
            ++count;
        }
    }
    red /= count;
    green /= count;
    blue /= count;
    const auto close = [&](QRgb p) {
        return std::abs(qRed(p) - red) <= tolerance && std::abs(qGreen(p) - green) <= tolerance
               && std::abs(qBlue(p) - blue) <= tolerance;
    };
    QByteArray mask(qsizetype(width) * height, 0);
    std::vector<QPoint> open{seed};
    mask[qsizetype(seed.y()) * width + seed.x()] = 1;   // the pixel that was clicked, whatever is around it
    while (!open.empty()) {
        const QPoint at = open.back();
        open.pop_back();
        for (const QPoint &step : {QPoint(1, 0), QPoint(-1, 0), QPoint(0, 1), QPoint(0, -1)}) {
            const QPoint next = at + step;
            if (next.x() < 0 || next.y() < 0 || next.x() >= width || next.y() >= height)
                continue;
            char &there = mask[qsizetype(next.y()) * width + next.x()];
            if (there == 0 && close(reinterpret_cast<const QRgb *>(pixels.constScanLine(next.y()))[next.x()])) {
                there = 1;
                open.push_back(next);
            }
        }
    }
    // Specks of another colour inside belong to it.
    Rings rings = MaskPolygons::ringsWithHoles(mask, width, height, 16.0);
    std::stable_sort(rings.begin(), rings.end(), [](const auto &a, const auto &b) { return areaOfRing(a) > areaOfRing(b); });
    return rings;
}

QVector<QPointF> ellipse(const QRectF &bounds)
{
    const double a = bounds.width() / 2.0, b = bounds.height() / 2.0;
    if (a <= 0.0 || b <= 0.0)
        return {};
    // A chord of a circle with radius r is off by r (1 - cos(step / 2)).
    const double r = std::max(a, b);
    const double step = 2.0 * std::acos(std::max(0.0, 1.0 - std::min(0.5, 0.25 / r)));
    const int count = std::clamp(int(std::ceil(2.0 * M_PI / step)), 12, 180);
    QVector<QPointF> points;
    points.reserve(count);
    for (int i = 0; i < count; ++i) {
        const double angle = 2.0 * M_PI * i / count;
        points.append(bounds.center() + QPointF(a * std::cos(angle), b * std::sin(angle)));
    }
    return points;
}

} // namespace MaskPaint
