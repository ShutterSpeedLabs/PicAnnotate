#include "annoshape.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTransform>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace {

QString sourceToString(ShapeSource source)
{
    switch (source) {
    case ShapeSource::Tracked:
        return "tracked";
    case ShapeSource::Interpolated:
        return "interpolated";
    case ShapeSource::Predicted:
        return "predicted";
    case ShapeSource::Manual:
    default:
        return "manual";
    }
}

ShapeSource sourceFromString(const QString &s)
{
    if (s == "tracked")
        return ShapeSource::Tracked;
    if (s == "interpolated")
        return ShapeSource::Interpolated;
    if (s == "predicted")
        return ShapeSource::Predicted;
    return ShapeSource::Manual;
}

// Axis-aligned bounds of a point set. QRectF::united() cannot be used here: a
// zero-size rect around one point counts as null, and united() drops null
// rectangles, so unioning point rects yields an empty result.
QRectF boundsOf(const QVector<QPointF> &points)
{
    if (points.isEmpty())
        return QRectF();

    double minX = points.first().x();
    double maxX = minX;
    double minY = points.first().y();
    double maxY = minY;

    for (const QPointF &p : points) {
        minX = qMin(minX, p.x());
        maxX = qMax(maxX, p.x());
        minY = qMin(minY, p.y());
        maxY = qMax(maxY, p.y());
    }
    return QRectF(minX, minY, maxX - minX, maxY - minY);
}

int clampVisibility(int raw)
{
    if (raw < 0)
        return static_cast<int>(PointVisibility::NotLabeled);
    if (raw > 2)
        return static_cast<int>(PointVisibility::Visible);
    return raw;
}

} // namespace

ShapeTypeFlag shapeTypeToFlag(ShapeType type)
{
    switch (type) {
    case ShapeType::Polygon:
        return PolygonShapeFlag;
    case ShapeType::Polyline:
        return PolylineShapeFlag;
    case ShapeType::Keypoint:
        return KeypointShapeFlag;
    case ShapeType::Skeleton:
        return SkeletonShapeFlag;
    case ShapeType::Ellipse:
        return EllipseShapeFlag;
    case ShapeType::Rect:
    default:
        return RectShapeFlag;
    }
}

QString shapeTypeToString(ShapeType type)
{
    switch (type) {
    case ShapeType::Polygon:
        return "polygon";
    case ShapeType::Polyline:
        return "polyline";
    case ShapeType::Keypoint:
        return "keypoint";
    case ShapeType::Skeleton:
        return "skeleton";
    case ShapeType::Ellipse:
        return "ellipse";
    case ShapeType::Rect:
    default:
        return "rect";
    }
}

ShapeType shapeTypeFromString(const QString &s)
{
    if (s == "polygon")
        return ShapeType::Polygon;
    if (s == "polyline")
        return ShapeType::Polyline;
    if (s == "keypoint")
        return ShapeType::Keypoint;
    if (s == "skeleton")
        return ShapeType::Skeleton;
    if (s == "ellipse")
        return ShapeType::Ellipse;
    return ShapeType::Rect;
}

void AnnoShape::initIdentity()
{
    if (m_id.isEmpty())
        m_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
}

std::optional<QRectF> AnnoShape::rectFromCorners(const QVector<QPointF> &points, double tolerance)
{
    QVector<QPointF> corners = points;
    if (corners.size() == 5) {
        const QPointF d = corners.first() - corners.last();
        if (std::abs(d.x()) > tolerance || std::abs(d.y()) > tolerance)
            return std::nullopt;
        corners.removeLast();
    }
    if (corners.size() != 4)
        return std::nullopt;

    double left = corners.first().x(), right = left;
    double top = corners.first().y(), bottom = top;
    for (const QPointF &p : corners) {
        left = std::min(left, p.x());
        right = std::max(right, p.x());
        top = std::min(top, p.y());
        bottom = std::max(bottom, p.y());
    }
    if (right - left <= tolerance || bottom - top <= tolerance)
        return std::nullopt;

    // Each corner of the box exactly once.
    const QPointF wanted[4] = {{left, top}, {right, top}, {right, bottom}, {left, bottom}};
    bool used[4] = {false, false, false, false};
    for (const QPointF &p : corners) {
        bool matched = false;
        for (int i = 0; i < 4 && !matched; ++i) {
            if (!used[i] && std::abs(p.x() - wanted[i].x()) <= tolerance
                && std::abs(p.y() - wanted[i].y()) <= tolerance) {
                used[i] = true;
                matched = true;
            }
        }
        if (!matched)
            return std::nullopt;
    }
    return QRectF(QPointF(left, top), QPointF(right, bottom));
}

