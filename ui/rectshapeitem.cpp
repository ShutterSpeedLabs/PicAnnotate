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
    return QPointF(r.center().x(), r.top() - kRotateHandleOffset * m_scale);
}

void RectShapeItem::viewScaleChanged()
{
    prepareGeometryChange();
    m_scale = CanvasUtil::scenePerPixel(this);
}

QRectF RectShapeItem::boundingRect() const
{
    // Room for the rotation handle and its stem, which sit outside the box.
    const qreal margin = (kRotateHandleOffset + kRotateHandleRadius + 4.0) * m_scale;
    return QGraphicsRectItem::boundingRect().adjusted(-margin, -margin, margin, margin);
}

QPainterPath RectShapeItem::shape() const
{
    QPainterPath path;
    // The corners of an ellipse are its handles, once it is selected.
    if (m_ellipse && !isSelected())
        path.addEllipse(rect());
    else
        path.addRect(rect());

    // Without the handle in the shape, clicks on it fall through to the scene and
    // rotation becomes unreachable. Only while it is shown: a click there on a box that is
    // not selected is meant for the image, or for the box below.
    if (isSelected()) {
        const QPointF handle = rotationHandlePos();
        const qreal radius = (kRotateHandleRadius + 3.0) * m_scale;
        path.addEllipse(handle, radius, radius);
    }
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
    QPen line(handleColor, 1, Qt::DotLine);
    line.setCosmetic(true);
    painter->setPen(line);
    painter->drawLine(QPointF(rect().center().x(), rect().top()), handle);
    line.setStyle(Qt::SolidLine);
    painter->setPen(line);
    painter->setBrush(Qt::white);
    painter->drawEllipse(handle, kRotateHandleRadius * m_scale, kRotateHandleRadius * m_scale);
    painter->restore();
}

