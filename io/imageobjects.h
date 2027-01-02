#ifndef IMAGEOBJECTS_H
#define IMAGEOBJECTS_H

#include "../core/annoshape.h"

#include <QRectF>
#include <QSize>
#include <QString>
#include <QVector>

#include <optional>

// An object of an image. It can be in several pieces, such as a car behind a pole: these are
// shapes of one class that share ShapeAttribute::kObjectGroup. Formats that give an object
// one box or one row go through this, or each piece would become an object of its own.
struct ImageObject
{
    QVector<const AnnoShape *> pieces;   // at least one; they belong to the shapes given to of()

    const AnnoShape &first() const { return *pieces.first(); }
    // A place with many objects of a class that nobody drew one by one.
    bool isCrowd() const;
    // The number of its track, also where it is in pieces; -1 without one.
    static int trackOf(const AnnoShape &shape);
    int track() const { return trackOf(first()); }
    // Upright, around all pieces; it can reach beyond the image.
    QRectF box(const QSize &imageSize) const;
    // The corners of the smallest turned box around all pieces, clockwise. A single box
    // gives its own corners. Empty for what has no extent.
    QVector<QPointF> turnedBox(const QSize &imageSize = QSize()) const;

    // In the order of the image, each object where its first piece is. Points and skeletons
    // always stand alone. Without `joined` every shape does.
    static QVector<ImageObject> of(const QVector<AnnoShape> &shapes, bool joined = true);
    // Not for a list that is gone after the call: the pieces point into it.
    static QVector<ImageObject> of(QVector<AnnoShape> &&shapes, bool joined = true) = delete;
    static QVector<ImageObject> of(const QVector<AnnoShape> &&shapes, bool joined = true) = delete;

    // An outline of four corners that is a box, only turned, as such; its other properties
    // carry over. Some formats have no other way to write one. Files round, so that about a
    // pixel is allowed. Nothing for any other shape.
    static std::optional<AnnoShape> asTurnedBox(const AnnoShape &outline);

    // The box with an angle around four corners. Corners set by hand are not quite square: then it
    // is the smallest one around them. The first side says which way it points.
    static AnnoShape boxAround(const QVector<QPointF> &corners, int labelId);

    // For the report of a format that has no word for crowds.
    static QString crowdNote(int crowds);
};

// People with marked points, and outlines of what is visible of an object. Their dataset gives
// each a box as well, which is larger: around the whole person, or around the object with its
// hidden part. It is what a model for boxes learns. These shapes have no place for it, so it is
// kept as an attribute, in fractions of the image, together with where the points were.
namespace SkeletonBox {

// Kept only where it differs from the box around the points. The points and `box` are in the
// units of `imageSize`, which is 1 x 1 for fractions.
void keep(AnnoShape *shape, const QRectF &box, const QSize &imageSize);

// The kept box, larger where points were moved out of it since. When all of the points are
// elsewhere, as in a mirrored or cut copy, it goes along with them. The box around the shape
// for one without it, whatever kind it is.
QRectF of(const AnnoShape &shape, const QSize &imageSize);

// Whether a box is kept with it.
bool isKept(const AnnoShape &shape);

// The shapes with the box of each skeleton in its place, for formats that have no skeletons.
QVector<AnnoShape> asBoxes(const QVector<AnnoShape> &shapes, const QSize &imageSize);

// A person whose points nobody marked is a box or an outline here. This says so, for pose
// datasets to have it again: such a person is there, only without points.
void markWithoutPoints(AnnoShape *shape);
bool isWithoutPoints(const AnnoShape &shape);

// Whether an attribute is one of these two, or the track of an object in pieces: no format needs
// to write them out as such.
bool isOwnAttribute(const QString &name);

} // namespace SkeletonBox

#endif // IMAGEOBJECTS_H
