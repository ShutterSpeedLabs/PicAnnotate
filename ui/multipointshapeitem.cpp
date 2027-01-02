#include "multipointshapeitem.h"
#include "canvasutil.h"
#include "vertexhandle.h"

#include <QFontMetricsF>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSimpleTextItem>
#include <QPainter>
#include <QPainterPathStroker>
#include <QStyleOptionGraphicsItem>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

constexpr int kManyPoints = 24;
constexpr qreal kNamePoints = 7.0;   // size of the names of points, on the screen

// Handles are plain QGraphicsItems, so they cannot deleteLater(). One may be
// the item whose mouse handler led here, so it is taken out of the scene now
// and destroyed once the event is over.
void deleteHandlesLater(const QVector<VertexHandle *> &handles)
{
    if (handles.isEmpty())
        return;
    for (VertexHandle *handle : handles) {
        if (QGraphicsScene *scene = handle->scene())
            scene->removeItem(handle);
        else
            handle->setParentItem(nullptr);
    }
    QTimer::singleShot(0, [handles] { qDeleteAll(handles); });
}

QPointF closestOnSegment(const QPointF &a, const QPointF &b, const QPointF &p)
{
    const QPointF ab = b - a;
    const double lengthSquared = ab.x() * ab.x() + ab.y() * ab.y();
    if (lengthSquared <= 0.0)
        return a;
    const double t = std::clamp(((p.x() - a.x()) * ab.x() + (p.y() - a.y()) * ab.y()) / lengthSquared,
                                0.0, 1.0);
    return a + ab * t;
}

double distance(const QPointF &a, const QPointF &b)
{
    return std::hypot(a.x() - b.x(), a.y() - b.y());
}

} // namespace

MultiPointShapeItem::MultiPointShapeItem(const QVector<QPointF> &points, const QVector<int> &visibility,
                                         int shapeIndex, const QColor &color, const Config &config,
                                         QGraphicsItem *parent)
    : QGraphicsObject(parent)
    , m_shapeIndex(shapeIndex)
    , m_color(color)
    , m_config(config)
    , m_points(points)
    , m_visibility(visibility)
{
    setFlag(QGraphicsItem::ItemIsSelectable, true);
    setCursor(Qt::SizeAllCursor);

    while (m_visibility.size() < m_points.size())
        m_visibility.append(static_cast<int>(PointVisibility::Visible));

    rebuildHandles();
    applyLabel();
    measureNames();
}

void MultiPointShapeItem::measureNames()
{
    qreal reach = 0.0;
    if (showsPointNames()) {
        QFont font;
        font.setPointSizeF(kNamePoints);
        const QFontMetricsF metrics(font);
        for (const QString &name : std::as_const(m_config.pointNames))
            reach = std::max(reach, metrics.horizontalAdvance(name));
        reach = 1.25 * reach + 10.0;   // the font of the view may be a little wider
    }
    if (reach == m_namesReach)
        return;
    prepareGeometryChange();
    m_namesReach = reach;
}

bool MultiPointShapeItem::canEditPoints() const
{
    return m_config.type == ShapeType::Polygon || m_config.type == ShapeType::Polyline;
}

int MultiPointShapeItem::minimumPoints() const
{
    return m_config.type == ShapeType::Polygon ? 3 : 2;
}

bool MultiPointShapeItem::wantsHandles() const
{
    return !canEditPoints() || m_points.size() <= kManyPoints || isSelected();
}

void MultiPointShapeItem::rebuildHandles()
{
    deleteHandlesLater(m_handles);
    m_handles.clear();

    m_applying = true;
    for (int i = 0; i < m_points.size() && wantsHandles(); ++i) {
        auto *handle = new VertexHandle(i, this);
        handle->setPos(m_points.at(i));
        m_handles.append(handle);
    }
    m_applying = false;
    applyHandleStyles();
    if (m_locked)
        setLocked(true);
}

void MultiPointShapeItem::moveHandlesToPoints()
{
    m_applying = true;
    for (int i = 0; i < m_handles.size() && i < m_points.size(); ++i)
        m_handles.at(i)->setPos(m_points.at(i));
    m_applying = false;
}

