// The main window's commands around labelling screens: the canvas is lent to them, and what
// is answered there goes into the project.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "core/annotationcontroller.h"
#include "core/shapeedits.h"
#include "ui/annotationgraphicsview.h"
#include "ui/labelpanel.h"
#include "ui/screensdialog.h"
#include "ui/screenwindow.h"

#include <QComboBox>
#include <QLabel>
#include <QLayout>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QToolBar>

void PicAnnotate::setupScreenCommands()
{
    auto *action = new QAction(tr("Labelling Screens..."), this);
    action->setObjectName(QStringLiteral("actionScreens"));
    action->setToolTip(tr("Your own questions beside images, pairs of images or videos, and choosing the better of two answers"));
    connect(action, &QAction::triggered, this, [this] { openScreens(); });
    menuDataset->insertAction(findChild<QAction *>(QStringLiteral("actionVersions")), action);
    // Labels that change while a screen is open are drawn there too.
    connect(annotations, &AnnotationController::frameAnnotationsChanged, this, [this] {
        if (screenWindow)
            screenWindow->refreshShapes();
    });
}

void PicAnnotate::openScreens(int page)
{
    if (!project.hasSource()) {
        QMessageBox::information(this, tr("Labelling Screens"), tr("Open images or a video first."));
        return;
    }
    if (!screensDialog) {
        ScreensDialog::Host host;
        host.project = &project;
        host.changed = [this] {
            unsavedOutsideUndo = true;
            updateWindowModifiedState();
            if (screenWindow)
                screenWindow->dropDeleted();
        };
        host.holdStill = [this] { return holdProjectStill(); };
        host.open = [this](const Screen &screen, bool tryOut) { openScreen(screen, tryOut); };
        host.close = [this](const QString &id) {
            if (!screenWindow || screenWindow->screen().id != id)
                return false;
            screenWindow->close();
            delete screenWindow;
            return true;
        };
        screensDialog = new ScreensDialog(host, this);
        screensDialog->setAttribute(Qt::WA_DeleteOnClose);
    }
    screensDialog->refresh();
    if (page >= 0)
        screensDialog->showPage(page);
    screensDialog->show();
    screensDialog->raise();
}

void PicAnnotate::openScreen(const Screen &screen, bool tryOut)
{
    if (!tryOut && screenWindow) {
        // One at a time: there is only one canvas.
        screenWindow->close();
        delete screenWindow;
    }
    ScreenWindow::Host host;
    host.project = &project;
    host.lendCanvas = [this]() -> QWidget * {
        canvasAway = new QLabel(tr("The image is in the labelling screen now. It comes back when that is closed."), ui->centralwidget);
        canvasAway->setAlignment(Qt::AlignCenter);
        canvasAway->setWordWrap(true);
        ui->centralwidget->layout()->replaceWidget(ui->graphicsView, canvasAway, Qt::FindChildrenRecursively);
        return ui->graphicsView;
    };
    host.takeCanvasBack = [this](QWidget *canvas) {
        if (canvasAway) {
            ui->centralwidget->layout()->replaceWidget(canvasAway, canvas, Qt::FindChildrenRecursively);
            delete canvasAway;
        }
        canvas->show();
    };
    host.tools = ui->toolBarTools->actions();
    host.tools.prepend(nullptr);
    host.tools.prepend(findChild<QAction *>(QStringLiteral("actionDelete_Selected")));
    host.tools.prepend(findChild<QAction *>(QStringLiteral("actionRedo")));
    host.tools.prepend(findChild<QAction *>(QStringLiteral("actionUndo")));
    host.classChooser = [this](QWidget *parent) -> QWidget * {
        auto *classes = new QComboBox(parent);
        classes->setObjectName(QStringLiteral("screenClass"));
        for (const LabelClass &label : std::as_const(project).labelSchema().classes()) {
            QPixmap colour(12, 12);
            colour.fill(label.color);
            classes->addItem(colour, label.name, label.id);
        }
        classes->setCurrentIndex(classes->findData(labelPanel->currentLabelId()));
        classes->setToolTip(tr("The class of what is drawn next"));
        connect(classes, &QComboBox::activated, this, [this, classes] { labelPanel->setCurrentLabelId(classes->currentData().toInt()); });
        return classes;
    };
    host.goToFrame = [this](int frame) {
        if (frame != project.currentIndex())
            onFrameRequested(frame);
    };
    host.changed = [this] {
        unsavedOutsideUndo = true;
        updateWindowModifiedState();
        if (screensDialog)
            screensDialog->refresh();
    };
    host.giveImageClasses = [this](int frame, const QStringList &holds, const QStringList &of) { takeScreenClasses(frame, holds, of); };
    host.addShapes = [this](int frame, const QVector<AnnoShape> &shapes) {
        annotations->beginCompound(tr("Copy labels to the second image"));
        QVector<AnnoShape> copies = shapes;
        ShapeEdits::tieAnew(&copies, project.resolvedShapes(frame));
        for (const AnnoShape &shape : std::as_const(copies))
            annotations->addShape(frame, shape);
        annotations->endCompound();
    };
    auto *window = new ScreenWindow(screen, host, tryOut, tryOut ? static_cast<QWidget *>(QApplication::activeWindow()) : this);
    window->setAttribute(Qt::WA_DeleteOnClose);
    if (tryOut) {
        window->setWindowModality(Qt::ApplicationModal);
    } else {
        screenWindow = window;
        // Their shortcuts work in that window as well.
        for (QAction *action : host.tools) {
            if (action)
                window->addAction(action);
        }
    }
    window->show();
}

void PicAnnotate::takeScreenClasses(int frame, const QStringList &holds, const QStringList &of)
{
    ImageClassSet set = std::as_const(project).imageClasses();
    bool added = false;
    for (const QString &name : of) {
        if (!set.schema.findClassByName(name)) {
            set.schema.ensureClass(name);
            added = true;
        }
    }
    if (added)
        project.setImageClasses(set);
    FrameAnnotations updated = std::as_const(project).annotationsAt(frame);
    QVector<int> ids;
    for (int id : updated.imageClasses()) {
        const LabelClass *label = set.schema.findClass(id);
        if (label && !of.contains(label->name))
            ids.append(id);
    }
    if (set.onlyOne && !holds.isEmpty())
        ids.clear();
    for (const QString &name : holds)
        ids.append(set.schema.findClassByName(name)->id);
    std::sort(ids.begin(), ids.end());
    if (ids != updated.imageClasses()) {
        updated.setImageClasses(ids);
        annotations->setFrameAnnotations(frame, updated, tr("Classes from a labelling screen"));
    }
    if (added)
        refreshImageClassPanel();
}
