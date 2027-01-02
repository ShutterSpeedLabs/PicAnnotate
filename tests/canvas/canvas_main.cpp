// Offscreen UI checks for the Phase 2 canvas work, driven by synthetic events.
#include "ui/annotationgraphicsview.h"

#include <QApplication>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTest>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstdio>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);               \
        }                                                                              \
    } while (0)

static void wheel(QWidget *target, const QPointF &pos, int delta,
                  Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    QWheelEvent event(pos, target->mapToGlobal(pos), QPoint(), QPoint(0, delta), Qt::NoButton,
                      modifiers, Qt::NoScrollPhase, false);
    QApplication::sendEvent(target, &event);
}

static void mouse(QWidget *target, QEvent::Type type, const QPoint &pos, Qt::MouseButton button,
                  Qt::MouseButtons buttons)
{
    QMouseEvent event(type, QPointF(pos), target->mapToGlobal(QPointF(pos)), button, buttons,
                      Qt::NoModifier);
    QApplication::sendEvent(target, &event);
}

static void key(QWidget *target, QEvent::Type type, int k, bool autoRepeat = false)
{
    QKeyEvent event(type, k, Qt::NoModifier, QString(), autoRepeat);
    QApplication::sendEvent(target, &event);
}

static AnnotationGraphicsView *makeView(int w, int h)
{
    auto *view = new AnnotationGraphicsView;
    view->resize(800, 600);
    view->show();
    QTest::qWaitForWindowExposed(view);
    QImage image(w, h, QImage::Format_RGB32);
    image.fill(QColor(10, 200, 30));
    view->setImage(image);
    QApplication::processEvents();
    return view;
}

static void testZoomAndPan()
{
    std::printf("-- U1: wheel zoom at the pointer, wheel modes, pan, 100%%\n");
    AnnotationGraphicsView *view = makeView(4000, 2000);
    QWidget *vp = view->viewport();
    QSignalSpy zoomSpy(view, &AnnotationGraphicsView::zoomChanged);

    const double fitted = view->zoomFactor();
    std::printf("   fitted zoom %.3f\n", fitted);
    CHECK(fitted > 0.15 && fitted < 0.25);

    // Zoom in well past fit so the anchor has room to hold.
    const QPointF at(260, 180);
    for (int i = 0; i < 6; ++i)
        wheel(vp, at, 120);
    const QPointF before = view->mapToScene(at.toPoint());
    wheel(vp, at, 120);
    const QPointF after = view->mapToScene(at.toPoint());
    std::printf("   zoom %.3f, anchor drift %.2f scene px\n", view->zoomFactor(),
                std::hypot(after.x() - before.x(), after.y() - before.y()));
    CHECK(view->zoomFactor() > fitted * 3.0);
    CHECK(std::hypot(after.x() - before.x(), after.y() - before.y()) < 2.0);
    CHECK(!zoomSpy.isEmpty());

    // Zoom is clamped.
    for (int i = 0; i < 200; ++i)
        wheel(vp, at, 120);
    CHECK(view->zoomFactor() <= 64.0 + 1e-6);

    view->zoomToActualSize();
    CHECK(std::abs(view->zoomFactor() - 1.0) < 1e-9);

    // Scroll mode: plain wheel scrolls, Ctrl+wheel zooms.
    view->setWheelAction(AppSettings::WheelAction::Scroll);
    const int v0 = view->verticalScrollBar()->value();
    wheel(vp, at, -120);
    CHECK(std::abs(view->zoomFactor() - 1.0) < 1e-9);
    CHECK(view->verticalScrollBar()->value() > v0);
    wheel(vp, at, 120, Qt::ControlModifier);
    CHECK(view->zoomFactor() > 1.1);

    // Frame-step mode: one step per full notch, wheel up goes back.
    view->setWheelAction(AppSettings::WheelAction::StepFrames);
    QSignalSpy stepSpy(view, &AnnotationGraphicsView::frameStepRequested);
    const double z = view->zoomFactor();
    wheel(vp, at, 40);
    wheel(vp, at, 40);
    CHECK(stepSpy.isEmpty());
    wheel(vp, at, 40);
    CHECK(stepSpy.size() == 1 && stepSpy.at(0).at(0).toInt() == -1);
    wheel(vp, at, -240);
    CHECK(stepSpy.size() == 3 && stepSpy.at(2).at(0).toInt() == 1);
    CHECK(std::abs(view->zoomFactor() - z) < 1e-9);

    // Space+drag pans.
    view->setWheelAction(AppSettings::WheelAction::Zoom);
    view->zoomToActualSize();
    const int h0 = view->horizontalScrollBar()->value();
    const int vv0 = view->verticalScrollBar()->value();
    key(view, QEvent::KeyPress, Qt::Key_Space);
    CHECK(vp->cursor().shape() == Qt::OpenHandCursor);
    mouse(vp, QEvent::MouseButtonPress, QPoint(400, 300), Qt::LeftButton, Qt::LeftButton);
    mouse(vp, QEvent::MouseMove, QPoint(300, 250), Qt::NoButton, Qt::LeftButton);
    mouse(vp, QEvent::MouseButtonRelease, QPoint(300, 250), Qt::LeftButton, Qt::NoButton);
    key(view, QEvent::KeyRelease, Qt::Key_Space);
    std::printf("   space-drag moved scroll by (%d, %d)\n",
                view->horizontalScrollBar()->value() - h0, view->verticalScrollBar()->value() - vv0);
    CHECK(view->horizontalScrollBar()->value() - h0 == 100);
    CHECK(view->verticalScrollBar()->value() - vv0 == 50);
    CHECK(vp->cursor().shape() == Qt::ArrowCursor);

    // Middle-drag pans without Space, and draws nothing in box mode.
    view->setDrawMode(AnnotationGraphicsView::DrawMode::Rect);
    QSignalSpy rectSpy(view, &AnnotationGraphicsView::rectDrawn);
    const int h1 = view->horizontalScrollBar()->value();
    mouse(vp, QEvent::MouseButtonPress, QPoint(400, 300), Qt::MiddleButton, Qt::MiddleButton);
    mouse(vp, QEvent::MouseMove, QPoint(460, 300), Qt::NoButton, Qt::MiddleButton);
    mouse(vp, QEvent::MouseButtonRelease, QPoint(460, 300), Qt::MiddleButton, Qt::NoButton);
    CHECK(view->horizontalScrollBar()->value() - h1 == -60);
    CHECK(rectSpy.isEmpty());
    CHECK(vp->cursor().shape() == Qt::CrossCursor);

    // Pointer position and pixel value.
    QSignalSpy cursorSpy(view, &AnnotationGraphicsView::cursorMoved);
    mouse(vp, QEvent::MouseMove, QPoint(100, 100), Qt::NoButton, Qt::NoButton);
    CHECK(cursorSpy.size() == 1);
    if (!cursorSpy.isEmpty()) {
        const QPointF expected = view->mapToScene(QPoint(100, 100));
        const QPointF got = cursorSpy.at(0).at(0).toPointF();
        CHECK(std::hypot(got.x() - expected.x(), got.y() - expected.y()) < 1e-6);
        CHECK(cursorSpy.at(0).at(1).toBool());
        CHECK(cursorSpy.at(0).at(2).value<QColor>() == QColor(10, 200, 30));
    }
    delete view;
}