void MultiPointShapeItem::applyLabel()
{
    if (m_config.labelText.isEmpty()) {
        delete m_labelItem;
        m_labelItem = nullptr;
        return;
    }
    if (!m_labelItem) {
        m_labelItem = new QGraphicsSimpleTextItem(this);
        // Constant on-screen size, and transparent to the mouse so it cannot
        // swallow a click meant for a vertex handle underneath it.
        m_labelItem->setFlag(QGraphicsItem::ItemIgnoresTransformations, true);
        m_labelItem->setAcceptedMouseButtons(Qt::NoButton);

        QFont font = m_labelItem->font();
        font.setPointSizeF(8.0);
        font.setBold(true);
        m_labelItem->setFont(font);
    }
    m_labelItem->setText(m_config.labelText);
    m_labelItem->setBrush(m_color);
    m_labelItem->setVisible(m_config.showLabel);
    updateLabelPos();
}

void MultiPointShapeItem::applyShape(const QVector<QPointF> &points, const QVector<int> &visibility,
                                     const QColor &color, const Config &config)
{
    // Before anything that boundingRect() looks at, the curve among it: the scene finds the item
    // by the room it had. Else it keeps it, and paints it after it was deleted.
    prepareGeometryChange();
    m_color = color;
    m_config = config;

    if (!isInteracting()) {
        m_points = points;
        if (m_handles.size() == (wantsHandles() ? m_points.size() : 0)) {
            moveHandlesToPoints();
        } else {
            rebuildHandles();
            if (m_activeVertex >= m_points.size())
                m_activeVertex = -1;
        }
    }

    m_visibility = visibility;
    while (m_visibility.size() < m_points.size())
        m_visibility.append(static_cast<int>(PointVisibility::Visible));

    applyHandleStyles();
    applyLabel();
    measureNames();
    update();
}

void MultiPointShapeItem::setBounds(const QRectF &bounds)
{
    m_config.bounds = bounds;
}

void MultiPointShapeItem::setFillAlpha(int alpha)
{
    if (alpha == m_fillAlpha)
        return;
    m_fillAlpha = alpha;
    update();
}

void MultiPointShapeItem::setLocked(bool locked)
{
    m_locked = locked;
    setCursor(locked ? Qt::ArrowCursor : Qt::SizeAllCursor);
    for (VertexHandle *handle : std::as_const(m_handles)) {
        handle->setFlag(QGraphicsItem::ItemIsMovable, !locked);
        handle->setCursor(locked ? Qt::ArrowCursor : Qt::SizeAllCursor);
    }
}

QPointF MultiPointShapeItem::clampToBounds(const QPointF &point) const
{
    // Stored points are shown where they are, even outside the bounds; only
    // the user's own drags are kept inside.
    if (m_applying)
        return point;
    return CanvasUtil::clamp(point, m_config.bounds);
}

PointVisibility MultiPointShapeItem::visibilityAt(int index) const
{
    if (index < 0 || index >= m_visibility.size())
        return PointVisibility::Visible;
    return static_cast<PointVisibility>(m_visibility.at(index));
}

void MultiPointShapeItem::applyHandleStyles()
{
    for (int i = 0; i < m_handles.size(); ++i) {
        m_handles.at(i)->setVisibilityState(visibilityAt(i), m_color, i == m_activeVertex);
        if (canEditPoints())
            m_handles.at(i)->setToolTip(QString());   // it speaks of the right-click, which does nothing here
        if (i < m_config.pointNames.size()) {
            m_handles.at(i)->setToolTip(QStringLiteral("%1 — %2")
                                            .arg(m_config.pointNames.at(i),
                                                 m_handles.at(i)->toolTip()));
        }
    }
}

QRectF MultiPointShapeItem::boundingRect() const
{
    if (m_points.isEmpty())
        return QRectF();

    // Tracked as min/max rather than via QRectF::united(), which discards the
    // null (zero-size) rects a single point produces and would leave the bounds
    // sitting on the first point only — clipping the rest of the shape.
    double minX = m_points.first().x();
    double maxX = minX;
    double minY = m_points.first().y();
    double maxY = minY;

    // A curve stays within its points and handles.
    QVector<QPointF> reach = m_points;
    for (int i = 0; isCurved() && i < m_config.curve.size(); ++i)
        reach.append(m_points.at(i / 2) + m_config.curve.at(i));
    for (const QPointF &p : std::as_const(reach)) {
        minX = qMin(minX, p.x());
        maxX = qMax(maxX, p.x());
        minY = qMin(minY, p.y());
        maxY = qMax(maxY, p.y());
    }
    // Room for the hit tolerance and the names, which are in screen pixels.
    const qreal margin = 10.0 + std::max(kHitTolerancePx, m_namesReach) * m_scale;
    return QRectF(minX, minY, maxX - minX, maxY - minY).adjusted(-margin, -margin, margin, margin);
}

