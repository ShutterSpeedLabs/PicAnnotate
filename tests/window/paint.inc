// The brush, the eraser, the magic wand, ellipses, and commands for outlines.
#include "io/maskpaint.h"
#include "io/maskpolygons.h"

using MaskPaint::Combine;
using MaskPaint::Rings;

// How much of the image a region covers, in pixels, and how much two have in common.
static QImage drawnRegion(const Rings &rings, const QSize &size)
{
    QImage image(size * 2, QImage::Format_Grayscale8);
    image.fill(0);
    QPainter p(&image);
    p.scale(2, 2);
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::white);
    for (const auto &ring : rings)
        p.drawPolygon(ring.constData(), int(ring.size()), Qt::OddEvenFill);
    return image;
}

static double regionIou(const Rings &a, const Rings &b, const QSize &size)
{
    const QImage x = drawnRegion(a, size), y = drawnRegion(b, size);
    qint64 both = 0, any = 0;
    for (int row = 0; row < x.height(); ++row) {
        const uchar *p = x.constScanLine(row), *q = y.constScanLine(row);
        for (int c = 0; c < x.width(); ++c) {
            both += p[c] && q[c];
            any += p[c] || q[c];
        }
    }
    return any == 0 ? 1.0 : double(both) / double(any);
}

static void testMaskPaint()
{
    std::printf("-- painting on outlines\n");
    const QSize size(640, 480);
    const auto box = [](double x, double y, double w, double h) { return QVector<QPointF>{{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}}; };
    const auto near = [](double a, double b, double by) { return std::fabs(a - b) <= by; };

    // A dot is a disc, a stroke a sausage.
    Rings dot = MaskPaint::painted({}, {{100, 100}}, 20, false, size);
    CHECK(dot.size() == 1 && near(MaskPaint::areaOf(dot), M_PI * 400, 25) && dot[0].size() < 34);
    std::printf("   a dot of radius 20 has %d points and an area of %.1f (%.1f)\n", int(dot[0].size()), MaskPaint::areaOf(dot), M_PI * 400);
    Rings line = MaskPaint::painted({}, {{100, 100}, {200, 100}}, 10, false, size);
    CHECK(line.size() == 1 && near(MaskPaint::areaOf(line), M_PI * 100 + 2000, 40));
    Rings tiny = MaskPaint::painted({}, {{50, 50}}, 1.5, false, size);
    CHECK(tiny.size() == 1 && near(MaskPaint::areaOf(tiny), M_PI * 2.25, 1.5));
    // Over the edge of the image nothing is painted.
    Rings corner = MaskPaint::painted({}, {{0, 0}}, 40, false, size);
    CHECK(corner.size() == 1 && near(MaskPaint::areaOf(corner), M_PI * 1600 / 4, 40));
    for (const QPointF &p : corner[0])
        CHECK(p.x() >= 0 && p.y() >= 0);
    CHECK(MaskPaint::painted({}, {{-100, -100}}, 20, false, size).isEmpty());

    // More of an outline, and a second part away from it.
    const Rings square{box(100, 100, 100, 100)};
    CHECK(near(MaskPaint::areaOf(MaskPaint::painted(square, {{200, 150}}, 20, false, size)), 10000 + M_PI * 200, 60));
    Rings apart = MaskPaint::painted(square, {{400, 300}}, 10, false, size);
    CHECK(apart.size() == 2 && near(MaskPaint::areaOf({apart[0]}), 10000, 60) && near(MaskPaint::areaOf({apart[1]}), M_PI * 100, 20));
    // A hole, and through the middle.
    Rings holed = MaskPaint::painted(square, {{150, 150}}, 20, true, size);
    CHECK(holed.size() == 1 && regionIou(holed, square, size) < 0.9);
    const Rings expected{holed};
    CHECK(near(MaskPaint::areaOf(holed), 10000 - M_PI * 400, 60));
    CHECK(near(MaskPaint::areaOf(MaskPaint::filled(holed, size)), 10000, 30));
    CHECK(near(MaskPaint::areaOf(MaskPaint::painted(holed, {{150, 150}}, 25, false, size)), 10000, 30));   // painted shut
    Rings halves = MaskPaint::painted(square, {{150, 80}, {150, 220}}, 10, true, size);
    CHECK(halves.size() == 2 && near(MaskPaint::areaOf(halves), 8000, 40));
    CHECK(MaskPaint::painted(square, {{150, 150}}, 200, true, size).isEmpty());
    CHECK(MaskPaint::painted(square, {{500, 400}}, 20, true, size) == square);   // elsewhere: not even redrawn

    // Strokes that change nothing change nothing, and many small ones do not wear an
    // outline away.
    Rings worn{MaskPaint::ellipse(QRectF(60, 60, 300, 200))};
    const Rings fresh = worn;
    CHECK(MaskPaint::painted(worn, {{210, 160}}, 30, false, size) == worn);
    worn = MaskPaint::painted(worn, {{500, 400}}, 10, false, size);
    CHECK(worn.size() == 2 && worn[0] == fresh[0]);
    worn = fresh;
    for (int i = 0; i < 20; ++i) {   // a dent at the top, and filled again
        worn = MaskPaint::painted(worn, {{210, 60}}, 6, true, size);
        worn = MaskPaint::painted(worn, {{210, 66}}, 9, false, size);
    }
    CHECK(worn.size() == 1);
    const double kept = regionIou({worn[0]}, fresh, size);
    std::printf("   after 40 strokes an ellipse is still %.4f the same, with %d of %d points\n", kept, int(worn[0].size()), int(fresh[0].size()));
    CHECK(kept > 0.965 && worn[0].size() < 2 * fresh[0].size());

    // Two regions.
    CHECK(near(MaskPaint::areaOf(MaskPaint::combined(square, {box(150, 100, 100, 100)}, Combine::Add, size)), 15000, 40));
    CHECK(near(MaskPaint::areaOf(MaskPaint::combined(square, {box(150, 100, 100, 100)}, Combine::TakeAway, size)), 5000, 40));
    CHECK(MaskPaint::combined(square, {box(90, 90, 200, 200)}, Combine::TakeAway, size).isEmpty());

    // An ellipse is close to the true one.
    const QVector<QPointF> round = MaskPaint::ellipse(QRectF(100, 100, 200, 100));
    CHECK(near(MaskPaint::areaOf({round}), M_PI * 100 * 50, 60) && round.size() < 90);
    CHECK(QPolygonF(round).boundingRect() == QRectF(100, 100, 200, 100) || near(QPolygonF(round).boundingRect().height(), 100, 0.6));

    // Fewer points, and never further off than allowed.
    QVector<QPointF> wavy;
    for (int i = 0; i < 400; ++i) {
        const double a = 2 * M_PI * i / 400, r = 120 + 0.6 * std::sin(a * 60);
        wavy.append({300 + r * std::cos(a), 240 + r * std::sin(a)});
    }
    const QVector<QPointF> simple = MaskPaint::simplified(wavy, 2.0);
    CHECK(simple.size() < 40 && simple.size() > 8 && regionIou({simple}, {wavy}, size) > 0.96);
    CHECK(MaskPaint::simplified(box(0, 0, 9, 9), 50.0).size() == 4);
    const QVector<QPointF> stillHoled = MaskPaint::simplified(holed[0], 1.5);
    CHECK(stillHoled.size() < holed[0].size() && regionIou({stillHoled}, holed, size) > 0.96);

    // The wand takes what hangs together and looks alike.
    QImage image(200, 150, QImage::Format_RGB32);
    image.fill(QColor(30, 60, 90));
    { QPainter p(&image); p.fillRect(20, 20, 60, 50, QColor(200, 40, 40)); p.fillRect(120, 20, 60, 50, QColor(200, 40, 40)); p.fillRect(40, 40, 2, 2, Qt::black); p.fillRect(55, 40, 12, 12, Qt::white); p.fillRect(20, 60, 60, 10, QColor(170, 40, 40)); }
    Rings red = MaskPaint::alike(image, {25, 25}, 10);
    CHECK(red.size() == 1 && near(MaskPaint::areaOf(red), 60 * 40 - 144, 12));   // the speck is filled, the white hole is not
    CHECK(near(MaskPaint::areaOf(MaskPaint::alike(image, {25, 25}, 40)), 60 * 50 - 144, 12));
    CHECK(MaskPaint::alike(image, {-1, 5}, 10).isEmpty());
}

