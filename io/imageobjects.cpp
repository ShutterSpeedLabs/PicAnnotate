#include "imageobjects.h"

#include <QHash>
#include <QPair>
#include <QtMath>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

bool ImageObject::isCrowd() const
{
    const QVariant value = first().attributes().value(QLatin1String(ShapeAttribute::kCrowd));
    return value.toBool() || value.toInt() > 0;
}

int ImageObject::trackOf(const AnnoShape &shape)
{
    return shape.trackId() >= 0 ? shape.trackId() : shape.attributes().value(QLatin1String(ShapeAttribute::kTrackOfPieces), -1).toInt();
}

QRectF ImageObject::box(const QSize &imageSize) const
{
    QRectF all;
    for (const AnnoShape *piece : pieces)
        all = all.united(SkeletonBox::of(*piece, imageSize));
    return all;
}

QVector<QPointF> ImageObject::turnedBox(const QSize &imageSize) const
{
    // Around a person is the box that belongs to the points, not one around the points alone.
    if (first().type() == ShapeType::Skeleton) {
        const QRectF b = box(imageSize);
        return b.isEmpty() ? QVector<QPointF>() : QVector<QPointF>{b.topLeft(), b.topRight(), b.bottomRight(), b.bottomLeft()};
    }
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

std::optional<AnnoShape> ImageObject::asTurnedBox(const AnnoShape &outline)
{
    const QVector<QPointF> p = outline.points();
    if (outline.type() != ShapeType::Polygon || p.size() != 4 || outline.isCurved())
        return std::nullopt;
    QPointF along = p.at(1) - p.at(0), down = p.at(3) - p.at(0);
    if (along.x() * down.y() - along.y() * down.x() < 0.0)
        std::swap(along, down);   // set the other way round
    const double w = std::hypot(along.x(), along.y()), h = std::hypot(down.x(), down.y());
    const QPointF skew = p.at(0) + p.at(2) - p.at(1) - p.at(3), one = p.at(2) - p.at(0), other = p.at(3) - p.at(1);
    const double allowed = std::min(1.5, 0.1 * std::min(w, h));
    if (std::min(w, h) < 2.0 || std::hypot(skew.x(), skew.y()) > allowed
        || std::abs(std::hypot(one.x(), one.y()) - std::hypot(other.x(), other.y())) > allowed)
        return std::nullopt;
    const QPointF centre = (p.at(0) + p.at(1) + p.at(2) + p.at(3)) / 4.0;
    AnnoShape box = AnnoShape::makeRect(QRectF(centre.x() - w / 2.0, centre.y() - h / 2.0, w, h), outline.labelId());
    box.setRotation(qRadiansToDegrees(std::atan2(along.y(), along.x())));
    box.setId(outline.id());
    box.setTrackId(outline.trackId());
    box.setSource(outline.source());
    box.setAttributes(outline.attributes());
    box.setText(outline.text());
    box.setLocked(outline.isLocked());
    return box;
}

AnnoShape ImageObject::boxAround(const QVector<QPointF> &corners, int labelId)
{
    // The first side says which way it points: a box turned by 90 degrees is not another
    // box that stands upright.
    const QPointF top = corners.at(1) - corners.at(0);
    if (top.x() > 0.0 && std::abs(top.y()) < 0.1) {
        if (const std::optional<QRectF> upright = AnnoShape::rectFromCorners(corners, 0.05))
            return AnnoShape::makeRect(*upright, labelId);
    }
    std::vector<cv::Point2f> points;
    for (const QPointF &p : corners)
        points.emplace_back(float(p.x()), float(p.y()));
    const cv::RotatedRect box = cv::minAreaRect(points);
    double width = box.size.width, height = box.size.height, angle = box.angle;
    // The way round that the corners were set in.
    const double wanted = qRadiansToDegrees(std::atan2(top.y(), top.x()));
    double turn = std::remainder(angle - wanted, 180.0);
    if (std::abs(turn) > 45.0) {
        std::swap(width, height);
        angle += 90.0;
    }
    angle = std::remainder(angle, 360.0);
    if (std::abs(std::remainder(angle - wanted, 360.0)) > 90.0)
        angle = std::remainder(angle + 180.0, 360.0);
    AnnoShape shape = AnnoShape::makeRect(QRectF(box.center.x - width / 2.0, box.center.y - height / 2.0, width, height), labelId);
    shape.setRotation(angle);
    return shape;
}

QString ImageObject::crowdNote(int crowds)
{
    return QStringLiteral("%1 crowd(s) were left out: this format has no word for many objects under one outline, "
                          "and a model would take each for a single object.").arg(crowds);
}

namespace {

constexpr const char *kBoxAttribute = "skeleton_box";
constexpr const char *kWholeBoxAttribute = "whole_box";     // the same for an outline
constexpr const char *kNoPointsAttribute = "no_points";
// Of the image's width or height; less is only rounding.
constexpr double kSame = 0.0005;

QLatin1String attributeFor(const AnnoShape &shape)
{
    return QLatin1String(shape.type() == ShapeType::Polygon ? kWholeBoxAttribute : kBoxAttribute);
}

bool isSame(double a, double b)
{
    return std::abs(a - b) <= kSame;
}

} // namespace

void SkeletonBox::keep(AnnoShape *shape, const QRectF &box, const QSize &imageSize)
{
    if ((shape->type() != ShapeType::Skeleton && shape->type() != ShapeType::Polygon) || imageSize.isEmpty() || box.width() <= 0.0 || box.height() <= 0.0)
        return;
    const double w = imageSize.width(), h = imageSize.height();
    const QRectF points = shape->boundingRect();
    if (isSame(box.left() / w, points.left() / w) && isSame(box.right() / w, points.right() / w)
        && isSame(box.top() / h, points.top() / h) && isSame(box.bottom() / h, points.bottom() / h))
        return;
    QStringList numbers;
    for (const QRectF &rect : {box, points}) {
        for (double value : {rect.left() / w, rect.top() / h, rect.width() / w, rect.height() / h})
            numbers << QString::number(value, 'g', 10);
    }
    shape->setAttribute(attributeFor(*shape), numbers.join(QLatin1Char(' ')));
}

QRectF SkeletonBox::of(const AnnoShape &shape, const QSize &imageSize)
{
    const QRectF points = shape.boundingRect();
    if ((shape.type() != ShapeType::Skeleton && shape.type() != ShapeType::Polygon) || imageSize.isEmpty())
        return points;
    const QStringList numbers = shape.attributes().value(attributeFor(shape)).toString().split(QLatin1Char(' '));
    if (numbers.size() != 8)
        return points;
    const double w = imageSize.width(), h = imageSize.height();
    const auto rectAt = [&](int i) {
        return QRectF(numbers.at(i).toDouble() * w, numbers.at(i + 1).toDouble() * h, numbers.at(i + 2).toDouble() * w, numbers.at(i + 3).toDouble() * h);
    };
    const QRectF box = rectAt(0), then = rectAt(4);
    const bool left = isSame(points.left() / w, then.left() / w), right = isSame(points.right() / w, then.right() / w);
    const bool top = isSame(points.top() / h, then.top() / h), bottom = isSame(points.bottom() / h, then.bottom() / h);
    if (left && right && top && bottom)
        return box;
    if ((left || right) && (top || bottom))
        return box.united(points);
    // Points that are all in one place, or in one line, have no size to compare.
    double x = then.width() > 1.0 ? points.width() / then.width() : 0.0;
    double y = then.height() > 1.0 ? points.height() / then.height() : 0.0;
    x = x > 0.0 ? x : y > 0.0 ? y : 1.0;
    y = y > 0.0 ? y : x;
    return points.adjusted(std::min(0.0, box.left() - then.left()) * x, std::min(0.0, box.top() - then.top()) * y,
                           std::max(0.0, box.right() - then.right()) * x, std::max(0.0, box.bottom() - then.bottom()) * y);
}

bool SkeletonBox::isKept(const AnnoShape &shape)
{
    return shape.attributes().contains(attributeFor(shape));
}

void SkeletonBox::markWithoutPoints(AnnoShape *shape)
{
    shape->setAttribute(QLatin1String(kNoPointsAttribute), 1);
}

bool SkeletonBox::isWithoutPoints(const AnnoShape &shape)
{
    return (shape.type() == ShapeType::Rect || shape.type() == ShapeType::Polygon)
           && shape.attributes().value(QLatin1String(kNoPointsAttribute)).toInt() == 1;
}

bool SkeletonBox::isOwnAttribute(const QString &name)
{
    return name == QLatin1String(kBoxAttribute) || name == QLatin1String(kWholeBoxAttribute) || name == QLatin1String(kNoPointsAttribute) || name == QLatin1String(ShapeAttribute::kTrackOfPieces);
}

QVector<AnnoShape> SkeletonBox::asBoxes(const QVector<AnnoShape> &shapes, const QSize &imageSize)
{
    QVector<AnnoShape> out;
    out.reserve(shapes.size());
    for (const AnnoShape &shape : shapes) {
        const QRectF box = shape.type() == ShapeType::Skeleton ? of(shape, imageSize) : QRectF();
        if (box.isEmpty()) {
            out.append(shape);
            continue;
        }
        AnnoShape person = AnnoShape::makeRect(box, shape.labelId());
        person.setId(shape.id());
        person.setTrackId(shape.trackId());
        person.setSource(shape.source());
        person.setText(shape.text());
        out.append(person);
    }
    return out;
}
