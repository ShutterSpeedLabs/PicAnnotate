// Drives the real PicAnnotate main window offscreen, with settings in a
// throwaway INI folder so the user's own settings are never read or written.
// What the headers below read from elsewhere, before their private parts are opened.
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <opencv2/core.hpp>
#include <QNetworkAccessManager>
#include <QThreadPool>
#include <QRadioButton>
#define private public
#include "ui/trainingwordsdialog.h"
#include "ui/datasetcheckdialog.h"
#define protected public
#include "picannotate.h"
#include "ui_picannotate.h"
#include "ui/shortcutsdialog.h"
#include "ui/framelistpanel.h"
#include "ui/shapetablepanel.h"
#include "ui/annotationgraphicsview.h"
#include "ui/labelpanel.h"
#include "ui/framenavigator.h"
#include "ui/imageadjustpanel.h"
#include "ui/textpanel.h"
#include "ui/trackpanel.h"
#include "ui/predictionpanel.h"
#include "ui/modelmanagerdialog.h"
#include "ui/exportdatasetdialog.h"
#include "ui/customformatdialog.h"
#include "ui/datasetsummarydialog.h"
#include "ui/datasetwizard.h"
#include "core/fileio.h"
#include <opencv2/videoio.hpp>
#include "ui/textwindow.h"
#include "ui/videosdialog.h"
#include "ui/importdatasetdialog.h"
#include "ui/imageclasspanel.h"
#include "ui/draftsdialog.h"
#include "ui/serverchooser.h"
#include "ui/mediapanel.h"
#include "ui/trainwindow.h"
#include "ui/comparedialog.h"
#include "ui/classeditdialog.h"
#include "ui/fieldspanel.h"
#include "ui/fieldtable.h"
#include "ui/filechooser.h"
#include "ui/findtracksdialog.h"
#include "ui/outlinedialog.h"
#include "ui/reviewbar.h"
#include "core/project.h"
#include "ui/layoutsdialog.h"
#include "remote/remotecomputer.h"
#include "remote/remotedisk.h"
#undef private
#undef protected

#include "testpaths.h"
#include "core/annoshape.h"
#include "core/framesearch.h"
#include "core/annotationcontroller.h"
#include "ui/progressrunner.h"
#include "io/yoloformat.h"
#include "io/vlmformat.h"
#include "ui/actionregistry.h"
#include "ui/annotationgraphicsview.h"
#include "ui/labelpanel.h"
#include "ui/theme.h"

#include <QActionGroup>
#include "io/cocoformat.h"
#include "io/datasetimporter.h"
#include "ui/welcomeoverlay.h"
#include "ui/aboutdialog.h"
#include <QStandardPaths>
#include <QTableWidget>
#include <QTabWidget>
#include <QPainter>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QThread>
#include <atomic>
#include "ui/branding.h"
#include <QDockWidget>
#include <QElapsedTimer>
#include <QScrollArea>
#include <QScrollBar>
#include <QTreeWidget>
#include <QApplication>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QStatusBar>
#include <QDir>
#include <QImage>
#include <QInputDialog>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QLabel>
#include <QSpinBox>
#include <QCheckBox>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QGroupBox>
#include <QThreadPool>
#include <QRadioButton>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTableView>
#include <QWindow>
#include <QAbstractItemView>
#include <QListWidget>
#include <QListView>
#include <QLineEdit>
#include <QComboBox>
#include <QTimer>
#include "core/appsettings.h"
#include <QUndoStack>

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

static QAction *action(PicAnnotate &w, const char *name)
{
    return w.findChild<QAction *>(QString::fromLatin1(name));
}

// A picture of a window for people to look at, where a folder for them is named.
static void keepShot(QWidget &window, const QString &name)
{
    if (!TestPaths::shots().isEmpty())
        CHECK(window.grab().save(TestPaths::shots() + QLatin1Char('/') + name));
}

static void makeFolder(const QString &dir, int count, QSize size = QSize(640, 480))
{
    QDir().mkpath(dir);
    for (int i = 0; i < count; ++i) {
        QImage image(size, QImage::Format_RGB32);
        image.fill(QColor(40 + i * 10, 90, 140));
        image.save(QStringLiteral("%1/img%2.png").arg(dir).arg(i));
    }
}

// Opens a folder the way Open Folder does, without its file dialog.
// Answers the next message box, however long it takes to come: a fixed wait would be
// over before it on a busy computer, and the test would then wait for ever.
template <class Answer>
static void whenAsked(Answer answer)
{
    auto *timer = new QTimer(qApp);
    QObject::connect(timer, &QTimer::timeout, qApp, [timer, answer] {
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            timer->stop();
            timer->deleteLater();
            answer(box);
        }
    });
    timer->start(20);
}

static bool openFolder(PicAnnotate &w, const QString &dir)
{
    QString error;
    if (!w.project.openFolder(dir, &error))
        return false;
    w.onSourceOpened();
    QApplication::processEvents();
    return true;
}

static void testShortcutsAndTools(PicAnnotate &w)
{
    std::printf("-- U2/U3: icons, default shortcuts, tool group, Esc, shortcut editor\n");
    QAction *rect = action(w, "actionRectBox");
    QAction *select = action(w, "actionSelect_Tool");
    QAction *sam = action(w, "actionSAM_Segment");
    CHECK(rect && select && sam);
    if (!rect || !select || !sam)
        return;

    CHECK(rect->shortcut() == QKeySequence(Qt::Key_R));
    CHECK(action(w, "actionNext_Frame")->shortcut() == QKeySequence(Qt::Key_D));
    CHECK(action(w, "actionDetect_On_Frame")->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_M));
    CHECK(action(w, "actionEdit_Label")->shortcuts().size() == 2);
    // Its name and key, and below them what it does; in the menus as well.
    CHECK(rect->toolTip() == QStringLiteral("Box (R)\nDraw an axis-aligned bounding box"));
    CHECK(action(w, "actionCheck_Quality")->toolTip().count(QLatin1Char('\n')) == 1);
    CHECK(!action(w, "actionExit")->toolTip().contains(QLatin1Char('\n')));
    for (const QAction *top : w.menuBar()->actions())
        CHECK(top->menu() && top->menu()->toolTipsVisible());

    // Icons render (the SVG engine is present and the files are in resources).
    const QImage icon = rect->icon().pixmap(18, 18).toImage();
    int opaque = 0;
    for (int y = 0; y < icon.height(); ++y)
        for (int x = 0; x < icon.width(); ++x)
            opaque += qAlpha(icon.pixel(x, y)) > 0 ? 1 : 0;
    std::printf("   box icon: %dx%d, %d drawn pixels\n", icon.width(), icon.height(), opaque);
    CHECK(opaque > 20);

    // Every registered action with a toolbar presence has an icon.
    CHECK(!action(w, "actionSave")->icon().isNull());
    CHECK(!select->icon().isNull());

    // One tool at a time; Select is the resting state.
    CHECK(select->isChecked());
    QTest::keyClick(&w, Qt::Key_R);
    CHECK(rect->isChecked() && !select->isChecked());
    CHECK(w.ui->graphicsView->drawMode() == AnnotationGraphicsView::DrawMode::Rect);
    QTest::keyClick(&w, Qt::Key_P);
    CHECK(action(w, "actionPolygone")->isChecked() && !rect->isChecked());
    CHECK(w.ui->graphicsView->drawMode() == AnnotationGraphicsView::DrawMode::Polygon);

    // Escape on the canvas with nothing in progress goes back to Select.
    w.ui->graphicsView->setFocus();
    QTest::keyClick(w.ui->graphicsView, Qt::Key_Escape);
    CHECK(select->isChecked());
    CHECK(w.ui->graphicsView->drawMode() == AnnotationGraphicsView::DrawMode::None);

    int checked = 0;
    for (QAction *a : w.toolGroup->actions())
        checked += a->isChecked() ? 1 : 0;
    CHECK(checked == 1);

    // A/D step frames.
    const int before = w.project.currentIndex();
    QTest::keyClick(&w, Qt::Key_D);
    CHECK(w.project.currentIndex() == before + 1);
    QTest::keyClick(&w, Qt::Key_A);
    CHECK(w.project.currentIndex() == before);

    // The editor saves an override; a fresh registry reads it back.
    {
        ShortcutsDialog dialog(w.actionRegistry, &w);
        dialog.setPending(rect, {QKeySequence(Qt::Key_B)});
        dialog.accept();
    }
    CHECK(rect->shortcut() == QKeySequence(Qt::Key_B));
    CHECK(rect->toolTip() == QStringLiteral("Box (B)\nDraw an axis-aligned bounding box"));
    CHECK(QSettings().value(QStringLiteral("shortcuts/actionRectBox")).toString()
          == QStringLiteral("B"));
    rect->setShortcut(QKeySequence());
    w.actionRegistry->applySaved();
    CHECK(rect->shortcut() == QKeySequence(Qt::Key_B));
    {
        ShortcutsDialog dialog(w.actionRegistry, &w);
        dialog.setPending(rect, {QKeySequence(Qt::Key_R)});
        dialog.accept();
    }
    CHECK(!QSettings().contains(QStringLiteral("shortcuts/actionRectBox")));
}

