#ifndef RECTSHAPEITEM_H
#define RECTSHAPEITEM_H

#include <QColor>
#include <QGraphicsRectItem>
#include <QObject>
#include <QString>

class QGraphicsSimpleTextItem;

class RectShapeItem : public QObject, public QGraphicsRectItem
{
    Q_OBJECT
public:
    // `interpolated` draws the box dashed and unfilled: it marks a frame the
    // annotator has not pinned down, produced by a track between keyframes.
    // `rotation` is clockwise degrees about the box centre.
    RectShapeItem(const QRectF &rect, int shapeIndex, const QColor &color,
                  bool interpolated = false, double rotation = 0.0,
                  QGraphicsItem *parent = nullptr);

    int shapeIndex() const { return m_shapeIndex; }
    void setShapeIndex(int index) { m_shapeIndex = index; }

    // Id of the shape this item shows; the view reuses the item while a shape
    // with this id is on the frame.
    QString shapeId() const { return m_shapeId; }
    void setShapeId(const QString &id) { m_shapeId = id; }

    // Brings an existing item up to date. While the user is dragging it the
    // geometry is left alone: the drag commits its own result on release.
    void applyShape(const QRectF &rect, double rotation, const QColor &color, bool interpolated);
    bool isInteracting() const { return m_dragMode != DragMode::None; }

    // Moves and resizes keep the box inside this rectangle; empty means anywhere.
    void setBounds(const QRectF &bounds) { m_bounds = bounds; }

    // A locked box can be selected but not moved, resized or rotated.
    void setLocked(bool locked) { m_locked = locked; }

    // Fill opacity, 0-255, for boxes that are not interpolated.
    void setFillAlpha(int alpha);

    // Drawn as the ellipse in the box; it is turned and resized by the same handles.
    void setEllipse(bool ellipse);
    // Partly hidden objects have a dashed outline.
    void setPartlyHidden(bool hidden);

    // Class caption drawn above the box. An empty text removes it.
    //
    // A child QGraphicsSimpleTextItem rather than something painted in paint():
    // the caption has to stay a constant size on screen (the canvas is scaled to
    // fit the frame, so scene-space text is unreadable on a 4K image), and
    // ItemIgnoresTransformations does that for free. A child rather than a
    // sibling because a child inherits the parent's transform and therefore
    // follows a drag without any repositioning of its own.
    void setLabelText(const QString &text);
    void setLabelVisible(bool visible);

    // The view's zoom changed, or the item has just come into it: grips and the handle are as
    // large as before on the screen, so in the image they are not.
    void viewScaleChanged();

    QRectF boundingRect() const override;
    QPainterPath shape() const override;
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget) override;

signals:
    void geometryChanged(int shapeIndex, const QRectF &rect);
    void rotationChanged(int shapeIndex, double degrees);

protected:
    void mousePressEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseMoveEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent *event) override;
    void hoverMoveEvent(QGraphicsSceneHoverEvent *event) override;

private:
    enum class DragMode {
        None,
        Move,
        Rotate,
        ResizeTopLeft,
        ResizeTopRight,
        ResizeBottomLeft,
        ResizeBottomRight
    };

    DragMode hitTest(const QPointF &pos) const;
    static Qt::CursorShape cursorForDragMode(DragMode mode);

    // Handle position in item (unrotated) coordinates: the item's own transform
    // carries the rotation, so all hit-testing stays in the upright frame.
    QPointF rotationHandlePos() const;

    // The box after a drag by `delta`, a way in the scene; turned about its own middle again.
    QRectF draggedRect(const QPointF &delta) const;
    // What `rect` takes up in the scene when it is turned as this box is.
    QRectF turnedExtent(const QRectF &rect) const;
    // As much of the way `delta` as a turned box can go inside the bounds.
    QPointF keptInside(const QPointF &delta) const;

    void updateLabelPos();
    void applyStyle(const QColor &color, bool interpolated);

    int m_shapeIndex;
    // Pixels of the image for one of the screen. Kept rather than asked for, because
    // boundingRect() depends on it and must not change without viewScaleChanged().
    qreal m_scale = 1.0;
    QString m_shapeId;
    QRectF m_bounds;
    bool m_locked = false;
    QColor m_color;
    bool m_interpolated = false;
    int m_fillAlpha = 50;
    bool m_ellipse = false;
    bool m_partlyHidden = false;
    QGraphicsSimpleTextItem *m_labelItem = nullptr;
    bool m_labelVisible = true;
    DragMode m_dragMode = DragMode::None;
    QRectF m_dragStartRect;
    QPointF m_dragStartScene;
    double m_dragStartRotation = 0.0;

    // In pixels of the screen.
    static constexpr qreal kHandleMargin = 6.0;
    static constexpr qreal kRotateHandleOffset = 22.0;
    static constexpr qreal kRotateHandleRadius = 5.0;
    static constexpr double kRotationSnapDegrees = 15.0;
};

#endif // RECTSHAPEITEM_H