std::optional<AnnoShape> AnnoShape::asBoxIfRectangular(double tolerance) const
{
    if (m_type != ShapeType::Polygon)
        return std::nullopt;
    const std::optional<QRectF> rect = rectFromCorners(m_points, tolerance);
    if (!rect)
        return std::nullopt;
    AnnoShape box = makeRect(*rect, m_labelId);
    box.m_id = m_id;
    box.m_trackId = m_trackId;
    box.m_source = m_source;
    box.m_attributes = m_attributes;
    box.m_locked = m_locked;
    box.m_text = m_text;
    return box;
}

AnnoShape AnnoShape::makeRect(const QRectF &rect, int labelId)
{
    AnnoShape shape;
    shape.m_type = ShapeType::Rect;
    shape.setRect(rect);
    shape.m_labelId = labelId;
    shape.initIdentity();
    return shape;
}

AnnoShape AnnoShape::makeEllipse(const QRectF &rect, int labelId, double rotation)
{
    AnnoShape shape = makeRect(rect, labelId);
    shape.m_type = ShapeType::Ellipse;
    shape.m_rotation = rotation;
    return shape;
}

AnnoShape AnnoShape::makePolygon(const QVector<QPointF> &points, int labelId)
{
    AnnoShape shape;
    shape.m_type = ShapeType::Polygon;
    shape.setPoints(points);
    shape.m_labelId = labelId;
    shape.initIdentity();
    return shape;
}

AnnoShape AnnoShape::makePolyline(const QVector<QPointF> &points, int labelId)
{
    AnnoShape shape;
    shape.m_type = ShapeType::Polyline;
    shape.setPoints(points);
    shape.m_labelId = labelId;
    shape.initIdentity();
    return shape;
}

AnnoShape AnnoShape::makeKeypoint(const QPointF &point, int labelId)
{
    AnnoShape shape;
    shape.m_type = ShapeType::Keypoint;
    shape.setPoints({point});
    shape.m_labelId = labelId;
    shape.initIdentity();
    return shape;
}

AnnoShape AnnoShape::makeSkeleton(const QVector<QPointF> &points, int labelId,
                                  const QVector<int> &visibilityFlags)
{
    AnnoShape shape;
    shape.m_type = ShapeType::Skeleton;
    shape.setPoints(points);
    if (!visibilityFlags.isEmpty())
        shape.setVisibilityFlags(visibilityFlags);
    shape.m_labelId = labelId;
    shape.initIdentity();
    return shape;
}

void AnnoShape::setPoints(const QVector<QPointF> &points)
{
    m_points = points;

    // Keep the visibility vector in lock-step with the geometry; new points are
    // visible until the user says otherwise.
    if (m_curve.size() != 2 * points.size())
        m_curve.clear();

    const int visibleFlag = static_cast<int>(PointVisibility::Visible);
    if (m_visibility.size() > points.size())
        m_visibility.resize(points.size());
    while (m_visibility.size() < points.size())
        m_visibility.append(visibleFlag);
}

void AnnoShape::setVisibilityFlags(const QVector<int> &flags)
{
    const int visibleFlag = static_cast<int>(PointVisibility::Visible);
    m_visibility.clear();
    m_visibility.reserve(m_points.size());
    for (int i = 0; i < m_points.size(); ++i)
        m_visibility.append(i < flags.size() ? clampVisibility(flags.at(i)) : visibleFlag);
}

PointVisibility AnnoShape::visibilityAt(int index) const
{
    if (index < 0 || index >= m_visibility.size())
        return PointVisibility::Visible;
    return static_cast<PointVisibility>(m_visibility.at(index));
}

void AnnoShape::setVisibilityAt(int index, PointVisibility visibility)
{
    if (index < 0 || index >= m_points.size())
        return;
    while (m_visibility.size() < m_points.size())
        m_visibility.append(static_cast<int>(PointVisibility::Visible));
    m_visibility[index] = static_cast<int>(visibility);
}

void AnnoShape::cycleVisibilityAt(int index)
{
    switch (visibilityAt(index)) {
    case PointVisibility::Visible:
        setVisibilityAt(index, PointVisibility::Occluded);
        break;
    case PointVisibility::Occluded:
        setVisibilityAt(index, PointVisibility::NotLabeled);
        break;
    case PointVisibility::NotLabeled:
        setVisibilityAt(index, PointVisibility::Visible);
        break;
    }
}

int AnnoShape::labeledPointCount() const
{
    int count = 0;
    for (int i = 0; i < m_points.size(); ++i) {
        if (visibilityAt(i) != PointVisibility::NotLabeled)
            ++count;
    }
    return count;
}

QRectF AnnoShape::rect() const
{
    if (m_points.size() < 2)
        return QRectF();
    return QRectF(m_points.at(0), m_points.at(1)).normalized();
}

void AnnoShape::setRect(const QRectF &rect)
{
    setPoints({rect.topLeft(), rect.bottomRight()});
}