static void testSelectionSurvivesEdits(PicAnnotate &w)
{
    std::printf("-- U7: an edit through the undo stack keeps the selection\n");
    const int frame = w.project.currentIndex();
    const int label = w.project.labelSchema().addClass(QStringLiteral("thing"), Qt::green);
    w.annotations->addShape(frame, AnnoShape::makeRect(QRectF(10, 10, 50, 40), label));
    w.annotations->addShape(frame, AnnoShape::makeRect(QRectF(100, 100, 50, 40), label));
    QApplication::processEvents();
    w.ui->graphicsView->selectShape(1);
    CHECK(w.ui->graphicsView->selectedShapeIndex() == 1);

    AnnoShape moved = w.project.resolvedShapes(frame).at(1);
    moved.setRect(QRectF(120, 110, 50, 40));
    w.annotations->editShape(frame, 1, moved);
    QApplication::processEvents();
    CHECK(w.ui->graphicsView->selectedShapeIndex() == 1);
    w.annotations->undoStack()->undo();
    QApplication::processEvents();
    CHECK(w.ui->graphicsView->selectedShapeIndex() == 1);
    CHECK(w.project.resolvedShapes(frame).at(1).rect() == QRectF(100, 100, 50, 40));
}

static int shapesOn(PicAnnotate &w, int frame)
{
    return w.project.resolvedShapes(frame).size();
}

static void testClassKeysAndClipboard(PicAnnotate &w)
{
    std::printf("-- U6/U8: class keys, copy/paste, duplicate, repeat, multi-delete, picker\n");
    LabelSchema &schema = w.project.labelSchema();
    const int car = schema.addClass(QStringLiteral("car"), Qt::red);
    const int bus = schema.addClass(QStringLiteral("bus"), Qt::blue);
    w.labelPanel->refresh();
    int carNumber = 0;
    int busNumber = 0;
    for (int i = 0; i < schema.classes().size(); ++i) {
        if (schema.classes().at(i).id == car)
            carNumber = i + 1;
        if (schema.classes().at(i).id == bus)
            busNumber = i + 1;
    }

    QTest::keyClick(&w, Qt::Key_D);   // a fresh frame
    const int frame = w.project.currentIndex();
    w.annotations->addShape(frame, AnnoShape::makeRect(QRectF(10, 10, 40, 40), car));
    w.annotations->addShape(frame, AnnoShape::makeRect(QRectF(100, 10, 40, 40), car));
    QApplication::processEvents();

    // Number key: relabels the selection in one undo step and sets the class.
    w.ui->graphicsView->selectShapes({0, 1});
    const int undoBefore = w.annotations->undoStack()->index();
    QTest::keyClick(&w, Qt::Key(Qt::Key_0 + busNumber));
    const QVector<AnnoShape> relabelled = w.project.resolvedShapes(frame);
    CHECK(relabelled.size() == 2 && relabelled.at(0).labelId() == bus && relabelled.at(1).labelId() == bus);
    CHECK(w.labelPanel->currentLabelId() == bus);
    CHECK(w.annotations->undoStack()->index() == undoBefore + 1);
    CHECK(w.ui->graphicsView->selectedShapeIndices() == QVector<int>({0, 1}));
    w.annotations->undoStack()->undo();
    CHECK(w.project.resolvedShapes(frame).at(1).labelId() == car);
    QTest::keyClick(&w, Qt::Key(Qt::Key_0 + carNumber));
    CHECK(w.labelPanel->currentLabelId() == car);

    // Copy on this frame, paste on the next: same geometry, new id, selected.
    w.ui->graphicsView->selectShapes({1});
    QTest::keyClick(&w, Qt::Key_C, Qt::ControlModifier);
    QTest::keyClick(&w, Qt::Key_D);
    const int next = w.project.currentIndex();
    const int before = shapesOn(w, next);
    QTest::keyClick(&w, Qt::Key_V, Qt::ControlModifier);
    QApplication::processEvents();
    QVector<AnnoShape> pasted = w.project.resolvedShapes(next);
    CHECK(pasted.size() == before + 1);
    CHECK(!pasted.isEmpty() && pasted.last().rect() == QRectF(100, 10, 40, 40));
    CHECK(!pasted.isEmpty() && pasted.last().id() != w.project.resolvedShapes(frame).at(1).id());
    CHECK(w.ui->graphicsView->selectedShapeIndices() == QVector<int>({before}));

    // Pasting again on the same frame the copy came from is nudged.
    QTest::keyClick(&w, Qt::Key_A);
    QTest::keyClick(&w, Qt::Key_V, Qt::ControlModifier);
    CHECK(w.project.resolvedShapes(frame).last().rect() == QRectF(112, 22, 40, 40));

    // Duplicate: a nudged copy, and the clipboard is left alone.
    w.ui->graphicsView->selectShapes({0});
    QTest::keyClick(&w, Qt::Key_D, Qt::ControlModifier);
    CHECK(shapesOn(w, frame) == 4);
    CHECK(w.project.resolvedShapes(frame).last().rect() == QRectF(22, 22, 40, 40));
    CHECK(w.shapeClipboard.size() == 1 && w.shapeClipboard.first().rect() == QRectF(100, 10, 40, 40));

    // Repeat previous frame onto the next one.
    QTest::keyClick(&w, Qt::Key_D);
    const int nextCount = shapesOn(w, next);
    QTest::keyClick(&w, Qt::Key_R, Qt::ControlModifier);
    CHECK(shapesOn(w, next) == nextCount + 4);

    // Delete several at once: one undo step.
    w.ui->graphicsView->selectShapes({0, 2});
    const int countBefore = shapesOn(w, next);
    const int undoIndex = w.annotations->undoStack()->index();
    QTest::keyClick(&w, Qt::Key_Delete);
    CHECK(shapesOn(w, next) == countBefore - 2);
    CHECK(w.annotations->undoStack()->index() == undoIndex + 1);
    w.annotations->undoStack()->undo();
    CHECK(shapesOn(w, next) == countBefore);

    // The class picker: type to filter, Enter accepts; Escape discards.
    AppSettings::setAskClassAfterDrawing(true);
    w.labelPanel->setCurrentLabelId(car);
    QTimer::singleShot(0, [] {
        QWidget *popup = QApplication::activePopupWidget();
        if (!popup)
            popup = QApplication::activeModalWidget();
        if (popup) {
            QTest::keyClicks(QApplication::focusWidget(), QStringLiteral("bu"));
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        }
    });
    const int beforePick = shapesOn(w, next);
    w.onRectDrawn(QRectF(200, 200, 30, 30));
    CHECK(shapesOn(w, next) == beforePick + 1);
    CHECK(w.project.resolvedShapes(next).last().labelId() == bus);
    CHECK(w.labelPanel->currentLabelId() == bus);
    QTimer::singleShot(0, [] {
        if (QWidget *focus = QApplication::focusWidget())
            QTest::keyClick(focus, Qt::Key_Escape);
    });
    w.onRectDrawn(QRectF(250, 250, 30, 30));
    CHECK(shapesOn(w, next) == beforePick + 1);
    AppSettings::setAskClassAfterDrawing(false);
}