RectShapeItem::DragMode RectShapeItem::hitTest(const QPointF &pos) const
{
    // The rotation handle wins over everything, including the corner nearest it.
    if (isSelected()) {
        const QPointF toHandle = pos - rotationHandlePos();
        if (std::hypot(toHandle.x(), toHandle.y()) <= (kRotateHandleRadius + 4.0) * m_scale)
            return DragMode::Rotate;
    }

    const QRectF r = rect();
    // At most a third of a side, so that a small box can be taken in the middle and moved.
    const qreal gripX = std::min(kHandleMargin * m_scale, r.width() / 3.0);
    const qreal gripY = std::min(kHandleMargin * m_scale, r.height() / 3.0);
    const bool nearLeft = qAbs(pos.x() - r.left()) <= gripX;
    const bool nearRight = qAbs(pos.x() - r.right()) <= gripX;
    const bool nearTop = qAbs(pos.y() - r.top()) <= gripY;
    const bool nearBottom = qAbs(pos.y() - r.bottom()) <= gripY;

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
    const bool wasSelected = isSelected();
    CanvasUtil::selectOnPress(this, event->modifiers());
    m_dragMode = isSelected() && !m_locked ? hitTest(event->pos()) : DragMode::None;
    if (m_dragMode == DragMode::Rotate && !wasSelected)
        m_dragMode = DragMode::None;   // nobody could see the handle yet
    m_dragStartRect = rect();
    m_dragStartScene = event->scenePos();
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

    // In the scene as well: each step moves the middle that the box is turned about, and
    // the item's own coordinates with it.
    QPointF delta = event->scenePos() - m_dragStartScene;
    const bool turned = !qFuzzyIsNull(rotation());
    if (turned && !m_bounds.isEmpty())
        delta = keptInside(delta);
    QRectF newRect = draggedRect(delta);
    if (!m_bounds.isEmpty() && !turned) {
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
    if (m_dragMode == DragMode::Move)
        CanvasUtil::dragOthers(this, newRect.topLeft() - m_dragStartRect.topLeft());
    // Keep rotating about the box's own middle as it is resized.
    setTransformOriginPoint(rect().center());
    updateLabelPos();
}

QRectF RectShapeItem::draggedRect(const QPointF &delta) const
{
    if (m_dragMode == DragMode::Move)
        return m_dragStartRect.translated(delta);

    // The sides of a turned box lie across the way of the mouse, which is turned back for them.
    const bool turned = !qFuzzyIsNull(rotation());
    const QPointF way = turned ? QTransform().rotate(-rotation()).map(delta) : delta;
    QRectF rect = m_dragStartRect;
    switch (m_dragMode) {
    case DragMode::ResizeTopLeft:
        rect.setTopLeft(rect.topLeft() + way);
        break;
    case DragMode::ResizeTopRight:
        rect.setTopRight(rect.topRight() + way);
        break;
    case DragMode::ResizeBottomLeft:
        rect.setBottomLeft(rect.bottomLeft() + way);
        break;
    case DragMode::ResizeBottomRight:
        rect.setBottomRight(rect.bottomRight() + way);
        break;
    default:
        break;
    }
    rect = rect.normalized();
    if (turned) {
        // So far it is turned about its old middle. It will be about its own, and there the
        // opposite corner stays where it is only when the new middle is put in its place.
        const QPointF before = m_dragStartRect.center();
        rect.moveCenter(before + QTransform().rotate(rotation()).map(rect.center() - before));
    }
    return rect;
}

QRectF RectShapeItem::turnedExtent(const QRectF &rect) const
{
    const double angle = rotation() * M_PI / 180.0;
    const double c = std::abs(std::cos(angle)), s = std::abs(std::sin(angle));
    const double w = rect.width() / 2.0, h = rect.height() / 2.0;
    const QPointF reach = m_ellipse ? QPointF(std::hypot(w * c, h * s), std::hypot(w * s, h * c))
                                    : QPointF(w * c + h * s, w * s + h * c);
    return QRectF(rect.center() - reach, rect.center() + reach);
}

QPointF RectShapeItem::keptInside(const QPointF &delta) const
{
    const QRectF start = turnedExtent(m_dragStartRect);
    if (m_dragMode == DragMode::Move) {
        // A turned box cannot be cut off at the edge, so one may reach over it, as its object
        // does. It is not pulled in then, but goes no further out.
        return QPointF(std::clamp(delta.x(), std::min(0.0, m_bounds.left() - start.left()), std::max(0.0, m_bounds.right() - start.right())),
                       std::clamp(delta.y(), std::min(0.0, m_bounds.top() - start.top()), std::max(0.0, m_bounds.bottom() - start.bottom())));
    }
    // A hair more, for what rounding does to a box that lies at the edge.
    const QRectF room = m_bounds.adjusted(-1e-3, -1e-3, 1e-3, 1e-3);
    if (!room.contains(start) || room.contains(turnedExtent(draggedRect(delta))))
        return delta;
    // As far on this way as all of it stays inside.
    double inside = 0.0, outside = 1.0;
    for (int i = 0; i < 24; ++i) {
        const double half = (inside + outside) / 2.0;
        (room.contains(turnedExtent(draggedRect(delta * half))) ? inside : outside) = half;
    }
    return delta * inside;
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
    const DragMode finished = m_dragMode;
    m_dragMode = DragMode::None;
    CanvasUtil::selectOnRelease(this, event);

    // Emitted last, and after m_dragMode is already cleared: the handler rebuilds
    // the scene, so nothing may touch this object afterwards.
    if (finished == DragMode::Rotate) {
        if (!qFuzzyCompare(rotation() + 1.0, m_dragStartRotation + 1.0))
            emit rotationChanged(m_shapeIndex, rotation());
        return;
    }

    if (finished == DragMode::Move)
        CanvasUtil::dragOthers(this, QPointF());
    if (finished != DragMode::None && rect() != m_dragStartRect)
        emit geometryChanged(m_shapeIndex, rect());
}

void RectShapeItem::hoverMoveEvent(QGraphicsSceneHoverEvent *event)
{
    setCursor(m_locked ? Qt::ArrowCursor : cursorForDragMode(hitTest(event->pos())));
    QGraphicsRectItem::hoverMoveEvent(event);
}