bool AnnoShape::isRotated() const
{
    return isBoxLike() && !qFuzzyIsNull(m_rotation);
}

void AnnoShape::setCurve(const QVector<QPointF> &curve)
{
    const bool canCurve = m_type == ShapeType::Polygon || m_type == ShapeType::Polyline;
    const bool straight = std::all_of(curve.begin(), curve.end(), [](const QPointF &p) { return p.isNull(); });
    m_curve = canCurve && curve.size() == 2 * m_points.size() && !straight ? curve : QVector<QPointF>();
}

QVector<QPointF> AnnoShape::smoothCurve(const QVector<QPointF> &points, bool closed)
{
    const qsizetype n = points.size();
    QVector<QPointF> curve(2 * n);
    if (n < 3)
        return curve;
    for (qsizetype i = 0; i < n; ++i) {
        if (!closed && (i == 0 || i == n - 1))
            continue;
        const QPointF before = points.at((i + n - 1) % n) - points.at(i);
        const QPointF after = points.at((i + 1) % n) - points.at(i);
        const double a = std::hypot(before.x(), before.y());
        const double b = std::hypot(after.x(), after.y());
        if (a < 1e-9 || b < 1e-9)
            continue;
        // Along the line between the neighbours, a third of the way to each.
        QPointF along = after - before;
        const double length = std::hypot(along.x(), along.y());
        if (length < 1e-9)
            continue;
        along /= length;
        curve[2 * i] = -along * a / 3.0;
        curve[2 * i + 1] = along * b / 3.0;
    }
    return curve;
}

QVector<QPointF> AnnoShape::flattened(const QVector<QPointF> &points, const QVector<QPointF> &curve, bool closed, double tolerance)
{
    const qsizetype n = points.size();
    if (curve.size() != 2 * n || n < 2)
        return points;
    QVector<QPointF> out;
    const qsizetype edges = closed ? n : n - 1;
    for (qsizetype i = 0; i < edges; ++i) {
        const QPointF a = points.at(i);
        const QPointF d = points.at((i + 1) % n);
        const QPointF b = a + curve.at(2 * i + 1);
        const QPointF c = d + curve.at(2 * ((i + 1) % n));
        out.append(a);
        if (curve.at(2 * i + 1).isNull() && curve.at(2 * ((i + 1) % n)).isNull())
            continue;
        // As many steps as keep the lines within the tolerance of the curve.
        const QPointF bend1 = a - 2 * b + c;
        const QPointF bend2 = b - 2 * c + d;
        const double bend = std::max(std::hypot(bend1.x(), bend1.y()), std::hypot(bend2.x(), bend2.y()));
        const int steps = std::clamp(int(std::ceil(std::sqrt(0.75 * bend / std::max(tolerance, 0.01)))), 1, 200);
        for (int k = 1; k < steps; ++k) {
            const double t = double(k) / steps;
            const double u = 1.0 - t;
            out.append(u * u * u * a + 3 * u * u * t * b + 3 * u * t * t * c + t * t * t * d);
        }
    }
    if (!closed)
        out.append(points.last());
    return out;
}

QVector<QPointF> AnnoShape::outline() const
{
    if (m_type == ShapeType::Ellipse) {
        const QRectF box = rect();
        if (box.isNull())
            return {};
        const double a = box.width() / 2.0;
        const double b = box.height() / 2.0;
        // Lines that stay within a quarter of a pixel of it.
        const int steps = std::clamp(int(std::ceil(M_PI / std::acos(1.0 - std::min(0.5, 0.25 / std::max({a, b, 0.5}))))), 12, 180);
        const double turn = m_rotation * M_PI / 180.0;
        QVector<QPointF> points;
        points.reserve(steps);
        for (int i = 0; i < steps; ++i) {
            const double t = 2.0 * M_PI * i / steps;
            const double x = a * std::cos(t);
            const double y = b * std::sin(t);
            points.append(box.center() + QPointF(x * std::cos(turn) - y * std::sin(turn), x * std::sin(turn) + y * std::cos(turn)));
        }
        return points;
    }
    if (m_type == ShapeType::Rect)
        return rotatedRectCorners();
    return isCurved() ? flattened(m_points, m_curve, m_type == ShapeType::Polygon) : m_points;
}

AnnoShape AnnoShape::plain() const
{
    if (m_type != ShapeType::Ellipse && !isCurved())
        return *this;
    AnnoShape shape = *this;
    const QVector<QPointF> points = outline();
    shape.m_curve.clear();
    shape.m_rotation = 0.0;
    if (m_type == ShapeType::Ellipse)
        shape.m_type = ShapeType::Polygon;
    shape.m_visibility.clear();
    shape.setPoints(points);
    return shape;
}