static void testFramePanelAndShapeTable(PicAnnotate &w, const QString &tempDir)
{
    std::printf("-- U9/U10: frame list status, filters; shapes table sync, hide, lock\n");
    FrameListModel *model = w.framePanel->model();
    QListView *list = w.framePanel->listView();
    CHECK(model->rowCount() == w.project.frameCount());

    // Frame 4 is untouched so far.
    w.onFrameRequested(4);
    CHECK(model->statusOf(4) == FrameListModel::Status::NotStarted);
    w.ui->actionMark_Frame_Done->trigger();
    CHECK(model->statusOf(4) == FrameListModel::Status::DoneEmpty);
    w.ui->actionMark_Frame_Done->trigger();

    const int label = w.project.labelSchema().addClass(QStringLiteral("tree"), Qt::darkGreen);
    w.labelPanel->refresh();
    w.framePanel->refreshClasses();
    w.annotations->addShape(4, AnnoShape::makeRect(QRectF(5, 5, 30, 30), label));
    w.annotations->addShape(4, AnnoShape::makeRect(QRectF(50, 5, 30, 30), label));
    QApplication::processEvents();
    CHECK(model->statusOf(4) == FrameListModel::Status::InProgress);
    CHECK(model->shapeCount(4) == 2);
    CHECK(model->frameHasClass(4, label));

    // The current frame's row is selected in the list.
    CHECK(list->currentIndex().data().toString() == w.project.frameLabel(4));

    // The arrows go from image to image; Enter goes to the marked one, and only there.
    QTest::keyClick(list, Qt::Key_Up);
    CHECK(w.project.currentIndex() == 3 && list->currentIndex().data().toString() == w.project.frameLabel(3));
    QTest::keyClick(list, Qt::Key_Down);
    CHECK(w.project.currentIndex() == 4);
    list->setCurrentIndex(list->model()->index(1, 0));
    CHECK(w.project.currentIndex() == 4);
    QTest::keyClick(list, Qt::Key_Return);
    CHECK(w.project.currentIndex() == 1);
    w.onFrameRequested(4);

    // Filters: by name, by status, by class.
    auto *name = w.framePanel->findChild<QLineEdit *>();
    QList<QComboBox *> combos = w.framePanel->findChildren<QComboBox *>();
    CHECK(name && combos.size() == 2);
    if (!name || combos.size() != 2)
        return;
    name->setText(QStringLiteral("img3"));
    CHECK(list->model()->rowCount() == 1);
    name->clear();
    combos.at(1)->setCurrentIndex(combos.at(1)->findData(label));
    CHECK(list->model()->rowCount() == 1);
    combos.at(1)->setCurrentIndex(0);
    combos.at(0)->setCurrentIndex(2);   // In progress
    const int inProgress = list->model()->rowCount();
    CHECK(inProgress >= 1 && inProgress < model->rowCount());
    combos.at(0)->setCurrentIndex(0);
    CHECK(list->model()->rowCount() == model->rowCount());

    // Clicking a row goes to that frame.
    emit list->clicked(list->model()->index(1, 0));
    CHECK(w.project.currentIndex() == 1);
    w.onFrameRequested(4);

    // Shapes table rows and selection follow the canvas, and the other way.
    QTableView *table = w.shapeTable->view();
    CHECK(table->model()->rowCount() == 2);
    w.ui->graphicsView->selectShapes({1});
    CHECK(w.shapeTable->selectedRows() == QVector<int>({1}));
    table->selectRow(0);
    CHECK(w.ui->graphicsView->selectedShapeIndices() == QVector<int>({0}));

    // Hide: the canvas stops drawing it; the table greys it.
    emit w.shapeTable->visibilityToggled(0);
    CHECK(w.ui->graphicsView->m_hiddenShapeIndices.contains(0));
    w.ui->graphicsView->selectAllShapes();
    CHECK(w.ui->graphicsView->selectedShapeIndices() == QVector<int>({1}));
    emit w.shapeTable->visibilityToggled(0);
    CHECK(!w.ui->graphicsView->m_hiddenShapeIndices.contains(0));

    // Hiding the class hides both.
    QListWidget *classes = w.labelPanel->findChild<QListWidget *>();
    for (int i = 0; classes && i < classes->count(); ++i) {
        if (classes->item(i)->data(Qt::UserRole).toInt() == label)
            classes->item(i)->setCheckState(Qt::Unchecked);
    }
    CHECK(w.ui->graphicsView->m_hiddenShapeIndices.size() == 2);
    for (int i = 0; classes && i < classes->count(); ++i)
        classes->item(i)->setCheckState(Qt::Checked);
    CHECK(w.ui->graphicsView->m_hiddenShapeIndices.isEmpty());

    // Lock: kept by Delete, saved with the project, undoable.
    emit w.shapeTable->lockToggled(0);
    CHECK(w.project.resolvedShapes(4).at(0).isLocked());
    // The class picker popup above leaves the offscreen window inactive, and
    // window shortcuts only fire in the active window.
    QApplication::setActiveWindow(&w);
    w.ui->graphicsView->setFocus();
    w.ui->graphicsView->selectShapes({0, 1});
    std::printf("   before delete: %d shapes, selected %d, focus %s\n",
                int(w.project.resolvedShapes(4).size()),
                int(w.ui->graphicsView->selectedShapeIndices().size()),
                QApplication::focusWidget() ? QApplication::focusWidget()->metaObject()->className() : "none");
    QTest::keyClick(&w, Qt::Key_Delete);
    std::printf("   after delete: %d shapes\n", int(w.project.resolvedShapes(4).size()));
    CHECK(w.project.resolvedShapes(4).size() == 1);
    CHECK(w.project.resolvedShapes(4).at(0).isLocked());

    const QString projectPath = tempDir + "/locked.pannot";
    CHECK(w.saveProjectTo(projectPath));
    Project reloaded;
    QString error;
    CHECK(reloaded.load(projectPath, &error));
    bool lockedAfterLoad = false;
    for (int f = 0; f < reloaded.frameCount(); ++f) {
        for (const AnnoShape &shape : reloaded.resolvedShapes(f))
            lockedAfterLoad = lockedAfterLoad || shape.isLocked();
    }
    CHECK(lockedAfterLoad);

    // A track locks as a whole.
    const int trackId = w.annotations->startTrack(4, AnnoShape::makeRect(QRectF(60, 60, 20, 20), label),
                                                  ShapeType::Rect);
    w.annotations->setTrackKeyframe(trackId, 0, AnnoShape::makeRect(QRectF(10, 60, 20, 20), label));
    QApplication::processEvents();
    const QVector<AnnoShape> now = w.project.resolvedShapes(4);
    int trackRow = -1;
    for (int i = 0; i < now.size(); ++i)
        if (now.at(i).trackId() == trackId)
            trackRow = i;
    CHECK(trackRow >= 0);
    emit w.shapeTable->lockToggled(trackRow);
    CHECK(w.project.tracks().track(trackId)->isLocked());
    bool lockedElsewhere = false;
    for (const AnnoShape &shape : w.project.resolvedShapes(2))
        if (shape.trackId() == trackId)
            lockedElsewhere = shape.isLocked();
    CHECK(lockedElsewhere);
    w.annotations->undoStack()->undo();
    CHECK(!w.project.tracks().track(trackId)->isLocked());
}

static void testFrameBox()
{
    std::printf("-- the box for the number of the frame goes there with Enter, not with every digit\n");
    FrameNavigator navigator;
    navigator.setFrameCount(2000);
    navigator.setCurrentFrame(4);
    navigator.show();
    QSignalSpy asked(&navigator, &FrameNavigator::frameRequested);
    auto *box = navigator.findChild<QSpinBox *>();
    CHECK(box);
    if (!box)
        return;
    box->selectAll();
    QTest::keyClicks(box, QStringLiteral("1500"));
    CHECK(asked.isEmpty());
    QTest::keyClick(box, Qt::Key_Return);
    CHECK(asked.size() == 1 && asked.value(0).value(0).toInt() == 1499);
}