static void testPaintTools(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- the painting tools in the window\n");
    freshProject(w, tmp + "/paint", 3);
    AnnotationGraphicsView *view = w.ui->graphicsView;
    const int car = w.project.labelSchema().addClass("car", Qt::red), road = w.project.labelSchema().addClass("road", Qt::blue);
    w.annotations->notifyLabelSchemaChanged();
    w.labelPanel->setCurrentLabelId(car);
    QApplication::processEvents();
    const auto at = [view](double x, double y) { return view->mapFromScene(QPointF(x, y)); };
    const auto shapes = [&w] { return std::as_const(w.project).resolvedShapes(w.project.currentIndex()); };
    const auto drag = [&](const QList<QPointF> &points, Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers keys = {}) {
        QTest::mousePress(view->viewport(), button, keys, at(points.first().x(), points.first().y()));
        for (const QPointF &p : points)
            QTest::mouseMove(view->viewport(), at(p.x(), p.y()));
        // A test's moves come without their button; the canvas goes by its own stroke.
        QTest::mouseRelease(view->viewport(), button, keys, at(points.last().x(), points.last().y()));
        QApplication::processEvents();
    };
    // By its action: in a narrow window the tool bar puts what does not fit behind an arrow.
    const auto brushSizeShown = [&w] {
        for (QAction *one : w.ui->toolBarTools->actions()) {
            if (QWidget *widget = w.ui->toolBarTools->widgetForAction(one); widget && widget->isAncestorOf(w.brushSize))
                return one->isVisible();
        }
        return false;
    };
    const auto area = [&](int i) { return MaskPaint::areaOf({shapes().at(i).points()}); };

    for (const char *name : {"actionEllipse", "actionBrush", "actionEraser", "actionWand"})
        CHECK(action(w, name) && !action(w, name)->icon().isNull() && !action(w, name)->shortcut().isEmpty());
    action(w, "actionEllipse")->trigger();
    CHECK(view->drawMode() == AnnotationGraphicsView::DrawMode::Ellipse);
    drag({{100, 100}, {200, 150}, {300, 200}});
    CHECK(shapes().size() == 1 && shapes()[0].type() == ShapeType::Ellipse
          && std::fabs(MaskPaint::areaOf({shapes()[0].outline()}) - M_PI * 100 * 50) < 400);
    w.annotations->undoStack()->undo();

    // A new outline, more of it, a hole, and away again: each is one step.
    action(w, "actionBrush")->trigger();
    CHECK(view->isPainting() && brushSizeShown());
    w.brushSize->setValue(40);
    CHECK(view->brushRadius() == 20.0);
    drag({{100, 100}, {200, 100}});
    CHECK(shapes().size() == 1 && shapes()[0].labelId() == car && view->selectedShapeIndices() == QVector<int>{0});
    CHECK(std::fabs(area(0) - (4000 + M_PI * 400)) < 250);
    const QString id = shapes()[0].id();
    drag({{200, 100}, {200, 200}});
    CHECK(shapes().size() == 1 && shapes()[0].id() == id && area(0) > 7500);
    const double large = area(0);
    view->setBrushRadius(10);
    drag({{150, 100}}, Qt::RightButton);   // the brush takes away with the right button
    CHECK(shapes().size() == 1 && std::fabs(area(0) - (large - M_PI * 100)) < 60);
    view->setBrushRadius(20);
    w.annotations->undoStack()->undo();
    CHECK(std::fabs(area(0) - large) < 1e-6);
    // Away from it: a second part of the same object.
    drag({{400, 300}});
    CHECK(shapes().size() == 2 && view->selectedShapeIndices().size() == 2);
    const auto group = [&](int i) { return shapes().at(i).attributes().value(ShapeAttribute::kObjectGroup).toString(); };
    CHECK(!group(0).isEmpty() && group(0) == group(1) && shapes()[1].labelId() == car);
    // A bridge makes it one again, whichever part is selected.
    view->selectShapes({1});
    drag({{200, 200}, {300, 250}, {400, 300}});
    CHECK(shapes().size() == 1 && group(0).isEmpty() && shapes()[0].id() == id);
    // Esc: a new object. Esc again: back to Select.
    view->setFocus();
    QTest::keyClick(view, Qt::Key_Escape);
    CHECK(view->selectedShapeIndices().isEmpty() && view->isPainting());
    w.labelPanel->setCurrentLabelId(road);
    QApplication::processEvents();
    drag({{500, 60}});
    CHECK(shapes().size() == 2 && shapes()[1].labelId() == road && group(1).isEmpty());
    // Ctrl+click goes on with another one.
    QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::ControlModifier, at(200, 150));
    CHECK(view->selectedShapeIndices() == QVector<int>{0} && shapes().size() == 2);
    keepShot(w, "brush.png");
    // The size by keys and wheel.
    QTest::keyClick(view, Qt::Key_BracketRight);
    CHECK(view->brushRadius() > 20.0 && w.brushSize->value() == qRound(view->brushRadius() * 2));
    QTest::keyClick(view, Qt::Key_BracketLeft);
    CHECK(std::fabs(view->brushRadius() - 20.0) < 1e-6);

    // The eraser, with nothing selected, takes from what it begins on; through the middle
    // it leaves two parts.
    QTest::keyClick(view, Qt::Key_Escape);
    CHECK(view->selectedShapeIndices().isEmpty() && view->isPainting());
    QTest::keyClick(view, Qt::Key_Escape);
    CHECK(!view->isPainting() && action(w, "actionSelect_Tool")->isChecked() && !brushSizeShown());
    action(w, "actionEraser")->trigger();
    drag({{150, 60}, {150, 140}});
    CHECK(shapes().size() == 3 && !group(0).isEmpty() && area(0) > MaskPaint::areaOf({shapes()[2].points()}));
    w.annotations->undoStack()->undo();
    CHECK(shapes().size() == 2 && group(0).isEmpty());
    // All of it gone is a deleted shape.
    view->selectShapes({1});
    view->setBrushRadius(60);
    drag({{500, 60}});
    CHECK(shapes().size() == 1);
    view->setBrushRadius(20);
    // Over nothing: nothing.
    view->selectShapes({});
    const int steps = w.annotations->undoStack()->count();
    drag({{600, 440}});
    CHECK(w.annotations->undoStack()->count() == steps);
    // Locked ones stay.
    AnnoShape locked = shapes()[0];
    locked.setLocked(true);
    w.annotations->editShape(0, 0, locked, "lock");
    const double before = area(0);
    view->selectShapes({0});
    drag({{150, 100}});
    CHECK(std::fabs(area(0) - before) < 1e-9);

    // The outline of a track gets a keyframe, and stays one part.
    w.onFrameRequested(1);
    AnnoShape outline = AnnoShape::makePolygon({{100, 100}, {300, 100}, {300, 200}, {100, 200}}, car);
    const int track = w.annotations->startTrack(1, outline, ShapeType::Polygon);
    QApplication::processEvents();
    view->selectShapes({0});
    drag({{200, 80}, {200, 220}});
    CHECK(shapes().size() == 1 && shapes()[0].trackId() == track && area(0) > 7000 && area(0) < 9200);
    w.annotations->deleteTrack(track);

    // The wand: the background of this image is of one colour.
    action(w, "actionWand")->trigger();
    w.labelPanel->setCurrentLabelId(car);
    drag({{300, 300}});
    CHECK(shapes().size() == 1 && std::fabs(area(0) - 640 * 480) < 10);
    w.annotations->undoStack()->undo();

    // Commands: a small one cut out of a large one, joined, filled, simplified.
    action(w, "actionSelect_Tool")->trigger();
    const auto rect = [](double x, double y, double a, double b) { return QVector<QPointF>{{x, y}, {x + a, y}, {x + a, y + b}, {x, y + b}}; };
    w.annotations->addShape(1, AnnoShape::makePolygon(rect(150, 150, 50, 50), road));
    w.annotations->addShape(1, AnnoShape::makePolygon(rect(100, 100, 200, 200), car));
    view->selectShapes({0, 1});
    action(w, "actionOutlines_Cut")->trigger();
    CHECK(shapes().size() == 2 && std::fabs(area(1) - 37500) < 60 && std::fabs(area(0) - 2500) < 1);
    view->selectShapes({1});
    action(w, "actionOutlines_Fill")->trigger();
    CHECK(std::fabs(area(1) - 40000) < 60);
    w.annotations->addShape(1, AnnoShape::makePolygon(rect(250, 250, 200, 100), road));
    view->selectShapes({1, 2});
    const int stepsBefore = w.annotations->undoStack()->index();
    action(w, "actionOutlines_Join")->trigger();
    CHECK(shapes().size() == 2 && shapes()[1].labelId() == car && std::fabs(area(1) - 57500) < 80 && w.annotations->undoStack()->index() == stepsBefore + 1);
    w.annotations->undoStack()->undo();
    CHECK(shapes().size() == 3);
    QVector<QPointF> many = MaskPaint::ellipse(QRectF(400, 50, 150, 150));
    w.annotations->addShape(1, AnnoShape::makePolygon(many, car));
    view->selectShapes({3});
    const auto points = w.simplifySelected(3.0);
    CHECK(points.first == many.size() && points.second < many.size() / 2 && shapes()[3].points().size() == points.second);
    // Asked with one selected where two are needed.
    whenAsked([](QMessageBox *box) { CHECK(box->text().contains("two or more")); box->accept(); });
    action(w, "actionOutlines_Join")->trigger();

    // A class that may not be an outline has no brush.
    w.project.labelSchema().setClassAllowedTypes(road, RectShapeFlag);
    w.labelPanel->setCurrentLabelId(road);
    w.updateDrawToolsForLabel(road);
    CHECK(!action(w, "actionBrush")->isEnabled() && !action(w, "actionWand")->isEnabled());
    w.updateDrawToolsForLabel(car);
    CHECK(action(w, "actionBrush")->isEnabled());
    // What is painted is saved as any polygon.
    w.annotations->clearHistory();
}