void MultiPointShapeItem::viewScaleChanged()
{
    prepareGeometryChange();
    m_scale = CanvasUtil::scenePerPixel(this);
}

QPainterPath MultiPointShapeItem::outlinePath() const
{
    QPainterPath path;
    if (m_points.isEmpty())
        return path;

    if (!m_config.edges.isEmpty()) {
        for (const auto &edge : m_config.edges) {
            if (edge.first >= m_points.size() || edge.second >= m_points.size())
                continue;
            path.moveTo(m_points.at(edge.first));
            path.lineTo(m_points.at(edge.second));
        }
        return path;
    }

    path.moveTo(m_points.first());
    if (isCurved()) {
        const int n = m_points.size();
        const int edges = m_config.closed && n >= 3 ? n : n - 1;
        for (int i = 0; i < edges; ++i) {
            const int next = (i + 1) % n;
            path.cubicTo(m_points.at(i) + m_config.curve.at(2 * i + 1), m_points.at(next) + m_config.curve.at(2 * next), m_points.at(next));
        }
        return path;
    }
    for (int i = 1; i < m_points.size(); ++i)
        path.lineTo(m_points.at(i));
    if (m_config.closed && m_points.size() >= 3)
        path.closeSubpath();
    return path;
}

QPainterPath MultiPointShapeItem::shape() const
{
    // What a click hits: the outline give or take a few screen pixels, plus the
    // inside of a polygon. The bounding box would also catch clicks well away
    // from a thin diagonal shape and steal them from whatever is underneath.
    QPainterPathStroker stroker;
    stroker.setWidth(2.0 * kHitTolerancePx * CanvasUtil::scenePerPixel(this));
    stroker.setCapStyle(Qt::RoundCap);
    stroker.setJoinStyle(Qt::RoundJoin);
    QPainterPath hit = stroker.createStroke(outlinePath());
    hit.setFillRule(Qt::WindingFill);
    if (m_config.closed && m_points.size() >= 3)
        hit.addPath(isCurved() ? outlinePath() : [this] { QPainterPath p; p.addPolygon(QPolygonF(m_points)); return p; }());
    if (isSelected() && isCurved() && m_activeVertex >= 0) {
        const double radius = kHitTolerancePx * CanvasUtil::scenePerPixel(this);
        for (int side : {0, 1})
            hit.addEllipse(m_points.at(m_activeVertex) + m_config.curve.at(2 * m_activeVertex + side), radius, radius);
    }
    return hit;
}

void MultiPointShapeItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *)
{
    if (m_points.size() < 2)
        return;

    const bool selected = option->state & QStyle::State_Selected;

    // Cosmetic pens keep a constant on-screen width, so outlines stay visible on
    // a zoomed-out 4K frame and do not turn into bars when zoomed in.
    const qreal width = (m_config.interpolated ? 1.0 : 2.0) + (selected ? 1.0 : 0.0);
    QPen solidPen(selected ? m_color.lighter(130) : m_color, width,
                  m_config.interpolated ? Qt::DashLine : m_config.partlyHidden ? Qt::DashDotLine : Qt::SolidLine);
    solidPen.setCosmetic(true);
    // An edge touching an occluded joint is drawn dotted so the annotator can see
    // at a glance which parts of the pose are inferred rather than observed.
    QPen occludedPen(m_color, 1, Qt::DotLine);
    occludedPen.setCosmetic(true);

    const auto isDrawable = [this](int index) {
        return visibilityAt(index) != PointVisibility::NotLabeled;
    };

    if (!m_config.edges.isEmpty()) {
        for (const auto &edge : m_config.edges) {
            if (edge.first >= m_points.size() || edge.second >= m_points.size())
                continue;
            if (!isDrawable(edge.first) || !isDrawable(edge.second))
                continue;

            const bool occluded = visibilityAt(edge.first) == PointVisibility::Occluded
                               || visibilityAt(edge.second) == PointVisibility::Occluded;
            painter->setPen(occluded ? occludedPen : solidPen);
            painter->drawLine(m_points.at(edge.first), m_points.at(edge.second));
        }
    } else if (m_config.closed) {
        QColor fill = m_color;
        fill.setAlpha(m_config.interpolated ? m_fillAlpha / 2
                                            : std::min(255, m_fillAlpha + (selected ? 30 : 0)));
        painter->setPen(solidPen);
        painter->setBrush(fill);
        if (isCurved())
            painter->drawPath(outlinePath());
        else
            painter->drawPolygon(QPolygonF(m_points));
    } else {
        painter->setPen(solidPen);
        painter->setBrush(Qt::NoBrush);
        if (isCurved())
            painter->drawPath(outlinePath());
        else
            painter->drawPolyline(QPolygonF(m_points));
    }
    if (selected && isCurved() && m_activeVertex >= 0 && m_activeVertex < m_points.size()) {
        // The handles of the point that was clicked: pull them to bend the curve.
        const double radius = 3.5 * CanvasUtil::scenePerPixel(this);
        QPen thin(Qt::white, 1);
        thin.setCosmetic(true);
        const QPointF at = m_points.at(m_activeVertex);
        for (int side : {0, 1}) {
            const QPointF end = at + m_config.curve.at(2 * m_activeVertex + side);
            painter->setPen(thin);
            painter->drawLine(at, end);
            painter->setBrush(m_color);
            painter->drawEllipse(end, radius, radius);
        }
    }

    if (showsPointNames()) {
        // On the screen, not on the image: there they cannot be read on a large photo.
        const QTransform toScreen = painter->worldTransform();
        painter->save();
        painter->resetTransform();
        QFont font = painter->font();
        font.setPointSizeF(kNamePoints);
        painter->setFont(font);
        painter->setPen(m_color.darker(140));
        for (int i = 0; i < m_points.size() && i < m_config.pointNames.size(); ++i) {
            if (!isDrawable(i))
                continue;
            painter->drawText(toScreen.map(m_points.at(i)) + QPointF(6, -4), m_config.pointNames.at(i));
        }
        painter->restore();
    }
}

// ---- point editing ------------------------------------------------------------

void MultiPointShapeItem::handleMoved(int index, const QPointF &newPos)
{
    if (m_applying || index < 0 || index >= m_points.size())
        return;
    prepareGeometryChange();
    m_points[index] = newPos;
    updateLabelPos();
    update();
}

void MultiPointShapeItem::handlePressed(int index, Qt::KeyboardModifiers modifiers)
{
    CanvasUtil::selectOnPress(this, modifiers);
    if (m_locked)
        return;
    m_activeVertex = index;
    applyHandleStyles();
    m_draggingHandle = true;
    m_pointsAtPress = m_points;
}

void MultiPointShapeItem::handleReleased()
{
    // A Shift+click that removed a vertex never started a drag.
    if (!m_draggingHandle)
        return;
    m_draggingHandle = false;
    // A click that moved nothing commits nothing, rather than an empty undo step.
    if (m_points != m_pointsAtPress)
        emit geometryChanged(m_shapeIndex, m_points);
}

int MultiPointShapeItem::curveHandleAt(const QPointF &pos) const
{
    if (!isCurved() || m_locked || m_activeVertex < 0 || m_activeVertex >= m_points.size())
        return -1;
    const double radius = (kHitTolerancePx + 1.0) * CanvasUtil::scenePerPixel(this);
    for (int side : {1, 0}) {
        const QPointF offset = m_config.curve.at(2 * m_activeVertex + side);
        if (!offset.isNull() && distance(m_points.at(m_activeVertex) + offset, pos) <= radius)
            return side;
    }
    return -1;
}

void MultiPointShapeItem::toggleCurve(int index)
{
    if (m_locked || !canEditPoints() || index < 0 || index >= m_points.size() || m_points.size() < 3)
        return;
    QVector<QPointF> curve = isCurved() ? m_config.curve : QVector<QPointF>(2 * m_points.size());
    if (!curve.at(2 * index).isNull() || !curve.at(2 * index + 1).isNull()) {
        curve[2 * index] = curve[2 * index + 1] = QPointF();
    } else {
        const QVector<QPointF> smooth = AnnoShape::smoothCurve(m_points, m_config.closed);
        curve[2 * index] = smooth.at(2 * index);
        curve[2 * index + 1] = smooth.at(2 * index + 1);
    }
    // Not from inside the click, as in removeVertex().
    QTimer::singleShot(0, this, [this, curve] { emit curveChanged(m_shapeIndex, m_points, curve); });
}