static void testFileWindow(const QString &tmp)
{
    std::printf("-- the program's own file window: another path with Enter\n");
    const QString one = QFileInfo(tmp).canonicalFilePath() + "/files/one", two = QFileInfo(tmp).canonicalFilePath() + "/files/two";
    QDir().mkpath(one);
    QDir().mkpath(two);
    FileChooser save(nullptr, "Save", one + "/labels.json", "PicAnnotate Project (*.json)", FileChooser::Wanted::NewFile);
    save.show();
    auto *path = save.findChild<QLineEdit *>("filePath");
    auto *ok = save.findChild<QPushButton *>("fileOk");
    CHECK(path && ok);
    if (!path || !ok)
        return;
    CHECK(QTest::qWaitFor([&] { return save.folder() == one && ok->isEnabled(); }, 10000));
    path->setText(QDir::toNativeSeparators(two));
    QTest::keyClick(path, Qt::Key_Return);
    // The window stays, and nothing can be taken until the other folder is there.
    CHECK(save.isVisible() && save.chosen().isEmpty() && !ok->isEnabled());
    CHECK(QTest::qWaitFor([&] { return save.folder() == two; }, 10000) && ok->isEnabled());
    ok->click();
    CHECK(save.result() == QDialog::Accepted && save.chosen() == QStringList{two + "/labels.json"});
    // One that is not there: the one before stays, and can be used.
    FileChooser folder(nullptr, "Folder", one, {}, FileChooser::Wanted::Folder);
    folder.show();
    CHECK(QTest::qWaitFor([&] { return folder.folder() == one && !folder.m_loading; }, 10000));
    folder.m_path->setText(one + "/nothing");
    QTest::keyClick(folder.m_path, Qt::Key_Return);
    CHECK(folder.isVisible() && !folder.m_ok->isEnabled());
    CHECK(QTest::qWaitFor([&] { return !folder.m_loading; }, 10000) && folder.folder() == one && folder.m_ok->isEnabled() && !folder.m_state->text().isEmpty());
    // The lower field takes a whole path too, and still a name in the folder that is shown.
    const auto chooses = [&](const QString &typed) {
        FileChooser other(nullptr, "Folder", one, {}, FileChooser::Wanted::Folder);
        other.show();
        CHECK(QTest::qWaitFor([&] { return other.folder() == one && !other.m_loading; }, 10000));
        other.m_name->setText(typed);
        other.m_ok->click();
        return other.result() == QDialog::Accepted ? other.chosen().value(0) : other.m_state->text();
    };
    QDir().mkpath(one + "/inside");
    CHECK(chooses(QDir::toNativeSeparators(two)) == two && chooses(two + "/") == two && chooses("inside") == one + "/inside" && chooses(QString()) == one);
    CHECK(chooses(two + "/nothing").contains("no folder") && chooses("nothing").contains("no folder"));

    // Cancel: its window stays as long as something is still being done, and nothing comes of it.
    std::atomic_bool stays{false};
    QTimer look;
    QObject::connect(&look, &QTimer::timeout, &look, [&stays] {
        for (QWidget *window : QApplication::topLevelWidgets()) {
            auto *dialog = qobject_cast<QProgressDialog *>(window);
            if (!dialog || !dialog->isVisible())
                continue;
            if (dialog->labelText().startsWith("Stopping"))
                stays = true;
            else if (auto *cancel = dialog->labelText() == "Busy" ? dialog->findChild<QPushButton *>() : nullptr)
                cancel->click();
        }
    });
    look.start(20);
    QString error = "not touched";
    const bool done = FileChooser::runLong(nullptr, "Busy", [&stays](const RemoteDisk::Progress &progress, QString *) {
        while (progress("Busy", -1))
            QThread::msleep(5);
        for (int i = 0; i < 1000 && !stays; ++i)
            QThread::msleep(5);
        return true;   // it was finished all the same
    }, &error);
    CHECK(!done && error.isEmpty() && stays);
}

static void testNavigation(PicAnnotate &w)
{
    std::printf("-- U11/P1: jump to unannotated/keyframe, timeline marks, scrub, speed, prefetch\n");
    QApplication::setActiveWindow(&w);
    w.ui->graphicsView->setFocus();
    const int frames = w.project.frameCount();

    // Unannotated: no shapes of any kind and not marked done.
    w.onFrameRequested(0);
    const int expected = FrameSearch::nextUnannotated(w.project, 0, 1);
    QTest::keyClick(&w, Qt::Key_D, Qt::ShiftModifier);
    CHECK(expected < 0 || w.project.currentIndex() == expected);
    if (expected >= 0) {
        CHECK(std::as_const(w.project).annotationsAt(expected).shapes().isEmpty());
        CHECK(w.project.tracks().tracksOnFrame(expected).isEmpty());
    }

    // Keyframes, forward and back.
    const QVector<int> keys = FrameSearch::allKeyframes(w.project);
    std::printf("   keyframes at:");
    for (int k : keys)
        std::printf(" %d", k);
    std::printf("\n");
    CHECK(!keys.isEmpty());
    if (!keys.isEmpty()) {
        w.onFrameRequested(0);
        if (keys.first() == 0) {
            QTest::keyClick(&w, Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier);
            CHECK(keys.size() < 2 || w.project.currentIndex() == keys.at(1));
        }
        w.onFrameRequested(frames - 1);
        QTest::keyClick(&w, Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier);
        CHECK(w.project.currentIndex() == keys.last() || keys.last() == frames - 1);
    }

    // Timeline marks follow the annotations.
    QApplication::processEvents();
    TimelineSlider *slider = w.frameNavigator->findChild<TimelineSlider *>();
    CHECK(slider != nullptr);
    if (slider) {
        CHECK(slider->m_annotated == FrameSearch::framesWithOwnShapes(w.project));
        CHECK(slider->m_keyframes == keys);
    }

    // Scrubbing decodes only the newest position.
    if (slider) {
        QSignalSpy requested(w.frameNavigator, &FrameNavigator::frameRequested);
        slider->setSliderDown(true);
        for (int v = 0; v < frames; ++v)
            slider->setValue(v);
        CHECK(requested.isEmpty());
        // However late a busy computer's timer is; and then there must be no second one.
        CHECK(QTest::qWaitFor([&requested] { return !requested.isEmpty(); }, 5000));
        QTest::qWait(80);
        CHECK(requested.size() == 1 && requested.last().at(0).toInt() == frames - 1);
        slider->setValue(1);
        slider->setSliderDown(false);
        emit slider->sliderReleased();
        CHECK(requested.last().at(0).toInt() == 1);
    }

    // Speed scales the playback interval.
    w.frameNavigator->setPlaybackFps(25.0);
    w.frameNavigator->setSpeed(2.0);
    CHECK(w.frameNavigator->m_timer->interval() == 20);
    w.frameNavigator->setSpeed(0.5);
    CHECK(w.frameNavigator->m_timer->interval() == 80);
    w.frameNavigator->setSpeed(1.0);

    // Showing a frame prefetches the next ones.
    w.project.frameCache().setSource(w.project.m_source);   // start empty
    w.onFrameRequested(1);
    w.project.frameCache().waitForPrefetch();
    CHECK(w.project.frameCache().contains(1));
    CHECK(w.project.frameCache().contains(2) && w.project.frameCache().contains(3));
    CHECK(w.project.frameCache().contains(0));   // a folder also gets the previous one
}

