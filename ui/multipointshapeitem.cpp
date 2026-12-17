#include "multipointshapeitem.h"
#include "vertexhandle.h"

#include <QGraphicsScene>
#include <QPainter>
#include <QTimer>

namespace {

// Handles are plain QGraphicsItems, so they cannot deleteLater(). One may be
// the item whose mouse handler led here (dropping a vertex is a click on it),
// so it is taken out of the scene now and destroyed once the event is over.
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

    while (m_visibility.size() < m_points.size())
        m_visibility.append(static_cast<int>(PointVisibility::Visible));

    rebuildHandles();
    applyLabel();
}

void MultiPointShapeItem::rebuildHandles()
{
    deleteHandlesLater(m_handles);
    m_handles.clear();

    m_applying = true;
    for (int i = 0; i < m_points.size(); ++i) {
        auto *handle = new VertexHandle(i, this);
        handle->setPos(m_points.at(i));
        m_handles.append(handle);
    }
    m_applying = false;
    applyHandleStyles();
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
    m_color = color;
    m_config = config;

    if (!m_draggingHandle) {
        prepareGeometryChange();
        m_points = points;
        if (m_handles.size() == m_points.size()) {
            m_applying = true;
            for (int i = 0; i < m_handles.size(); ++i)
                m_handles.at(i)->setPos(m_points.at(i));
            m_applying = false;
        } else {
            rebuildHandles();
        }
    }

    m_visibility = visibility;
    while (m_visibility.size() < m_points.size())
        m_visibility.append(static_cast<int>(PointVisibility::Visible));

    applyHandleStyles();
    applyLabel();
    update();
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
        m_handles.at(i)->setVisibilityState(visibilityAt(i), m_color);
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

    for (const QPointF &p : m_points) {
        minX = qMin(minX, p.x());
        maxX = qMax(maxX, p.x());
        minY = qMin(minY, p.y());
        maxY = qMax(maxY, p.y());
    }
    return QRectF(minX, minY, maxX - minX, maxY - minY).adjusted(-10, -10, 10, 10);
}

void MultiPointShapeItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *, QWidget *)
{
    if (m_points.size() < 2)
        return;

    const QPen solidPen(m_color, m_config.interpolated ? 1 : 2,
                        m_config.interpolated ? Qt::DashLine : Qt::SolidLine);
    // An edge touching an occluded joint is drawn dashed so the annotator can see
    // at a glance which parts of the pose are inferred rather than observed.
    QPen occludedPen(m_color, 1, Qt::DotLine);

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
    } else {
        painter->setPen(solidPen);
        for (int i = 0; i + 1 < m_points.size(); ++i)
            painter->drawLine(m_points.at(i), m_points.at(i + 1));
        if (m_config.closed)
            painter->drawLine(m_points.last(), m_points.first());
    }

    if (m_config.showPointNames && !m_config.pointNames.isEmpty()) {
        QFont font = painter->font();
        font.setPointSizeF(7.0);
        painter->setFont(font);
        painter->setPen(m_color.darker(140));
        for (int i = 0; i < m_points.size() && i < m_config.pointNames.size(); ++i) {
            if (!isDrawable(i))
                continue;
            painter->drawText(m_points.at(i) + QPointF(6, -4), m_config.pointNames.at(i));
        }
    }
}

void MultiPointShapeItem::handleMoved(int index, const QPointF &newPos)
{
    if (m_applying || index < 0 || index >= m_points.size())
        return;
    prepareGeometryChange();
    m_points[index] = newPos;
    updateLabelPos();
    update();
}

void MultiPointShapeItem::handlePressed()
{
    m_draggingHandle = true;
    m_pointsAtPress = m_points;
}

void MultiPointShapeItem::handleReleased()
{
    m_draggingHandle = false;
    // A click that moved nothing commits nothing, rather than an empty undo step.
    if (m_points != m_pointsAtPress)
        emit geometryChanged(m_shapeIndex, m_points);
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
    update();
}

void MultiPointShapeItem::cycleVisibility(int index)
{
    if (index < 0 || index >= m_visibility.size())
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
