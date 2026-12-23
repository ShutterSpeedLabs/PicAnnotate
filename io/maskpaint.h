#ifndef MASKPAINT_H
#define MASKPAINT_H

#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QVector>

// Painting on outlines. A region is kept as polygons everywhere in the program, with
// holes as slits (see MaskPolygons); for a stroke of the brush it becomes a mask, is
// changed there and becomes polygons again. Small regions are painted finer than the
// image's pixels, so that a stroke on a small object is round.
namespace MaskPaint {

using Rings = QVector<QVector<QPointF>>;

enum class Combine {
    Add,        // what is in the one or the other
    TakeAway    // what is in the first and not in the second
};

// Everything stays inside of the image. The largest part comes first; none when nothing
// is left.
Rings combined(const Rings &region, const Rings &other, Combine how, const QSize &image);

// A stroke of a round brush along `path`; one point makes a dot. Erasing takes it away.
Rings painted(const Rings &region, const QVector<QPointF> &path, double radius, bool erase, const QSize &image);

// Without its holes.
Rings filled(const Rings &region, const QSize &image);

// With fewer points: none of the old ones is further from the new outline than
// `tolerance` pixels. Slits to holes stay closed.
QVector<QPointF> simplified(const QVector<QPointF> &ring, double tolerance);

// The pixels around `seed` whose colour differs from the colour there by at most
// `tolerance` (0 to 255) in each channel, as far as they hang together.
Rings alike(const QImage &image, const QPoint &seed, int tolerance);

// An ellipse as a polygon that follows it to a quarter of a pixel.
QVector<QPointF> ellipse(const QRectF &bounds);

double areaOf(const Rings &region);   // holes not counted

} // namespace MaskPaint

#endif // MASKPAINT_H