bool MultiPointShapeItem::removeVertex(int index)
{
    if (m_locked || !canEditPoints() || index < 0 || index >= m_points.size()
        || m_points.size() <= minimumPoints()) {
        return false;
    }
    QVector<QPointF> points = m_points;
    points.remove(index);
    m_activeVertex = -1;
    if (isCurved()) {
        QVector<QPointF> curve = m_config.curve;
        curve.remove(2 * index, 2);
        QTimer::singleShot(0, this, [this, points, curve] { emit curveChanged(m_shapeIndex, points, curve); });
        return true;
    }
    // Not emitted from inside the click that asked for it: the edit rebuilds
    // the handles, and the clicked one must not leave the scene while the
    // scene is still delivering that click to it.
    QTimer::singleShot(0, this, [this, points] { emit geometryChanged(m_shapeIndex, points); });
    return true;
}

bool MultiPointShapeItem::removeActiveVertex()
{
    return isSelected() && removeVertex(m_activeVertex);
}

int MultiPointShapeItem::edgeAt(const QPointF &pos, QPointF *onEdge) const
{
    const int n = m_points.size();
    if (n < 2)
        return -1;
    const int edgeCount = (m_config.closed && n >= 3) ? n : n - 1;
    const double tolerance = kHitTolerancePx * CanvasUtil::scenePerPixel(this);

    int best = -1;
    double bestDistance = std::numeric_limits<double>::max();
    for (int i = 0; i < edgeCount; ++i) {
        const QPointF candidate = closestOnSegment(m_points.at(i), m_points.at((i + 1) % n), pos);
        const double d = distance(candidate, pos);
        if (d < bestDistance) {
            bestDistance = d;
            best = i;
            if (onEdge)
                *onEdge = candidate;
        }
    }
    return bestDistance <= tolerance ? best : -1;
}

bool MultiPointShapeItem::insertVertexAt(const QPointF &pos)
{
    if (m_locked || !canEditPoints())
        return false;
    QPointF onEdge;
    const int edge = edgeAt(pos, &onEdge);
    if (edge < 0)
        return false;

    QVector<QPointF> points = m_points;
    points.insert(edge + 1, CanvasUtil::clamp(onEdge, m_config.bounds));
    m_activeVertex = edge + 1;
    if (isCurved()) {
        QVector<QPointF> curve = m_config.curve;
        curve.insert(2 * (edge + 1), 2, QPointF());
        emit curveChanged(m_shapeIndex, points, curve);
        return true;
    }
    emit geometryChanged(m_shapeIndex, points);
    return true;
}

void MultiPointShapeItem::mousePressEvent(QGraphicsSceneMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        event->ignore();
        return;
    }

    if (event->modifiers().testFlag(Qt::AltModifier) && insertVertexAt(event->pos())) {
        event->accept();
        return;
    }

    if (isSelected()) {
        m_curveHandle = curveHandleAt(event->pos());
        if (m_curveHandle >= 0) {
            m_curveAtPress = m_config.curve;
            event->accept();
            return;
        }
    }

    CanvasUtil::selectOnPress(this, event->modifiers());
    if (m_activeVertex >= 0) {
        m_activeVertex = -1;
        applyHandleStyles();
    }

    // A Ctrl+click that just deselected the shape does not also start a move.
    if (isSelected() && !m_locked && m_points.size() >= 2) {
        m_movingBody = true;
        m_moveStartScene = event->scenePos();
        m_pointsAtPress = m_points;
    }
    event->accept();
}

