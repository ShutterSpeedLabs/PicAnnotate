// What shortens the everyday work: menus, Open Recent, dropping, finding commands, the zoom, the
// filter above the list, several shapes at once.
#include "ui/commandfinder.h"
#include "ui/losschart.h"

#include <QDropEvent>
#include <QMimeData>

static void testEasier(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- everyday helpers\n");
    AnnotationGraphicsView *view = w.ui->graphicsView;
    makeFolder(tmp + "/easy", 6);
    w.currentProjectPath.clear();       // of the test before: this folder has no project
    CHECK(openFolder(w, tmp + "/easy"));
    w.project.setLabelSchema(LabelSchema());
    const int thing = w.project.labelSchema().addClass("thing", Qt::red);
    w.annotations->notifyLabelSchemaChanged();
    w.annotations->clearHistory();

    // Every command of the AI menu is in a group, each once.
    QStringList groups, names;
    for (QAction *one : w.ui->menuAI->actions()) {
        if (!one->menu())
            continue;
        groups << one->text();
        CHECK(!one->menu()->isEmpty());
        for (QAction *inside : one->menu()->actions()) {
            if (!inside->isSeparator())
                names << inside->objectName();
        }
    }
    CHECK(groups == QStringList({"Find Objects", "Check Labels", "Drafts", "Train", "Models and Computers"}));
    CHECK(names.size() >= 26 && QSet<QString>(names.cbegin(), names.cend()).size() == names.size() && !names.contains(QString()));
    for (const char *name : {"actionDetect_On_Frame", "actionFind_Mistakes", "actionWrite_Drafts", "actionTrain_Detector", "actionModel_Manager", "actionComputers", "actionAI_Services"})
        CHECK(names.contains(name));
    w.groupAiMenu();        // again, as when the agents' command comes: nothing is there twice
    int again = 0;
    for (QAction *one : w.ui->menuAI->actions())
        again += one->menu() ? int(std::count_if(one->menu()->actions().cbegin(), one->menu()->actions().cend(), [](QAction *a) { return !a->isSeparator(); })) : 0;
    CHECK(again == names.size());

    // Found by its name, by a part of it, or by what it does.
    CHECK(CommandFinder::fits("track", "Find Tracks", "AI", "") > CommandFinder::fits("track", "Backtracking", "AI", ""));
    CHECK(CommandFinder::fits("exp data", "Export Dataset", "File", "") > 0 && CommandFinder::fits("exp nothing", "Export Dataset", "File", "") == 0);
    {
        CommandFinder finder(w.actionRegistry, &w);
        auto *typed = finder.findChild<QLineEdit *>("findCommand");
        auto *list = finder.findChild<QListWidget *>();
        const int all = list->count();
        typed->setText("fit window");
        CHECK(all > 80 && list->count() >= 1 && list->count() < all && list->item(0)->text().startsWith("Fit"));
        QTest::keyClick(typed, Qt::Key_Return);
        CHECK(finder.result() == QDialog::Accepted && finder.chosen() == w.ui->actionFit_Window);
        typed->setText("no such command at all");
        QTest::keyClick(typed, Qt::Key_Return);
        keepShot(finder, "command_finder.png");
    }
    CHECK(action(w, "actionFind_Command")->shortcut() == QKeySequence("Ctrl+Shift+P") && w.findChild<QMenu *>("menuGuides")->actions().size() >= 14);

    // What was open before, the newest first; one that is gone is said and forgotten.
    w.fillRecent();
    CHECK(w.menuRecent->actions().first()->data().toString() == w.project.sourcePath() && w.menuRecent->menuAction()->isEnabled());
    w.noteOpened(tmp + "/gone.json");
    w.fillRecent();
    CHECK(w.menuRecent->actions().first()->data().toString() == tmp + "/gone.json");
    whenAsked([](QMessageBox *box) { CHECK(box->text().contains("not there any more")); box->accept(); });
    CHECK(!w.openAny(tmp + "/gone.json"));
    w.fillRecent();
    CHECK(w.menuRecent->actions().first()->data().toString() == w.project.sourcePath());

    // The zoom stays from image to image, and a new size of image is fitted.
    w.onFrameRequested(0);
    view->fitImageInView();
    const double fitted = view->zoomFactor();
    w.ui->actionZoom_In->trigger();
    w.ui->actionZoom_In->trigger();
    const double near = view->zoomFactor();
    w.ui->actionNext_Frame->trigger();
    CHECK(near > fitted * 1.1 && qFuzzyCompare(view->zoomFactor(), near) && w.project.currentIndex() == 1);
    view->setImage(QImage(64, 480, QImage::Format_RGB32));
    CHECK(!qFuzzyCompare(view->zoomFactor(), near));
    w.displayCurrentFrame();
    view->fitImageInView();

    // Next and Previous go through what the list shows.
    w.framePanel->showOnly({1, 4}, "two of them");
    CHECK(w.framePanel->isFiltering());
    w.onFrameRequested(0);
    w.ui->actionNext_Frame->trigger();
    CHECK(w.project.currentIndex() == 1);
    w.ui->actionNext_Frame->trigger();
    CHECK(w.project.currentIndex() == 4);
    w.ui->actionNext_Frame->trigger();
    CHECK(w.project.currentIndex() == 4);
    w.ui->actionPrevious_Frame->trigger();
    CHECK(w.project.currentIndex() == 1);
    w.framePanel->resetSource();
    w.framePanel->findChildren<QComboBox *>().first()->setCurrentIndex(0);

    // Several shapes: arrow keys, one step to undo, and none goes over the edge.
    w.onFrameRequested(2);
    const QSize size = w.project.frameSize(2);
    w.annotations->addShape(2, AnnoShape::makeRect(QRectF(4, 5, 10, 8), thing));
    w.annotations->addShape(2, AnnoShape::makePolygon({{20, 20}, {30, 20}, {25, 30}}, thing));
    w.annotations->addShape(2, AnnoShape::makeRect(QRectF(40, 30, 6, 6), thing));
    const auto at = [&w](int i) { return std::as_const(w.project).resolvedShapes(2).at(i).boundingRect().topLeft(); };
    view->selectShapes({0, 1});
    view->setFocus();
    const int steps = w.annotations->undoStack()->count();
    QTest::keyClick(view, Qt::Key_Right);
    CHECK(at(0) == QPointF(5, 5) && at(1) == QPointF(21, 20) && at(2) == QPointF(40, 30) && w.annotations->undoStack()->count() == steps + 1);
    CHECK(view->selectedShapeIndices().size() == 2);
    QTest::keyClick(view, Qt::Key_Up, Qt::ShiftModifier);
    CHECK(at(0) == QPointF(5, 0) && at(1) == QPointF(21, 15));      // only as far as the edge, both alike
    // One of them dragged: the other goes along. Resized: it does not.
    w.onShapeGeometryChanged(0, QRectF(8, 3, 10, 8));
    CHECK(at(0) == QPointF(8, 3) && at(1) == QPointF(24, 18));
    w.onShapeGeometryChanged(0, QRectF(8, 3, 14, 8));
    CHECK(at(1) == QPointF(24, 18) && std::as_const(w.project).resolvedShapes(2).at(0).rect().width() == 14);
    view->selectShapes({2});
    QTest::keyClick(view, Qt::Key_Down);
    CHECK(at(2) == QPointF(40, 31) && size.height() > 40);

    // Files that are dropped on the window.
    makeFolder(tmp + "/dropped", 3);
    QMimeData data;
    data.setUrls({QUrl::fromLocalFile(tmp + "/dropped")});
    QDragEnterEvent enter(QPoint(5, 5), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
    CHECK(QCoreApplication::sendEvent(view->viewport(), &enter) && enter.isAccepted());
    whenAsked([](QMessageBox *box) { box->button(QMessageBox::Discard) ? box->button(QMessageBox::Discard)->click() : box->accept(); });
    QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(view->viewport(), &drop);
    CHECK(QTest::qWaitFor([&w] { return w.project.frameCount() == 3; }, 10000) && w.project.sourcePath().endsWith("dropped"));
    QMimeData words;
    words.setText("only words");
    QDragEnterEvent other(QPoint(5, 5), Qt::CopyAction, &words, Qt::LeftButton, Qt::NoModifier);
    other.ignore();
    CHECK(!w.takesDrop(&other));

    whenAsked([](QMessageBox *box) { CHECK(box->objectName() == "firstSteps" && box->text().contains("Track From Here")); box->accept(); });
    action(w, "actionFirst_Steps")->trigger();

    // The two curves of a training.
    LossChart chart(&w);
    chart.resize(500, 200);
    chart.setLoss({{1, 2.0}, {10, 1.0}, {20, 0.6}, {30, 0.3}}, 30, {{10, 1.1}, {20, 0.8}, {30, 0.95}});
    if (!TestPaths::shots().isEmpty())
        chart.grab().save(TestPaths::shots() + "/loss_two.png");

    // What an export has written.
    ExportCheck::Result read;
    read.ok = true;
    read.lines = {{"car", 10, 8, false}, {"night", 3, 3, true}};
    QTimer::singleShot(200, &w, [] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        CHECK(dialog && dialog->objectName() == "exportCheck");
        if (!dialog)
            return;
        auto *table = dialog->findChild<QTableWidget *>();
        CHECK(table->rowCount() == 2 && table->item(0, 3)->text() == "2 fewer" && table->item(1, 3)->text() == "none" && table->item(1, 0)->text().contains("whole"));
        keepShot(*dialog, "export_check.png");
        dialog->reject();
    });
    w.showExportCheck(read, false);
    w.annotations->undoStack()->setClean();
}
