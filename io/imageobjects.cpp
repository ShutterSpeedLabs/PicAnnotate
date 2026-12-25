#include "imageobjects.h"

#include <QHash>
#include <QPair>

#include <opencv2/imgproc.hpp>

#include <vector>

bool ImageObject::isCrowd() const
{
    const QVariant value = first().attributes().value(QLatin1String(ShapeAttribute::kCrowd));
    return value.toBool() || value.toInt() > 0;
}

QRectF ImageObject::box() const
{
    QRectF all;
    for (const AnnoShape *piece : pieces)
        all = all.united(piece->boundingRect());
    return all;
}

QVector<QPointF> ImageObject::turnedBox() const
{
    if (pieces.size() == 1 && first().type() == ShapeType::Rect)
        return first().rotatedRectCorners();
    std::vector<cv::Point2f> outline;
    for (const AnnoShape *piece : pieces) {
        for (const QPointF &p : piece->type() == ShapeType::Rect ? piece->rotatedRectCorners() : piece->points())
            outline.emplace_back(float(p.x()), float(p.y()));
    }
    if (outline.size() < 3)
        return {};
    cv::Point2f around[4];
    cv::minAreaRect(outline).points(around);
    QVector<QPointF> corners;
    for (int i : {1, 2, 3, 0})   // clockwise from the top left, as far as there is one
        corners.append(QPointF(around[i].x, around[i].y));
    return corners;
}

QVector<ImageObject> ImageObject::of(const QVector<AnnoShape> &shapes, bool joined)
{
    QVector<ImageObject> objects;
    objects.reserve(shapes.size());
    QHash<QPair<int, QString>, qsizetype> groups;
    for (const AnnoShape &shape : shapes) {
        const bool alone = !joined || shape.type() == ShapeType::Keypoint || shape.type() == ShapeType::Skeleton;
        const QString group = alone ? QString() : shape.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString();
        if (!group.isEmpty()) {
            const auto known = groups.constFind({shape.labelId(), group});
            if (known != groups.constEnd()) {
                objects[known.value()].pieces.append(&shape);
                continue;
            }
            groups.insert({shape.labelId(), group}, objects.size());
        }
        objects.append(ImageObject{{&shape}});
    }
    return objects;
}

QString ImageObject::crowdNote(int crowds)
{
    return QStringLiteral("%1 crowd(s) were left out: this format has no word for many objects under one outline, "
                          "and a model would take each for a single object.").arg(crowds);
}
