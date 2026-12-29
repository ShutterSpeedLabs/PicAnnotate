#ifndef CANVASUTIL_H
#define CANVASUTIL_H

#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QRectF>
#include <QSignalBlocker>

#include <algorithm>
#include <cmath>

// Small helpers shared by the canvas's shape items.
namespace CanvasUtil {

// Click selection as QGraphicsItem's default press handler does it: Ctrl
// toggles this item, a plain click selects it alone. Items that handle presses
// themselves must call this, or a click adds to the selection instead of
// replacing it.
inline void selectOnPress(QGraphicsItem *item, Qt::KeyboardModifiers modifiers)
{
    if (modifiers.testFlag(Qt::ControlModifier)) {
        item->setSelected(!item->isSelected());
        return;
    }
    if (!item->isSelected()) {
        if (QGraphicsScene *scene = item->scene())
            scene->clearSelection();
        item->setSelected(true);
    }
}

// While one of several selected shapes is dragged, the others go along on the screen.
inline void dragOthers(QGraphicsItem *item, const QPointF &by)
{
    if (!item->scene())
        return;
    for (QGraphicsItem *other : item->scene()->selectedItems()) {
        if (other != item)
            other->setPos(by);
    }
}

// The release that belongs to it, also as in QGraphicsItem: a plain click, one that has moved
// nothing, on one of several selected items leaves this one selected alone. Only at the
// release, for a drag may be meant for the item that was pressed without giving up the rest.
inline void selectOnRelease(QGraphicsItem *item, const QGraphicsSceneMouseEvent *event)
{
    QGraphicsScene *scene = item->scene();
    if (!scene || !item->isSelected() || event->button() != Qt::LeftButton || event->modifiers().testFlag(Qt::ControlModifier)
        || event->scenePos() != event->buttonDownScenePos(Qt::LeftButton))
        return;
    QList<QGraphicsItem *> others = scene->selectedItems();
    others.removeOne(item);
    for (qsizetype i = 0; i < others.size(); ++i) {
        // Told once, with the last of them.
        const QSignalBlocker quiet(i + 1 < others.size() ? scene : nullptr);
        others.at(i)->setSelected(false);
    }
}

// Scene units covered by one screen pixel in the first view showing `item`,
// so hit tolerances can be given in pixels and mean the same at any zoom.
inline qreal scenePerPixel(const QGraphicsItem *item)
{
    const QGraphicsScene *scene = item ? item->scene() : nullptr;
    if (!scene || scene->views().isEmpty())
        return 1.0;
    const QTransform view = scene->views().first()->transform();
    const qreal scale = std::hypot(view.m11(), view.m12());   // also when the view is turned
    return scale > 1e-6 ? 1.0 / scale : 1.0;
}

// `point` moved inside `bounds`; an empty `bounds` means unbounded.
inline QPointF clamp(const QPointF &point, const QRectF &bounds)
{
    if (bounds.isEmpty())
        return point;
    return QPointF(std::clamp(point.x(), bounds.left(), bounds.right()),
                   std::clamp(point.y(), bounds.top(), bounds.bottom()));
}

} // namespace CanvasUtil

#endif // CANVASUTIL_H
