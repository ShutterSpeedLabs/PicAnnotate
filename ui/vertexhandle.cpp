#include "vertexhandle.h"
#include "canvasutil.h"
#include "multipointshapeitem.h"

#include <QCursor>
#include <QGraphicsSceneMouseEvent>
#include <QPen>

namespace {
constexpr qreal kHandleRadius = 4.0;
constexpr qreal kActiveHandleRadius = 5.5;
const QColor kActiveRing(0x4f, 0x8c, 0xff);
} // namespace

VertexHandle::VertexHandle(int index, MultiPointShapeItem *owner)
    : QGraphicsEllipseItem(-kHandleRadius, -kHandleRadius, kHandleRadius * 2, kHandleRadius * 2, owner)
    , m_index(index)
    , m_owner(owner)
{
    setFlag(QGraphicsItem::ItemIsMovable, true);
    setFlag(QGraphicsItem::ItemSendsGeometryChanges, true);
    // A constant size on screen: in image pixels a handle is invisible on a
    // zoomed-out 4K frame and a blob when zoomed in.
    setFlag(QGraphicsItem::ItemIgnoresTransformations, true);
    setCursor(Qt::SizeAllCursor);
    setZValue(1);
}

void VertexHandle::setVisibilityState(PointVisibility visibility, const QColor &shapeColor,
                                      bool active)
{
    const qreal radius = active ? kActiveHandleRadius : kHandleRadius;
    setRect(-radius, -radius, radius * 2, radius * 2);

    switch (visibility) {
    case PointVisibility::Visible:
        setBrush(Qt::white);
        setPen(QPen(Qt::black, 1));
        setToolTip(QStringLiteral("Visible (v=2) — right-click to change"));
        break;
    case PointVisibility::Occluded:
        // Hollow, shape-coloured outline: annotated but hidden in the image.
        setBrush(Qt::NoBrush);
        setPen(QPen(shapeColor, 2));
        setToolTip(QStringLiteral("Occluded (v=1) — right-click to change"));
        break;
    case PointVisibility::NotLabeled:
        setBrush(QColor(120, 120, 120, 90));
        setPen(QPen(QColor(90, 90, 90), 1, Qt::DotLine));
        setToolTip(QStringLiteral("Not labeled (v=0) — right-click to change"));
        break;
    }

    // The last vertex clicked, which Delete removes, wears the accent ring.
    if (active)
        setPen(QPen(kActiveRing, 2.5));
}

QVariant VertexHandle::itemChange(GraphicsItemChange change, const QVariant &value)
{
    if (change == ItemPositionChange)
        return m_owner->clampToBounds(value.toPointF());
    if (change == ItemPositionHasChanged)
        m_owner->handleMoved(m_index, value.toPointF());
    return QGraphicsEllipseItem::itemChange(change, value);
}

void VertexHandle::mousePressEvent(QGraphicsSceneMouseEvent *event)
{
    // Right-click cycles visible -> occluded -> not labeled, which is the fastest
    // way through a skeleton where only some joints are in frame.
    if (event->button() == Qt::RightButton) {
        m_owner->cycleVisibility(m_index);
        event->accept();
        return;
    }
    // Shift+click removes the vertex (polygons and polylines only).
    if (event->button() == Qt::LeftButton && event->modifiers().testFlag(Qt::ShiftModifier)) {
        m_owner->removeVertex(m_index);
        event->accept();
        return;
    }
    m_owner->handlePressed(m_index, event->modifiers());
    QGraphicsEllipseItem::mousePressEvent(event);
}

void VertexHandle::mouseReleaseEvent(QGraphicsSceneMouseEvent *event)
{
    QGraphicsEllipseItem::mouseReleaseEvent(event);
    if (!event->modifiers().testFlag(Qt::ShiftModifier))   // that one has removed the point
        CanvasUtil::selectOnRelease(m_owner, event);
    // Last: the owner may emit an edit that updates this handle.
    m_owner->handleReleased();
}

void VertexHandle::mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_owner->toggleCurve(m_index);
        event->accept();
        return;
    }
    QGraphicsEllipseItem::mouseDoubleClickEvent(event);
}
