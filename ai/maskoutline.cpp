#include "maskoutline.h"

#include "../io/maskpaint.h"
#include "../io/maskpolygons.h"

#include <QByteArray>
#include <QPolygonF>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

std::optional<MaskOutline> MaskOutline::of(const cv::Mat &logits, const QSize &image, double tolerance)
{
    const cv::Rect around = cv::boundingRect(logits > 0.0f);
    if (around.area() == 0)
        return std::nullopt;
    // That part of it in the image's own pixels, with a little around it for the edges.
    const double sx = double(image.width()) / logits.cols, sy = double(image.height()) / logits.rows;
    const cv::Rect cells = (around + cv::Size(4, 4) - cv::Point(2, 2)) & cv::Rect(0, 0, logits.cols, logits.rows);
    const int x0 = int(std::floor(cells.x * sx)), y0 = int(std::floor(cells.y * sy));
    const int x1 = std::min(image.width(), int(std::ceil(cells.br().x * sx)));
    const int y1 = std::min(image.height(), int(std::ceil(cells.br().y * sy)));
    const int width = x1 - x0, height = y1 - y0;
    if (width < 1 || height < 1)
        return std::nullopt;
    // The middle of pixel x of the image is at (x + 0.5) / sx - 0.5 of the grid.
    const cv::Mat back = (cv::Mat_<double>(2, 3) << 1.0 / sx, 0.0, (x0 + 0.5) / sx - 0.5, 0.0, 1.0 / sy, (y0 + 0.5) / sy - 0.5);
    cv::Mat fine;
    cv::warpAffine(logits, fine, back, cv::Size(width, height), cv::INTER_LINEAR | cv::WARP_INVERSE_MAP, cv::BORDER_REPLICATE);
    MaskOutline out;
    QByteArray bits(qsizetype(width) * height, 0);
    for (int y = 0; y < height; ++y) {
        const float *row = fine.ptr<float>(y);
        for (int x = 0; x < width; ++x) {
            const bool on = row[x] > 0.0f;
            bits[qsizetype(y) * width + x] = on ? 1 : 0;
            out.pixels += on ? 1 : 0;
        }
    }
    QVector<QVector<QPointF>> rings = MaskPolygons::ringsWithHoles(bits, width, height, std::max(4.0, 0.01 * out.pixels));
    if (rings.isEmpty())
        rings = MaskPolygons::outerRings(bits, width, height);
    if (rings.isEmpty())
        return std::nullopt;
    for (QVector<QPointF> &ring : rings) {
        for (QPointF &p : ring)
            p += QPointF(x0, y0);
        const QRectF bounds = QPolygonF(ring).boundingRect();
        out.box = out.box.isNull() ? bounds : out.box.united(bounds);
    }
    const auto largest = std::max_element(rings.cbegin(), rings.cend(), [](const auto &a, const auto &b) {
        return MaskPaint::areaOf({a}) < MaskPaint::areaOf({b});
    });
    double length = 0.0;
    for (int i = 0; i < largest->size(); ++i) {
        const QPointF step = largest->at(i) - largest->at((i + 1) % largest->size());
        length += std::hypot(step.x(), step.y());
    }
    const double cell = std::max(sx, sy);
    // The outline goes from pixel to pixel in steps, which are not the object's.
    out.outline = MaskPaint::simplified(*largest, std::max({1.1, 0.35 * cell, tolerance * length}));
    if (out.outline.size() < 3)
        return std::nullopt;
    return out;
}
