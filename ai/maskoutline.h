#ifndef MASKOUTLINE_H
#define MASKOUTLINE_H

#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QVector>

#include <opencv2/core.hpp>

#include <optional>

// What a model's mask is in an image: the networks give one value for each cell of a grid
// that covers the whole image, however wide or high that is; the object is where it is
// above zero.
struct MaskOutline
{
    QVector<QPointF> outline;   // of the largest part, in pixels of the image
    QRectF box;                 // around all parts
    int pixels = 0;             // of the image, in all parts

    // Nothing when there is no object. Specks and pinholes of less than a hundredth of the
    // object are left out. `tolerance` is that of the outline, as a part of its length;
    // it is never finer than the grid was.
    static std::optional<MaskOutline> of(const cv::Mat &logits, const QSize &image, double tolerance = 0.002);
};

#endif // MASKOUTLINE_H