// ---- U7: items updated in place, keyed by shape id --------------------------

#include "ui/multipointshapeitem.h"
#include "ui/rectshapeitem.h"

#include <QAbstractGraphicsShapeItem>
#include <QGraphicsScene>

template <typename T>
static QVector<T *> itemsOf(AnnotationGraphicsView *view)
{
    QVector<T *> out;
    for (QGraphicsItem *item : view->scene()->items()) {
        if (auto *typed = dynamic_cast<T *>(item))
            out.append(typed);
    }
    return out;
}

static AnnoShape withId(AnnoShape shape, const QString &id)
{
    shape.setId(id);
    return shape;
}

static void testIncrementalUpdate()
{
    std::printf("-- U7: incremental item updates keep identity and selection\n");
    AnnotationGraphicsView *view = makeView(1000, 800);
    LabelSchema schema;
    const int cls = schema.addClass(QStringLiteral("car"), Qt::red);
    const int cls2 = schema.addClass(QStringLiteral("bus"), Qt::blue);

    const AnnoShape a = withId(AnnoShape::makeRect(QRectF(10, 10, 100, 50), cls), "a");
    const AnnoShape b = withId(AnnoShape::makePolygon({{200, 200}, {300, 200}, {300, 300}, {200, 300}}, cls), "b");
    view->setShapes({a, b}, schema);
    QApplication::processEvents();

    QVector<RectShapeItem *> rects = itemsOf<RectShapeItem>(view);
    QVector<MultiPointShapeItem *> multis = itemsOf<MultiPointShapeItem>(view);
    CHECK(rects.size() == 1 && multis.size() == 1);
    if (rects.size() != 1 || multis.size() != 1)
        return;
    RectShapeItem *rectItem = rects.first();
    MultiPointShapeItem *polyItem = multis.first();

    view->selectShape(0);
    CHECK(rectItem->isSelected());

    // Move the box, relabel it, and put a new shape in front of it.
    const AnnoShape aMoved = withId(AnnoShape::makeRect(QRectF(20, 30, 100, 50), cls2), "a");
    const AnnoShape c = withId(AnnoShape::makeRect(QRectF(500, 500, 40, 40), cls), "c");
    view->setShapes({c, aMoved, b}, schema);
    QApplication::processEvents();

    rects = itemsOf<RectShapeItem>(view);
    CHECK(rects.size() == 2);
    CHECK(rects.contains(rectItem));                   // same item, not a new one
    CHECK(rectItem->rect() == QRectF(20, 30, 100, 50));
    CHECK(rectItem->pen().color() == QColor(Qt::blue));
    CHECK(rectItem->shapeIndex() == 1);
    CHECK(rectItem->isSelected());                      // selection survived
    CHECK(view->selectedShapeIndex() == 1);
    CHECK(itemsOf<MultiPointShapeItem>(view).value(0) == polyItem);
    CHECK(polyItem->shapeIndex() == 2);

    // A vertex added to the polygon keeps the item and rebuilds its handles.
    const AnnoShape b5 = withId(AnnoShape::makePolygon({{200, 200}, {250, 180}, {300, 200}, {300, 300}, {200, 300}}, cls), "b");
    view->setShapes({c, aMoved, b5}, schema);
    QApplication::processEvents();
    CHECK(itemsOf<MultiPointShapeItem>(view).value(0) == polyItem);
    CHECK(polyItem->childItems().size() >= 5);
    int handles = 0;
    for (QGraphicsItem *child : polyItem->childItems())
        handles += child->type() == QGraphicsEllipseItem::Type ? 1 : 0;
    CHECK(handles == 5);

    // Interpolated -> keyframe switches the style in place.
    AnnoShape interp = withId(AnnoShape::makeRect(QRectF(20, 30, 100, 50), cls2), "a");
    interp.setSource(ShapeSource::Interpolated);
    view->setShapes({c, interp, b5}, schema);
    CHECK(rectItem->pen().style() == Qt::DashLine);
    view->setShapes({c, aMoved, b5}, schema);
    CHECK(rectItem->pen().style() == Qt::SolidLine);

    // Removed shapes lose their items; the survivor keeps its own.
    view->setShapes({aMoved}, schema);
    QApplication::processEvents();
    CHECK(itemsOf<RectShapeItem>(view).size() == 1);
    CHECK(itemsOf<RectShapeItem>(view).value(0) == rectItem);
    CHECK(itemsOf<MultiPointShapeItem>(view).isEmpty());

    // Shapes without ids are never matched, so nothing leaks or doubles up.
    AnnoShape noId = AnnoShape::makeRect(QRectF(1, 1, 5, 5), cls);
    noId.setId(QString());
    view->setShapes({noId, noId}, schema);
    QApplication::processEvents();
    view->setShapes({noId, noId}, schema);
    QApplication::processEvents();
    CHECK(itemsOf<RectShapeItem>(view).size() == 2);
    delete view;
}

// ---- U4/U5: polygon editing, clamping, selection ----------------------------

static void mouseAt(AnnotationGraphicsView *view, QEvent::Type type, const QPointF &scenePos,
                    Qt::MouseButton button, Qt::MouseButtons buttons,
                    Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    const QPoint pos = view->mapFromScene(scenePos);
    QWidget *vp = view->viewport();
    QMouseEvent event(type, QPointF(pos), vp->mapToGlobal(QPointF(pos)), button, buttons, modifiers);
    QApplication::sendEvent(vp, &event);
}

