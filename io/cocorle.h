#ifndef COCORLE_H
#define COCORLE_H

#include <QByteArray>
#include <QJsonValue>
#include <QRect>
#include <QString>
#include <QVector>

// COCO's run-length mask encoding, as pycocotools writes it.
//
// Runs alternate background/foreground starting with background, over the
// mask read column by column (Fortran order). `counts` is either a plain JSON
// array of run lengths or pycocotools' compressed string: each run delta-coded
// against the run two before it and packed six bits to a printable character.
namespace CocoRle {

// Run lengths from an RLE object's "counts". Empty with *ok false when the
// value is neither form or does not decode.
QVector<quint32> decodeCounts(const QJsonValue &counts, bool *ok);

// The compressed string for runs, which decodeCounts() reads back.
QString encodeCompressed(const QVector<quint32> &runs);

// Row-major mask, one byte per pixel (0 or 1). Fails when the runs do not add
// up to width * height.
QByteArray toMask(const QVector<quint32> &runs, int width, int height, bool *ok);

// The same for the smallest part of the image that holds everything set; `part` is where it lies,
// empty when nothing is set.
QByteArray toCrop(const QVector<quint32> &runs, int width, int height, QRect *part, bool *ok);

// Runs for a row-major 0/1 mask.
QVector<quint32> fromMask(const QByteArray &mask, int width, int height);

} // namespace CocoRle

#endif // COCORLE_H
