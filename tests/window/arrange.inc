// Ellipses, curves, scissors, cutting, groups, links, order, turned views, and tracks.
#include "core/shapeedits.h"
#include "ui/fieldwalkbar.h"

static void testArranging(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- shapes together: tools and commands\n");
    const QString folder = tmp + "/arrange";
    QDir().mkpath(folder);
    for (int i = 0; i < 4; ++i) {
        QImage image(640, 480, QImage::Format_RGB32);
        image.fill(QColor(40, 45, 50));
        { QPainter p(&image); p.fillRect(100, 100, 200, 150, QColor(210, 200, 190)); }
        CHECK(image.save(QString("%1/i%2.png").arg(folder).arg(i)));
    }
    CHECK(openFolder(w, folder));
    w.project.setLabelSchema(LabelSchema());
    LabelSchema &schema = w.project.labelSchema();
    const int vehicle = schema.addClass("vehicle", Qt::gray);
    const int person = schema.addClass("person", Qt::green);
    const int car = schema.addClass("car", Qt::red);
    schema.setClassParent(car, vehicle);
    ClassField colour{"colour", ClassField::Kind::Choice, {"red", "blue"}, false, {}};
    ClassField wet{"wet", ClassField::Kind::YesNo, {}, false, "colour = blue"};
    ClassField wheels{"wheels", ClassField::Kind::Number, {}, false, {}};
    schema.setClassFields(car, {colour, wet, wheels});
    w.annotations->notifyLabelSchemaChanged();
    w.labelPanel->refresh();
    w.annotations->clearHistory();
    AnnotationGraphicsView *view = w.ui->graphicsView;
    QApplication::processEvents();
    const auto at = [view](double x, double y) { return view->mapFromScene(QPointF(x, y)); };
    const auto shapes = [&w] { return std::as_const(w.project).resolvedShapes(w.project.currentIndex()); };
    const auto click = [&](double x, double y) { QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(x, y)); QApplication::processEvents(); };
    const auto area = [&](int i) { return MaskPaint::areaOf({shapes().value(i).outline()}); };

    // The list has kinds below their class, and the number keys go by the list.
    CHECK(w.labelPanel->findChild<QListWidget *>()->item(1)->text().trimmed() == "car" && w.labelPanel->findChild<QListWidget *>()->item(1)->text().startsWith(" "));
    w.applyClassKey(2);
    CHECK(w.labelPanel->currentLabelId() == car);

    for (const char *name : {"actionScissors", "actionCut_Line"})
        CHECK(action(w, name) && !action(w, name)->icon().isNull() && !action(w, name)->shortcut().isEmpty());

    // Scissors: two clicks at opposite corners, and the line goes round the edge.
    action(w, "actionScissors")->trigger();
    CHECK(view->drawMode() == AnnotationGraphicsView::DrawMode::Scissors);
    click(100, 100);
    QTest::mouseMove(view->viewport(), at(250, 120));
    click(300, 100);
    click(300, 250);
    click(100, 250);
    click(500, 400);
    view->setFocus();
    QTest::keyClick(view, Qt::Key_Backspace);           // that one was a mistake
    click(100, 100);                                    // the first point closes it
    CHECK(shapes().size() == 1 && shapes()[0].type() == ShapeType::Polygon && std::fabs(area(0) - 200 * 150) < 1200);
    if (shapes().size() == 1 && std::fabs(area(0) - 200 * 150) >= 1200)
        std::printf("     area %.0f with %d points\n", area(0), int(shapes()[0].points().size()));

    // Cut in two.
    action(w, "actionCut_Line")->trigger();
    click(160, 60);
    click(160, 300);
    QTest::keyClick(view, Qt::Key_Return);
    CHECK(shapes().size() == 2 && shapes()[1].labelId() == car && view->selectedShapeIndices().size() == 2);
    CHECK(std::fabs(std::min(area(0), area(1)) - 60 * 150) < 900 && std::fabs(area(0) + area(1) - 30000) < 1300);
    w.annotations->undoStack()->undo();
    CHECK(shapes().size() == 1);
    // A box cut straight is two boxes.
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(400, 100, 100, 80), car));
    view->selectShapes({1});
    w.cutAlong({{450, 50}, {450, 300}});
    CHECK(shapes().size() == 3 && shapes()[1].type() == ShapeType::Rect && shapes()[2].type() == ShapeType::Rect && shapes()[2].rect().width() == 50);

    // A neighbour's line is taken over.
    action(w, "actionSnap")->setChecked(true);
    action(w, "actionSnap")->trigger();                 // off again
    CHECK(!view->isSnapping());
    action(w, "actionSnap")->trigger();
    CHECK(view->isSnapping());
    w.annotations->clearFrame(0);
    w.annotations->addShape(0, AnnoShape::makePolygon({{100, 100}, {200, 100}, {220, 150}, {200, 200}, {100, 200}}, car));
    w.annotations->clearHistory();
    action(w, "actionPolygone")->trigger();
    click(201, 101);
    click(201, 199);
    click(300, 200);
    click(300, 100);
    QTest::keyClick(view, Qt::Key_Return);
    CHECK(shapes().size() == 2 && shapes()[1].points().contains(QPointF(220, 150)));
    CHECK(MaskPaint::combined({shapes()[0].points()}, {shapes()[1].points()}, MaskPaint::Combine::Add, QSize(640, 480)).size() == 1);
    action(w, "actionSnap")->trigger();

    // A point pulled while the button is down gets a curve.
    w.annotations->clearFrame(0);
    click(100, 300);
    QTest::mousePress(view->viewport(), Qt::LeftButton, {}, at(200, 220));
    QTest::mouseMove(view->viewport(), at(240, 220));
    QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, at(240, 220));
    click(300, 300);
    QTest::keyClick(view, Qt::Key_Return);
    CHECK(shapes().size() == 1 && shapes()[0].isCurved() && shapes()[0].points().size() == 3);
    const QPointF pulled = shapes()[0].curve().value(3);
    CHECK(std::fabs(pulled.x() - 40) < 2 && std::fabs(pulled.y()) < 2 && shapes()[0].curve().value(2) == -pulled);
    action(w, "actionSelect_Tool")->trigger();
    view->selectShapes({0});
    keepShot(w, "curve.png");
    action(w, "actionOutlines_Straight")->trigger();
    CHECK(!shapes()[0].isCurved());
    action(w, "actionOutlines_Curve")->trigger();
    CHECK(shapes()[0].isCurved());
    // Double-click on a point: a corner, and a curve again.
    QTest::mouseDClick(view->viewport(), Qt::LeftButton, {}, at(200, 220));
    QApplication::processEvents();
    CHECK(shapes()[0].isCurved() && shapes()[0].curve().value(2).isNull());
    action(w, "actionOutlines_Polygon")->trigger();
    CHECK(!shapes()[0].isCurved() && shapes()[0].points().size() > 5);

    // Groups, links, order and marks.
    w.annotations->clearFrame(0);
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(100, 100, 200, 100), car));
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(180, 60, 60, 100), person));
    w.annotations->addShape(0, AnnoShape::makeEllipse(QRectF(400, 300, 80, 60), car, 20));
    w.annotations->clearHistory();
    view->selectShapes({0, 1});
    action(w, "actionGroup")->trigger();
    CHECK(shapes()[0].attributes().value(kTogetherAttribute).toInt() == 1 && shapes()[1].attributes().value(kTogetherAttribute).toInt() == 1);
    view->selectShapes({1});
    action(w, "actionSelect_Group")->trigger();
    CHECK(view->selectedShapeIndices() == QVector<int>({0, 1}));
    answerText("drives");
    action(w, "actionLink")->trigger();
    CHECK(std::as_const(w.project).annotationsAt(0).links().size() == 1 && view->m_linkItems.size() == 2);
    answerText("< carries");
    action(w, "actionLink")->trigger();
    CHECK(std::as_const(w.project).annotationsAt(0).links().size() == 2 && std::as_const(w.project).annotationsAt(0).links()[1].from == shapes()[1].ref());
    view->selectShapes({0});
    action(w, "actionTo_Front")->trigger();
    CHECK(shapes()[0].order() == 1);
    view->selectShapes({1});
    action(w, "actionTo_Front")->trigger();
    CHECK(shapes()[1].order() == 2);
    action(w, "actionPartly_Hidden")->trigger();
    CHECK(shapes()[1].attributes().value("occluded").toBool() && view->selectedShapeIndices() == QVector<int>{1});
    keepShot(w, "arrange.png");
    action(w, "actionPartly_Hidden")->trigger();
    CHECK(!shapes()[1].attributes().contains("occluded"));
    action(w, "actionUnlink")->trigger();
    CHECK(std::as_const(w.project).annotationsAt(0).links().isEmpty());

    // The ellipse by its handles, as a box: turned and still an ellipse.
    emit view->shapeRotationChanged(2, 45);
    CHECK(shapes()[2].type() == ShapeType::Ellipse && shapes()[2].rotation() == 45);

    // Copies ahead.
    view->selectShapes({0, 2});
    QTimer::singleShot(100, qApp, [] {
        auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
        CHECK(dialog && dialog->intMaximum() == 3);
        if (dialog) {
            dialog->setIntValue(2);
            dialog->accept();
        }
    });
    action(w, "actionCopy_Ahead")->trigger();
    CHECK(std::as_const(w.project).annotationsAt(2).shapes().size() == 2 && std::as_const(w.project).annotationsAt(3).shapes().isEmpty());

    // The view turned: drawing still hits what one points at.
    action(w, "actionTurn_Right")->trigger();
    CHECK(view->viewRotation() == 90 && view->zoomFactor() > 0.05);
    const double zoom = view->zoomFactor();
    view->zoomBy(1.5);
    CHECK(std::fabs(view->zoomFactor() / zoom - 1.5) < 1e-6);
    w.onFrameRequested(3);
    action(w, "actionRectBox")->trigger();
    const QPoint a = at(300, 200), b = at(360, 280);
    QTest::mousePress(view->viewport(), Qt::LeftButton, {}, a);
    QTest::mouseMove(view->viewport(), b);
    QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, b);
    CHECK(shapes().size() == 1 && std::fabs(shapes()[0].rect().width() - 60) < 4 && std::fabs(shapes()[0].rect().height() - 80) < 4);
    keepShot(w, "turned.png");
    action(w, "actionTurn_Upright")->trigger();
    CHECK(view->viewRotation() == 0);

    // The next image comes by itself.
    w.onFrameRequested(0);
    action(w, "actionOne_Each")->trigger();
    emit view->rectDrawn(QRectF(10, 10, 30, 30));
    QApplication::processEvents();
    CHECK(w.project.currentIndex() == 1);
    // Not when nothing was added, as with a class that does not allow boxes, nor while the
    // commands that move through the images are locked.
    {
        const int current = w.labelPanel->currentLabelId();
        const ShapeTypeFlags allowed = std::as_const(w.project).labelSchema().findClass(current)->allowedTypes;
        w.project.labelSchema().setClassAllowedTypes(current, shapeTypeToFlag(ShapeType::Keypoint));
        const int before = shapesOn(w, 1);
        emit view->rectDrawn(QRectF(10, 10, 30, 30));
        QApplication::processEvents();
        CHECK(w.project.currentIndex() == 1 && shapesOn(w, 1) == before);
        w.project.labelSchema().setClassAllowedTypes(current, allowed);
        w.setTrackingUiActive(true);
        emit view->rectDrawn(QRectF(10, 10, 30, 30));
        QApplication::processEvents();
        CHECK(w.project.currentIndex() == 1 && shapesOn(w, 1) == before + 1);
        w.setTrackingUiActive(false);
        w.annotations->undoStack()->undo();
    }
    action(w, "actionOne_Each")->trigger();
    CHECK(!w.oneEachAction->isChecked());

    // Fields one after the other, with number keys. "wet" is asked only of blue ones.
    for (int f = 0; f < 4; ++f)
        w.annotations->clearFrame(f);
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(100, 100, 20, 10), car));
    w.annotations->addShape(2, AnnoShape::makeRect(QRectF(100, 100, 200, 100), car));
    w.annotations->addShape(2, AnnoShape::makeRect(QRectF(10, 10, 20, 20), person));
    w.onFrameRequested(0);
    action(w, "actionSelect_Tool")->trigger();
    action(w, "actionFill_Fields")->trigger();
    CHECK(w.fieldWalkBar->isVisible() && w.fieldSteps.size() == 6);
    view->setFocus();
    QTest::keyClick(view, Qt::Key_1);                    // red
    const auto valueOf = [&](int frame, const char *name) { return std::as_const(w.project).annotationsAt(frame).shapes().first().attributes().value(name); };
    CHECK(valueOf(0, "colour").toString() == "red" && w.labelPanel->currentLabelId() == car);
    auto *edit = w.fieldWalkBar->findChild<QLineEdit *>("fieldWalkEdit");
    CHECK(edit->isVisible());                            // not "wet": it is red
    edit->setText("four");
    QTest::keyClick(edit, Qt::Key_Return);
    CHECK(!valueOf(0, "wheels").isValid());
    edit->setText("4");
    QTest::keyClick(edit, Qt::Key_Return);
    CHECK(valueOf(0, "wheels").toDouble() == 4 && w.project.currentIndex() == 2);
    keepShot(w, "fieldwalk.png");
    view->setFocus();
    QTest::keyClick(view, Qt::Key_2);                    // blue
    QTest::keyClick(view, Qt::Key_1);                    // wet: yes
    CHECK(valueOf(2, "colour").toString() == "blue" && valueOf(2, "wet").toBool());
    QTest::keyClick(w.fieldWalkBar->findChild<QLineEdit *>("fieldWalkEdit"), Qt::Key_Tab);
    CHECK(!w.fieldWalkBar->isVisible() && !valueOf(2, "wheels").isValid());
}