void MultiPointShapeItem::mouseMoveEvent(QGraphicsSceneMouseEvent *event)
{
    if (m_curveHandle >= 0) {
        prepareGeometryChange();
        const QPointF offset = event->pos() - m_points.at(m_activeVertex);
        m_config.curve[2 * m_activeVertex + m_curveHandle] = offset;
        // The other side stays in line, so that the curve has no kink; Alt makes one.
        QPointF &other = m_config.curve[2 * m_activeVertex + 1 - m_curveHandle];
        const double length = std::hypot(offset.x(), offset.y());
        if (!event->modifiers().testFlag(Qt::AltModifier) && length > 1e-6 && !other.isNull())
            other = -offset * std::hypot(other.x(), other.y()) / length;
        update();
        return;
    }
    if (!m_movingBody)
        return;

    QPointF delta = event->scenePos() - m_moveStartScene;
    const QRectF &bounds = m_config.bounds;
    if (!bounds.isEmpty() && !m_pointsAtPress.isEmpty()) {
        // Keep the whole shape inside by limiting how far it may travel.
        const QRectF extent = QPolygonF(m_pointsAtPress).boundingRect();
        const double minDx = bounds.left() - extent.left();
        const double maxDx = bounds.right() - extent.right();
        const double minDy = bounds.top() - extent.top();
        const double maxDy = bounds.bottom() - extent.bottom();
        delta.setX(minDx <= maxDx ? std::clamp(delta.x(), minDx, maxDx) : minDx);
        delta.setY(minDy <= maxDy ? std::clamp(delta.y(), minDy, maxDy) : minDy);
    }

    prepareGeometryChange();
    for (int i = 0; i < m_points.size() && i < m_pointsAtPress.size(); ++i)
        m_points[i] = m_pointsAtPress.at(i) + delta;
    CanvasUtil::dragOthers(this, delta);
    moveHandlesToPoints();
    updateLabelPos();
    update();
}

void MultiPointShapeItem::mouseReleaseEvent(QGraphicsSceneMouseEvent *event)
{
    if (m_curveHandle >= 0) {
        m_curveHandle = -1;
        if (m_config.curve != m_curveAtPress)
            emit curveChanged(m_shapeIndex, m_points, m_config.curve);
        return;
    }
    const bool wasMoving = m_movingBody;
    m_movingBody = false;
    // Not after Alt+click, which has put a new point on the edge.
    if (!event->modifiers().testFlag(Qt::AltModifier))
        CanvasUtil::selectOnRelease(this, event);
    if (!wasMoving)
        return;
    CanvasUtil::dragOthers(this, QPointF());
    // Emitted last: the handler may update this item.
    if (m_points != m_pointsAtPress)
        emit geometryChanged(m_shapeIndex, m_points);
}

void MultiPointShapeItem::mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && insertVertexAt(event->pos())) {
        event->accept();
        return;
    }
    QGraphicsObject::mouseDoubleClickEvent(event);
}

QVariant MultiPointShapeItem::itemChange(GraphicsItemChange change, const QVariant &value)
{
    if (change == ItemSelectedHasChanged && !value.toBool() && m_activeVertex >= 0) {
        prepareGeometryChange();
        m_activeVertex = -1;
        applyHandleStyles();
    }
    if (change == ItemSelectedHasChanged && m_handles.size() != (wantsHandles() ? m_points.size() : 0))
        rebuildHandles();
    return QGraphicsObject::itemChange(change, value);
}

void MultiPointShapeItem::setLabelVisible(bool visible)
{
    m_config.showLabel = visible;
    if (m_labelItem)
        m_labelItem->setVisible(visible);
}

void MultiPointShapeItem::updateLabelPos()
{
    if (!m_labelItem || m_points.isEmpty())
        return;

    // The topmost point, so the caption sits at the visual top of the shape
    // rather than wherever the point list happens to start.
    QPointF anchor = m_points.first();
    for (const QPointF &p : m_points) {
        if (p.y() < anchor.y())
            anchor = p;
    }
    m_labelItem->setPos(anchor);
}

void MultiPointShapeItem::setShowPointNames(bool show)
{
    if (m_config.showPointNames == show)
        return;
    m_config.showPointNames = show;
    measureNames();
    update();
}

void MultiPointShapeItem::cycleVisibility(int index)
{
    // The points of an outline are neither hidden nor missing, and a locked shape stays as it is.
    if (m_locked || canEditPoints() || index < 0 || index >= m_visibility.size())
        return;

    switch (visibilityAt(index)) {
    case PointVisibility::Visible:
        m_visibility[index] = static_cast<int>(PointVisibility::Occluded);
        break;
    case PointVisibility::Occluded:
        m_visibility[index] = static_cast<int>(PointVisibility::NotLabeled);
        break;
    case PointVisibility::NotLabeled:
        m_visibility[index] = static_cast<int>(PointVisibility::Visible);
        break;
    }

    applyHandleStyles();
    update();
    emit visibilityChanged(m_shapeIndex, m_visibility);
}
