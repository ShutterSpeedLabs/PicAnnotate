#ifndef MASKPOLYGONS_H
#define MASKPOLYGONS_H

#include <QByteArray>
#include <QPointF>
#include <QVector>

// Outlines of the regions in a 0/1 mask (row by row, one byte per pixel), as
// polygon rings in image pixels that run along pixel edges.
namespace MaskPolygons {

// The outer outline of each region; holes in it are filled.
QVector<QVector<QPointF>> outerRings(const QByteArray &mask, int width, int height);

// As above, but a region with holes keeps them: its ring runs in along a slit of
// no width, round the hole, and back out. Filled by either rule it covers exactly
// the region. Regions and holes under `minArea` pixels are dropped and filled;
// `dropped` counts those regions.
QVector<QVector<QPointF>> ringsWithHoles(const QByteArray &mask, int width, int height,
                                         double minArea, int *dropped = nullptr);

} // namespace MaskPolygons

#endif // MASKPOLYGONS_H