static void testTrackEdits(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- correcting tracks\n");
    makeFolder(tmp + "/trackedits", 12);
    CHECK(openFolder(w, tmp + "/trackedits"));
    w.project.setLabelSchema(LabelSchema());
    const int car = w.project.labelSchema().addClass("car", Qt::red);
    w.annotations->notifyLabelSchemaChanged();
    for (int f = 0; f < 10; ++f)
        w.annotations->addShape(f, AnnoShape::makeRect(QRectF(100 + 4 * f, 100, 40, 30), car));
    w.annotations->clearHistory();
    const auto &tracks = [&w]() -> const TrackTimeline & { return std::as_const(w.project).tracks(); };
    const auto edit = [&w](const char *what) { w.trackPanel->findChild<QAction *>(QStringLiteral("trackEdit_") + QLatin1String(what))->trigger(); };
    const auto choose = [&w](int id) {
        auto *list = w.trackPanel->findChild<QListWidget *>();
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->text().contains(QStringLiteral("#%1").arg(id)))
                list->setCurrentRow(i);
        }
        CHECK(w.trackPanel->selectedTrackId() == id);
    };
    w.onFrameRequested(0);
    w.ui->graphicsView->selectShapes({0});
    edit("boxes");
    CHECK(tracks().trackCount() == 1 && tracks().tracks().first().keyframeCount() == 10 && w.annotations->undoStack()->count() == 1);
    const int first = tracks().trackIds().first();
    w.onFrameRequested(4);
    choose(first);
    edit("split");
    CHECK(tracks().trackCount() == 2 && tracks().track(first)->lastFrame() == 3);
    const int second = tracks().trackIds().last();
    choose(first);
    QTimer::singleShot(100, qApp, [] {
        auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
        CHECK(dialog && dialog->comboBoxItems().size() == 1);
        if (dialog)
            dialog->accept();
    });
    edit("join");
    CHECK(tracks().trackCount() == 1 && tracks().track(first)->lastFrame() == 9 && !tracks().track(second));
    w.annotations->undoStack()->undo();
    w.annotations->undoStack()->undo();
    w.annotations->undoStack()->undo();
    CHECK(tracks().isEmpty() && std::as_const(w.project).annotationsAt(5).shapes().size() == 1);
}