static void clickAt(AnnotationGraphicsView *view, const QPointF &scenePos,
                    Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    mouseAt(view, QEvent::MouseButtonPress, scenePos, Qt::LeftButton, Qt::LeftButton, modifiers);
    mouseAt(view, QEvent::MouseButtonRelease, scenePos, Qt::LeftButton, Qt::NoButton, modifiers);
}

static void dragAt(AnnotationGraphicsView *view, const QPointF &from, const QPointF &to,
                   Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    mouseAt(view, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, modifiers);
    mouseAt(view, QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton, modifiers);
    mouseAt(view, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, modifiers);
    mouseAt(view, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, modifiers);
}

static QVector<QPointF> lastPoints(QSignalSpy &spy)
{
    return spy.isEmpty() ? QVector<QPointF>() : spy.last().at(1).value<QVector<QPointF>>();
}

// An outline of very many points shows them only while it is selected.
static void testManyPoints()
{
    LabelSchema schema;
    const int cls = schema.addClass("c", Qt::red);
    AnnotationGraphicsView *view = makeView(1000, 800);
    QVector<QPointF> ring;
    for (int i = 0; i < 90; ++i)
        ring.append(QPointF(200 + 80 * std::cos(i * 0.0698), 200 + 80 * std::sin(i * 0.0698)));
    view->setShapes({withId(AnnoShape::makePolygon(ring, cls), "round"), withId(AnnoShape::makePolygon({{10, 10}, {60, 10}, {60, 60}}, cls), "few")}, schema);
    MultiPointShapeItem *round = nullptr, *few = nullptr;
    for (QGraphicsItem *item : view->scene()->items()) {
        if (auto *one = dynamic_cast<MultiPointShapeItem *>(item))
            (one->shapeIndex() == 0 ? round : few) = one;
    }
    CHECK(round && few && round->childItems().size() <= 1 && few->childItems().size() >= 3);
    round->setSelected(true);
    CHECK(round->childItems().size() >= 90);
    round->setSelected(false);
    CHECK(round->childItems().size() <= 1);
    QCoreApplication::processEvents();
}

static void testPolygonEditing()
{
    std::printf("-- U4/U5: move, insert/remove vertices, close on first point, clamping\n");
    AnnotationGraphicsView *view = makeView(1000, 800);
    view->zoomToActualSize();
    view->centerOn(500, 400);
    LabelSchema schema;
    const int cls = schema.addClass(QStringLiteral("roof"), Qt::red);
    const QVector<QPointF> square{{300, 300}, {500, 300}, {500, 500}, {300, 500}};
    view->setShapes({withId(AnnoShape::makePolygon(square, cls), "p")}, schema);
    QApplication::processEvents();
    QSignalSpy geometry(view, &AnnotationGraphicsView::multiPointShapeGeometryChanged);
    QSignalSpy deleted(view, &AnnotationGraphicsView::deleteRequested);

    // Drag the body: every point moves together.
    dragAt(view, QPointF(400, 400), QPointF(450, 430));
    CHECK(geometry.size() == 1);
    QVector<QPointF> moved = lastPoints(geometry);
    CHECK(moved.size() == 4 && moved.value(0) == QPointF(350, 330) && moved.value(2) == QPointF(550, 530));

    // Clicks outside the shape but inside its box no longer hit it.
    const QVector<QPointF> diagonal{{100, 100}, {200, 200}};
    view->setShapes({withId(AnnoShape::makePolyline(diagonal, cls), "l")}, schema);
    QApplication::processEvents();
    clickAt(view, QPointF(190, 110));
    CHECK(view->selectedShapeIndex() == -1);
    clickAt(view, QPointF(150, 151));
    CHECK(view->selectedShapeIndex() == 0);

    // Clamped to the image: dragged far off the left, it stops at x = 0.
    view->setShapes({withId(AnnoShape::makePolygon(square, cls), "p")}, schema);
    QApplication::processEvents();
    geometry.clear();
    view->centerOn(300, 400);
    dragAt(view, QPointF(400, 400), QPointF(20, 400));
    moved = lastPoints(geometry);
    double minX = 1e9;
    for (const QPointF &pt : moved)
        minX = std::min(minX, pt.x());
    std::printf("   dragged past the edge: left edge at x = %.1f\n", minX);
    CHECK(!moved.isEmpty() && std::abs(minX) < 1e-9);

    // Alt+click on an edge inserts a vertex there.
    view->setShapes({withId(AnnoShape::makePolygon(square, cls), "p")}, schema);
    QApplication::processEvents();
    view->centerOn(400, 400);
    geometry.clear();
    clickAt(view, QPointF(400, 301), Qt::AltModifier);
    QVector<QPointF> five = lastPoints(geometry);
    CHECK(five.size() == 5);
    CHECK(five.size() == 5 && std::abs(five.at(1).x() - 400) < 1.5 && std::abs(five.at(1).y() - 300) < 1e-6);

    // Double-click on an edge does the same.
    geometry.clear();
    mouseAt(view, QEvent::MouseButtonPress, QPointF(499, 400), Qt::LeftButton, Qt::LeftButton);
    mouseAt(view, QEvent::MouseButtonRelease, QPointF(499, 400), Qt::LeftButton, Qt::NoButton);
    mouseAt(view, QEvent::MouseButtonDblClick, QPointF(499, 400), Qt::LeftButton, Qt::LeftButton);
    mouseAt(view, QEvent::MouseButtonRelease, QPointF(499, 400), Qt::LeftButton, Qt::NoButton);
    CHECK(lastPoints(geometry).size() == 5);

    // Apply the five-point shape and remove a vertex with Shift+click.
    view->setShapes({withId(AnnoShape::makePolygon(five, cls), "p")}, schema);
    QApplication::processEvents();
    geometry.clear();
    clickAt(view, five.at(1), Qt::ShiftModifier);
    QApplication::processEvents();   // removal is emitted after the click
    CHECK(lastPoints(geometry).size() == 4);

    // Click a vertex, then Delete: that vertex goes, not the shape.
    view->setShapes({withId(AnnoShape::makePolygon(square, cls), "p")}, schema);
    QApplication::processEvents();
    geometry.clear();
    clickAt(view, square.at(2));
    CHECK(view->selectedShapeIndex() == 0);
    key(view, QEvent::KeyPress, Qt::Key_Delete);
    QApplication::processEvents();
    CHECK(lastPoints(geometry).size() == 3);
    CHECK(deleted.isEmpty());

    // At the minimum, Delete removes the shape instead.
    const QVector<QPointF> triangle{{300, 300}, {500, 300}, {400, 480}};
    view->setShapes({withId(AnnoShape::makePolygon(triangle, cls), "p")}, schema);
    QApplication::processEvents();
    clickAt(view, triangle.at(2));
    key(view, QEvent::KeyPress, Qt::Key_Delete);
    QApplication::processEvents();
    CHECK(deleted.size() == 1);

    // A vertex dragged outside the image stops at the edge.
    view->setShapes({withId(AnnoShape::makePolygon({{10, 300}, {200, 300}, {100, 400}}, cls), "p")}, schema);
    QApplication::processEvents();
    view->centerOn(200, 400);
    geometry.clear();
    dragAt(view, QPointF(10, 300), QPointF(-60, 290));
    moved = lastPoints(geometry);
    CHECK(!moved.isEmpty() && std::abs(moved.value(0).x()) < 1e-9);
    delete view;
}