static void testImageAdjustPanel(PicAnnotate &w)
{
    std::printf("-- U12: image adjustment panel and crosshair actions\n");
    QAction *adjust = w.findChild<QAction *>(QStringLiteral("actionImage_Adjustments"));
    QAction *crosshair = w.findChild<QAction *>(QStringLiteral("actionCrosshair"));
    CHECK(adjust && crosshair);
    if (!adjust || !crosshair)
        return;
    CHECK(crosshair->shortcut() == QKeySequence(Qt::Key_C));
    CHECK(!w.imageAdjustPanel->isVisible());
    adjust->trigger();
    QApplication::processEvents();
    CHECK(w.imageAdjustPanel->isVisible());
    const QRect panel = w.imageAdjustPanel->geometry();
    CHECK(panel.right() <= w.ui->graphicsView->width() - 10 && panel.top() <= 14);
    w.imageAdjustPanel->setFillOpacity(55);
    emit w.imageAdjustPanel->fillOpacityChanged(55);
    CHECK(AppSettings::fillOpacityPercent() == 55);
    adjust->trigger();
    CHECK(!w.imageAdjustPanel->isVisible());
}

static void testSaveAndExport(PicAnnotate &w, const QString &tempDir)
{
    std::printf("-- P3/P9: autosave off the UI thread, compact JSON, export with progress/cancel\n");

    // Autosave: written by the worker, valid, compact. A recovery copy, as it was never saved.
    w.currentProjectPath.clear();
    w.annotations->addShape(w.project.currentIndex(),
                            AnnoShape::makeRect(QRectF(3, 3, 9, 9), w.labelPanel->currentLabelId()));
    CHECK(w.hasUnsavedChanges());
    const QString recovery = w.autoSavePath();
    QFile::remove(recovery);
    w.onAutoSaveTimeout();
    w.autoSavePool->waitForDone();
    QApplication::processEvents();
    CHECK(QFileInfo::exists(recovery));
    CHECK(!w.autoSaveRunning);
    QFile file(recovery);
    CHECK(file.open(QIODevice::ReadOnly));
    const QByteArray bytes = file.readAll();
    file.close();
    CHECK(QJsonDocument::fromJson(bytes).isObject());
    CHECK(bytes.count('\n') <= 1);   // compact
    Project fromRecovery;
    QString error;
    CHECK(fromRecovery.load(recovery, &error));

    // An explicit save leaves no recovery copy behind.
    const QString projectPath = tempDir + "/saved.pannot";
    CHECK(w.saveProjectTo(projectPath));
    CHECK(!QFileInfo::exists(w.autoSavePath()));

    // From then on it is saved by itself, and how it was when it was opened stays beside it.
    CHECK(AppSettings::autoSaveIntervalMinutes() >= 1 && w.openProjectFile(projectPath));
    const QByteArray asOpened = [&] { QFile f(projectPath); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); }();
    const auto itself = [&w] { w.onAutoSaveTimeout(); w.autoSavePool->waitForDone(); QApplication::processEvents(); };
    w.annotations->addShape(w.project.currentIndex(), AnnoShape::makeRect(QRectF(5, 5, 9, 9), w.labelPanel->currentLabelId()));
    const int now = int(std::as_const(w.project).annotationsAt(w.project.currentIndex()).shapes().size());
    itself();
    CHECK(!w.hasUnsavedChanges() && !w.isWindowModified() && !QFileInfo::exists(w.autoSavePath()));
    Project again;
    CHECK(again.load(projectPath, &error) && std::as_const(again).annotationsAt(w.project.currentIndex()).shapes().size() == now);
    QFile opened(projectPath + ".as-opened.json");
    CHECK(opened.open(QIODevice::ReadOnly) && opened.readAll() == asOpened);
    // What is changed while it writes is not taken for saved.
    w.annotations->addShape(w.project.currentIndex(), AnnoShape::makeRect(QRectF(7, 7, 9, 9), w.labelPanel->currentLabelId()));
    w.onAutoSaveTimeout();
    w.annotations->addShape(w.project.currentIndex(), AnnoShape::makeRect(QRectF(9, 9, 9, 9), w.labelPanel->currentLabelId()));
    w.autoSavePool->waitForDone();
    QApplication::processEvents();
    CHECK(w.hasUnsavedChanges());
    itself();
    CHECK(!w.hasUnsavedChanges());
    w.annotations->undoStack()->undo();
    CHECK(w.hasUnsavedChanges() && w.saveProjectTo(projectPath));

    // Export through the progress runner.
    YoloFormat yolo;
    ExportOptions options;
    options.outputDir = tempDir + "/yolo_export";
    options.task = DatasetTask::Detection;
    IoReport report;
    int calls = 0;
    ProgressRunner::run(&w, QStringLiteral("Export"), QStringLiteral("%1 of %2"),
                        [&](const ProgressRunner::Progress &progress) {
                            options.progress = [&](int d, int t) {
                                ++calls;
                                return progress(d, t);
                            };
                            report = yolo.exportDataset(w.project, options);
                        });
    CHECK(report.ok);
    CHECK(calls >= 1);

    // Cancelling stops at the next frame and says so.
    ExportOptions cancelling = options;
    cancelling.outputDir = tempDir + "/yolo_cancel";
    cancelling.progress = [](int done, int) { return done < 1; };
    const IoReport stopped = yolo.exportDataset(w.project, cancelling);
    CHECK(!stopped.ok && stopped.error.contains(QStringLiteral("cancelled")));
}

static void testTextPanel(PicAnnotate &w)
{
    std::printf("-- VLM: Text panel edits captions, Q&A and shape text through undo\n");
    QApplication::setActiveWindow(&w);
    w.onFrameRequested(2);
    const int frame = w.project.currentIndex();
    TextPanel *panel = w.textPanel;
    const int undoStart = w.annotations->undoStack()->index();

    // A caption: add, type, leave the field.
    panel->m_addCaption->click();
    CHECK(panel->m_texts.size() >= 1);
    panel->m_text->setFocus();
    QTest::keyClicks(panel->m_text, QStringLiteral("Two cars at a crossing"));
    // A refresh while typing must not wipe the field.
    w.refreshTextPanel();
    CHECK(panel->m_text->toPlainText() == QStringLiteral("Two cars at a crossing"));
    panel->commitEditor();
    QVector<ImageText> stored = std::as_const(w.project).annotationsAt(frame).texts();
    CHECK(stored.size() == 1 && stored.value(0).text == QStringLiteral("Two cars at a crossing"));
    CHECK(stored.value(0).kind == ImageText::Kind::Caption);
    CHECK(w.annotations->undoStack()->index() == undoStart + 1);

    // A question in Hindi with its answer.
    panel->m_addQuestion->click();
    TextPanel::setComboLanguage(panel->m_language, QStringLiteral("hi"));
    panel->m_text->setPlainText(QStringLiteral("\u0915\u093f\u0924\u0928\u0940 \u0915\u093e\u0930\u0947\u0902?"));
    panel->m_answer->setPlainText(QStringLiteral("\u0926\u094b"));
    panel->commitEditor();
    stored = std::as_const(w.project).annotationsAt(frame).texts();
    CHECK(stored.size() == 2 && stored.value(1).kind == ImageText::Kind::Question);
    CHECK(stored.size() == 2 && stored.value(1).language == QStringLiteral("hi"));
    CHECK(stored.size() == 2 && stored.value(1).answer == QStringLiteral("\u0926\u094b"));

    // An entry left empty is not stored.
    panel->m_addOcr->click();
    panel->commitEditor();
    CHECK(std::as_const(w.project).annotationsAt(frame).texts().size() == 2);

    // Undo takes the question back off, in one step.
    w.annotations->undoStack()->undo();
    w.refreshTextPanel();
    CHECK(std::as_const(w.project).annotationsAt(frame).texts().size() == 1);

    // Shape text: select one shape, type words, leave the field.
    const int label = w.labelPanel->currentLabelId();
    w.annotations->addShape(frame, AnnoShape::makeRect(QRectF(20, 20, 60, 30), label));
    QApplication::processEvents();
    const int last = w.project.resolvedShapes(frame).size() - 1;
    w.ui->graphicsView->selectShapes({last});
    CHECK(panel->m_shapeBox->isEnabled());
    panel->m_shapeKind->setCurrentIndex(panel->m_shapeKind->findData(int(ShapeText::Kind::Words)));
    panel->m_shapeText->setText(QStringLiteral("NO PARKING"));
    emit panel->m_shapeText->editingFinished();
    const AnnoShape withText = w.project.resolvedShapes(frame).at(last);
    CHECK(withText.text().text == QStringLiteral("NO PARKING"));
    CHECK(withText.text().kind == ShapeText::Kind::Words);
    CHECK(w.ui->graphicsView->selectedShapeIndices() == QVector<int>({last}));
    // Two shapes selected: the shape section is off.
    if (last > 0) {
        w.ui->graphicsView->selectShapes({0, last});
        CHECK(!panel->m_shapeBox->isEnabled());
    }
}

