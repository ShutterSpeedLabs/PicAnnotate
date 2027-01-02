#ifndef MULTIPOINTSHAPEITEM_H
#define MULTIPOINTSHAPEITEM_H

#include <QColor>
#include <QGraphicsObject>
#include <QPair>
#include <QStringList>
#include <QVector>

#include "../core/annoshape.h"

class VertexHandle;
class QGraphicsSimpleTextItem;

// Polygons, polylines, keypoints and skeletons: anything drawn from a list of
// points, each point with a draggable handle.
//
// Polygons and polylines can be moved as a whole by dragging their body, and
// edited point by point: Alt+click or double-click on an edge inserts a vertex,
// Shift+click on a vertex (or Delete on the last one clicked) removes it.
// Skeletons keep the point count their template gives them.
class MultiPointShapeItem : public QGraphicsObject
{
    Q_OBJECT
public:
    struct Config
    {
        // Which kind of shape this draws; an item is only reused for the same.
        ShapeType type = ShapeType::Polyline;
        bool closed = false;
        QVector<QPair<int, int>> edges;   // skeleton edges; empty for poly shapes
        QStringList pointNames;           // shown on hover, from the keypoint template
        bool showPointNames = false;

        // Produced by a track between keyframes: drawn thinner so it reads as
        // provisional next to a keyframed shape.
        bool interpolated = false;

        // Class caption for the shape. Empty draws none. See
        // RectShapeItem::setLabelText for why this is a child text item.
        QString labelText;
        bool showLabel = true;

        // Points are kept inside this rectangle while editing; empty means
        // anywhere.
        QRectF bounds;

        // Bezier handles, see AnnoShape::curve(); empty for straight lines.
        QVector<QPointF> curve;
        bool partlyHidden = false;
    };

    MultiPointShapeItem(const QVector<QPointF> &points, const QVector<int> &visibility,
                        int shapeIndex, const QColor &color, const Config &config,
                        QGraphicsItem *parent = nullptr);

    int shapeIndex() const { return m_shapeIndex; }
    void setShapeIndex(int index) { m_shapeIndex = index; }

    QString shapeId() const { return m_shapeId; }
    void setShapeId(const QString &id) { m_shapeId = id; }
    ShapeType shapeType() const { return m_config.type; }

    // Brings an existing item up to date (see RectShapeItem::applyShape). The
    // points are left alone while a vertex or the body is being dragged.
    void applyShape(const QVector<QPointF> &points, const QVector<int> &visibility,
                    const QColor &color, const Config &config);
    bool isInteracting() const { return m_draggingHandle || m_movingBody || m_curveHandle >= 0; }

    QRectF boundingRect() const override;
    QPainterPath shape() const override;
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget) override;

    // The view's zoom changed: hit tolerances are in screen pixels, so the
    // item's extent in scene units changes with it.
    void viewScaleChanged();

    // ---- point editing --------------------------------------------------------
    QPointF clampToBounds(const QPointF &point) const;
    void setBounds(const QRectF &bounds);

    // Polygon fill opacity, 0-255 (a selected polygon gets a little more).
    void setFillAlpha(int alpha);

    // A locked shape can be selected but not moved or reshaped.
    void setLocked(bool locked);
    bool isLocked() const { return m_locked; }

    // Removes a vertex and commits the edit. False when the shape would drop
    // below its minimum (3 for a polygon, 2 for a polyline) or is not one whose
    // points can be removed.
    bool removeVertex(int index);

    // The vertex last clicked, which Delete removes; -1 when none.
    int activeVertex() const { return m_activeVertex; }
    bool removeActiveVertex();

    // Called by the handles.
    void handleMoved(int index, const QPointF &newPos);
    void handlePressed(int index, Qt::KeyboardModifiers modifiers);
    void handleReleased();
    // A corner becomes a smooth curve through the point, and a curve a corner.
    void toggleCurve(int index);

    void cycleVisibility(int index);
    void setShowPointNames(bool show);
    bool showsPointNames() const { return m_config.showPointNames && !m_config.pointNames.isEmpty(); }
    void setLabelVisible(bool visible);

signals:
    void geometryChanged(int shapeIndex, const QVector<QPointF> &points);
    // The handles of a curve; `points` as well, since both can change at once.
    void curveChanged(int shapeIndex, const QVector<QPointF> &points, const QVector<QPointF> &curve);
    void visibilityChanged(int shapeIndex, const QVector<int> &visibility);

protected:
    void mousePressEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseMoveEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event) override;
    QVariant itemChange(GraphicsItemChange change, const QVariant &value) override;

private:
    PointVisibility visibilityAt(int index) const;
    void applyHandleStyles();
    void updateLabelPos();
    void applyLabel();
    void rebuildHandles();
    // An outline of very many points shows them only while it is selected: else they hide it, and
    // what it lies on.
    bool wantsHandles() const;
    void moveHandlesToPoints();
    void measureNames();

    bool canEditPoints() const;
    int minimumPoints() const;

    // Index of the edge nearest `pos` within the hit tolerance, with the closest
    // point on it; -1 when none is close enough. Edge i runs from point i to i+1
    // (and, for a polygon, the last back to the first).
    int edgeAt(const QPointF &pos, QPointF *onEdge) const;
    bool insertVertexAt(const QPointF &pos);

    // The outline as drawn: the ring for a polygon, the chain for a polyline,
    // the edges for a skeleton.
    QPainterPath outlinePath() const;
    bool isCurved() const { return m_config.curve.size() == 2 * m_points.size() && !m_points.isEmpty(); }
    // Which handle of the active point is under `pos`: 0 in, 1 out, -1 none.
    int curveHandleAt(const QPointF &pos) const;

    int m_shapeIndex;
    // What boundingRect() adds, which must not change without prepareGeometryChange(): pixels
    // of the image for one of the screen, and how far the names reach on the screen.
    qreal m_scale = 1.0;
    qreal m_namesReach = 0.0;
    QString m_shapeId;
    QGraphicsSimpleTextItem *m_labelItem = nullptr;
    QColor m_color;
    Config m_config;
    QVector<VertexHandle *> m_handles;
    QVector<QPointF> m_points;
    QVector<int> m_visibility;

    // Points when a drag began, so a click that moves nothing commits nothing.
    QVector<QPointF> m_pointsAtPress;
    bool m_draggingHandle = false;
    bool m_movingBody = false;
    QPointF m_moveStartScene;
    int m_activeVertex = -1;
    int m_curveHandle = -1;        // being dragged
    QVector<QPointF> m_curveAtPress;
    bool m_locked = false;
    int m_fillAlpha = 40;

    // Set while applyShape() moves the handles, whose position callbacks would
    // otherwise write back into m_points one by one.
    bool m_applying = false;

    static constexpr qreal kHitTolerancePx = 6.0;
};

#endif // MULTIPOINTSHAPEITEM_H