static void testDrawingAndRects()
{
    std::printf("-- U4/U5: polygon drawing, rubber band clamp, box selection and clamp\n");
    AnnotationGraphicsView *view = makeView(1000, 800);
    view->zoomToActualSize();
    view->centerOn(500, 400);
    LabelSchema schema;
    const int cls = schema.addClass(QStringLiteral("car"), Qt::red);

    QSignalSpy drawn(view, &AnnotationGraphicsView::multiPointShapeDrawn);
    view->setDrawMode(AnnotationGraphicsView::DrawMode::Polygon);
    clickAt(view, QPointF(300, 300));
    clickAt(view, QPointF(400, 300));
    clickAt(view, QPointF(450, 380));
    clickAt(view, QPointF(350, 450));
    key(view, QEvent::KeyPress, Qt::Key_Backspace);   // takes back (350, 450)
    clickAt(view, QPointF(360, 420));
    clickAt(view, QPointF(302, 302));                  // near the first point: closes
    CHECK(drawn.size() == 1);
    if (!drawn.isEmpty()) {
        const QVector<QPointF> pts = drawn.last().at(1).value<QVector<QPointF>>();
        CHECK(pts.size() == 4 && pts.last() == QPointF(360, 420));
    }

    // The box tool's rubber band stops at the image edge.
    QSignalSpy rect(view, &AnnotationGraphicsView::rectDrawn);
    view->setDrawMode(AnnotationGraphicsView::DrawMode::Rect);
    view->centerOn(950, 750);
    dragAt(view, QPointF(900, 700), QPointF(1100, 900));
    CHECK(rect.size() == 1 && rect.value(0).value(0).toRectF() == QRectF(900, 700, 100, 100));

    // So does a square, whose shorter side grows to the longer one.
    rect.clear();
    view->setDrawMode(AnnotationGraphicsView::DrawMode::Square);
    dragAt(view, QPointF(950, 600), QPointF(960, 690));
    CHECK(rect.size() == 1 && rect.value(0).value(0).toRectF() == QRectF(950, 600, 50, 50));
    dragAt(view, QPointF(900, 760), QPointF(850, 780));
    CHECK(rect.size() == 2 && rect.value(1).value(0).toRectF() == QRectF(860, 760, 40, 40));

    // Box selection replaces, Ctrl+click adds; a box drag stays inside.
    view->setDrawMode(AnnotationGraphicsView::DrawMode::None);
    view->setShapes({withId(AnnoShape::makeRect(QRectF(100, 100, 100, 100), cls), "a"),
                     withId(AnnoShape::makeRect(QRectF(300, 100, 100, 100), cls), "b")},
                    schema);
    QApplication::processEvents();
    view->centerOn(300, 300);
    const QVector<RectShapeItem *> boxes = itemsOf<RectShapeItem>(view);
    auto boxWithIndex = [&](int index) -> RectShapeItem * {
        for (RectShapeItem *b : boxes)
            if (b->shapeIndex() == index)
                return b;
        return nullptr;
    };
    clickAt(view, QPointF(150, 150));
    clickAt(view, QPointF(350, 150));
    CHECK(boxWithIndex(1)->isSelected() && !boxWithIndex(0)->isSelected());
    clickAt(view, QPointF(150, 150), Qt::ControlModifier);
    CHECK(boxWithIndex(0)->isSelected() && boxWithIndex(1)->isSelected());

    QSignalSpy boxMoved(view, &AnnotationGraphicsView::shapeGeometryChanged);
    clickAt(view, QPointF(150, 150));
    dragAt(view, QPointF(150, 150), QPointF(-200, 150));
    CHECK(!boxMoved.isEmpty() && boxMoved.last().at(1).toRectF().left() == 0.0);
    delete view;
}

// The corner of a turned box in the image: 0 top left, 1 top right, 2 bottom right, 3 bottom left.
static QPointF cornerOf(const QRectF &box, double degrees, int corner)
{
    const QPointF at = QVector<QPointF>{box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft()}.at(corner);
    return box.center() + QTransform().rotate(degrees).map(at - box.center());
}

static bool isAt(const QPointF &a, const QPointF &b, double by = 0.01)
{
    return std::hypot(a.x() - b.x(), a.y() - b.y()) <= by;
}