static void testVlmExportDialog(PicAnnotate &w)
{
    std::printf("-- VLM: export dialog sample choices\n");
    ExportDatasetDialog dialog(false, &w);
    dialog.m_outputEdit->setText(QStringLiteral("C:/tmp/out"));
    dialog.m_formatCombo->setCurrentIndex(dialog.m_formatCombo->findData(QStringLiteral("paligemma")));
    CHECK(dialog.isVlmFormat());
    CHECK(!dialog.m_vlmBox->isHidden() && dialog.m_taskCombo->isHidden());
    dialog.setMaskEncoderAvailable(false);
    dialog.m_vlmSegment->setChecked(true);
    CHECK(!dialog.m_vlmNote->isHidden());
    dialog.setMaskEncoderAvailable(true);
    CHECK(dialog.m_vlmNote->isHidden());

    dialog.m_vlmKeypoints->setChecked(false);
    dialog.m_vlmAbsent->setValue(3);
    const ExportOptions options = dialog.options();
    CHECK(options.vlm.records.segment && !options.vlm.records.keypoints);
    CHECK(options.vlm.records.absentClassesPerImage == 3);

    for (const auto &entry : dialog.sampleChecks())
        entry.first->setChecked(false);
    CHECK(!dialog.m_exportButton->isEnabled());
    dialog.m_vlmCaptions->setChecked(true);
    CHECK(dialog.m_exportButton->isEnabled());

    dialog.m_formatCombo->setCurrentIndex(dialog.m_formatCombo->findData(QStringLiteral("yolo")));
    CHECK(dialog.m_vlmBox->isHidden() && !dialog.m_taskCombo->isHidden());
}

static void testVlmScriptsWritten(PicAnnotate &w, const QString &tempDir)
{
    std::printf("-- VLM: export writes the training script beside the data\n");
    for (const VlmFormat::Model model : {VlmFormat::Model::PaliGemma, VlmFormat::Model::Gemma4}) {
        VlmFormat format(model);
        ExportOptions options;
        options.outputDir = tempDir + "/vlm_" + format.id();
        options.vlm.writeTrainingScript = true;
        const IoReport report = format.exportDataset(w.project, options);
        CHECK(report.ok);
        const QString script = options.outputDir + (model == VlmFormat::Model::PaliGemma
                                                        ? "/train_paligemma.py" : "/train_gemma4.py");
        CHECK(QFileInfo::exists(script) && QFileInfo(script).size() > 1000);
        CHECK(QFileInfo::exists(options.outputDir + "/requirements.txt"));
        CHECK(QFileInfo::exists(options.outputDir + "/README.md"));
        CHECK(QFileInfo::exists(options.outputDir + "/train.jsonl"));
    }
}

static void testConvertBoxPolygons(PicAnnotate &w)
{
    std::printf("-- Edit > Convert Box-Shaped Polygons to Boxes (hourglass fix)\n");
    auto *action = w.findChild<QAction *>(QStringLiteral("actionConvert_Box_Polygons"));
    CHECK(action != nullptr);
    CHECK(action && w.ui->menuEdit->actions().contains(action));
    if (!action)
        return;

    const int frame = w.project.currentIndex();
    const int label = w.project.labelSchema().addClass(QStringLiteral("light"), Qt::cyan);
    w.annotations->clearFrame(frame);
    w.annotations->addShape(frame, AnnoShape::makePolygon(
        {QPointF(100, 50), QPointF(160, 50), QPointF(100, 200), QPointF(160, 200)}, label));
    w.annotations->addShape(frame, AnnoShape::makePolygon(
        {QPointF(300, 50), QPointF(360, 60), QPointF(330, 120)}, label));
    QApplication::processEvents();
    const int steps = w.annotations->undoStack()->count();

    action->trigger();
    QApplication::processEvents();
    const QVector<AnnoShape> shapes = w.project.resolvedShapes(frame);
    CHECK(shapes.size() == 2);
    CHECK(shapes.size() == 2 && shapes.at(0).type() == ShapeType::Rect
          && shapes.at(0).rect() == QRectF(100, 50, 60, 150));
    CHECK(shapes.size() == 2 && shapes.at(1).type() == ShapeType::Polygon);
    CHECK(w.annotations->undoStack()->count() == steps + 1);
    CHECK(w.statusBar()->currentMessage().contains("Converted 1"));

    w.annotations->undoStack()->undo();
    QApplication::processEvents();
    CHECK(w.project.resolvedShapes(frame).at(0).type() == ShapeType::Polygon);
    w.annotations->undoStack()->redo();
    QApplication::processEvents();
    CHECK(w.project.resolvedShapes(frame).at(0).type() == ShapeType::Rect);

    action->trigger();   // nothing left: no new undo step
    QApplication::processEvents();
    CHECK(w.annotations->undoStack()->count() == steps + 1);
    CHECK(w.statusBar()->currentMessage().contains("No polygon"));
    w.annotations->clearFrame(frame);
}

static void renderFlirFrame(PicAnnotate &w)
{
    // The user's dataset, when present: import it the way the dialog does and
    // save a picture of a busy frame's canvas.
    const QString json = TestPaths::flir(QStringLiteral("images_thermal_val/coco.json"));
    if (!QFile::exists(json))
        return;
    std::printf("-- FLIR ADAS v2 through the main window: boxes on the canvas\n");
    ImportOptions options;
    options.path = json;
    ImportedDataset dataset;
    const IoReport read = CocoFormat().importDataset(options, &dataset);
    CHECK(read.ok);
    w.annotations->undoStack()->clear();
    const IoReport applied = DatasetImporter::apply(w.project, dataset, true, true);
    CHECK(applied.ok);
    w.onSourceOpened();
    QApplication::processEvents();

    int busiest = 0, most = -1, polygons = 0;
    for (int f = 0; f < w.project.frameCount(); ++f) {
        const QVector<AnnoShape> shapes = w.project.resolvedShapes(f);
        for (const AnnoShape &shape : shapes)
            polygons += shape.type() == ShapeType::Polygon ? 1 : 0;
        if (shapes.size() > most) {
            most = shapes.size();
            busiest = f;
        }
    }
    std::printf("   %d frames, busiest frame %d has %d shapes, %d polygons in all\n",
                w.project.frameCount(), busiest + 1, most, polygons);
    CHECK(polygons == 0);
    w.resize(1600, 1000);
    w.onFrameRequested(busiest);
    w.on_actionFit_Window_triggered();
    QApplication::processEvents();
    QTest::qWait(300);
    if (!TestPaths::shots().isEmpty())
        CHECK(w.grab().save(TestPaths::shots() + QStringLiteral("/flir_canvas.png")));
}

