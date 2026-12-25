#ifndef IMAGEOBJECTS_H
#define IMAGEOBJECTS_H

#include "../core/annoshape.h"

#include <QVector>

// An object of an image. It can be in several pieces, such as a car behind a pole: these are
// shapes of one class that share ShapeAttribute::kObjectGroup. Formats that give an object
// one box or one row go through this, or each piece would become an object of its own.
struct ImageObject
{
    QVector<const AnnoShape *> pieces;   // at least one; they belong to the shapes given to of()

    const AnnoShape &first() const { return *pieces.first(); }
    // A place with many objects of a class that nobody drew one by one.
    bool isCrowd() const;
    // Upright, around all pieces; it can reach beyond the image.
    QRectF box() const;
    // The corners of the smallest turned box around all pieces, clockwise. A single box
    // gives its own corners. Empty for what has no extent.
    QVector<QPointF> turnedBox() const;

    // In the order of the image, each object where its first piece is. Points and skeletons
    // always stand alone. Without `joined` every shape does.
    static QVector<ImageObject> of(const QVector<AnnoShape> &shapes, bool joined = true);

    // For the report of a format that has no word for crowds.
    static QString crowdNote(int crowds);
};

#endif // IMAGEOBJECTS_H