static void testTurnedBoxes()
{
    std::printf("-- turned boxes: dragged in small steps they follow the mouse, and the opposite corner stays\n");
    AnnotationGraphicsView *view = makeView(1000, 800);
    view->zoomToActualSize();
    view->centerOn(500, 400);
    LabelSchema schema;
    const int cls = schema.addClass(QStringLiteral("ship"), Qt::red);
    const QRectF box(400, 340, 200, 120);
    QSignalSpy moved(view, &AnnotationGraphicsView::shapeGeometryChanged);
    // As a hand does it: many events, each of which moves the box. Returns the way in the image.
    const auto drag = [&](const QPointF &from, const QPointF &by) {
        const QPointF start = view->mapToScene(view->mapFromScene(from));
        mouseAt(view, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 12; ++i)
            mouseAt(view, QEvent::MouseMove, start + by * i / 12.0, Qt::NoButton, Qt::LeftButton);
        mouseAt(view, QEvent::MouseButtonRelease, start + by, Qt::LeftButton, Qt::NoButton);
        QApplication::processEvents();
        return view->mapToScene(view->mapFromScene(start + by)) - start;
    };
    for (const double degrees : {0.0, 30.0, 45.0, 90.0, 180.0, 250.0}) {
        AnnoShape shape = withId(AnnoShape::makeRect(box, cls), QStringLiteral("t"));
        shape.setRotation(degrees);
        const auto fresh = [&] {
            view->setShapes({shape}, schema);
            QApplication::processEvents();
            moved.clear();
        };
        fresh();
        QPointF way = drag(QPointF(500, 400), QPointF(60, -36));
        CHECK(moved.size() == 1 && isAt(moved.value(0).value(1).toRectF().center(), box.center() + way)
              && moved.value(0).value(1).toRectF().size() == box.size());
        for (int corner = 0; corner < 4; ++corner) {
            fresh();
            const QPointF from = cornerOf(box, degrees, corner);
            const QPointF inward = (box.center() - from) * 0.02;
            // Outward, and so that no side gets shorter than nothing.
            way = drag(from + inward, (from - box.center()) * 0.4);
            const QRectF now = moved.value(0).value(1).toRectF();
            CHECK(moved.size() == 1 && isAt(cornerOf(now, degrees, corner), from + way));
            CHECK(isAt(cornerOf(now, degrees, (corner + 2) % 4), cornerOf(box, degrees, (corner + 2) % 4)));
        }
    }
    // The handle to turn it is there only while it is selected: it lies on what is above the box.
    QSignalSpy turned(view, &AnnotationGraphicsView::shapeRotationChanged);
    view->setShapes({}, schema);   // so that the large box comes to lie on top
    view->setShapes({withId(AnnoShape::makeRect(QRectF(480, 300, 40, 30), cls), QStringLiteral("small")),
                     withId(AnnoShape::makeRect(box, cls), QStringLiteral("t"))}, schema);
    view->selectShapes({});
    QApplication::processEvents();
    const QPointF handle(500, 340 - 22);
    drag(handle, QPointF(8, 0));
    CHECK(turned.isEmpty() && view->selectedShapeIndices() == QVector<int>{0});   // the small one under it
    view->selectShapes({1});
    drag(handle, QPointF(30, 0));
    CHECK(turned.size() == 1 && turned.value(0).value(0).toInt() == 1 && turned.value(0).value(1).toDouble() > 5.0);
    // Inside the image it stays, turned or not, moved or made larger.
    AnnoShape shape = withId(AnnoShape::makeRect(QRectF(150, 340, 200, 120), cls), QStringLiteral("t"));
    shape.setRotation(45);
    view->setShapes({shape}, schema);
    view->centerOn(300, 400);
    QApplication::processEvents();
    moved.clear();
    drag(QPointF(250, 400), QPointF(-240, 0));
    const auto leftOf = [](const QRectF &one) {
        double left = 1e9;
        for (int corner = 0; corner < 4; ++corner)
            left = std::min(left, cornerOf(one, 45, corner).x());
        return left;
    };
    CHECK(moved.size() == 1 && std::abs(leftOf(moved.value(0).value(1).toRectF())) < 0.01);
    view->setShapes({shape}, schema);
    moved.clear();
    drag(cornerOf(shape.rect(), 45, 3) + QPointF(2, 0), QPointF(-160, 0));   // the leftmost corner
    CHECK(moved.size() == 1 && std::abs(leftOf(moved.value(0).value(1).toRectF())) < 0.01);
    CHECK(moved.size() == 1 && isAt(cornerOf(moved.value(0).value(1).toRectF(), 45, 1), cornerOf(shape.rect(), 45, 1)));
    delete view;
}

static void testCancelDrawing()
{
    std::printf("-- half drawn: Esc, another tool or another image drops it, the same image does not\n");
    AnnotationGraphicsView *view = makeView(1000, 800);
    view->zoomToActualSize();
    view->centerOn(500, 400);
    using Mode = AnnotationGraphicsView::DrawMode;
    QSignalSpy rect(view, &AnnotationGraphicsView::rectDrawn);
    QSignalSpy ellipse(view, &AnnotationGraphicsView::ellipseDrawn);
    QSignalSpy outline(view, &AnnotationGraphicsView::multiPointShapeDrawn);
    QSignalSpy stroke(view, &AnnotationGraphicsView::strokePainted);
    QSignalSpy prompt(view, &AnnotationGraphicsView::samPromptChanged);
    QSignalSpy left(view, &AnnotationGraphicsView::escapePressed);
    const auto begin = [view] {
        mouseAt(view, QEvent::MouseButtonPress, QPointF(300, 300), Qt::LeftButton, Qt::LeftButton);
        mouseAt(view, QEvent::MouseMove, QPointF(380, 360), Qt::NoButton, Qt::LeftButton);
    };
    const auto end = [view] {
        mouseAt(view, QEvent::MouseMove, QPointF(400, 380), Qt::NoButton, Qt::LeftButton);
        mouseAt(view, QEvent::MouseButtonRelease, QPointF(400, 380), Qt::LeftButton, Qt::NoButton);
    };
    const int items = int(view->scene()->items().size());
    for (Mode mode : {Mode::Rect, Mode::Square, Mode::Ellipse, Mode::Brush, Mode::Sam}) {
        view->setDrawMode(mode);
        begin();
        key(view, QEvent::KeyPress, Qt::Key_Escape);
        end();
        begin();
        view->setDrawMode(Mode::None);
        end();
        CHECK(!view->cancelDrawing() && int(view->scene()->items().size()) == items);
    }
    CHECK(rect.isEmpty() && ellipse.isEmpty() && stroke.isEmpty() && prompt.isEmpty() && left.isEmpty());
    // An outline goes on over an image that is shown again.
    view->setDrawMode(Mode::Polygon);
    clickAt(view, QPointF(300, 300));
    clickAt(view, QPointF(400, 300));
    QImage same(1000, 800, QImage::Format_RGB32);
    same.fill(Qt::gray);
    view->setImage(same);
    clickAt(view, QPointF(400, 400));
    key(view, QEvent::KeyPress, Qt::Key_Return);
    CHECK(outline.size() == 1 && lastPoints(outline).size() == 3);
    clickAt(view, QPointF(300, 300));
    CHECK(view->cancelDrawing() && !view->cancelDrawing());
    delete view;
}