static void testWelcomeAndBranding(PicAnnotate &w)
{
    std::printf("-- logo: welcome screen, About dialog, app icon, splash\n");
    auto *overlay = w.findChild<WelcomeOverlay *>();
    CHECK(overlay != nullptr);
    if (!overlay)
        return;
    QApplication::processEvents();
    CHECK(overlay->isVisible());
    CHECK(overlay->geometry() == w.ui->graphicsView->rect());
    CHECK(overlay->wordmarkLabel()->pixmap().width() > overlay->wordmarkLabel()->pixmap().height());
    QStringList texts;
    for (QPushButton *b : overlay->buttons())
        texts << b->text();
    std::printf("   buttons: %s\n", qPrintable(texts.join(" | ")));
    CHECK(overlay->buttons().size() == 4);
    CHECK(!texts.join(" ").contains("&") && !texts.join(" ").contains("..."));
    CHECK(overlay->buttons().size() == 4 && !overlay->buttons().at(0)->icon().isNull());

    // Follows the canvas as the window resizes.
    w.resize(w.width() - 40, w.height() - 30);
    QApplication::processEvents();
    CHECK(overlay->geometry() == w.ui->graphicsView->rect());

    AboutDialog about(QStringLiteral("<p>details</p>"), &w);
    CHECK(about.windowTitle() == "About PicAnnotate");
    CHECK(!about.wordmarkLabel()->pixmap().isNull());

    const QIcon icon = Branding::appIcon();
    CHECK(!icon.isNull());
    CHECK(icon.availableSizes().contains(QSize(16, 16)) && icon.availableSizes().contains(QSize(256, 256)));
    const QImage small = icon.pixmap(QSize(16, 16)).toImage();
    CHECK(small.hasAlphaChannel() && small.pixelColor(0, 0).alpha() == 0);   // transparent corner
    const QPixmap splash = Branding::splash(2.0);
    CHECK(splash.size() == QSize(1040, 560) && splash.devicePixelRatio() == 2.0);
    CHECK(splash.toImage().pixelColor(0, 0).alpha() == 0);                   // rounded corner
}

static void testWelcomeHidesOnOpen(PicAnnotate &w)
{
    auto *overlay = w.findChild<WelcomeOverlay *>();
    CHECK(overlay && !overlay->isVisible());
}

static void testDocksDoNotOverlap(PicAnnotate &w)
{
    // A window cannot be shorter than its docks' minimums added up. When the
    // screen is shorter than that (a maximized window on a laptop), Qt squeezes
    // the docks below their minimums and they draw over each other.
    std::printf("-- the docks fit a laptop-height window (Text panel spilled over Frames)\n");
    for (QDockWidget *dock : w.findChildren<QDockWidget *>()) {
        std::printf("   %-26s minimum height %4d (content %4d)\n", qPrintable(dock->windowTitle()),
                    dock->minimumSizeHint().height(),
                    dock->widget() ? dock->widget()->minimumSizeHint().height() : -1);
    }
    const int minimum = w.minimumSizeHint().height();
    std::printf("   main window minimum height %d px\n", minimum);
    // 1366x768 laptop, maximized, after the taskbar and title bar: about 700 px.
    CHECK(minimum <= 700);
    CHECK(w.textDock->minimumSizeHint().height() < 200);

    // And the Text panel still works inside its dock: reachable and full width.
    w.showNormal();
    w.resize(1500, 700);
    w.textDock->show();
    w.textDock->raise();
    QApplication::processEvents();
    CHECK(w.textPanel->isVisible());
    CHECK(w.textPanel->width() >= w.textDock->width() - 40);
    // Vertical scrolling only, and nothing cut off on the right.
    auto *area = qobject_cast<QScrollArea *>(w.textDock->widget());
    CHECK(area && area->horizontalScrollBarPolicy() == Qt::ScrollBarAlwaysOff);
    CHECK(area && area->viewport()->width() >= w.textPanel->minimumSizeHint().width());
    CHECK(w.height() <= 720);
    w.showMaximized();
    QApplication::processEvents();
}

static QStringList captionsOn(PicAnnotate &w, int frame)
{
    QStringList out;
    for (const ImageText &t : std::as_const(w.project).annotationsAt(frame).texts())
        out << t.text;
    return out;
}

// Bugs found by clicking through the app on 2026-12-22.
static void testClickThroughFindings(PicAnnotate &w, const QString &tempDir)
{
    std::printf("-- text being typed belongs to the frame it was typed on\n");
    makeFolder(tempDir + "/typing", 4);
    CHECK(openFolder(w, tempDir + "/typing"));
    w.textDock->show();
    w.textDock->raise();
    QApplication::setActiveWindow(&w);
    QApplication::processEvents();
    w.onFrameRequested(0);
    w.textPanel->m_addCaption->click();
    w.textPanel->m_text->setFocus();
    QTest::keyClicks(w.textPanel->m_text, "first image");
    CHECK(QApplication::focusWidget() == w.textPanel->m_text);
    w.onFrameRequested(1);                       // Next, with the cursor still in the box
    QApplication::processEvents();
    w.ui->graphicsView->setFocus();              // leaving the box is what used to save it
    QApplication::processEvents();
    std::printf("   frame 1: [%s]  frame 2: [%s]\n", qPrintable(captionsOn(w, 0).join("|")),
                qPrintable(captionsOn(w, 1).join("|")));
    CHECK(captionsOn(w, 0) == QStringList{"first image"});
    CHECK(captionsOn(w, 1).isEmpty());
    CHECK(w.textPanel->m_list->count() == 0);    // frame 2 shows its own (no) captions

    w.textPanel->m_addCaption->click();          // an entry added but never filled in...
    w.onFrameRequested(2);
    CHECK(w.textPanel->m_list->count() == 0);    // ...does not follow to the next frame

    std::printf("-- text being typed is saved and noticed\n");
    w.textPanel->m_addCaption->click();
    w.textPanel->m_text->setFocus();
    QTest::keyClicks(w.textPanel->m_text, "third image");
    const QString saved = tempDir + "/typing.pann.json";
    CHECK(w.saveProjectTo(saved));
    QFile f(saved);
    CHECK(f.open(QIODevice::ReadOnly) && f.readAll().contains("third image"));

    std::printf("-- a new source starts clean\n");
    w.textPanel->m_addCaption->click();
    w.predictionPanel->onRunFinished(10, 85, QString());
    w.trackPanel->setStatusText("Stopped: end of frames");
    makeFolder(tempDir + "/clean", 3);
    CHECK(openFolder(w, tempDir + "/clean"));
    CHECK(w.textPanel->m_list->count() == 0);
    CHECK(!w.predictionPanel->m_status->text().contains("85"));
    CHECK(!w.trackPanel->m_statusLabel->text().contains("Stopped"));

    std::printf("-- frame list keeps the current frame highlighted after a filter\n");
    w.framePanel->m_nameFilter->setText("zzz");
    w.framePanel->m_nameFilter->clear();
    QApplication::processEvents();
    CHECK(w.framePanel->m_list->currentIndex().isValid()
          && w.framePanel->m_list->selectionModel()->isSelected(w.framePanel->m_list->currentIndex()));

    std::printf("-- shortcuts list names Undo by its command\n");
    const int label = w.project.labelSchema().addClass(QStringLiteral("clicked"), Qt::red);
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(5, 5, 30, 30), label));
    ShortcutsDialog shortcuts(w.actionRegistry, &w);
    bool plainUndo = false;
    for (QTreeWidgetItemIterator it(shortcuts.findChild<QTreeWidget *>()); *it; ++it) {
        plainUndo = plainUndo || (*it)->text(0) == "Undo";
        CHECK(!(*it)->text(0).startsWith("Undo "));
    }
    CHECK(plainUndo);

    std::printf("-- Model Manager has nothing to use before a model is picked\n");
    ModelManagerDialog models(&w);
    CHECK(models.currentSpec() != nullptr || !models.m_useButton->isEnabled());
}

#include "marks.inc"
#include "training_data.inc"
#include "datasets.inc"
#include "panels.inc"
#include "ai.inc"
#include "review.inc"
#include "curate.inc"
#include "paint.inc"
#include "follow.inc"
#include "easier.inc"
#include "choices.inc"
#include "explore.inc"
#include "arrange.inc"
#include "scores.inc"
#include "versions.inc"
#include "screens.inc"
#include "sound.inc"
#include "safety.inc"
#include "agents.inc"
#include "../crashtrace.h"

