// Labelling screens in the window: designing, using, lending the canvas, better answers.
#define private public
#include "ui/imagepane.h"
#include "ui/screendesigner.h"
#include "ui/screensdialog.h"
#include "ui/screenview.h"
#include "ui/screenwindow.h"
#undef private

static void testScreens(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- labelling screens\n");
    const QString folder = tmp + "/screens";
    busyFolder(folder, 6);
    CHECK(openFolder(w, folder));
    w.project.setLabelSchema(LabelSchema());
    const int car = w.project.labelSchema().addClass("car", Qt::red);
    w.annotations->notifyLabelSchemaChanged();
    w.labelPanel->refresh();
    w.project.setImageClasses(ImageClassSet());
    w.project.setScreens(ScreenBook());
    w.annotations->clearHistory();
    action(w, "actionScreens")->trigger();
    ScreensDialog *dialog = w.screensDialog;
    CHECK(dialog && dialog->isVisible() && dialog->m_table->rowCount() == 0);

    // The designer: parts from the buttons, moved and made larger with the mouse.
    Screen empty;
    empty.id = "one";
    empty.name = "My screen";
    ScreenDesigner designer(empty);
    designer.show();
    QApplication::processEvents();
    CHECK(!designer.m_ok->isEnabled());
    const auto add = [&](const char *kind) { designer.findChild<QPushButton *>(QStringLiteral("add_") + kind)->click(); };
    add("image");
    CHECK(designer.m_screen.parts.size() == 1 && designer.m_screen.parts[0].tools && !designer.m_ok->isEnabled());   // nothing is asked
    add("choice");
    CHECK(designer.m_ok->isEnabled() && designer.m_screen.parts[1].name == "what_is_it" && designer.m_canvas->selected() == 1);
    designer.m_title->setPlainText("Which light?");
    designer.m_options->setPlainText("day\nnight\n\nday");
    designer.m_partName->setText("light");
    designer.m_imageClass->setChecked(true);
    designer.m_required->setChecked(true);
    CHECK(designer.m_screen.parts[1].options == QStringList({"day", "night"}) && designer.m_screen.parts[1].name == "light" && designer.m_screen.parts[1].imageClass);
    add("text");
    designer.m_partName->setText("why");
    designer.m_onlyWhen->setText("light = dusk day");
    CHECK(designer.m_ok->isEnabled());
    designer.m_onlyWhen->setText("light = night");
    add("rating");
    DesignCanvas *canvas = designer.m_canvas;
    const QRect before = designer.m_screen.parts[3].cells;
    const QPoint grab = canvas->place(before).center().toPoint();
    const QSizeF cell = canvas->cell();
    QTest::mousePress(canvas, Qt::LeftButton, {}, grab);
    QTest::mouseMove(canvas, grab + QPoint(0, int(cell.height() * 2)));
    { QMouseEvent move(QEvent::MouseMove, QPointF(grab.x(), grab.y() + cell.height() * 3), canvas->mapToGlobal(QPointF(grab)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(canvas, &move); }
    QTest::mouseRelease(canvas, Qt::LeftButton, {}, grab);
    CHECK(designer.m_screen.parts[3].cells.y() == before.y() + 3 && designer.m_screen.parts[3].cells.size() == before.size());
    keepShot(designer, "screen_designer.png");
    const Screen made = designer.screen();
    // Deleted while the mouse still holds it: what moves then is nothing.
    const QPoint held = canvas->place(designer.m_screen.parts[3].cells).center().toPoint();
    QTest::mousePress(canvas, Qt::LeftButton, {}, held);
    CHECK(canvas->selected() == 3 && canvas->m_moving);
    QTest::keyClick(canvas, Qt::Key_Delete);
    CHECK(designer.m_screen.parts.size() == 3 && canvas->selected() == -1 && !canvas->m_moving && !canvas->m_sizing);
    if (!canvas->m_moving) {
        QMouseEvent move(QEvent::MouseMove, QPointF(held) + QPointF(0, cell.height() * 3), canvas->mapToGlobal(QPointF(held)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(canvas, &move);
    }
    QTest::mouseRelease(canvas, Qt::LeftButton, {}, held);
    CHECK(designer.m_screen.parts.size() == 3 && designer.m_screen.parts == made.parts.mid(0, 3));
    designer.close();
    w.project.screens().setScreen(made);
    dialog->refresh();
    CHECK(dialog->m_table->rowCount() == 1);

    // Used: the canvas comes over with its tools, answers are kept, and are classes too.
    dialog->findChild<QPushButton *>("screenOpenIt")->click();
    QApplication::processEvents();
    ScreenWindow *window = w.screenWindow;
    CHECK(window && window->isVisible() && window->itemCount() == 6 && window->current() == 0);
    CHECK(w.ui->graphicsView->window() == window && w.canvasAway && window->findChild<QToolBar *>("screenTools"));
    CHECK(!window->next() && window->m_problem->text().contains("Which light?"));      // has to be answered
    QTest::keyClick(window, Qt::Key_2);
    CHECK(window->m_view->answers()["light"].toString() == "night");
    QTest::keyClick(window, Qt::Key_4);                                                   // the stars
    CHECK(window->m_view->answers().value("how_good_is_it").toInt() == 4);
    QPlainTextEdit *why = window->m_view->findChild<QPlainTextEdit *>();
    CHECK(why && why->isVisible());
    why->setPlainText("lamps are on");
    // Drawing goes into the project, as in the main window.
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(50, 60, 100, 80), car));
    QApplication::processEvents();
    keepShot(*window, "screen_use.png");
    CHECK(window->next() && window->current() == 1 && w.project.currentIndex() == 1);
    const auto given = [&] { return std::as_const(w.project).screens().answers.value(made.id); };
    CHECK(given().size() == 1 && given()["b00.png"]["why"].toString() == "lamps are on" && w.isWindowModified());
    const auto classes = [&](int f) { QStringList names; for (int id : std::as_const(w.project).annotationsAt(f).imageClasses()) names << std::as_const(w.project).imageClasses().schema.findClass(id)->name; return names; };
    CHECK(classes(0) == QStringList{"night"});
    CHECK(window->m_view->answers().isEmpty());
    window->previous();
    CHECK(window->current() == 0 && window->m_view->answers()["why"].toString() == "lamps are on");
    // Day instead: the question behind it goes, with its answer, and the class changes.
    QRadioButton *day = nullptr;
    for (QRadioButton *one : window->m_view->findChildren<QRadioButton *>()) if (one->text().contains("day")) day = one;
    day->click();
    CHECK(!why->isVisible() && !window->m_view->answers().contains("why") && window->next() && classes(0) == QStringList{"day"} && !given()["b00.png"].contains("why"));
    window->nextOpen();
    CHECK(window->current() == 2);
    window->goTo(5);
    window->close();
    QApplication::processEvents();
    CHECK(w.ui->graphicsView->window() == &w && !w.canvasAway && w.ui->graphicsView->isVisibleTo(&w));
    CHECK(w.ui->centralwidget->layout()->indexOf(w.ui->graphicsView) >= 0);

    // A try keeps nothing and takes no canvas.
    w.openScreen(made, true);
    QApplication::processEvents();
    ScreenWindow *trial = nullptr;
    for (QWidget *one : QApplication::topLevelWidgets()) if (auto *s = qobject_cast<ScreenWindow *>(one); s && s->isVisible()) trial = s;
    CHECK(trial && trial->m_tryOut && w.ui->graphicsView->window() == &w);
    QTest::keyClick(trial, Qt::Key_1);
    trial->next();
    trial->close();
    CHECK(given().size() == 1);

    // Side by side, within the project: b00 with b01 by a table.
    { QFile table(tmp + "/pairs.csv"); CHECK(table.open(QIODevice::WriteOnly)); table.write("b00,b01\n"); }
    dialog->showPage(ScreensDialog::Pairs);
    dialog->m_byTable->setChecked(true);
    dialog->m_tableFile->setText(tmp + "/pairs.csv");
    dialog->takePairs();
    CHECK(dialog->m_pairState->text().startsWith("1 of 6"));
    Screen pair = Screen::ready()[2];
    pair.parts[0].tools = false;
    w.project.screens().setScreen(pair);
    w.openScreen(pair, false);
    QApplication::processEvents();
    window = w.screenWindow;
    ImagePane *left = window->m_view->imagePane(), *right = window->m_view->secondPane();
    CHECK(window->current() == 0 && !right->image().isNull() && left->isVisible());
    left->show(QRectF(0.2, 0.2, 0.4, 0.4));
    emit left->visibleChanged(left->visible());
    CHECK(QLineF(right->visible().center(), left->visible().center()).length() < 0.01);
    window->copyAcross();
    CHECK(std::as_const(w.project).annotationsAt(1).shapes().size() == 1 && right->m_shapes.size() == 1);
    window->copyAcross();
    CHECK(std::as_const(w.project).annotationsAt(1).shapes().size() == 1);       // not twice
    // Matched points move them.
    window->m_match->setChecked(true);
    const QSize size = left->image().size();
    for (const QPointF &p : {QPointF(0.1, 0.1), QPointF(0.8, 0.2), QPointF(0.3, 0.9)}) {
        const QPointF here(p.x() * size.width(), p.y() * size.height());
        window->takePoint(false, here);
        window->takePoint(true, here + QPointF(20, 0));
    }
    CHECK(std::as_const(w.project).screens().pairs.correction.size() == 6);
    keepShot(*window, "screen_pair.png");
    w.annotations->clearFrame(1);
    window->copyAcross();
    CHECK(std::abs(std::as_const(w.project).annotationsAt(1).shapes().value(0).boundingRect().x() - 70) < 0.5);
    window->close();

    // The better answer: in an order of its own, without names.
    ScreenBook &book = w.project.screens();
    for (int i = 0; i < 3; ++i) {
        Comparison one;
        one.id = QStringLiteral("q%1").arg(i);
        one.image = QStringLiteral("b0%1.png").arg(i);
        one.prompt = "What is in the image?";
        one.answers = {{"First answer", "model-a"}, {"Second answer", "model-b"}};
        book.comparisons.append(one);
    }
    const Screen better = Screen::ready()[1];
    book.setScreen(better);
    w.openScreen(better, false);
    QApplication::processEvents();
    window = w.screenWindow;
    CHECK(window->itemCount() == 3);
    bool names = false;
    for (QLabel *label : window->findChildren<QLabel *>()) names = names || label->text().contains("model-");
    CHECK(!names && !window->next());
    QTest::keyClick(window, Qt::Key_1);
    const QString first = window->m_view->answers()["better"].toString();
    CHECK(first == "1" || first == "2");
    keepShot(*window, "screen_better.png");
    CHECK(window->next() && book.comparisons[0].best == first.toInt() - 1);
    for (QPushButton *button : window->m_view->findChildren<QPushButton *>()) if (button->property("answer").toString() == "equal") { button->click(); break; }
    CHECK(window->next() && book.comparisons[1].equal && book.comparisons[1].best == -1);
    window->close();
    QApplication::processEvents();
    dialog->refresh();
    CHECK(dialog->m_compared->text().contains("3 questions, 2"));
    dialog->showPage(ScreensDialog::Comparisons);
    keepShot(*dialog, "screens_dialog.png");
    dialog->close();
    // Kept in the project file.
    QString error;
    CHECK(w.project.save(tmp + "/screens.json", &error));
    Project again;
    CHECK(again.loadProject(tmp + "/screens.json").ok && again.screens() == std::as_const(w.project).screens());

    // All questions deleted while one of them is shown: nothing of it is touched any more.
    const QVector<Comparison> questions = std::as_const(w.project).screens().comparisons;
    const auto deleteWhileOpen = [&]() -> ScreenWindow * {
        w.project.screens().comparisons = questions;
        w.openScreen(better, false);
        QApplication::processEvents();
        w.screenWindow->goTo(1);
        QTest::keyClick(w.screenWindow, Qt::Key_1);
        w.project.screens().comparisons.clear();
        return w.screenWindow;
    };
    window = deleteWhileOpen();
    CHECK(!window->next() && window->itemCount() == 0 && window->m_problem->text().contains("deleted") && !window->next());
    window = deleteWhileOpen();
    window->previous();
    CHECK(window->itemCount() == 0);
    window = deleteWhileOpen();
    window->nextOpen();
    CHECK(window->itemCount() == 0);
    window = deleteWhileOpen();
    window->close();
    QApplication::processEvents();
    CHECK(std::as_const(w.project).screens().comparisons.isEmpty());
    // The dialog says so to the open window itself.
    action(w, "actionScreens")->trigger();
    window = deleteWhileOpen();
    w.screensDialog->changed();
    CHECK(window->itemCount() == 0 && !window->m_next->isEnabled());
    window->close();
    QApplication::processEvents();

    // A question gets another name: its answers go along, also the one that is just being given.
    dialog = w.screensDialog;
    Screen asked = made;
    asked.parts.removeAt(0);                                                        // without the canvas
    w.project.screens().setScreen(asked);
    w.project.screens().answers[made.id] = {{"b00.png", {{"light", "night"}, {"why", "lamps"}}}, {"b01.png", {{"light", "day"}, {"lamp", "of a deleted question"}}}};
    w.openScreen(asked, false);
    QApplication::processEvents();
    w.screenWindow->goTo(2);
    QTest::keyClick(w.screenWindow, Qt::Key_1);
    ScreenDesigner anew(asked);
    CHECK(anew.renamed().isEmpty());
    anew.m_canvas->select(0);
    anew.m_partName->setText("lamp");
    anew.m_canvas->select(1);
    anew.m_onlyWhen->setText("lamp = night");
    anew.add(ScreenPart::Kind::Heading);
    const QMap<QString, QString> renamed{{"light", "lamp"}};
    CHECK(anew.m_ok->isEnabled() && anew.renamed() == renamed);
    dialog->takeDesign(anew.screen(), anew.renamed());
    CHECK(given()["b00.png"] == QVariantMap({{"lamp", "night"}, {"why", "lamps"}}) && given()["b01.png"] == QVariantMap({{"lamp", "day"}}) && given()["b02.png"].value("lamp").toString() == "day");
    CHECK(w.screenWindow && w.screenWindow->screen() == anew.screen());             // goes on with the new design
    w.screenWindow->close();
    QApplication::processEvents();
    ScreenBook swapped;
    swapped.answers["one"]["a.png"] = {{"left", 1}, {"right", 2}, {"other", 3}};
    ScreensDialog::renameAnswers(&swapped, "one", {{"left", "right"}, {"right", "left"}});
    CHECK(swapped.answers["one"]["a.png"] == QVariantMap({{"left", 2}, {"right", 1}, {"other", 3}}));
    // Pieces of another length: asked before, when there are answers.
    Screen pieces = anew.screen();
    pieces.id = "pieces";
    pieces.unit = Screen::Unit::Stretches;
    pieces.seconds = 10;
    dialog->takeDesign(pieces, {});
    pieces.seconds = 5;
    dialog->takeDesign(pieces, {});                                                 // no answers yet, so no question
    const auto length = [&] { return std::as_const(w.project).screens().screen("pieces")->seconds; };
    CHECK(length() == 5);
    w.project.screens().answers["pieces"]["1-50"] = {{"lamp", "day"}};
    const auto press = [](QMessageBox::ButtonRole role) {
        whenAsked([role](QMessageBox *box) {
            for (QAbstractButton *button : box->buttons()) if (box->buttonRole(button) == role) { button->click(); break; }
        });
    };
    pieces.seconds = 20;
    press(QMessageBox::RejectRole);
    dialog->takeDesign(pieces, {});
    CHECK(length() == 5);
    press(QMessageBox::AcceptRole);
    dialog->takeDesign(pieces, {});
    CHECK(length() == 20 && std::as_const(w.project).screens().answers["pieces"].size() == 1);
    w.screensDialog->close();
    QApplication::processEvents();
}