static void doubleClickAt(AnnotationGraphicsView *view, const QPointF &scenePos)
{
    clickAt(view, scenePos);
    mouseAt(view, QEvent::MouseButtonDblClick, scenePos, Qt::LeftButton, Qt::LeftButton);
    mouseAt(view, QEvent::MouseButtonRelease, scenePos, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
}

static void testDoubleClicks()
{
    std::printf("-- double-clicks with a drawing tool\n");
    AnnotationGraphicsView *view = makeView(1000, 800);
    view->zoomToActualSize();
    view->centerOn(500, 400);
    LabelSchema schema;
    const int cls = schema.addClass(QStringLiteral("roof"), Qt::red);
    using Mode = AnnotationGraphicsView::DrawMode;
    QSignalSpy geometry(view, &AnnotationGraphicsView::multiPointShapeGeometryChanged);
    QSignalSpy curve(view, &AnnotationGraphicsView::curveChanged);
    QSignalSpy drawn(view, &AnnotationGraphicsView::multiPointShapeDrawn);
    // As the window does it: what was drawn is a shape at once.
    QObject::connect(view, &AnnotationGraphicsView::multiPointShapeDrawn, view, [&](ShapeType, const QVector<QPointF> &points) {
        if (points.size() >= 3)
            view->setShapes({withId(AnnoShape::makePolygon(points, cls), "new")}, schema);
    });
    // Closed by a double-click on the first point, it stays as it was drawn.
    view->setDrawMode(Mode::Polygon);
    for (const QPointF &point : {QPointF(300, 300), QPointF(500, 300), QPointF(500, 500)})
        clickAt(view, point);
    doubleClickAt(view, QPointF(300, 300));
    CHECK(drawn.size() == 1 && lastPoints(drawn).size() == 3 && !view->cancelDrawing());
    CHECK(geometry.isEmpty() && curve.isEmpty());
    // The one that ends an outline puts its point once, as before.
    clickAt(view, QPointF(600, 300));
    clickAt(view, QPointF(700, 300));
    doubleClickAt(view, QPointF(700, 400));
    CHECK(drawn.size() == 2 && lastPoints(drawn).size() == 3);
    // A box begun by the second of two quick presses, over a point of the outline.
    QSignalSpy rect(view, &AnnotationGraphicsView::rectDrawn);
    view->setDrawMode(Mode::Rect);
    clickAt(view, QPointF(600, 300));
    mouseAt(view, QEvent::MouseButtonDblClick, QPointF(600, 300), Qt::LeftButton, Qt::LeftButton);
    mouseAt(view, QEvent::MouseMove, QPointF(660, 350), Qt::NoButton, Qt::LeftButton);
    mouseAt(view, QEvent::MouseButtonRelease, QPointF(660, 350), Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    CHECK(rect.size() == 1 && rect.value(0).value(0).toRectF() == QRectF(600, 300, 60, 50) && curve.isEmpty());
    view->setDrawMode(Mode::Keypoint);
    doubleClickAt(view, QPointF(200, 200));
    CHECK(drawn.size() == 3);

    // SAM: the double-click takes the mask over, and the prompt is empty afterwards.
    view->setShapes({}, schema);
    view->setDrawMode(Mode::Sam);
    QSignalSpy prompt(view, &AnnotationGraphicsView::samPromptChanged);
    QSignalSpy commit(view, &AnnotationGraphicsView::samCommitRequested);
    QObject::connect(view, &AnnotationGraphicsView::samCommitRequested, view, &AnnotationGraphicsView::clearSamPrompt);
    clickAt(view, QPointF(400, 400));
    view->setSamPreview({{350, 350}, {450, 350}, {450, 450}});
    doubleClickAt(view, QPointF(400, 400));
    CHECK(commit.size() == 1 && !view->hasSamPrompt() && prompt.size() == 2);
    // Without a mask yet, two quick clicks are two points.
    doubleClickAt(view, QPointF(600, 400));
    CHECK(commit.size() == 1 && prompt.size() == 4 && prompt.last().at(0).value<QVector<QPointF>>().size() == 2);
    delete view;
}

static void testScreenSizes()
{
    std::printf("-- grips, lines and names have their size on the screen, not in the image\n");
    LabelSchema schema;
    const int cls = schema.addClass(QStringLiteral("car"), Qt::red);
    using Mode = AnnotationGraphicsView::DrawMode;
    {
        // A small box, taken in the middle, is moved. Its corner still makes it larger.
        AnnotationGraphicsView *view = makeView(1000, 800);
        view->zoomToActualSize();
        view->centerOn(500, 400);
        QSignalSpy moved(view, &AnnotationGraphicsView::shapeGeometryChanged);
        const QRectF small(400, 300, 10, 10);
        view->setShapes({withId(AnnoShape::makeRect(small, cls), "a")}, schema);
        dragAt(view, QPointF(405, 305), QPointF(425, 325));
        CHECK(moved.size() == 1 && moved.value(0).value(1).toRectF() == small.translated(20, 20));
        view->setShapes({withId(AnnoShape::makeRect(small, cls), "a")}, schema);
        dragAt(view, QPointF(409, 309), QPointF(429, 319));
        CHECK(moved.size() == 2 && moved.value(1).value(1).toRectF() == QRectF(400, 300, 30, 20));
        // Zoomed in, the grips do not cover more of it.
        view->zoomBy(8.0);
        view->setShapes({withId(AnnoShape::makeRect(QRectF(400, 300, 40, 40), cls), "a")}, schema);
        view->centerOn(420, 320);
        moved.clear();
        dragAt(view, QPointF(403, 303), QPointF(408, 303));
        CHECK(moved.size() == 1 && moved.value(0).value(1).toRectF() == QRectF(405, 300, 40, 40));
        // An object of two pixels can be drawn there.
        QSignalSpy drawn(view, &AnnotationGraphicsView::rectDrawn);
        view->setDrawMode(Mode::Rect);
        dragAt(view, QPointF(410, 350), QPointF(412, 352));
        CHECK(drawn.size() == 1 && drawn.value(0).value(0).toRectF() == QRectF(410, 350, 2, 2));
        delete view;
    }
    // A large photo that fits into the window.
    AnnotationGraphicsView *view = makeView(5000, 4000);
    const double zoom = view->zoomFactor();
    CHECK(zoom < 0.2);
    QSignalSpy moved(view, &AnnotationGraphicsView::shapeGeometryChanged);
    const QRectF box(1000, 1000, 1500, 1200);
    view->setShapes({withId(AnnoShape::makeRect(box, cls), "a")}, schema);
    const QPointF grip = box.bottomRight() - QPointF(4, 4) / zoom;   // four pixels of the screen
    dragAt(view, grip, grip + QPointF(600, 300));
    const QRectF now = moved.value(0).value(1).toRectF();
    CHECK(moved.size() == 1 && now.topLeft() == box.topLeft() && now.width() > box.width() + 500 && now.height() > box.height() + 200);
    // A click with a shaky hand is no box, nor a box for SAM.
    QSignalSpy drawn(view, &AnnotationGraphicsView::rectDrawn);
    QSignalSpy prompt(view, &AnnotationGraphicsView::samPromptChanged);
    const QPointF shaky = QPointF(2, 2) / zoom;
    view->setDrawMode(Mode::Rect);
    dragAt(view, QPointF(3000, 3000), QPointF(3000, 3000) + shaky);
    CHECK(drawn.isEmpty());
    dragAt(view, QPointF(3000, 3000), QPointF(3200, 3200));
    CHECK(drawn.size() == 1);
    view->setDrawMode(Mode::Sam);
    dragAt(view, QPointF(3000, 3000), QPointF(3000, 3000) + shaky);
    CHECK(prompt.size() == 1 && prompt.value(0).value(0).value<QVector<QPointF>>().size() == 1 && !prompt.value(0).value(2).toRectF().isValid());
    // Whatever is being drawn has lines of one pixel.
    for (Mode mode : {Mode::Rect, Mode::Sam, Mode::Polygon}) {
        view->setDrawMode(mode);
        const QList<QGraphicsItem *> before = view->scene()->items();
        mouseAt(view, QEvent::MouseButtonPress, QPointF(3000, 500), Qt::LeftButton, Qt::LeftButton);
        mouseAt(view, QEvent::MouseMove, QPointF(3500, 900), Qt::NoButton, Qt::LeftButton);
        int lines = 0;
        for (QGraphicsItem *item : view->scene()->items()) {
            auto *shape = dynamic_cast<QAbstractGraphicsShapeItem *>(item);
            if (!shape || before.contains(item) || item->flags().testFlag(QGraphicsItem::ItemIgnoresTransformations))
                continue;
            ++lines;
            CHECK(shape->pen().isCosmetic());
        }
        CHECK(lines == 1);
        view->cancelDrawing();
        mouseAt(view, QEvent::MouseButtonRelease, QPointF(3500, 900), Qt::LeftButton, Qt::NoButton);
    }
    view->setDrawMode(Mode::None);

    // The names of points can be read: 17 of them take up more than a few dots.
    QVector<QPointF> points;
    for (int i = 0; i < 17; ++i)
        points.append(QPointF(300 + 1150 * (i % 4), 400 + 750 * (i / 4)));
    view->setShapes({withId(AnnoShape::makeSkeleton(points, cls, QVector<int>(17, 2)), "s")}, schema);
    QApplication::processEvents();
    const QImage without = view->viewport()->grab().toImage();
    view->setShowPointNames(true);
    QApplication::processEvents();
    const QImage with = view->viewport()->grab().toImage();
    int changed = 0;
    for (int y = 0; y < with.height(); ++y) {
        for (int x = 0; x < with.width(); ++x)
            changed += with.pixel(x, y) != without.pixel(x, y) ? 1 : 0;
    }
    std::printf("   the names change %d pixels\n", changed);
    CHECK(changed > 1000);
    delete view;
}

static void testRubberBand()
{
    std::printf("-- U8: rubber-band selection in the Select tool\n");
    AnnotationGraphicsView *view = makeView(1000, 800);
    view->zoomToActualSize();
    view->centerOn(300, 300);
    LabelSchema schema;
    const int cls = schema.addClass(QStringLiteral("car"), Qt::red);
    view->setShapes({withId(AnnoShape::makeRect(QRectF(100, 100, 50, 50), cls), "a"),
                     withId(AnnoShape::makeRect(QRectF(200, 100, 50, 50), cls), "b"),
                     withId(AnnoShape::makePolygon({{100, 400}, {150, 400}, {125, 450}}, cls), "c")},
                    schema);
    QApplication::processEvents();
    dragAt(view, QPointF(80, 80), QPointF(260, 170));
    CHECK(view->selectedShapeIndices() == QVector<int>({0, 1}));
    view->selectAllShapes();
    CHECK(view->selectedShapeIndices() == QVector<int>({0, 1, 2}));
    // A plain click on one of them selects it alone; a drag and Ctrl+click are something else.
    QSignalSpy changes(view, &AnnotationGraphicsView::selectionChanged);
    clickAt(view, QPointF(225, 125));
    CHECK(view->selectedShapeIndices() == QVector<int>{1} && changes.size() == 1);
    view->selectAllShapes();
    clickAt(view, QPointF(125, 420));
    CHECK(view->selectedShapeIndices() == QVector<int>{2});
    view->selectAllShapes();
    clickAt(view, QPointF(125, 450));   // on a point of the polygon
    CHECK(view->selectedShapeIndices() == QVector<int>{2} && itemsOf<MultiPointShapeItem>(view).value(0)->activeVertex() == 2);
    view->selectAllShapes();
    clickAt(view, QPointF(225, 125), Qt::ControlModifier);
    CHECK(view->selectedShapeIndices() == QVector<int>({0, 2}));
    view->selectAllShapes();
    dragAt(view, QPointF(225, 125), QPointF(235, 135));
    CHECK(view->selectedShapeIndices() == QVector<int>({0, 1, 2}));
    QSignalSpy deleted(view, &AnnotationGraphicsView::deleteRequested);
    CHECK(view->deleteSelection());
    CHECK(deleted.size() == 1 && deleted.at(0).at(0).value<QVector<int>>() == QVector<int>({0, 1, 2}));
    // No rubber band while a drawing tool is active.
    view->setDrawMode(AnnotationGraphicsView::DrawMode::Rect);
    CHECK(view->dragMode() == QGraphicsView::NoDrag);
    delete view;
}

static void testPointVisibility()
{
    std::printf("-- a right-click says whether a joint is seen; not on outlines, nor on what is locked\n");
    AnnotationGraphicsView *view = makeView(1000, 800);
    view->zoomToActualSize();
    view->centerOn(400, 400);
    LabelSchema schema;
    const int cls = schema.addClass(QStringLiteral("person"), Qt::red);
    QSignalSpy changed(view, &AnnotationGraphicsView::shapeVisibilityChanged);
    const auto rightClick = [view](const QPointF &at) {
        mouseAt(view, QEvent::MouseButtonPress, at, Qt::RightButton, Qt::RightButton);
        mouseAt(view, QEvent::MouseButtonRelease, at, Qt::RightButton, Qt::NoButton);
        QApplication::processEvents();
    };
    AnnoShape joint = withId(AnnoShape::makeKeypoint({300, 300}, cls), "k");
    AnnoShape locked = withId(AnnoShape::makeKeypoint({400, 300}, cls), "l");
    locked.setLocked(true);
    const AnnoShape outline = withId(AnnoShape::makePolygon({{300, 400}, {500, 400}, {400, 500}}, cls), "p");
    view->setShapes({joint, locked, outline}, schema);
    QApplication::processEvents();
    rightClick(QPointF(400, 300));
    rightClick(QPointF(500, 400));
    CHECK(changed.isEmpty());
    rightClick(QPointF(300, 300));
    CHECK(changed.size() == 1 && changed.value(0).value(0).toInt() == 0);
    delete view;
}

// An outline that was curved and is straight again takes less room. The scene has to forget it
// where it was: it painted a shape there that had been deleted since.
static void testRoomOfCurves()
{
    std::printf("-- the scene forgets where a curve was\n");
    QGraphicsScene scene(0, 0, 4000, 4000);
    for (int i = 0; i < 40; ++i)
        scene.addRect(i * 90, i * 90, 20, 20);    // enough for the scene to sort them by place
    MultiPointShapeItem::Config straight, curved;
    straight.type = curved.type = ShapeType::Polygon;
    const QVector<QPointF> points{{100, 100}, {200, 100}, {200, 200}, {100, 200}};
    curved.curve = {QPointF(0, 0), QPointF(3000, 3000), QPointF(0, 0), QPointF(0, 0), QPointF(0, 0), QPointF(0, 0), QPointF(0, 0), QPointF(0, 0)};
    auto *item = new MultiPointShapeItem(points, {}, 0, Qt::red, curved);
    scene.addItem(item);
    const QRectF far(2500, 2500, 400, 400);
    scene.items(far);                             // sorts them
    QCoreApplication::processEvents();
    item->applyShape(points, {}, Qt::red, straight);
    scene.removeItem(item);
    item->applyShape(points, {}, Qt::red, curved);    // reaches there again, but is in no scene any more
    const QList<QGraphicsItem *> there = scene.items(far, Qt::IntersectsItemBoundingRect);
    CHECK(!there.contains(item));
    if (!there.contains(item))
        delete item;                              // else painting it would end the program
}

static void testViewAdjustments()
{
    std::printf("-- U12: brightness/contrast/gamma, fill opacity, instance colours, crosshair\n");
    AnnotationGraphicsView *view = makeView(400, 300);   // filled (10, 200, 30)
    view->zoomToActualSize();
    view->centerOn(200, 150);

    view->setImageAdjustment(0.5, 0.0, 1.0);
    const QColor brighter = view->displayedImage().pixelColor(10, 10);
    CHECK(brighter.red() > 10 && brighter.green() > 200);
    // The readout keeps reporting the real pixel.
    QSignalSpy cursor(view, &AnnotationGraphicsView::cursorMoved);
    mouse(view->viewport(), QEvent::MouseMove, view->mapFromScene(QPointF(20, 20)), Qt::NoButton, Qt::NoButton);
    CHECK(!cursor.isEmpty() && cursor.last().at(2).value<QColor>() == QColor(10, 200, 30));

    view->setImageAdjustment(0.0, 0.0, 2.0);
    CHECK(view->displayedImage().pixelColor(10, 10).red() > 10);   // gamma lifts the shadows
    view->setImageAdjustment(0.0, -1.0, 1.0);
    const QColor flat = view->displayedImage().pixelColor(10, 10);
    CHECK(std::abs(flat.red() - 128) <= 1 && std::abs(flat.green() - 128) <= 1);
    view->setImageAdjustment(0.0, 0.0, 1.0);
    CHECK(view->displayedImage().pixelColor(10, 10) == QColor(10, 200, 30));

    LabelSchema schema;
    const int cls = schema.addClass(QStringLiteral("cell"), Qt::red);
    view->setShapes({withId(AnnoShape::makeRect(QRectF(20, 20, 40, 40), cls), "a"),
                     withId(AnnoShape::makeRect(QRectF(100, 20, 40, 40), cls), "b")},
                    schema);
    QApplication::processEvents();
    QVector<RectShapeItem *> boxes = itemsOf<RectShapeItem>(view);
    CHECK(boxes.size() == 2);
    view->setFillOpacity(0);
    CHECK(boxes.size() == 2 && boxes.at(0)->brush().color().alpha() == 0);
    view->setFillOpacity(100);
    CHECK(boxes.size() == 2 && boxes.at(0)->brush().color().alpha() == 255);
    view->setFillOpacity(20);

    CHECK(boxes.at(0)->pen().color() == boxes.at(1)->pen().color());
    view->setColorByInstance(true);
    boxes = itemsOf<RectShapeItem>(view);
    CHECK(boxes.size() == 2 && boxes.at(0)->pen().color() != boxes.at(1)->pen().color());
    view->setColorByInstance(false);
    boxes = itemsOf<RectShapeItem>(view);
    CHECK(boxes.size() == 2 && boxes.at(0)->pen().color() == QColor(Qt::red));

    // The crosshair is drawn through the pointer.
    view->setShapes({}, schema);
    QApplication::processEvents();
    const QPoint at = view->mapFromScene(QPointF(200, 150));
    const auto whiteInRow = [&](int y) {
        // Antialiasing can spread the line over two rows, so look at three,
        // and count pixels lighter in red than the green background (red 10).
        const QImage grab = view->viewport()->grab().toImage();
        int white = 0;
        for (int x = 0; x < grab.width(); ++x) {
            bool lit = false;
            for (int dy = -1; dy <= 1; ++dy) {
                const int yy = std::clamp(y + dy, 0, grab.height() - 1);
                lit = lit || grab.pixelColor(x, yy).red() > 60;
            }
            white += lit ? 1 : 0;
        }
        return white;
    };
    mouse(view->viewport(), QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton);
    CHECK(whiteInRow(at.y()) == 0);
    view->setCrosshairVisible(true);
    mouse(view->viewport(), QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton);
    const int drawn = whiteInRow(at.y());
    std::printf("   crosshair row: %d light pixels\n", drawn);
    CHECK(drawn > 50);
    view->setCrosshairVisible(false);
    delete view;
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    testZoomAndPan();
    testIncrementalUpdate();
    testManyPoints();
    testPolygonEditing();
    testDrawingAndRects();
    testTurnedBoxes();
    testCancelDrawing();
    testDoubleClicks();
    testScreenSizes();
    testRubberBand();
    testPointVisibility();
    testRoomOfCurves();
    testViewAdjustments();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
