#include "rectshapeitem.h"
#include "canvasutil.h"

#include <QGraphicsSimpleTextItem>

#include <QCursor>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QPainter>
#include <QPen>
#include <QStyleOptionGraphicsItem>

#include <algorithm>
#include <cmath>

RectShapeItem::RectShapeItem(const QRectF &rect, int shapeIndex, const QColor &color,
                             bool interpolated, double rotation, QGraphicsItem *parent)
    : QGraphicsRectItem(rect, parent)
    , m_shapeIndex(shapeIndex)
{
    setFlag(QGraphicsItem::ItemIsSelectable, true);
    setAcceptHoverEvents(true);

    // The item's transform carries the angle, so every hit test below can work in
    // the unrotated frame and stay simple.
    setTransformOriginPoint(rect.center());
    setRotation(rotation);
    applyStyle(color, interpolated);
}

void RectShapeItem::setFillAlpha(int alpha)
{
    if (alpha == m_fillAlpha)
        return;
    m_fillAlpha = alpha;
    applyStyle(m_color, m_interpolated);
}

void RectShapeItem::setEllipse(bool ellipse)
{
    if (ellipse == m_ellipse)
        return;
    prepareGeometryChange();
    m_ellipse = ellipse;
    update();
}

void RectShapeItem::setPartlyHidden(bool hidden)
{
    if (hidden == m_partlyHidden)
        return;
    m_partlyHidden = hidden;
    applyStyle(m_color, m_interpolated);
}

void RectShapeItem::applyStyle(const QColor &color, bool interpolated)
{
    m_color = color;
    m_interpolated = interpolated;
    // Cosmetic pens keep a constant on-screen width at any zoom.
    if (interpolated) {
        QPen pen(color, 1, Qt::DashLine);
        pen.setCosmetic(true);
        setPen(pen);
        setBrush(Qt::NoBrush);
        setToolTip(QStringLiteral("Interpolated between keyframes — edit to pin a keyframe here"));
    } else {
        QColor fillColor = color;
        fillColor.setAlpha(m_fillAlpha);
        QPen pen(color, 2, m_partlyHidden ? Qt::DashDotLine : Qt::SolidLine);
        pen.setCosmetic(true);
        setPen(pen);
        setBrush(fillColor);
        setToolTip(QString());
    }
    if (m_labelItem)
        m_labelItem->setBrush(color);
}

void RectShapeItem::applyShape(const QRectF &rect, double rotation, const QColor &color,
                               bool interpolated)
{
    applyStyle(color, interpolated);
    if (isInteracting())
        return;
    if (rect != this->rect()) {
        prepareGeometryChange();
        setRect(rect);
    }
    setTransformOriginPoint(rect.center());
    setRotation(rotation);
    updateLabelPos();
}

QPointF RectShapeItem::rotationHandlePos() const
{
    const QRectF r = rect();
    return QPointF(r.center().x(), r.top() - kRotateHandleOffset);
}

QRectF RectShapeItem::boundingRect() const
{
    // Room for the rotation handle and its stem, which sit outside the box.
    const qreal margin = kRotateHandleOffset + kRotateHandleRadius + 2.0;
    return QGraphicsRectItem::boundingRect().adjusted(-margin, -margin, margin, margin);
}

QPainterPath RectShapeItem::shape() const
{
    // Without the handle in the shape, clicks on it fall through to the scene and
    // rotation becomes unreachable.
    QPainterPath path;
    // The corners of an ellipse are its handles, once it is selected.
    if (m_ellipse && !isSelected())
        path.addEllipse(rect());
    else
        path.addRect(rect());

    const QPointF handle = rotationHandlePos();
    path.addEllipse(handle, kRotateHandleRadius + 3.0, kRotateHandleRadius + 3.0);
    return path;
}

void RectShapeItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget)
{
    if (m_ellipse) {
        painter->setPen(pen());
        painter->setBrush(brush());
        painter->drawEllipse(rect());
        if (option->state & QStyle::State_Selected) {
            QPen frame(pen().color(), 1, Qt::DotLine);
            frame.setCosmetic(true);
            painter->setPen(frame);
            painter->setBrush(Qt::NoBrush);
            painter->drawRect(rect());
        }
    } else {
        QGraphicsRectItem::paint(painter, option, widget);
    }

    // Only on the selected box: drawn for every box at once it is just clutter.
    if (!(option->state & QStyle::State_Selected))
        return;

    const QColor handleColor = pen().color();
    const QPointF handle = rotationHandlePos();

    painter->save();
    painter->setPen(QPen(handleColor, 1, Qt::DotLine));
    painter->drawLine(QPointF(rect().center().x(), rect().top()), handle);
    painter->setPen(QPen(handleColor, 1));
    painter->setBrush(Qt::white);
    painter->drawEllipse(handle, kRotateHandleRadius, kRotateHandleRadius);
    painter->restore();
}

RectShapeItem::DragMode RectShapeItem::hitTest(const QPointF &pos) const
{
    // The rotation handle wins over everything, including the corner nearest it.
    if (isSelected()) {
        const QPointF toHandle = pos - rotationHandlePos();
        if (std::hypot(toHandle.x(), toHandle.y()) <= kRotateHandleRadius + 4.0)
            return DragMode::Rotate;
    }

    const QRectF r = rect();
    const bool nearLeft = qAbs(pos.x() - r.left()) <= kHandleMargin;
    const bool nearRight = qAbs(pos.x() - r.right()) <= kHandleMargin;
    const bool nearTop = qAbs(pos.y() - r.top()) <= kHandleMargin;
    const bool nearBottom = qAbs(pos.y() - r.bottom()) <= kHandleMargin;

    if (nearLeft && nearTop)
        return DragMode::ResizeTopLeft;
    if (nearRight && nearTop)
        return DragMode::ResizeTopRight;
    if (nearLeft && nearBottom)
        return DragMode::ResizeBottomLeft;
    if (nearRight && nearBottom)
        return DragMode::ResizeBottomRight;
    if (r.contains(pos))
        return DragMode::Move;
    return DragMode::None;
}

Qt::CursorShape RectShapeItem::cursorForDragMode(DragMode mode)
{
    switch (mode) {
    case DragMode::ResizeTopLeft:
    case DragMode::ResizeBottomRight:
        return Qt::SizeFDiagCursor;
    case DragMode::ResizeTopRight:
    case DragMode::ResizeBottomLeft:
        return Qt::SizeBDiagCursor;
    case DragMode::Move:
        return Qt::SizeAllCursor;
    case DragMode::Rotate:
        return Qt::CrossCursor;
    default:
        return Qt::ArrowCursor;
    }
}

void RectShapeItem::mousePressEvent(QGraphicsSceneMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        event->ignore();
        return;
    }
    // Selection as the default handler does it: a plain click selects this box
    // alone, Ctrl+click toggles it.
    CanvasUtil::selectOnPress(this, event->modifiers());
    m_dragMode = isSelected() && !m_locked ? hitTest(event->pos()) : DragMode::None;
    m_dragStartRect = rect();
    m_dragStartPos = event->pos();
    m_dragStartRotation = rotation();
    event->accept();
}