int main(int argc, char **argv)
{
    watchForCrashes();
    // A debugger with a Python of its own leaves these behind, and other Pythons do not start then.
    qunsetenv("PYTHONHOME");
    qunsetenv("PYTHONPATH");
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    QTemporaryDir settingsDir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());

    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("PicAnnotateTest"));
    QApplication::setApplicationName(QStringLiteral("mwt"));
    Theme::apply(app);

    QTemporaryDir data;
    makeFolder(data.path() + "/frames", 5);

    // The models that the app has built in and this program has not: CLIP, for one.
    if (QFileInfo::exists(TestPaths::project(QStringLiteral("bundled-models")))) {
        const QByteArray before = qgetenv("PICANNOTATE_MODELS");
        qputenv("PICANNOTATE_MODELS", (before.isEmpty() ? QByteArray() : before + QDir::listSeparator().toLatin1())
                                          + TestPaths::project(QStringLiteral("bundled-models")).toUtf8());
    }
    // A message that no test expects would wait for ever.
    QTimer watch;
    QPointer<QWidget> asking;
    QElapsedTimer since;
    QObject::connect(&watch, &QTimer::timeout, &app, [&] {
        QWidget *modal = QApplication::activeModalWidget();
        if (modal != asking) {
            asking = modal;
            since.start();
        } else if (modal && since.elapsed() > 30000) {
            const auto *box = qobject_cast<QMessageBox *>(modal);
            std::printf("FAIL a window waits for an answer: %s: %s\n", qPrintable(modal->windowTitle()), box ? qPrintable(box->text()) : "");
            ++g_failures;
            asking = nullptr;
            modal->close();
        }
    });
    watch.start(1000);

    // What was chosen in Preferences the last time holds from the start.
    AppSettings::setDetectorConfidence(0.35);
    AppSettings::setDetectorNmsThreshold(0.55);
    PicAnnotate w;
    CHECK(w.autoAnnotator->detectorOptions().confidenceThreshold == 0.35f && w.autoAnnotator->detectorOptions().nmsThreshold == 0.55f);
    AppSettings::setDetectorConfidence(0.25);
    AppSettings::setDetectorNmsThreshold(0.45);
    w.applyDetectorSettings();
    w.show();
    QTest::qWaitForWindowExposed(&w);
    // The newest part alone, for when it is being worked on.
    if (app.arguments().contains(QStringLiteral("finds"))) {
        testClassEditWindow(w, data.path());
        testFields(w, data.path());
        testTypedText(w, data.path());
        testReview(w, data.path());
        testFindingWindows(w, data.path());
        if (!app.arguments().contains(QStringLiteral("quick")))
            testAgentFinds(w, data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    if (app.arguments().contains(QStringLiteral("easier"))) {
        testEasier(w, data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    if (app.arguments().contains(QStringLiteral("choices"))) {
        testChoices(w, data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    if (app.arguments().contains(QStringLiteral("live"))) {
        testLiveWindow(w, data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    if (app.arguments().contains(QStringLiteral("curate"))) {
        testKeptPredictions(w, data.path());
        testMistakes(w, data.path());
        testSimilar(w, data.path());
        testMaskPaint();
        testPaintTools(w, data.path());
        testFollowWindow(w, data.path());
        testLiveWindow(w, data.path());
        testAgentCurate(w, data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    if (app.arguments().contains(QStringLiteral("scores"))) {
        testScoresPage(w, data.path());
        testOtherLabels(w, data.path());
        testAlikeWindow(w, data.path());
        testDetectorWindow(w, data.path());
        testAgentScores(w, data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    if (app.arguments().contains(QStringLiteral("sound"))) {
        testSamples(data.path());
        testSoundFiles(data.path());
        testMarkFields(data.path());
        testOneMarkWritten(data.path());
        testTypedWords(data.path());
        testOpenWhileWriting(data.path());
        testSpeech(data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    if (app.arguments().contains(QStringLiteral("panels"))) {
        testPanels(w, data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    if (app.arguments().contains(QStringLiteral("screens"))) {
        testScreens(w, data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    if (app.arguments().contains(QStringLiteral("versions"))) {
        testHistoryAndVersions(w, data.path());
        testAgentVersions(w, data.path());
        testJumpInVideo(w, data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    // test_window folder PATH [HOST USER KEYFILE PROGRAM]: opens a dataset of one's own as the
    // user does and says how long it takes and what is in it. Also one on another computer, which
    // is called "workstation" then: folder workstation:/data/set ...
    if (const QStringList given = app.arguments(); given.value(1) == QLatin1String("folder")) {
        if (given.size() >= 7) {
            RemoteComputer computer;
            computer.name = QStringLiteral("workstation");
            computer.host = given.at(3);
            computer.user = given.at(4);
            computer.keyFile = given.at(5);
            computer.program = given.at(6);
            computer.system = QStringLiteral("linux");
            computer.shell = QStringLiteral("sh");
            RemoteComputers::add(computer);
            RemoteDisk::install();
        }
        watch.stop();    // it may take its time
        tryFolder(w, given.value(2));
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    if (app.arguments().contains(QStringLiteral("layouts"))) {
        testDatasetsWindow(w, data.path());
        testLayoutsWindow(w, data.path());
        testCustomWindow(w, data.path());
        testOtherMedia(w, data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    if (app.arguments().contains(QStringLiteral("safety"))) {
        testSafety(w, data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    if (app.arguments().contains(QStringLiteral("agents"))) {
        testAgents(w, data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    if (app.arguments().contains(QStringLiteral("arrange"))) {
        testArranging(w, data.path());
        testTrackEdits(w, data.path());
        testPaintTools(w, data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    if (app.arguments().contains(QStringLiteral("explore"))) {
        const bool all = app.arguments().size() < 3;
        const auto wanted = [&](const char *part) { return all || app.arguments().contains(QLatin1String(part)); };
        if (wanted("grid"))
            testExplorer(w, data.path());
        if (wanted("quality"))
            testQualityWindow(w, data.path());
        if (wanted("ai"))
            testAiQuality(w, data.path());
        if (wanted("agent"))
            testAgentExplore(w, data.path());
        if (wanted("fields"))
            testFields(w, data.path());
            testTypedText(w, data.path());
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures == 0 ? 0 : 1;
    }
    testWelcomeAndBranding(w);
    CHECK(openFolder(w, data.path() + "/frames"));
    testWelcomeHidesOnOpen(w);

    testShortcutsAndTools(w);
    testSelectionSurvivesEdits(w);
    testClassKeysAndClipboard(w);
    testFramePanelAndShapeTable(w, data.path());
    testNavigation(w);
    testFrameBox();
    testFileWindow(data.path());
    testImageAdjustPanel(w);
    testSaveAndExport(w, data.path());
    testTextPanel(w);
    testVlmExportDialog(w);
    testVlmScriptsWritten(w, data.path());
    testConvertBoxPolygons(w);
    testDocksDoNotOverlap(w);
    testClickThroughFindings(w, data.path());
    renderFlirFrame(w);
    testStage1Window(w, data.path());
    stage2(w, data.path());
    testDatasetsWindow(w, data.path());
    testLayoutsWindow(w, data.path());
    testCustomWindow(w, data.path());
    testOtherMedia(w, data.path());
    testDraftsWindow(w, data.path());
    testClipsPanel(w, data.path());
    testTrainAndCompare(w, data.path());
    testAiTools(w, data.path());
    testClassEditWindow(w, data.path());
    testFields(w, data.path());
    testTypedText(w, data.path());
    testReview(w, data.path());
    testFindingWindows(w, data.path());
    testAgentFinds(w, data.path());
    testKeptPredictions(w, data.path());
    testMistakes(w, data.path());
    testSimilar(w, data.path());
    testMaskPaint();
    testPaintTools(w, data.path());
    testFollowWindow(w, data.path());
    testLiveWindow(w, data.path());
    testEasier(w, data.path());
    testChoices(w, data.path());
    testAgentCurate(w, data.path());
    testExplorer(w, data.path());
    testQualityWindow(w, data.path());
    testAiQuality(w, data.path());
    testAgentExplore(w, data.path());
    testArranging(w, data.path());
    testTrackEdits(w, data.path());
    testPanels(w, data.path());
    testScoresPage(w, data.path());
    testOtherLabels(w, data.path());
    testAlikeWindow(w, data.path());
    testDetectorWindow(w, data.path());
    testAgentScores(w, data.path());
    testSafety(w, data.path());
    testAgents(w, data.path());

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