QVector<QPointF> AnnoShape::rotatedRectCorners() const
{
    const QRectF base = rect();
    if (base.isNull())
        return {};

    if (!isRotated())
        return {base.topLeft(), base.topRight(), base.bottomRight(), base.bottomLeft()};

    QTransform transform;
    transform.translate(base.center().x(), base.center().y());
    transform.rotate(m_rotation);
    transform.translate(-base.center().x(), -base.center().y());

    return {transform.map(base.topLeft()), transform.map(base.topRight()),
            transform.map(base.bottomRight()), transform.map(base.bottomLeft())};
}

QRectF AnnoShape::boundingRect() const
{
    if (m_type == ShapeType::Ellipse) {
        const QRectF box = rect();
        if (!isRotated())
            return box;
        const double turn = m_rotation * M_PI / 180.0;
        const double a = box.width() / 2.0;
        const double b = box.height() / 2.0;
        const double x = std::hypot(a * std::cos(turn), b * std::sin(turn));
        const double y = std::hypot(a * std::sin(turn), b * std::cos(turn));
        return QRectF(box.center().x() - x, box.center().y() - y, 2 * x, 2 * y);
    }
    if (isCurved())
        return boundsOf(outline());
    if (m_type == ShapeType::Rect)
        return isRotated() ? boundsOf(rotatedRectCorners()) : rect();

    // For point-bearing shapes, unlabeled points carry no position information
    // and must not drag the bounds towards the origin.
    QVector<QPointF> labeled;
    labeled.reserve(m_points.size());
    for (int i = 0; i < m_points.size(); ++i) {
        if (visibilityAt(i) != PointVisibility::NotLabeled)
            labeled.append(m_points.at(i));
    }
    return boundsOf(labeled);
}

QJsonObject AnnoShape::toJson() const
{
    QJsonArray points;
    for (const QPointF &p : m_points)
        points.append(QJsonArray{p.x(), p.y()});

    QJsonArray visibility;
    for (int flag : m_visibility)
        visibility.append(flag);

    QJsonObject obj;
    obj["id"] = m_id;
    obj["type"] = shapeTypeToString(m_type);
    obj["points"] = points;
    obj["visibility"] = visibility;
    obj["labelId"] = m_labelId;
    obj["trackId"] = m_trackId;
    obj["source"] = sourceToString(m_source);
    if (!qFuzzyIsNull(m_rotation))
        obj["rotation"] = m_rotation;
    if (isCurved()) {
        QJsonArray curve;
        for (const QPointF &p : m_curve)
            curve.append(QJsonArray{p.x(), p.y()});
        obj["curve"] = curve;
    }
    if (!m_attributes.isEmpty())
        obj["attributes"] = QJsonObject::fromVariantMap(m_attributes);
    if (m_locked)
        obj["locked"] = true;
    if (!m_text.isEmpty())
        obj["text"] = m_text.toJson();
    return obj;
}

AnnoShape AnnoShape::fromJson(const QJsonObject &obj)
{
    AnnoShape shape;
    shape.m_type = shapeTypeFromString(obj["type"].toString());

    QVector<QPointF> points;
    const QJsonArray pointsArray = obj["points"].toArray();
    points.reserve(pointsArray.size());
    for (const QJsonValue &v : pointsArray) {
        const QJsonArray pair = v.toArray();
        if (pair.size() == 2)
            points.append(QPointF(pair.at(0).toDouble(), pair.at(1).toDouble()));
    }
    shape.setPoints(points);

    if (obj.contains("curve")) {
        QVector<QPointF> curve;
        for (const QJsonValue &v : obj["curve"].toArray())
            curve.append(QPointF(v.toArray().at(0).toDouble(), v.toArray().at(1).toDouble()));
        shape.setCurve(curve);
    }

    // Projects written before visibility flags existed simply have every point
    // visible, which setPoints() already arranged.
    if (obj.contains("visibility")) {
        QVector<int> flags;
        const QJsonArray visibilityArray = obj["visibility"].toArray();
        flags.reserve(visibilityArray.size());
        for (const QJsonValue &v : visibilityArray)
            flags.append(v.toInt(static_cast<int>(PointVisibility::Visible)));
        shape.setVisibilityFlags(flags);
    }

    shape.m_labelId = obj["labelId"].toInt(-1);
    shape.m_trackId = obj["trackId"].toInt(-1);
    shape.m_source = sourceFromString(obj["source"].toString());
    shape.m_rotation = obj["rotation"].toDouble(0.0);
    shape.m_attributes = obj["attributes"].toObject().toVariantMap();
    shape.m_locked = obj["locked"].toBool(false);
    if (obj["text"].isObject())
        shape.m_text = ShapeText::fromJson(obj["text"].toObject());
    shape.m_id = obj["id"].toString();
    shape.initIdentity();
    return shape;
}