void RectShapeItem::mouseMoveEvent(QGraphicsSceneMouseEvent *event)
{
    if (m_dragMode == DragMode::None)
        return;

    if (m_dragMode == DragMode::Rotate) {
        // Measured in scene space on purpose: item coordinates rotate with the
        // item, so using them here would feed the rotation back into itself.
        const QPointF centre = mapToScene(rect().center());
        const QPointF delta = event->scenePos() - centre;
        if (qFuzzyIsNull(delta.x()) && qFuzzyIsNull(delta.y()))
            return;

        // The handle sits above the centre at zero rotation, hence the +90.
        double angle = std::atan2(delta.y(), delta.x()) * 180.0 / M_PI + 90.0;
        if (event->modifiers() & Qt::ShiftModifier)
            angle = qRound(angle / kRotationSnapDegrees) * kRotationSnapDegrees;

        while (angle < 0.0)
            angle += 360.0;
        while (angle >= 360.0)
            angle -= 360.0;

        setTransformOriginPoint(rect().center());
        setRotation(angle);
        return;
    }

    const QPointF delta = event->pos() - m_dragStartPos;
    QRectF newRect = m_dragStartRect;

    switch (m_dragMode) {
    case DragMode::Move:
        newRect.translate(delta);
        break;
    case DragMode::ResizeTopLeft:
        newRect.setTopLeft(m_dragStartRect.topLeft() + delta);
        break;
    case DragMode::ResizeTopRight:
        newRect.setTopRight(m_dragStartRect.topRight() + delta);
        break;
    case DragMode::ResizeBottomLeft:
        newRect.setBottomLeft(m_dragStartRect.bottomLeft() + delta);
        break;
    case DragMode::ResizeBottomRight:
        newRect.setBottomRight(m_dragStartRect.bottomRight() + delta);
        break;
    default:
        break;
    }

    newRect = newRect.normalized();
    if (!m_bounds.isEmpty() && qFuzzyIsNull(rotation())) {
        if (m_dragMode == DragMode::Move) {
            // Slide back inside rather than shrinking.
            const double maxLeft = std::max(m_bounds.left(), m_bounds.right() - newRect.width());
            const double maxTop = std::max(m_bounds.top(), m_bounds.bottom() - newRect.height());
            newRect.moveLeft(std::clamp(newRect.left(), m_bounds.left(), maxLeft));
            newRect.moveTop(std::clamp(newRect.top(), m_bounds.top(), maxTop));
        } else {
            newRect = newRect.intersected(m_bounds);
        }
    }

    prepareGeometryChange();
    setRect(newRect);
    // Keep rotating about the box's own middle as it is resized.
    setTransformOriginPoint(rect().center());
    updateLabelPos();
}

void RectShapeItem::setLabelText(const QString &text)
{
    if (text.isEmpty()) {
        delete m_labelItem;
        m_labelItem = nullptr;
        return;
    }

    if (!m_labelItem) {
        m_labelItem = new QGraphicsSimpleTextItem(this);
        m_labelItem->setFlag(QGraphicsItem::ItemIgnoresTransformations, true);
        // Transparent to the mouse: the caption overlaps the box edge, and a
        // click there has to reach the resize handle underneath it.
        m_labelItem->setAcceptedMouseButtons(Qt::NoButton);
        m_labelItem->setBrush(pen().color());

        QFont font = m_labelItem->font();
        font.setPointSizeF(8.0);
        font.setBold(true);
        m_labelItem->setFont(font);
    }

    m_labelItem->setText(text);
    m_labelItem->setVisible(m_labelVisible);
    updateLabelPos();
}

void RectShapeItem::setLabelVisible(bool visible)
{
    m_labelVisible = visible;
    if (m_labelItem)
        m_labelItem->setVisible(visible);
}

void RectShapeItem::updateLabelPos()
{
    if (!m_labelItem)
        return;

    // Anchored just inside the top-left corner. Because the item ignores
    // transformations its own height is in device pixels and cannot be offset
    // against in scene units, so the caption hangs from the corner rather than
    // trying to sit exactly above it.
    m_labelItem->setPos(rect().topLeft());
}

void RectShapeItem::mouseReleaseEvent(QGraphicsSceneMouseEvent *event)
{
    Q_UNUSED(event);
    const DragMode finished = m_dragMode;
    m_dragMode = DragMode::None;

    // Emitted last, and after m_dragMode is already cleared: the handler rebuilds
    // the scene, so nothing may touch this object afterwards.
    if (finished == DragMode::Rotate) {
        if (!qFuzzyCompare(rotation() + 1.0, m_dragStartRotation + 1.0))
            emit rotationChanged(m_shapeIndex, rotation());
        return;
    }

    if (finished != DragMode::None && rect() != m_dragStartRect)
        emit geometryChanged(m_shapeIndex, rect());
}

void RectShapeItem::hoverMoveEvent(QGraphicsSceneHoverEvent *event)
{
    setCursor(m_locked ? Qt::ArrowCursor : cursorForDragMode(hitTest(event->pos())));
    QGraphicsRectItem::hoverMoveEvent(event);
}
