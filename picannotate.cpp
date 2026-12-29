#include "picannotate.h"
#include "ui_picannotate.h"

#include "ai/draftwriter.h"
#include "ai/autoannotator.h"
#include "ai/autotrackrun.h"
#include "ai/clipcontroller.h"
#include "ai/modelmanager.h"
#include "ai/paligemmamaskencoder.h"
#include "ai/followrun.h"
#include "ai/imageindex.h"
#include "ai/labelmistakes.h"
#include "ai/predictioncontroller.h"
#include "ai/predictionstore.h"
#include "ai/outlinerun.h"
#include "ai/imageclassifier.h"
#include "ai/samcontroller.h"
#include "ai/scorerun.h"
#include "core/annotationcontroller.h"
#include "core/shapeedits.h"
#include "core/annoshape.h"
#include "core/appsettings.h"
#include "core/frameannotations.h"
#include "core/framesearch.h"
#include "io/datasetimporter.h"
#include "io/formatregistry.h"
#include "trackers/trackcontroller.h"
#include "mainwindowactions.h"
#include "ai/bundledmodels.h"
#include "mcp/mcphost.h"
#include "remote/remotedisk.h"
#include "ui/aboutdialog.h"
#include "ui/agentsdialog.h"
#include "ui/actionregistry.h"
#include "ai/vlmfinder.h"
#include "core/edithistory.h"
#include "ui/aifinddialog.h"
#include "ui/screensdialog.h"
#include "ui/screenwindow.h"
#include "ui/dictation.h"
#include "ui/soundwindow.h"
#include "ai/classproposer.h"
#include "ai/suggestrun.h"
#include "ui/suggestdialog.h"
#include "ui/textwindow.h"
#include "ui/videosdialog.h"
#include "ui/historydialog.h"
#include "ui/versionsdialog.h"
#include "ui/annotationgraphicsview.h"
#include "ui/classifydialog.h"
#include "ui/detectortrainwindow.h"
#include "ui/classpicker.h"
#include "ui/datasetwizard.h"
#include "ui/comparedialog.h"
#include "ui/datasetcheckdialog.h"
#include "ui/datasetsummarydialog.h"
#include "ui/exportdatasetdialog.h"
#include "ui/trainwindow.h"
#include "ui/imageclasspanel.h"
#include "ui/explorerwindow.h"
#include "ui/framelistpanel.h"
#include "ai/vlmcheck.h"
#include "core/datasetchange.h"
#include "ui/framenavigator.h"
#include "ui/imageadjustpanel.h"
#include "ui/importdatasetdialog.h"
#include "ui/labelpanel.h"
#include "ui/mediapanel.h"
#include "ui/modelmanagerdialog.h"
#include "ui/mistakesdialog.h"
#include "ui/predictionpanel.h"
#include "ui/similardialog.h"
#include "ui/preferencesdialog.h"
#include "ui/progressrunner.h"
#include "ui/recentpaths.h"
#include "ui/shapetablepanel.h"
#include "ui/shortcutsdialog.h"
#include "ui/statusinfo.h"
#include "ui/fieldspanel.h"
#include "ui/textpanel.h"
#include "ui/theme.h"
#include "ui/trackpanel.h"
#include "ui/trainingwordsdialog.h"
#include "ui/welcomeoverlay.h"
#include "ui/filechooser.h"

#include <QVBoxLayout>
#include <QTableWidget>
#include <QHeaderView>
#include <QDialogButtonBox>
#include <QDialog>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QCursor>
#include <QDebug>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QInputDialog>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QToolBar>
#include <QUndoStack>
#include <QUuid>

#include <algorithm>
#include <functional>

#include <opencv2/core/version.hpp>

#include <QScrollArea>
#include <QScrollBar>

#include <utility>

namespace {

#ifndef APP_VERSION
#define APP_VERSION "0.0.0-dev"
#endif

// A dock's minimum height is its content's, and the window cannot be shorter
// than its docks' minimums added up; on a screen shorter than that, Qt squeezes
// the docks below their minimums and they draw over each other. Tall panels
// therefore sit in this scroll area, which needs only a few lines of height.
// It scrolls vertically only: its minimum width is the panel's plus the
// scroll bar's, so the dock stays wide enough instead of growing a second bar.
class DockScrollArea : public QScrollArea
{
public:
    using QScrollArea::QScrollArea;

    QSize minimumSizeHint() const override
    {
        QSize hint = QScrollArea::minimumSizeHint();
        if (widget()) {
            hint.setWidth(widget()->minimumSizeHint().width()
                          + verticalScrollBar()->sizeHint().width() + 2 * frameWidth());
        }
        return hint;
    }
};

QScrollArea *scrollableDockContent(QWidget *panel, QWidget *parent)
{
    auto *area = new DockScrollArea(parent);
    area->setWidget(panel);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    return area;
}

QString shapeTypeName(ShapeType type)
{
    switch (type) {
    case ShapeType::Rect:
        return "RectBox";
    case ShapeType::Polygon:
        return "Polygon";
    case ShapeType::Polyline:
        return "Polyline";
    case ShapeType::Keypoint:
        return "Keypoint";
    case ShapeType::Skeleton:
        return "Skeleton";
    case ShapeType::Ellipse:
        return "Ellipse";
    }
    return "Shape";
}
} // namespace

PicAnnotate::PicAnnotate(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::PicAnnotate)
    , annotations(new AnnotationController(&project, this))
    , labelPanel(new LabelPanel(this))
    , frameNavigator(new FrameNavigator(this))
    , trackPanel(new TrackPanel(this))
    , trackController(new TrackController(&project, annotations, this))
    , predictionStore(new PredictionStore(this))
    , predictionController(new PredictionController(&project, annotations, predictionStore, this))
    , autoAnnotator(new AutoAnnotator(&project, predictionStore, this))
    , predictionPanel(new PredictionPanel(this))
    , samController(new SamController(&project, this))
    , clipController(new ClipController(&project, annotations, this))
    , autoSaveTimer(new QTimer(this))
{
    ui->setupUi(this);

    // The Frames and Shapes docks get richer widgets than the .ui's plain lists.
    framePanel = new FrameListPanel(&project, predictionStore, this);
    ui->dockFilesLayout->replaceWidget(ui->listViewFiles, framePanel);
    delete ui->listViewFiles;
    ui->listViewFiles = nullptr;
    shapeTable = new ShapeTablePanel(this);
    textPanel = new TextPanel(this);
    ui->dockAnnotationsLayout->replaceWidget(ui->listViewClass, shapeTable);
    delete ui->listViewClass;
    ui->listViewClass = nullptr;

    setupDocks();
    labelPanel->setLabelSchema(&project.labelSchema());

    // ---- canvas navigation and the status bar fields -------------------------
    statusInfo = new StatusInfo(statusBar());
    connect(ui->graphicsView, &AnnotationGraphicsView::cursorMoved, statusInfo,
            &StatusInfo::setCursor);
    connect(ui->graphicsView, &AnnotationGraphicsView::cursorLeftCanvas, statusInfo,
            &StatusInfo::clearCursor);
    connect(ui->graphicsView, &AnnotationGraphicsView::zoomChanged, statusInfo,
            &StatusInfo::setZoom);
    connect(ui->graphicsView, &AnnotationGraphicsView::frameStepRequested, this, [this](int delta) {
        // Through the actions, so a run that has locked navigation stays locked.
        QAction *step = delta > 0 ? ui->actionNext_Frame : ui->actionPrevious_Frame;
        if (step->isEnabled())
            step->trigger();
    });
    connect(&ModelManager::instance(), &ModelManager::selectionChanged, this,
            [this] { updateModelStatus(); });
    connect(&ModelManager::instance(), &ModelManager::availabilityChanged, this,
            [this] { updateModelStatus(); });
    // The window that asked for it may be closed by then.
    connect(&ModelManager::instance(), &ModelManager::fetchEnded, this, [this](const QString &modelId, const QString &error, bool cancelled) {
        const ModelSpec *spec = ModelManager::instance().registry().model(modelId);
        const QString name = spec ? spec->displayName : modelId;
        if (cancelled)
            statusBar()->showMessage(tr("The download of %1 was cancelled.").arg(name), 10000);
        else if (error.isEmpty())
            statusBar()->showMessage(tr("%1 is downloaded.").arg(name), 10000);
        else
            statusBar()->showMessage(tr("%1 could not be downloaded: %2").arg(name, error));
    });
    updateModelStatus();
    predictionPanel->setStore(predictionStore);
    predictionPanel->setLabelSchema(&project.labelSchema());

    // Undo/redo come from the command stack itself, so their text tracks the
    // action that would be undone ("Undo Add polygon").
    QAction *undoAction = annotations->createUndoAction(this);
    QAction *redoAction = annotations->createRedoAction(this);
    undoAction->setObjectName(QStringLiteral("actionUndo"));
    redoAction->setObjectName(QStringLiteral("actionRedo"));
    ui->menuEdit->insertAction(ui->menuEdit->actions().value(0), undoAction);
    ui->menuEdit->insertAction(ui->menuEdit->actions().value(1), redoAction);
    ui->menuEdit->insertSeparator(ui->menuEdit->actions().value(2));
    addAction(undoAction);
    addAction(redoAction);

    ui->toolBarFile->addSeparator();
    ui->toolBarFile->addAction(undoAction);
    ui->toolBarFile->addAction(redoAction);
    ui->toolBarFile->addSeparator();
    ui->toolBarFile->addAction(ui->actionImport_Dataset);
    ui->toolBarFile->addAction(ui->actionExport_Dataset);

    // ---- tools, icons and shortcuts ------------------------------------------
    //
    // One exclusive group: Select (no drawing), the manual tools and SAM. The
    // group keeps exactly one checked, so "no tool" is Select rather than a
    // state with nothing highlighted.
    actionSelectTool = new QAction(tr("Select"), this);
    actionSelectTool->setObjectName(QStringLiteral("actionSelect_Tool"));
    toolGroup = new QActionGroup(this);
    toolGroup->setExclusionPolicy(QActionGroup::ExclusionPolicy::Exclusive);
    for (QAction *action : {actionSelectTool, ui->actionRectBox, ui->actionSquare,
                            ui->actionPolyline, ui->actionPolygone, ui->actionKeypoint,
                            ui->actionSketlton, ui->actionSAM_Segment}) {
        action->setCheckable(true);
        toolGroup->addAction(action);
    }
    actionSelectTool->setChecked(true);
    ui->menuAnnotate->insertAction(ui->actionRectBox, actionSelectTool);
    ui->toolBarTools->insertAction(ui->actionRectBox, actionSelectTool);
    for (QAction *action : {actionSelectTool, ui->actionRectBox, ui->actionSquare,
                            ui->actionPolyline, ui->actionPolygone, ui->actionKeypoint,
                            ui->actionSketlton}) {
        connect(action, &QAction::triggered, this, &PicAnnotate::onDrawToolTriggered);
    }
    connect(ui->graphicsView, &AnnotationGraphicsView::escapePressed, this, [this] {
        if (actionSelectTool->isEnabled())
            actionSelectTool->trigger();
    });

    actionPlayPause = new QAction(tr("Play / Pause"), this);
    actionPlayPause->setObjectName(QStringLiteral("actionPlay_Pause"));
    connect(actionPlayPause, &QAction::triggered, frameNavigator, &FrameNavigator::togglePlayback);
    QMenu *menuNavigate = new QMenu(tr("&Navigate"), this);
    menuNavigate->addAction(ui->actionPrevious_Frame);
    menuNavigate->addAction(ui->actionNext_Frame);
    menuNavigate->addAction(actionPlayPause);
    menuNavigate->addSeparator();
    const auto navigationAction = [this, menuNavigate](const QString &text, const char *name,
                                                      auto handler) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        connect(action, &QAction::triggered, this, handler);
        menuNavigate->addAction(action);
        return action;
    };
    navigationAction(tr("Next Unannotated Frame"), "actionNext_Unannotated",
                     [this] { jumpToUnannotated(1); });
    navigationAction(tr("Previous Unannotated Frame"), "actionPrevious_Unannotated",
                     [this] { jumpToUnannotated(-1); });
    navigationAction(tr("Next Keyframe"), "actionNext_Keyframe", [this] { jumpToKeyframe(1); });
    navigationAction(tr("Previous Keyframe"), "actionPrevious_Keyframe",
                     [this] { jumpToKeyframe(-1); });
    menuBar()->insertMenu(ui->menuAI->menuAction(), menuNavigate);

    // ---- selection, clipboard and class keys --------------------------------
    const auto makeAction = [this](const QString &text, const char *name) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        return action;
    };
    QAction *selectAllAction = makeAction(tr("Select All Shapes"), "actionSelect_All");
    QAction *copyAction = makeAction(tr("Copy Shapes"), "actionCopy_Shapes");
    QAction *pasteAction = makeAction(tr("Paste Shapes"), "actionPaste_Shapes");
    QAction *duplicateAction = makeAction(tr("Duplicate Shapes"), "actionDuplicate_Shapes");
    QAction *repeatAction = makeAction(tr("Repeat Previous Frame's Shapes"), "actionRepeat_Previous");
    QAction *deleteAction = makeAction(tr("Delete Selected"), "actionDelete_Selected");
    QAction *boxPolygonsAction = makeAction(tr("Convert Box-Shaped Polygons to Boxes"),
                                            "actionConvert_Box_Polygons");
    boxPolygonsAction->setToolTip(tr("On every frame, turn polygons that are just a box's four "
                                     "corners (as some datasets store boxes) into boxes"));
    repeatAction->setToolTip(tr("Copy the previous frame's own shapes (not tracks) onto this frame"));
    connect(selectAllAction, &QAction::triggered, ui->graphicsView, &AnnotationGraphicsView::selectAllShapes);
    connect(copyAction, &QAction::triggered, this, &PicAnnotate::copySelection);
    connect(pasteAction, &QAction::triggered, this, &PicAnnotate::pasteClipboard);
    connect(duplicateAction, &QAction::triggered, this, &PicAnnotate::duplicateSelection);
    connect(repeatAction, &QAction::triggered, this, &PicAnnotate::repeatPreviousFrame);
    connect(deleteAction, &QAction::triggered, ui->graphicsView, &AnnotationGraphicsView::deleteSelection);
    connect(boxPolygonsAction, &QAction::triggered, this, &PicAnnotate::convertBoxPolygons);

    QAction *editLabelAnchor = ui->actionClear_Frame_Annotations;
    for (QAction *action : {selectAllAction, copyAction, pasteAction, duplicateAction,
                            repeatAction, deleteAction}) {
        ui->menuEdit->insertAction(editLabelAnchor, action);
    }
    ui->menuEdit->insertSeparator(editLabelAnchor);
    ui->menuEdit->insertAction(editLabelAnchor, boxPolygonsAction);
    ui->menuEdit->insertSeparator(editLabelAnchor);

    QList<QAction *> classKeyActions;
    for (int n = 1; n <= 9; ++n) {
        QAction *action = makeAction(tr("Use Class %1").arg(n),
                                     QStringLiteral("actionUse_Class_%1").arg(n).toLatin1().constData());
        action->setToolTip(tr("Make class %1 in the Labels list current, and give it to the "
                              "selected shapes").arg(n));
        connect(action, &QAction::triggered, this, [this, n] { applyClassKey(n); });
        addAction(action);   // window-wide shortcut without a menu entry
        classKeyActions.append(action);
    }
    for (int n = 1; n <= 9; ++n) {
        QAction *action = makeAction(tr("Image Class %1").arg(n),
                                     QStringLiteral("actionImage_Class_%1").arg(n).toLatin1().constData());
        action->setToolTip(tr("Tick class %1 of the Image Classes list on or off for this image").arg(n));
        connect(action, &QAction::triggered, this, [this, n] {
            const QVector<LabelClass> &classes = std::as_const(project).imageClasses().schema.classes();
            if (n <= classes.size())
                toggleImageClass(classes.at(n - 1).id);
        });
        addAction(action);
    }

    // ---- view adjustments ------------------------------------------------------
    QAction *crosshairAction = makeAction(tr("Crosshair"), "actionCrosshair");
    crosshairAction->setCheckable(true);
    crosshairAction->setChecked(AppSettings::crosshairVisible());
    ui->graphicsView->setCrosshairVisible(crosshairAction->isChecked());
    connect(crosshairAction, &QAction::toggled, this, [this](bool on) {
        ui->graphicsView->setCrosshairVisible(on);
        AppSettings::setCrosshairVisible(on);
    });

    imageAdjustPanel = new ImageAdjustPanel(ui->graphicsView);
    imageAdjustPanel->setFillOpacity(AppSettings::fillOpacityPercent());
    imageAdjustPanel->setColorByInstance(AppSettings::colorByInstance());
    imageAdjustPanel->hide();
    ui->graphicsView->setFillOpacity(AppSettings::fillOpacityPercent());
    ui->graphicsView->setColorByInstance(AppSettings::colorByInstance());
    ui->graphicsView->installEventFilter(this);
    connect(imageAdjustPanel, &ImageAdjustPanel::imageAdjustmentChanged, ui->graphicsView,
            &AnnotationGraphicsView::setImageAdjustment);
    connect(imageAdjustPanel, &ImageAdjustPanel::fillOpacityChanged, this, [this](int percent) {
        ui->graphicsView->setFillOpacity(percent);
        AppSettings::setFillOpacityPercent(percent);
    });
    connect(imageAdjustPanel, &ImageAdjustPanel::colorByInstanceChanged, this, [this](bool on) {
        ui->graphicsView->setColorByInstance(on);
        AppSettings::setColorByInstance(on);
    });
    QAction *imageAdjustAction = makeAction(tr("Image Adjustments"), "actionImage_Adjustments");
    imageAdjustAction->setCheckable(true);
    imageAdjustAction->setToolTip(tr("Brightness, contrast, gamma, fill opacity and colours"));
    connect(imageAdjustAction, &QAction::toggled, this, [this](bool on) {
        imageAdjustPanel->setVisible(on);
        if (on) {
            imageAdjustPanel->adjustSize();
            placeImageAdjustPanel();
            imageAdjustPanel->raise();
        }
    });
    ui->menuView->insertAction(ui->actionZoom_In, crosshairAction);
    ui->menuView->insertAction(ui->actionZoom_In, imageAdjustAction);
    ui->menuView->insertSeparator(ui->actionZoom_In);
    ui->toolBarTools->addSeparator();
    ui->toolBarTools->addAction(crosshairAction);
    ui->toolBarTools->addAction(imageAdjustAction);

    actionShortcuts = new QAction(tr("Keyboard Shortcuts..."), this);
    actionShortcuts->setObjectName(QStringLiteral("actionKeyboard_Shortcuts"));
    ui->menuEdit->addAction(actionShortcuts);
    connect(actionShortcuts, &QAction::triggered, this, &PicAnnotate::onShortcutsTriggered);

    for (QToolBar *bar : {ui->toolBarFile, ui->toolBarTools})
        bar->setIconSize(QSize(18, 18));

    connect(ui->graphicsView, &AnnotationGraphicsView::rectDrawn, this, &PicAnnotate::onRectDrawn);
    connect(ui->graphicsView, &AnnotationGraphicsView::multiPointShapeDrawn, this, &PicAnnotate::onMultiPointShapeDrawn);
    connect(ui->graphicsView, &AnnotationGraphicsView::shapeGeometryChanged, this, &PicAnnotate::onShapeGeometryChanged);
    connect(ui->graphicsView, &AnnotationGraphicsView::shapeRotationChanged, this, &PicAnnotate::onShapeRotationChanged);
    connect(ui->graphicsView, &AnnotationGraphicsView::multiPointShapeGeometryChanged, this, &PicAnnotate::onMultiPointShapeGeometryChanged);
    connect(ui->graphicsView, &AnnotationGraphicsView::shapeVisibilityChanged, this, &PicAnnotate::onShapeVisibilityChanged);
    connect(ui->graphicsView, &AnnotationGraphicsView::deleteRequested, this, &PicAnnotate::onDeleteRequested);
    connect(annotations, &AnnotationController::frameAnnotationsChanged, this, &PicAnnotate::onFrameAnnotationsChanged);
    connect(annotations, &AnnotationController::tracksChanged, this, &PicAnnotate::onTracksChanged);
    connect(labelPanel, &LabelPanel::currentLabelChanged, this, &PicAnnotate::onCurrentLabelChanged);
    // Class colours and names are baked into the drawn shapes and the annotation
    // list, so both have to be rebuilt when the schema changes.
    connect(labelPanel, &LabelPanel::labelsChanged, this, &PicAnnotate::refreshShapes);
    // Adding a class does not go through the undo stack, so nothing else would say
    // that there is something to save.
    connect(labelPanel, &LabelPanel::labelsChanged, this, [this] {
        unsavedOutsideUndo = true;
        updateWindowModifiedState();
    });
    connect(labelPanel, &LabelPanel::labelsChanged, this,
            [this] { updateDrawToolsForLabel(labelPanel->currentLabelId()); });
    connect(labelPanel, &LabelPanel::editClassRequested, annotations, &AnnotationController::changeLabelClass);
    connect(labelPanel, &LabelPanel::removeClassRequested, this, &PicAnnotate::onRemoveClassRequested);
    connect(annotations, &AnnotationController::labelSchemaChanged, this, &PicAnnotate::onLabelSchemaChanged);
    connect(frameNavigator, &FrameNavigator::frameRequested, this, &PicAnnotate::onFrameRequested);
    connect(trackPanel, &TrackPanel::startTrackingRequested, this, &PicAnnotate::onStartTrackingRequested);
    connect(trackPanel, &TrackPanel::stopTrackingRequested, trackController, &TrackController::stop);
    connect(trackPanel, &TrackPanel::frameRequested, this, &PicAnnotate::onFrameRequested);
    connect(trackPanel, &TrackPanel::trackSelected, this, &PicAnnotate::onTrackSelected);
    connect(trackPanel, &TrackPanel::deleteTrackRequested, this, &PicAnnotate::onDeleteTrackRequested);
    connect(trackPanel, &TrackPanel::deleteKeyframeRequested, this, &PicAnnotate::onDeleteKeyframeRequested);
    connect(trackPanel, &TrackPanel::endTrackRequested, this, &PicAnnotate::onEndTrackRequested);
    connect(trackPanel, &TrackPanel::toggleOutsideRequested, this, &PicAnnotate::onToggleOutsideRequested);
    connect(trackPanel, &TrackPanel::toggleOccludedRequested, this, &PicAnnotate::onToggleOccludedRequested);
    connect(trackController, &TrackController::frameAdvanced, this, &PicAnnotate::displayCurrentFrame);
    connect(trackController, &TrackController::statusChanged, trackPanel, &TrackPanel::setStatusText);
    connect(trackController, &TrackController::trackingStarted, this, &PicAnnotate::onTrackingStarted);
    connect(trackController, &TrackController::trackingStopped, this, &PicAnnotate::onTrackingStopped);

    connect(predictionPanel, &PredictionPanel::runOnFrameRequested,
            this, &PicAnnotate::onRunModelOnFrameRequested);
    connect(predictionPanel, &PredictionPanel::runOnAllFramesRequested,
            this, &PicAnnotate::onRunModelOnAllFramesRequested);
    connect(predictionPanel, &PredictionPanel::cancelRunRequested,
            autoAnnotator, &AutoAnnotator::cancel);
    connect(predictionPanel, &PredictionPanel::acceptRequested,
            this, &PicAnnotate::onAcceptPredictionRequested);
    connect(predictionPanel, &PredictionPanel::rejectRequested,
            this, &PicAnnotate::onRejectPredictionRequested);
    connect(predictionPanel, &PredictionPanel::acceptFrameRequested,
            this, &PicAnnotate::onAcceptFramePredictionsRequested);
    connect(predictionPanel, &PredictionPanel::rejectFrameRequested,
            predictionController, &PredictionController::rejectFrame);
    connect(predictionPanel, &PredictionPanel::acceptAllRequested,
            this, &PicAnnotate::onAcceptAllPredictionsRequested);
    connect(predictionPanel, &PredictionPanel::rejectAllRequested,
            this, &PicAnnotate::onRejectAllPredictionsRequested);
    connect(predictionPanel, &PredictionPanel::scoreThresholdChanged,
            predictionStore, &PredictionStore::setScoreThreshold);
    connect(predictionPanel, &PredictionPanel::taskChanged,
            autoAnnotator, &AutoAnnotator::setTask);
    connect(predictionPanel, &PredictionPanel::taskChanged, this, [this] { updateModelStatus(); });
    connect(predictionPanel, &PredictionPanel::createMissingClassesChanged, this,
            [this](bool enabled) { predictionController->options().createMissingClasses = enabled; });
    connect(predictionPanel, &PredictionPanel::predictionSelected,
            ui->graphicsView, &AnnotationGraphicsView::setHighlightedPrediction);

    connect(autoAnnotator, &AutoAnnotator::started, predictionPanel, &PredictionPanel::onRunStarted);
    connect(autoAnnotator, &AutoAnnotator::started, this,
            [this] { setModelRunUiActive(true); });
    connect(autoAnnotator, &AutoAnnotator::progress, predictionPanel,
            &PredictionPanel::onRunProgress);
    connect(autoAnnotator, &AutoAnnotator::finished, this,
            &PicAnnotate::onPredictionRunFinished);

    connect(predictionStore, &PredictionStore::framePredictionsChanged,
            this, &PicAnnotate::onPredictionsChangedForFrame);
    connect(predictionStore, &PredictionStore::storeCleared,
            this, &PicAnnotate::refreshPredictions);
    connect(predictionStore, &PredictionStore::storeRestored, this, &PicAnnotate::refreshPredictions);
    connect(predictionStore, &PredictionStore::modifiedChanged, this, &PicAnnotate::updateWindowModifiedState);
    connect(predictionStore, &PredictionStore::scoreThresholdChanged, this,
            [this](double) { refreshPredictions(); });

    ui->menuAI->insertAction(ui->actionModel_Manager, ui->actionDetect_On_Frame);
    ui->menuAI->insertAction(ui->actionModel_Manager, ui->actionDetect_On_All_Frames);
    ui->menuAI->insertAction(ui->actionModel_Manager, ui->actionAccept_All_Predictions);
    ui->menuAI->insertAction(ui->actionModel_Manager, ui->actionClear_Predictions);
    ui->menuAI->insertSeparator(ui->actionModel_Manager);

    connect(ui->actionDetect_On_Frame, &QAction::triggered,
            this, &PicAnnotate::onRunModelOnFrameRequested);
    connect(ui->actionDetect_On_All_Frames, &QAction::triggered,
            this, &PicAnnotate::onRunModelOnAllFramesRequested);
    connect(ui->actionAccept_All_Predictions, &QAction::triggered,
            this, &PicAnnotate::onAcceptAllPredictionsRequested);
    connect(ui->actionClear_Predictions, &QAction::triggered,
            this, &PicAnnotate::onRejectAllPredictionsRequested);

    // SAM is a draw tool rather than a menu command: it stays on while the user
    // works through a frame, so it belongs beside the rectangle and polygon
    // tools and has to be mutually exclusive with them.
    ui->actionSAM_Segment->setCheckable(true);
    ui->menuAnnotate->addSeparator();
    ui->menuAnnotate->addAction(ui->actionSAM_Segment);
    ui->toolBarTools->insertAction(ui->actionPrevious_Frame, ui->actionSAM_Segment);
    ui->toolBarTools->insertSeparator(ui->actionPrevious_Frame);
    connect(ui->actionSAM_Segment, &QAction::toggled, this, &PicAnnotate::onSamToolToggled);

    connect(ui->graphicsView, &AnnotationGraphicsView::samPromptChanged,
            this, &PicAnnotate::onSamPromptChanged);
    connect(ui->graphicsView, &AnnotationGraphicsView::samCommitRequested,
            this, &PicAnnotate::onSamCommitRequested);
    connect(ui->graphicsView, &AnnotationGraphicsView::samCancelled,
            this, &PicAnnotate::onSamCancelled);

    connect(samController, &SamController::previewChanged, this,
            [this](const QVector<QPointF> &polygon, float) {
                ui->graphicsView->setSamPreview(polygon);
            });
    connect(samController, &SamController::previewCleared, this,
            [this] { ui->graphicsView->setSamPreview({}); });
    connect(samController, &SamController::statusChanged, this, [this](const QString &text) {
        if (!text.isEmpty())
            statusBar()->showMessage(text);
        else
            statusBar()->clearMessage();
    });
    connect(samController, &SamController::activeChanged, this, &PicAnnotate::onSamActiveChanged);
    connect(samController, &SamController::failed, this, &PicAnnotate::onSamFailed);

    ui->menuAI->insertAction(ui->actionModel_Manager, ui->actionClassify_Shape);
    ui->menuAI->insertAction(ui->actionModel_Manager, ui->actionClassify_Unlabelled);
    ui->menuAI->insertSeparator(ui->actionModel_Manager);
    connect(ui->actionClassify_Shape, &QAction::triggered,
            this, &PicAnnotate::onClassifySelectedShapeTriggered);
    connect(ui->actionClassify_Unlabelled, &QAction::triggered,
            this, &PicAnnotate::onClassifyUnlabelledOnFrameTriggered);

    connect(clipController, &ClipController::statusChanged, this, [this](const QString &text) {
        if (text.isEmpty())
            statusBar()->clearMessage();
        else
            statusBar()->showMessage(text);
    });
    connect(clipController, &ClipController::finished, this, &PicAnnotate::onClipFinished);
    connect(clipController, &ClipController::failed, this, [this](const QString &message) {
        QMessageBox::warning(this, "Classify", message);
    });
    // Renaming or removing a class changes what CLIP should score against, so
    // the cached text embeddings have to go.
    connect(annotations, &AnnotationController::labelSchemaChanged,
            clipController, &ClipController::invalidateCandidates);
    connect(labelPanel, &LabelPanel::labelsChanged,
            clipController, &ClipController::invalidateCandidates);

    // F2 as well as Ctrl+E: the usual "rename the selected thing" key.

    connect(framePanel, &FrameListPanel::frameActivated, this, &PicAnnotate::onFrameRequested);
    connect(framePanel, &FrameListPanel::contextMenuRequested, this,
            &PicAnnotate::onFrameListContextMenu);

    // The shapes table and the canvas share one selection.
    connect(shapeTable, &ShapeTablePanel::selectionChanged, ui->graphicsView,
            &AnnotationGraphicsView::selectShapes);
    connect(ui->graphicsView, &AnnotationGraphicsView::selectionChanged, shapeTable,
            &ShapeTablePanel::setSelectedRows);
    // Double-click relabels: the same thing Ctrl+E does.
    connect(shapeTable, &ShapeTablePanel::editRequested, this, [this](int row) {
        ui->graphicsView->selectShapes({row});
        on_actionEdit_Label_triggered();
    });
    connect(shapeTable, &ShapeTablePanel::visibilityToggled, this,
            &PicAnnotate::onShapeVisibilityToggled);
    connect(shapeTable, &ShapeTablePanel::lockToggled, this, &PicAnnotate::onShapeLockToggled);
    connect(textPanel, &TextPanel::imageTextsEdited, this, &PicAnnotate::onImageTextsEdited);
    connect(textPanel, &TextPanel::shapeTextEdited, this, &PicAnnotate::onShapeTextEdited);
    connect(mediaPanel, &MediaPanel::mediaEdited, this, [this](const MediaTexts &media, const QString &undoText) {
        annotations->setMediaTexts(media, undoText);
        refreshMediaPanel();   // the images per second may have changed what is possible
    });
    connect(textPanel, &TextPanel::typingStarted, this, [this](QWidget *field) { makeRoomToType(textDock, field); });
    connect(mediaPanel, &MediaPanel::typingStarted, this, [this](QWidget *field) { makeRoomToType(mediaDock, field); });
    connect(textPanel, &TextPanel::committing, mediaPanel, &MediaPanel::commitPending);
    connect(mediaPanel, &MediaPanel::frameRequested, this, &PicAnnotate::onFrameRequested);
    connect(annotations, &AnnotationController::mediaTextsChanged, this, &PicAnnotate::refreshMediaPanel);
    connect(imageClassPanel, &ImageClassPanel::classToggled, this, &PicAnnotate::toggleImageClass);
    connect(imageClassPanel, &ImageClassPanel::classesEdited, this, &PicAnnotate::onImageClassesEdited);
    connect(textPanel, &TextPanel::committing, imageClassPanel, &ImageClassPanel::commitPending);
    connect(imageClassPanel, &ImageClassPanel::tagsEdited, this, [this](int frameIndex, const QStringList &tags) {
        // The image they were typed on, which need not be the current one.
        if (!project.hasSource() || frameIndex < 0 || frameIndex >= project.frameCount())
            return;
        FrameAnnotations updated = std::as_const(project).annotationsAt(frameIndex);
        updated.setTags(tags);
        if (updated.tags() != std::as_const(project).annotationsAt(frameIndex).tags())
            annotations->setFrameAnnotations(frameIndex, updated, tr("Change tags"));
        refreshImageClassPanel();
    });
    connect(imageClassPanel, &ImageClassPanel::fieldEdited, this, [this](int frameIndex, const QString &field, const QVariant &value) {
        if (!project.hasSource() || frameIndex < 0 || frameIndex >= project.frameCount())
            return;
        DatasetChange change;
        change.kind = DatasetChange::Kind::SetImageField;
        change.frames = {frameIndex};
        change.text = field;
        change.value = value;
        changeDataset(change);
    });
    connect(ui->graphicsView, &AnnotationGraphicsView::selectionChanged, this,
            [this] { refreshTextPanel(); });
    connect(labelPanel, &LabelPanel::hiddenClassesChanged, this, [this] { refreshShapes(); });
    connect(predictionStore, &PredictionStore::storeCleared, framePanel,
            &FrameListPanel::allFramesChanged);
    connect(predictionStore, &PredictionStore::storeRestored, framePanel,
            &FrameListPanel::allFramesChanged);

    setupPanelsMenu();
    setupAiCommands();
    setupFindCommands();
    setupLiveTracking();
    setupEasier();
    setupCurateCommands();
    setupExploreCommands();
    setupPaintCommands();
    setupShapeCommands();
    setupScoreCommands();
    setupTrainCommands();
    setupVersionCommands();
    setupServiceCommands();
    setupRemoteCommands();
    setupScreenCommands();
    setupSoundCommands();
    setupMediaCommands();
    setupSuggestCommands();
    setupReviewCommands();

    // After every action exists: registers icons and default shortcuts, then
    // applies the user's saved overrides.
    actionRegistry = new ActionRegistry(this);
    CodeActions codeActions;
    codeActions.undo = undoAction;
    codeActions.redo = redoAction;
    codeActions.selectTool = actionSelectTool;
    codeActions.playPause = actionPlayPause;
    codeActions.shortcuts = actionShortcuts;
    codeActions.selectAll = findChild<QAction *>(QStringLiteral("actionSelect_All"));
    codeActions.copy = findChild<QAction *>(QStringLiteral("actionCopy_Shapes"));
    codeActions.paste = findChild<QAction *>(QStringLiteral("actionPaste_Shapes"));
    codeActions.duplicate = findChild<QAction *>(QStringLiteral("actionDuplicate_Shapes"));
    codeActions.repeatPrevious = findChild<QAction *>(QStringLiteral("actionRepeat_Previous"));
    codeActions.deleteSelected = findChild<QAction *>(QStringLiteral("actionDelete_Selected"));
    codeActions.convertBoxPolygons = findChild<QAction *>(QStringLiteral("actionConvert_Box_Polygons"));
    for (int n = 1; n <= 9; ++n)
        codeActions.classKeys.append(findChild<QAction *>(QStringLiteral("actionUse_Class_%1").arg(n)));
    for (int n = 1; n <= 9; ++n)
        codeActions.imageClassKeys.append(findChild<QAction *>(QStringLiteral("actionImage_Class_%1").arg(n)));
    codeActions.nextUnannotated = findChild<QAction *>(QStringLiteral("actionNext_Unannotated"));
    codeActions.previousUnannotated = findChild<QAction *>(QStringLiteral("actionPrevious_Unannotated"));
    codeActions.nextKeyframe = findChild<QAction *>(QStringLiteral("actionNext_Keyframe"));
    codeActions.previousKeyframe = findChild<QAction *>(QStringLiteral("actionPrevious_Keyframe"));
    codeActions.crosshair = findChild<QAction *>(QStringLiteral("actionCrosshair"));
    codeActions.imageAdjust = findChild<QAction *>(QStringLiteral("actionImage_Adjustments"));
    codeActions.train = findChild<QAction *>(QStringLiteral("actionTrain_Model"));
    codeActions.ellipse = findChild<QAction *>(QStringLiteral("actionEllipse"));
    codeActions.brush = findChild<QAction *>(QStringLiteral("actionBrush"));
    codeActions.eraser = findChild<QAction *>(QStringLiteral("actionEraser"));
    codeActions.wand = findChild<QAction *>(QStringLiteral("actionWand"));
    for (const char *name : {"actionOutlines_Join", "actionOutlines_Cut", "actionOutlines_Fill", "actionOutlines_Simplify"})
        codeActions.outlines.append(findChild<QAction *>(QLatin1String(name)));
    for (const char *name : {"actionFind_Mistakes", "actionFind_Similar", "actionFollow_Shapes"})
        codeActions.curate.append(findChild<QAction *>(QLatin1String(name)));
    codeActions.compare = findChild<QAction *>(QStringLiteral("actionCompare_Model"));
    codeActions.writeDrafts = findChild<QAction *>(QStringLiteral("actionWrite_Drafts"));
    codeActions.nextDraft = findChild<QAction *>(QStringLiteral("actionNext_Draft"));
    codeActions.acceptDrafts = findChild<QAction *>(QStringLiteral("actionAccept_Drafts"));
    codeActions.discardDrafts = findChild<QAction *>(QStringLiteral("actionDiscard_Drafts"));
    codeActions.discardAllDrafts = findChild<QAction *>(QStringLiteral("actionDiscard_All_Drafts"));
    const auto more = [&](const char *name, const QString &category, const QList<QKeySequence> &keys, const QString &icon = QString()) {
        codeActions.more.append({findChild<QAction *>(QLatin1String(name)), category, keys, icon});
    };
    const QString toolKeys = tr("Tools"), editKeys = tr("Edit"), viewKeys = tr("View"), datasetKeys = tr("Dataset"), fileKeys = tr("File");
    more("actionScissors", toolKeys, {QKeySequence(Qt::Key_I)}, QStringLiteral("edge-line"));
    more("actionCut_Line", toolKeys, {QKeySequence(Qt::Key_X)}, QStringLiteral("cut-line"));
    more("actionSnap", toolKeys, {QKeySequence(Qt::Key_G)});
    more("actionOne_Each", toolKeys, {});
    more("actionFill_Fields", toolKeys, {QKeySequence(Qt::Key_T)});
    more("actionOutlines_Curve", editKeys, {});
    more("actionOutlines_Straight", editKeys, {});
    more("actionOutlines_Polygon", editKeys, {});
    more("actionGroup", editKeys, {QKeySequence(Qt::CTRL | Qt::Key_G)});
    more("actionUngroup", editKeys, {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G)});
    more("actionSelect_Group", editKeys, {});
    more("actionLink", editKeys, {QKeySequence(Qt::CTRL | Qt::Key_L)});
    more("actionUnlink", editKeys, {});
    more("actionTo_Front", editKeys, {QKeySequence(Qt::CTRL | Qt::Key_BracketRight)});
    more("actionTo_Back", editKeys, {QKeySequence(Qt::CTRL | Qt::Key_BracketLeft)});
    more("actionPartly_Hidden", editKeys, {QKeySequence(Qt::Key_Q)});
    more("actionTruncated", editKeys, {QKeySequence(Qt::SHIFT | Qt::Key_Q)});
    more("actionCopy_Ahead", editKeys, {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_V)});
    more("actionTurn_Right", viewKeys, {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Right)});
    more("actionTurn_Left", viewKeys, {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Left)});
    more("actionTurn_By", viewKeys, {});
    more("actionTurn_Upright", viewKeys, {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Up)});
    more("actionFind_Command", tr("Help"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P)});
    more("actionFirst_Steps", tr("Help"), {});
    more("actionExplore", datasetKeys, {QKeySequence(Qt::CTRL | Qt::Key_F)});
    more("actionDataset_Map", datasetKeys, {});
    more("actionStatistics", datasetKeys, {});
    more("actionCheck_Quality", datasetKeys, {});
    more("actionCheck_Quality_AI", datasetKeys, {});
    more("actionTrain_Detector", tr("AI"), {});
    more("actionClassify_Images", tr("AI"), {});
    more("actionPublic_Datasets", fileKeys, {});
    more("actionAI_Find", tr("AI"), {});
    more("actionAI_Services", tr("AI"), {});
    more("actionMake_Images", tr("AI"), {});
    more("actionImages_Stay_Here", datasetKeys, {});
    more("actionScreens", datasetKeys, {});
    more("actionRecordings", fileKeys, {});
    more("actionVideo_Sound", fileKeys, {});
    more("actionSpeech_Server", tr("AI"), {});
    more("actionVersions", datasetKeys, {});
    more("actionMerge_Datasets", datasetKeys, {});
    more("actionImage_History", editKeys, {QKeySequence(Qt::CTRL | Qt::Key_H)});
    more("actionScores", datasetKeys, {});
    more("actionCompare_Labels", datasetKeys, {});
    more("actionFind_Alike", tr("AI"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F)});
    more("actionLeave_Out", datasetKeys, {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_X)});
    registerMainWindowActions(actionRegistry, ui, codeActions);
    // What a command does is said in the menus too.
    const std::function<void(const QList<QAction *> &)> explain = [&explain](const QList<QAction *> &actions) {
        for (const QAction *action : actions) {
            if (QMenu *menu = action->menu()) {
                menu->setToolTipsVisible(true);
                explain(menu->actions());
            }
        }
    };
    explain(menuBar()->actions());

    // The empty canvas offers the ways to start, until something is open.
    welcomeOverlay = new WelcomeOverlay(ui->graphicsView,
                                        {ui->actionOpen_Folder, ui->actionOpen_Video,
                                         ui->actionOpen_Project, ui->actionImport_Dataset});
    updateWelcomeOverlay();

    // ---- unsaved-changes tracking ------------------------------------------
    //
    // The undo stack already knows whether anything has changed since the last
    // save, so the dirty flag is derived from it rather than tracked separately.
    connect(annotations->undoStack(), &QUndoStack::cleanChanged,
            this, &PicAnnotate::onUndoCleanChanged);

    autoSavePool = new QThreadPool(this);
    autoSavePool->setMaxThreadCount(1);
    copyPool = new QThreadPool(this);
    copyPool->setMaxThreadCount(1);
    autoSaveTimer->setSingleShot(false);
    connect(autoSaveTimer, &QTimer::timeout, this, &PicAnnotate::onAutoSaveTimeout);

    // How many images a video has is only certain once it has been read through.
    exactFramesTimer = new QTimer(this);
    exactFramesTimer->setInterval(500);
    connect(exactFramesTimer, &QTimer::timeout, this, [this] {
        const int before = project.frameCount();
        if (!project.takeExactFrameCount())
            return;
        exactFramesTimer->stop();
        if (project.frameCount() == before)
            return;
        framePanel->resetSource();
        frameNavigator->setFrameCount(project.frameCount());
        scheduleTimelineMarkers();
        refreshMediaPanel();
        displayCurrentFrame();
    });

    // The action and the Preferences checkbox are two views of one setting, so
    // both go through applyAutoSaveSettings(). Set the initial check state with
    // signals blocked: connectSlotsByName() has already run, and letting the
    // toggle fire here would write the setting back before it has been read.
    {
        QSignalBlocker blocker(ui->actionAuto_Save);
        ui->actionAuto_Save->setChecked(AppSettings::autoSaveEnabled());
    }
    applyAutoSaveSettings();

    groupAiMenu();
    applyDisplaySettings();
    applyDetectorSettings();
    updateDrawToolsForLabel(labelPanel->currentLabelId());
    updateWindowModifiedState();

    // Snapshot the arrangement built above before any saved state is applied, so
    // Reset Layout always has a known-good target.
    defaultLayoutState = saveState();
    defaultLayoutGeometry = saveGeometry();
    if (AppSettings::restoreLayoutOnStart())
        restoreLayout();
    else
        setWindowState(windowState() | Qt::WindowMaximized);

    Theme::applyWindowChrome(this);
}

void PicAnnotate::setMcpHost(McpHost *host)
{
    mcpHost = host;

    auto *action = new QAction(tr("Agents (MCP)..."), this);
    action->setObjectName(QStringLiteral("actionAgents"));
    action->setToolTip(tr("Let AI agents such as Claude use PicAnnotate"));
    ui->menuAI->addAction(action);
    groupAiMenu();
    connect(action, &QAction::triggered, this, [this] {
        AgentsDialog dialog(mcpHost, this);
        dialog.exec();
    });

    // Someone at the window should always see that an agent is at work.
    agentStatus = new QLabel(this);
    agentStatus->setStyleSheet(QStringLiteral("color: #12A594; padding: 0 8px;"));
    statusBar()->addPermanentWidget(agentStatus);
    auto *quiet = new QTimer(this);
    quiet->setSingleShot(true);
    quiet->setInterval(6000);
    const auto showIdle = [this] {
        agentStatus->setVisible(mcpHost->isOn());
        agentStatus->setText(tr("Agents: on"));
    };
    connect(quiet, &QTimer::timeout, this, showIdle);
    connect(host, &McpHost::changed, this, showIdle);
    connect(host, &McpHost::activity, this, [this, quiet](const QString &client, const QString &what) {
        agentStatus->setVisible(true);
        agentStatus->setText(QStringLiteral("%1: %2").arg(client, what));
        quiet->start();
    });
    showIdle();
}

PicAnnotate::~PicAnnotate()
{
    // The project and the other members go before the panels and the canvas, which still
    // report as they go: a selection that ends, for one. Nothing may call back into a
    // window that is half gone.
    const QList<QObject *> children = findChildren<QObject *>();
    for (QObject *child : children)
        child->disconnect(this);
    // It has the canvas of this window.
    delete screenWindow;
    // It listens to the undo stack, which says that it is empty when it goes.
    delete editHistory;
    editHistory = nullptr;
    // An autosave still writing must finish before the window goes away.
    if (autoSavePool)
        autoSavePool->waitForDone();
    if (copyPool)
        copyPool->waitForDone();
    delete ui;
}

void PicAnnotate::setupDocks()
{
    // The canvas expands without limit, so without a floor on the side panels
    // QMainWindow squeezes the dock column down to almost nothing. Conversely the
    // panels must be allowed to get short, or the sum of their minimum heights
    // pushes the window's minimum past the screen height.
    constexpr int kPanelMinWidth = 230;
    for (QWidget *panel : {static_cast<QWidget *>(labelPanel),
                           static_cast<QWidget *>(trackPanel),
                           static_cast<QWidget *>(predictionPanel),
                           static_cast<QWidget *>(shapeTable),
                           static_cast<QWidget *>(framePanel)}) {
        panel->setMinimumWidth(kPanelMinWidth);
    }
    shapeTable->setMinimumHeight(60);
    framePanel->setMinimumHeight(60);
    ui->graphicsView->setMinimumSize(320, 240);

    labelDock = new QDockWidget(QStringLiteral("Labels"), this);
    labelDock->setObjectName(QStringLiteral("dockLabels"));
    labelDock->setWidget(labelPanel);

    trackDock = new QDockWidget(QStringLiteral("Tracking"), this);
    trackDock->setObjectName(QStringLiteral("dockTracking"));
    trackDock->setWidget(trackPanel);

    textDock = new QDockWidget(QStringLiteral("Text"), this);
    textDock->setObjectName(QStringLiteral("dockText"));
    textDock->setWidget(scrollableDockContent(textPanel, textDock));

    imageClassPanel = new ImageClassPanel(this);
    imageClassDock = new QDockWidget(QStringLiteral("Image Classes"), this);
    imageClassDock->setObjectName(QStringLiteral("dockImageClasses"));
    imageClassDock->setWidget(scrollableDockContent(imageClassPanel, imageClassDock));

    mediaPanel = new MediaPanel(this);
    mediaDock = new QDockWidget(QStringLiteral("Clips"), this);
    mediaDock->setObjectName(QStringLiteral("dockClips"));
    mediaDock->setWidget(scrollableDockContent(mediaPanel, mediaDock));

    predictionDock = new QDockWidget(QStringLiteral("Predictions"), this);
    predictionDock->setObjectName(QStringLiteral("dockPredictions"));
    predictionDock->setWidget(scrollableDockContent(predictionPanel, predictionDock));

    navigatorDock = new QDockWidget(QStringLiteral("Navigator"), this);
    navigatorDock->setObjectName(QStringLiteral("dockNavigator"));
    navigatorDock->setWidget(frameNavigator);
    navigatorDock->setFeatures(QDockWidget::NoDockWidgetFeatures);
    navigatorDock->setTitleBarWidget(new QWidget(navigatorDock));

    // The frame navigator spans the full width, so it is added first and claims
    // the whole bottom edge rather than sitting beside the side panels.
    addDockWidget(Qt::BottomDockWidgetArea, navigatorDock);

    // Stack the right-hand panels top to bottom. splitDockWidget is what fixes
    // the old layout: every side panel is now owned by the dock manager instead
    // of two of them competing with the canvas for the central widget's space.
    addDockWidget(Qt::RightDockWidgetArea, labelDock);
    splitDockWidget(labelDock, ui->dockAnnotations, Qt::Vertical);
    splitDockWidget(ui->dockAnnotations, ui->dockFiles, Qt::Vertical);

    // Frames, Tracking and Predictions are rarely needed at once, so they share
    // one slot. Frames stays on top: it is what a new user needs first.
    tabifyDockWidget(ui->dockFiles, trackDock);
    tabifyDockWidget(trackDock, predictionDock);
    // Captions and Q&A are about the image the shapes are on, so Text shares
    // the Shapes slot.
    tabifyDockWidget(ui->dockAnnotations, textDock);
    // So are the classes of the whole image. A slot of their own, or tabs on the
    // Labels slot, would not leave enough height on a laptop's screen.
    tabifyDockWidget(textDock, imageClassDock);
    tabifyDockWidget(imageClassDock, mediaDock);
    ui->dockAnnotations->raise();
    ui->dockFiles->raise();

    // resizeDocks() is only honoured once the window has been laid out, so the
    // initial panel sizes are applied after the event loop starts rather than
    // here, where the call is silently ignored.
    QTimer::singleShot(0, this, [this] {
        resizeDocks({labelDock, ui->dockAnnotations, ui->dockFiles},
                    {160, 220, 300}, Qt::Vertical);
        resizeDocks({labelDock}, {300}, Qt::Horizontal);
    });
}

void PicAnnotate::setupPanelsMenu()
{
    // Each dock contributes its own show/hide action, so a panel closed by
    // accident can always be brought back.
    for (QDockWidget *dock : {labelDock, imageClassDock, ui->dockAnnotations, textDock, mediaDock, ui->dockFiles,
                              trackDock, predictionDock}) {
        ui->menuPanels->addAction(dock->toggleViewAction());
    }

    ui->menuPanels->addSeparator();
    ui->menuPanels->addAction(ui->toolBarFile->toggleViewAction());
    ui->menuPanels->addAction(ui->toolBarTools->toggleViewAction());
}

void PicAnnotate::saveLayout()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("MainWindow"));
    settings.setValue(QStringLiteral("geometry"), saveGeometry());
    settings.setValue(QStringLiteral("state"), saveState());
    settings.endGroup();
}

void PicAnnotate::restoreLayout()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("MainWindow"));
    const QByteArray geometry = settings.value(QStringLiteral("geometry")).toByteArray();
    const QByteArray state = settings.value(QStringLiteral("state")).toByteArray();
    settings.endGroup();

    if (geometry.isEmpty()) {
        // First run: start maximised instead of trusting the designer's size,
        // which is not guaranteed to fit the panels on a small display. Set the
        // state rather than calling showMaximized(), since main() shows us.
        setWindowState(windowState() | Qt::WindowMaximized);
        return;
    }

    restoreGeometry(geometry);
    if (state.isEmpty())
        return;

    // A layout saved before a panel existed says nothing about it, and Qt does
    // not cope with a tab it finds no word about. So such a panel is taken out
    // while the layout is restored and put in its place afterwards. The names are
    // in the state as big-endian UTF-16.
    const auto isKnown = [&state](const QDockWidget *dock) {
        QByteArray name;
        for (const QChar c : dock->objectName()) {
            name.append(char(c.unicode() >> 8));
            name.append(char(c.unicode() & 0xff));
        }
        return state.contains(name);
    };
    QList<QDockWidget *> added;
    for (QDockWidget *dock : {imageClassDock, mediaDock}) {
        if (!isKnown(dock)) {
            removeDockWidget(dock);
            added << dock;
        }
    }
    restoreState(state);
    for (QDockWidget *dock : std::as_const(added)) {
        addDockWidget(Qt::RightDockWidgetArea, dock);
        tabifyDockWidget(textDock, dock);
        dock->show();
        ui->dockAnnotations->raise();
    }
}

void PicAnnotate::closeEvent(QCloseEvent *event)
{
    if (soundWindow && !soundWindow->close()) {
        event->ignore();
        return;
    }
    if (textWindow && !textWindow->close()) {
        event->ignore();
        return;
    }
    if (!confirmDiscardChanges()) {
        event->ignore();
        return;
    }

    // The copy of what was saved just now, while there is still a connection.
    if (copyPool->activeThreadCount() > 0) {
        statusBar()->showMessage(tr("Saving the project's copy ..."));
        statusBar()->repaint();
        copyPool->waitForDone(15000);
    }

    saveLayout();
    QMainWindow::closeEvent(event);
}

// ---------------------------------------------------------------------------
// Saving and unsaved-changes tracking
// ---------------------------------------------------------------------------

bool PicAnnotate::hasUnsavedChanges() const
{
    if (!project.hasSource())
        return false;
    return unsavedOutsideUndo || !annotations->undoStack()->isClean() || hasUnsavedPredictions();
}

bool PicAnnotate::hasUnsavedPredictions() const
{
    return predictionStore->isModified() && AppSettings::keepPredictions();
}

ProjectSnapshot PicAnnotate::snapshotFor(const QString &filePath) const
{
    ProjectSnapshot snapshot = project.snapshot(filePath);
    if (AppSettings::keepPredictions())
        snapshot.predictions = predictionStore->everything();
    return snapshot;
}

bool PicAnnotate::saveProjectTo(const QString &filePath)
{
    textPanel->commitPending();
    // An autosave finishing after this save would put the recovery copy back.
    autoSavePool->waitForDone();

    QString error;
    if (!Project::writeSnapshot(snapshotFor(filePath), filePath, &error)) {
        QMessageBox::warning(this, "Save", error);
        return false;
    }

    // Resolved before the path changes: on a first save the recovery copy is the
    // one keyed by source path, and looking it up afterwards would point at the
    // new project location and orphan the file that actually exists.
    const QString staleAutoSave = autoSavePath();

    currentProjectPath = filePath;
    noteOpened(filePath);
    keptAsOpened = filePath;    // saved by hand: that is the state to go back to
    QString historyError;
    if (!editHistory->projectSaved(filePath, &historyError))
        statusBar()->showMessage(historyError, 10000);

    // The single place a save is recorded: the undo stack's clean marker moves
    // here, the recovery copies are no longer needed, and the title's modified
    // marker clears through cleanChanged().
    annotations->undoStack()->setClean();
    predictionStore->setSaved();
    unsavedOutsideUndo = false;

    if (!staleAutoSave.isEmpty() && QFileInfo::exists(staleAutoSave))
        QFile::remove(staleAutoSave);
    removeAutoSave();

    updateWindowModifiedState();
    keepSecondCopy(filePath);
    if (project.isVideoSource())
        videoList->refresh();
    return true;
}

bool PicAnnotate::promptForPathAndSave()
{
    const QString startPath = !currentProjectPath.isEmpty()                 ? currentProjectPath
                              : RemoteDisk::isRemote(project.sourcePath()) ? ownProjectPath()
                              : project.isVideoSource()                     ? VideoList::projectNameFor(project.sourcePath())
                                                                            : RecentPaths::dir(RecentPaths::Projects);
    const QString filePath = FileChooser::getSaveFileName(
        this, "Save Project", startPath, "PicAnnotate Project (*.json)");
    if (filePath.isEmpty())
        return false;
    RecentPaths::remember(RecentPaths::Projects, filePath);

    return saveProjectTo(filePath);
}

bool PicAnnotate::saveProjectOrPromptForPath()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, "Save", "Open a source first.");
        return false;
    }

    if (currentProjectPath.isEmpty())
        return promptForPathAndSave();
    return saveProjectTo(currentProjectPath);
}

bool PicAnnotate::confirmDiscardChanges()
{
    textPanel->commitPending();   // text still being typed is unsaved work too
    // So is what is answered on a labelling screen: closing it puts that into this project, while
    // this is still the one that is open.
    if (screenWindow)
        screenWindow->close();
    // And what the tracker has found, which is one step that ends when it does.
    if (trackController->isTracking())
        trackController->stop();
    liveTrack->stop();
    if (!hasUnsavedChanges())
        return true;

    const bool onlyPredictions = !unsavedOutsideUndo && annotations->undoStack()->isClean();
    const auto reply = QMessageBox::warning(
        this, onlyPredictions ? tr("Unsaved Predictions") : tr("Unsaved Annotations"),
        onlyPredictions ? tr("What the model found has not been saved with the project.\n\nSave it before continuing?")
                        : tr("This project has annotations that have not been saved.\n\n"
                             "Save them before continuing?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
        QMessageBox::Save);

    switch (reply) {
    case QMessageBox::Save:
        // A save that fails must not be treated as a discard, so the caller is
        // told to abort rather than losing the work it was about to replace.
        return saveProjectOrPromptForPath();
    case QMessageBox::Discard:
        return true;
    default:
        return false;
    }
}

void PicAnnotate::onUndoCleanChanged(bool clean)
{
    Q_UNUSED(clean);
    updateWindowModifiedState();
}

void PicAnnotate::updateWindowModifiedState()
{
    // The [*] placeholder is what setWindowModified() replaces, so it has to
    // survive into whatever title is built here.
    if (currentProjectPath.isEmpty()) {
        setWindowTitle(tr("PicAnnotate[*]"));
    } else {
        setWindowTitle(tr("%1[*] - PicAnnotate")
                           .arg(QFileInfo(currentProjectPath).fileName()));
    }
    setWindowModified(hasUnsavedChanges());
}

// ---------------------------------------------------------------------------
// Autosave
// ---------------------------------------------------------------------------

void PicAnnotate::applyAutoSaveSettings()
{
    const bool enabled = AppSettings::autoSaveEnabled();
    ui->actionAuto_Save->setChecked(enabled);

    if (!enabled) {
        autoSaveTimer->stop();
        return;
    }

    autoSaveTimer->setInterval(AppSettings::autoSaveIntervalMinutes() * 60 * 1000);
    autoSaveTimer->start();
}

QString PicAnnotate::autoSavePath() const
{
    if (!project.hasSource())
        return QString();

    // Beside the project file once there is one: a recovery copy is easiest to
    // reason about when it sits next to what it is recovering. Not on another computer:
    // it is for the moment when something breaks, and that may be the connection.
    if (!currentProjectPath.isEmpty() && !RemoteDisk::isRemote(currentProjectPath))
        return currentProjectPath + QStringLiteral(".autosave.json");

    // Otherwise keyed by the source path, which is the only stable identity an
    // unsaved project has. The path itself is also stored inside the JSON, so a
    // recovered file still knows what it belongs to.
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                        + QStringLiteral("/autosave");
    const QString key = QString::fromLatin1(
        QCryptographicHash::hash((RemoteDisk::isRemote(currentProjectPath) ? currentProjectPath : project.sourcePath()).toUtf8(), QCryptographicHash::Sha1).toHex());
    return dir + QLatin1Char('/') + key + QStringLiteral(".json");
}

void PicAnnotate::onAutoSaveTimeout()
{
    if (!project.hasSource() || !hasUnsavedChanges())
        return;

    // A tracking run writes a keyframe per frame; saving mid-run stalls it and the
    // next tick would only save the same work again. A model that goes through all
    // images is another matter: hours of it would be lost, and nothing waits for it.
    if (runInProgress && !autoAnnotator->isRunning())
        return;

    // A project with a place of its own is saved there. What was never saved gets a recovery
    // copy, and so does a project on another computer: the connection may be what breaks.
    const bool inPlace = !currentProjectPath.isEmpty() && !RemoteDisk::isRemote(currentProjectPath);
    const QString path = inPlace ? currentProjectPath : autoSavePath();
    if (path.isEmpty())
        return;

    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return;

    // Deliberately not saveProjectTo(): that waits, and speaks up with a window.
    //
    // The snapshot is taken here and written on a worker thread, so a large
    // project does not freeze the window every few minutes. One at a time: a
    // tick that finds the previous autosave still writing skips.
    if (autoSaveRunning)
        return;
    saveBeside(path, inPlace, false);
}

void PicAnnotate::saveBeside(const QString &path, bool inPlace, bool byHand)
{
    autoSaveRunning = true;
    const ProjectSnapshot snapshot = snapshotFor(path);
    const int step = annotations->undoStack()->index();
    if (inPlace) {
        // Whatever changes from now on is not in the file that is being written.
        unsavedOutsideUndo = false;
        predictionStore->setSaved();
    }
    const bool keep = inPlace && !byHand && keptAsOpened != path;
    keptAsOpened = inPlace ? path : keptAsOpened;
    QPointer<PicAnnotate> self(this);
    autoSavePool->start([snapshot, path, self, inPlace, keep, step, byHand] {
        QString error;
        if (keep) {
            const QString opened = path + QStringLiteral(".as-opened.json");
            QFile::remove(opened);
            QFile::copy(path, opened);
        }
        const bool ok = Project::writeSnapshot(snapshot, path, &error);
        QMetaObject::invokeMethod(qApp, [self, ok, error, inPlace, path, step, byHand] {
            if (!self)
                return;
            self->autoSaveRunning = false;
            if (inPlace && self->currentProjectPath == path)
                self->autoSaved(ok, step);
            if (ok)
                self->statusBar()->showMessage(byHand ? tr("Saved.") : inPlace ? tr("Saved by itself.") : tr("Autosaved a recovery copy."), 3000);
            else if (byHand)
                QMessageBox::warning(self, tr("Save"), error);
            else
                self->statusBar()->showMessage(tr("Autosave failed: %1").arg(error), 5000);
        });
    });
}

void PicAnnotate::autoSaved(bool ok, int step)
{
    if (!ok) {
        unsavedOutsideUndo = true;
    } else {
        QString error;
        editHistory->projectSaved(currentProjectPath, &error);
        // Edited meanwhile: then the next one has to save again.
        if (annotations->undoStack()->index() == step)
            annotations->undoStack()->setClean();
        keepSecondCopy(currentProjectPath);
    }
    updateWindowModifiedState();
}

void PicAnnotate::removeAutoSave()
{
    const QString path = autoSavePath();
    if (!path.isEmpty() && QFileInfo::exists(path))
        QFile::remove(path);
}

void PicAnnotate::offerRecoveryAfterOpen()
{
    const QString path = autoSavePath();
    if (path.isEmpty())
        return;

    const QFileInfo recovery(path);
    if (!recovery.exists())
        return;

    // Only worth offering if it is newer than the file just opened; an older
    // recovery copy has already been superseded by an explicit save.
    // The clock of another computer says nothing about that; every save removes the recovery
    // copy, so one that is there is asked about.
    if (!currentProjectPath.isEmpty() && !RemoteDisk::isRemote(currentProjectPath)) {
        const QFileInfo opened(currentProjectPath);
        if (opened.exists() && recovery.lastModified() <= opened.lastModified()) {
            QFile::remove(path);
            return;
        }
    }

    const auto reply = QMessageBox::question(
        this, "Recover Annotations",
        QString("A recovery copy from %1 was found for this source.\n\n"
                "Load it? Choosing No deletes it and keeps what was just opened.")
            .arg(recovery.lastModified().toString(Qt::TextDate)),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);

    if (reply != QMessageBox::Yes) {
        QFile::remove(path);
        return;
    }

    const ProjectLoadResult recovered = project.loadProject(path);
    if (!recovered.ok) {
        QMessageBox::warning(this, "Recover Annotations", recovered.error);
        return;
    }

    onSourceOpened(recovered.predictions);
    // Recovered work is not in the project file yet. onSourceOpened() has just
    // cleared the undo history, so the flag is what keeps the prompt honest.
    unsavedOutsideUndo = true;
    updateWindowModifiedState();
    statusBar()->showMessage(tr("Recovered annotations from the autosave copy."), 5000);
}


bool PicAnnotate::waitForFrame()
{
    // Meanwhile the image that is shown stays the current one, so nothing lands on another.
    const bool waiting = waitedFrame.exchange(project.currentIndex()) >= 0;
    project.goToFrame(std::clamp(shownFrame, 0, std::max(0, project.frameCount() - 1)));
    if (waiting)
        return false;   // the slider has moved on since
    bool ready = false;
    ProgressRunner::run(this, tr("Video"), tr("Finding the exact images of this video: %1 of %2"), [&](const ProgressRunner::Progress &progress) {
        for (int frame = waitedFrame; frame >= 0; frame = waitedFrame) {
            ready = project.isFrameReady(frame);
            if (ready || !progress(project.framesRead(), frame + 2))
                break;
            QThread::msleep(20);
        }
    });
    const int wanted = waitedFrame.exchange(-1);
    if (ready && wanted >= 0)
        project.goToFrame(wanted);
    return true;
}

void PicAnnotate::displayCurrentFrame()
{
    if (!project.isFrameReady(project.currentIndex())) {
        if (!waitForFrame())
            return;
    } else if (project.currentIndex() != shownFrame) {
        waitedFrame = -1;   // somebody went elsewhere meanwhile
    }
    if (shownFrame != project.currentIndex()) {
        // What is still being typed belongs to the image that was shown until now.
        imageClassPanel->commitPending();
        fieldsPanel->commitPending();
        ui->graphicsView->cancelDrawing();   // and so does what is half drawn
        shownFrame = project.currentIndex();
    }
    // One on another computer may be a while on its way: the window goes on, and shows it then.
    bool coming = false;
    const QString away = project.framePath(project.currentIndex());
    const QImage frame = RemoteDisk::isRemote(away) ? project.frameCache().frameSoon(project.currentIndex(), 1500, &coming) : project.currentFrame();
    showImageIsComing(coming ? away : QString());
    ui->graphicsView->setImage(frame);
    statusInfo->setImageSize(frame.size());
    framePanel->setCurrentFrame(project.currentIndex());
    // Decode the frames likely to be wanted next while the user looks at this one.
    project.prefetchAround(project.currentIndex());
    frameNavigator->setCurrentFrame(project.currentIndex());
    refreshShapes();
    updateFrameDoneAction();
    showDraftsWaiting();
    mediaPanel->setCurrentFrame(project.currentIndex());

    // SAM's embedding belongs to one frame, so moving the playhead invalidates
    // it and starts encoding the new one.
    ui->graphicsView->clearSamPrompt();
    if (!coming)
        samController->onCurrentFrameChanged();
}

void PicAnnotate::refreshShapes()
{
    // The resolved view: shapes drawn on this frame plus every track that is
    // live here, interpolated included. Indices below match what the view shows,
    // which is what the edit handlers address.
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    ui->graphicsView->setShapes(shapes, project.labelSchema());
    const QSet<int> hidden = hiddenIndicesFor(shapes);
    ui->graphicsView->setHiddenShapeIndices(hidden);
    statusInfo->setShapeCount(shapes.size());

    shapeTable->setShapes(shapes, project.labelSchema(), hidden);
    shapeTable->setSelectedRows(ui->graphicsView->selectedShapeIndices());
    refreshTextPanel();
    refreshImageClassPanel();
    refreshFieldsPanel();

    refreshTrackPanel();
    refreshPredictions();
    refreshLinks();
}

void PicAnnotate::refreshTrackPanel()
{
    trackPanel->refresh(&project.tracks(), &project.labelSchema(), project.currentIndex());
}

void PicAnnotate::refreshPredictions()
{
    const int frameIndex = project.currentIndex();
    predictionPanel->setCurrentFrame(frameIndex);
    predictionPanel->refresh();

    QVector<Prediction> shown = frameIndex >= 0 ? predictionStore->visiblePredictions(frameIndex) : QVector<Prediction>();
    const bool suggested = frameIndex >= 0 && frameIndex == suggestionFrame;
    if (suggested)
        shown.append(suggestion);
    ui->graphicsView->setPredictions(shown, project.labelSchema());
    if (suggested)
        ui->graphicsView->setHighlightedPrediction(suggestion.id);
}

void PicAnnotate::onFrameAnnotationsChanged(int frameIndex)
{
    framePanel->frameChanged(frameIndex);
    scheduleTimelineMarkers();

    // Undo can target a frame the user has navigated away from; only redraw when
    // the change touches what is on screen.
    if (frameIndex == project.currentIndex()) {
        refreshShapes();
        updateFrameDoneAction();
    }
}

QString PicAnnotate::hideKey(const AnnoShape &shape)
{
    return shape.trackId() >= 0 ? QStringLiteral("track:%1").arg(shape.trackId()) : shape.id();
}

QSet<int> PicAnnotate::hiddenIndicesFor(const QVector<AnnoShape> &shapes) const
{
    const QSet<int> hiddenClasses = labelPanel->hiddenClassIds();
    QSet<int> hidden;
    for (int i = 0; i < shapes.size(); ++i) {
        const AnnoShape &shape = shapes.at(i);
        if (hiddenShapeKeys.contains(hideKey(shape)) || hiddenClasses.contains(shape.labelId()))
            hidden.insert(i);
    }
    return hidden;
}

void PicAnnotate::onShapeVisibilityToggled(int shapeIndex)
{
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    if (shapeIndex < 0 || shapeIndex >= shapes.size())
        return;
    const QString key = hideKey(shapes.at(shapeIndex));
    if (hiddenShapeKeys.contains(key))
        hiddenShapeKeys.remove(key);
    else
        hiddenShapeKeys.insert(key);
    refreshShapes();
}

void PicAnnotate::refreshTextPanel()
{
    textPanel->setEnabled(project.hasSource());
    if (!project.hasSource()) {
        textPanel->clear();
        return;
    }
    const int frameIndex = project.currentIndex();
    textPanel->setImageTexts(frameIndex, std::as_const(project).annotationsAt(frameIndex).texts());

    const QVector<int> selected = ui->graphicsView->selectedShapeIndices();
    const QVector<AnnoShape> shapes = project.resolvedShapes(frameIndex);
    if (selected.size() == 1 && selected.first() < shapes.size())
        textPanel->setShapeText(true, shapes.at(selected.first()).text(), frameIndex,
                                shapes.at(selected.first()).id());
    else
        textPanel->setShapeText(false, ShapeText());
}

void PicAnnotate::onImageTextsEdited(int frameIndex, const QVector<ImageText> &texts)
{
    // The frame the text was typed on, which need not be the current one.
    if (!project.hasSource() || frameIndex < 0 || frameIndex >= project.frameCount())
        return;
    FrameAnnotations updated = std::as_const(project).annotationsAt(frameIndex);
    if (updated.texts() == texts)
        return;
    updated.setTexts(texts);
    if (updated.status() == ReviewStatus::Unlabeled && updated.hasContent())
        updated.setStatus(ReviewStatus::InProgress);
    annotations->setFrameAnnotations(frameIndex, updated, tr("Edit image text"));
}

void PicAnnotate::refreshImageClassPanel()
{
    const int frameIndex = project.currentIndex();
    imageClassPanel->setContents(project.hasSource(), std::as_const(project).imageClasses(),
                          frameIndex >= 0 ? std::as_const(project).annotationsAt(frameIndex).imageClasses()
                                          : QVector<int>());
    imageClassPanel->setSorting(frameIndex, std::as_const(project).annotationsAt(frameIndex), knownTags());
}

void PicAnnotate::toggleImageClass(int classId)
{
    const int frameIndex = project.currentIndex();
    const ImageClassSet &classes = std::as_const(project).imageClasses();
    const LabelClass *one = classes.schema.findClass(classId);
    if (!project.hasSource() || frameIndex < 0 || !one)
        return;
    FrameAnnotations updated = std::as_const(project).annotationsAt(frameIndex);
    QVector<int> chosen = updated.imageClasses();
    if (chosen.contains(classId))
        chosen.removeAll(classId);
    else if (classes.onlyOne)
        chosen = {classId};
    else
        chosen.append(classId);
    updated.setImageClasses(chosen);
    if (updated.status() == ReviewStatus::Unlabeled && updated.hasContent())
        updated.setStatus(ReviewStatus::InProgress);
    annotations->setFrameAnnotations(frameIndex, updated, tr("Image class %1").arg(one->name));
}

void PicAnnotate::onImageClassesEdited(const ImageClassSet &classes, int removed, const QString &undoText)
{
    const ProjectAnnotationState before = project.annotationState();
    ProjectAnnotationState after = before;
    after.imageClasses = classes;
    int reduced = 0;
    for (auto it = after.frames.begin(); it != after.frames.end(); ++it) {
        QVector<int> chosen = it->imageClasses();
        chosen.removeAll(removed);
        // Allowing only one keeps an image's first.
        if (classes.onlyOne && chosen.size() > 1) {
            chosen.resize(1);
            ++reduced;
        }
        if (chosen != it->imageClasses())
            it->setImageClasses(chosen);
    }
    project.restoreAnnotationState(after);
    annotations->recordProjectStateChange(before, after, undoText);
    refreshImageClassPanel();
    framePanel->refreshClasses();
    framePanel->allFramesChanged();
    if (reduced > 0) {
        statusBar()->showMessage(tr("%n image(s) had several classes and kept the first. Undo brings the "
                                    "others back.", "", reduced), 8000);
    }
}

void PicAnnotate::onShapeTextEdited(int frameIndex, const QString &shapeId, const ShapeText &text)
{
    if (!project.hasSource() || frameIndex < 0 || frameIndex >= project.frameCount())
        return;
    // Found by id: the selection may already be on another shape or frame.
    const QVector<AnnoShape> shapes = project.resolvedShapes(frameIndex);
    int index = -1;
    for (int i = 0; i < shapes.size() && index < 0; ++i) {
        if (shapes.at(i).id() == shapeId)
            index = i;
    }
    if (index < 0 || shapes.at(index).text() == text)
        return;
    AnnoShape updated = shapes.at(index);
    updated.setText(text);
    const QVector<int> selected = ui->graphicsView->selectedShapeIndices();
    annotations->editShape(frameIndex, index, updated, tr("Edit shape text"));
    if (frameIndex == project.currentIndex())
        ui->graphicsView->selectShapes(selected);
}

void PicAnnotate::onShapeLockToggled(int shapeIndex)
{
    const int frameIndex = project.currentIndex();
    const QVector<AnnoShape> shapes = project.resolvedShapes(frameIndex);
    if (shapeIndex < 0 || shapeIndex >= shapes.size())
        return;
    const AnnoShape &shape = shapes.at(shapeIndex);
    const bool lock = !shape.isLocked();

    // A track's shapes are one object across frames, so the track is locked.
    const ShapeTarget target = project.shapeTargetAt(frameIndex, shapeIndex);
    if (target.isTrackShape()) {
        annotations->setTrackLocked(target.trackId, lock);
        return;
    }
    AnnoShape updated = shape;
    updated.setLocked(lock);
    annotations->editShape(frameIndex, shapeIndex, updated,
                           lock ? QStringLiteral("Lock shape") : QStringLiteral("Unlock shape"));
}

void PicAnnotate::updateFrameDoneAction()
{
    const QSignalBlocker blocker(ui->actionMark_Frame_Done);
    const int frameIndex = project.currentIndex();
    ui->actionMark_Frame_Done->setEnabled(project.hasSource() && frameIndex >= 0);
    ui->actionMark_Frame_Done->setChecked(
        frameIndex >= 0
        && std::as_const(project).annotationsAt(frameIndex).isDone());

    const QSignalBlocker completeBlocker(ui->actionBoxes_Complete);
    ui->actionBoxes_Complete->setEnabled(project.hasSource() && frameIndex >= 0);
    ui->actionBoxes_Complete->setChecked(
        frameIndex >= 0 && std::as_const(project).annotationsAt(frameIndex).boxesComplete());
    ui->actionAll_Boxes_Complete->setEnabled(project.hasSource());
    if (leaveOutAction) {
        const QSignalBlocker leaveBlocker(leaveOutAction);
        leaveOutAction->setEnabled(project.hasSource() && frameIndex >= 0);
        leaveOutAction->setChecked(frameIndex >= 0 && std::as_const(project).annotationsAt(frameIndex).isLeftOut());
    }
    updateReviewBar();
}

void PicAnnotate::on_actionMark_Frame_Done_triggered(bool checked)
{
    const int frameIndex = project.currentIndex();
    if (!project.hasSource() || frameIndex < 0)
        return;

    textPanel->commitPending();   // a caption being typed decides what "done" covers
    FrameAnnotations updated = std::as_const(project).annotationsAt(frameIndex);
    updated.markDone(checked, !project.tracks().tracksOnFrame(frameIndex).isEmpty());
    annotations->setFrameAnnotations(frameIndex, updated,
                                     checked ? QStringLiteral("Mark frame done")
                                             : QStringLiteral("Mark frame not done"));
    if (checked && !updated.boxesComplete()) {
        statusBar()->showMessage(tr("Marked done for its text only. If none of your objects are on "
                                    "this image, also tick Annotate > Boxes Complete."),
                                 8000);
    }
}

void PicAnnotate::on_actionBoxes_Complete_triggered(bool checked)
{
    const int frameIndex = project.currentIndex();
    if (!project.hasSource() || frameIndex < 0)
        return;
    FrameAnnotations updated = std::as_const(project).annotationsAt(frameIndex);
    updated.setBoxesComplete(checked);
    annotations->setFrameAnnotations(frameIndex, updated,
                                     checked ? QStringLiteral("Mark boxes complete")
                                             : QStringLiteral("Mark boxes not complete"));
}

void PicAnnotate::on_actionAll_Boxes_Complete_triggered()
{
    if (!project.hasSource())
        return;
    const auto reply = QMessageBox::question(
        this, tr("Boxes Complete"),
        tr("Mark the boxes complete on every frame that has shapes?\n\nDo this only if no object "
           "of your classes is missing on them. A model trained on them learns that whatever has "
           "no shape is not there. One Undo takes it back."),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (reply != QMessageBox::Yes)
        return;
    const int marked = annotations->markAllBoxesComplete();
    updateFrameDoneAction();
    statusBar()->showMessage(marked > 0 ? tr("Marked %n frame(s) complete.", "", marked)
                                        : tr("Every frame with shapes was marked complete already."),
                             5000);
}

// Later exports repeat the split this one used, so it becomes part of the
// project, to be saved with it.
void PicAnnotate::keepDatasetSplit(const IoReport &report)
{
    if (!report.ok || !report.split || *report.split == project.datasetSplit())
        return;
    project.setDatasetSplit(*report.split);
    unsavedOutsideUndo = true;
    updateWindowModifiedState();
}

void PicAnnotate::onTracksChanged()
{
    // A track edit can change any frame it spans, so there is no cheap test for
    // whether the current frame was affected.
    refreshShapes();
    framePanel->allFramesChanged();
    scheduleTimelineMarkers();
}

void PicAnnotate::onSourceOpened(const ProjectPredictions &predictions)
{
    // Work still running against the previous source would land on this one:
    // frame N of a new folder is a different image.
    if (trackController->isTracking())
        trackController->stop();
    noteOpened(currentProjectPath.isEmpty() ? project.sourcePath() : currentProjectPath);
    keptAsOpened.clear();
    liveTrack->abort();
    autoAnnotator->abort();
    outlineRun->abort();
    autoTrackRun->abort();
    classProposer->stop();
    suggestRun->abort();
    if (suggestDialog)
        suggestDialog->close();
    mistakeRun->abort();
    scoreRun->abort();
    imageClassRun->abort();
    followRun->abort();
    similarImages->abort();
    clipController->cancel();
    samController->onSourceChanged();
    if (checkDialog)
        checkDialog->close();   // its images are those of the previous source
    draftWriter->stop();
    if (compareDialog)
        compareDialog->close();
    if (mistakesDialog)
        mistakesDialog->close();
    if (similarDialog)
        similarDialog->close();
    if (alikeDialog)
        alikeDialog->close();
    if (classifyDialog)
        classifyDialog->close();
    if (versionsDialog)
        versionsDialog->close();
    if (historyDialog)
        historyDialog->close();
    editHistory->openProject(currentProjectPath);
    if (aiFindDialog)
        aiFindDialog->close();
    if (screensDialog)
        screensDialog->close();
    if (screenWindow) {
        screenWindow->forget();   // an agent opens a source without the question that closes it
        screenWindow->close();
    }
    findRun->stop();
    takeProjectLock();
    if (detectorTrainWindow)
        detectorTrainWindow->close();   // a training goes on, and is found again
    if (explorer)
        explorer->close();
    vlmCheckRun->abort();
    rightLabels.clear();
    suggestionFrame = -1;

    hiddenShapeKeys.clear();
    clipboardFrame = -1;
    clipboardFromBefore = true;
    // What these panels show belongs to the previous source.
    textPanel->clear();
    imageClassPanel->clear();
    fieldsPanel->clear();
    shownFrame = -1;
    refreshMediaPanel();
    predictionPanel->clearStatus();
    trackPanel->setStatusText(tr("Idle"));
    framePanel->resetSource();
    exactFramesTimer->start();
    frameNavigator->setFrameCount(project.frameCount());
    scheduleTimelineMarkers();
    frameNavigator->setPlaybackFps(project.frameRate());
    labelPanel->showAllClasses();
    labelPanel->refresh();
    // History from the previous source would undo into annotations that no
    // longer have a frame to sit on.
    annotations->clearHistory();
    // Predictions are indexed by frame number, so keeping them across a source
    // change would paint the old video's boxes onto the new one.
    predictionStore->restore(predictions);
    ui->graphicsView->setActiveLabelId(labelPanel->currentLabelId());
    updateDrawToolsForLabel(labelPanel->currentLabelId());

    // clearHistory() above left the undo stack clean, so nothing is unsaved
    // until the user changes something.
    unsavedOutsideUndo = false;
    updateWindowModifiedState();
    updateWelcomeOverlay();

    displayCurrentFrame();
}

void PicAnnotate::updateWelcomeOverlay()
{
    if (welcomeOverlay)
        welcomeOverlay->setVisible(!project.hasSource());
}

void PicAnnotate::onCurrentLabelChanged(int labelId)
{
    ui->graphicsView->setActiveLabelId(labelId);
    updateDrawToolsForLabel(labelId);
}

void PicAnnotate::onRemoveClassRequested(int labelId)
{
    const LabelClass *label = project.labelSchema().findClass(labelId);
    if (!label)
        return;

    const AnnotationController::LabelUsage usage = annotations->labelUsage(labelId);

    // Deleting a class in use destroys annotation work, so say exactly how much
    // before doing it. An unused class just goes.
    if (usage.isUsed()) {
        QStringList parts;
        if (usage.frameShapes > 0) {
            parts << QString("%1 shape%2 on %3 frame%4")
                         .arg(usage.frameShapes)
                         .arg(usage.frameShapes == 1 ? "" : "s")
                         .arg(usage.frames)
                         .arg(usage.frames == 1 ? "" : "s");
        }
        if (usage.tracks > 0) {
            parts << QString("%1 track%2").arg(usage.tracks).arg(usage.tracks == 1 ? "" : "s");
        }

        const auto reply = QMessageBox::warning(
            this, "Remove Class",
            QString("\"%1\" is used by %2.\n\nRemoving the class deletes them as well. "
                    "This can be undone.")
                .arg(label->name, parts.join(" and ")),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (reply != QMessageBox::Yes)
            return;
    }

    annotations->removeLabelClass(labelId);
}

void PicAnnotate::onLabelSchemaChanged()
{
    // Reached on undo/redo too, so the panel is rebuilt from the schema rather
    // than assumed to already match it.
    labelPanel->refresh();
    ui->graphicsView->setActiveLabelId(labelPanel->currentLabelId());
    // An edited class may allow other shapes than before.
    updateDrawToolsForLabel(labelPanel->currentLabelId());
    refreshShapes();
    framePanel->refreshClasses();
    framePanel->allFramesChanged();
}

void PicAnnotate::setSourceActionsEnabled(bool enabled)
{
    // Opening or importing replaces the source a run is reading frames from.
    // Export reads the annotations on a worker thread, so it waits for runs
    // that write them.
    for (QAction *action : {ui->actionOpen_Project, ui->actionOpen_Folder, ui->actionOpen_Image,
                            ui->actionOpen_Video, ui->actionOpen_Annotation,
                            ui->actionImport_Dataset, ui->actionCreate_Dataset,
                            ui->actionExport_Dataset}) {
        action->setEnabled(enabled);
    }

    // SAM would re-encode every frame the run steps through, keeping the CPU busy
    // for nothing; it is switched off for the run and can be turned back on after.
    if (!enabled && ui->actionSAM_Segment->isChecked())
        actionSelectTool->setChecked(true);
    ui->actionSAM_Segment->setEnabled(enabled);
}

void PicAnnotate::setTrackingUiActive(bool active)
{
    runInProgress = active;
    setSourceActionsEnabled(!active);

    frameNavigator->setInteractionEnabled(!active);
    trackPanel->setTrackingActive(active);

    // The frame list and the step actions move the playhead too, and the tracker
    // assumes it advances one frame at a time.
    framePanel->setEnabled(!active);
    ui->actionNext_Frame->setEnabled(!active);
    ui->actionPrevious_Frame->setEnabled(!active);
}

void PicAnnotate::onTrackingStarted(int trackId)
{
    Q_UNUSED(trackId);
    setTrackingUiActive(true);
}

void PicAnnotate::onTrackingStopped()
{
    setTrackingUiActive(false);
}

void PicAnnotate::setModelRunUiActive(bool active)
{
    runInProgress = active;
    setSourceActionsEnabled(!active);

    // A batch run drives the decoder frame by frame, so anything that also moves
    // the playhead has to stand down — same contract as a tracking run.
    frameNavigator->setInteractionEnabled(!active);
    framePanel->setEnabled(!active);
    ui->actionNext_Frame->setEnabled(!active);
    ui->actionPrevious_Frame->setEnabled(!active);
    ui->actionDetect_On_Frame->setEnabled(!active);
    ui->actionDetect_On_All_Frames->setEnabled(!active);
    trackPanel->setTrackingActive(active);
}

void PicAnnotate::onRunModelOnFrameRequested()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, "Run Model", "Open a source first.");
        return;
    }

    runModelOn({project.currentIndex()});
}

void PicAnnotate::prepareModelRun()
{
    const ModelTask task = predictionPanel->selectedTask();
    autoAnnotator->setTask(task);
    autoAnnotator->setMakesOutlines(predictionPanel->wantsOutlines());
    if (task == ModelTask::TextDetection)
        autoAnnotator->detectorOptions().phrases = phrasesToFind();
}

void PicAnnotate::runModelOn(const QList<int> &frames)
{
    prepareModelRun();
    const ModelTask task = predictionPanel->selectedTask();
    QString error;
    if (!autoAnnotator->runOnFrames(frames, &error)) {
        const ModelManager &manager = ModelManager::instance();
        const bool detectorThere = manager.isUsable(manager.selectedModelId(task));
        showModelProblem(tr("Run Model"), error, detectorThere && predictionPanel->wantsOutlines() ? ModelTask::SamEncoder : task);
    }
}

void PicAnnotate::onRunModelOnAllFramesRequested()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, "Run Model", "Open a source first.");
        return;
    }

    const int frameCount = project.frameCount();
    QList<int> frames;
    frames.reserve(frameCount);
    for (int i = 0; i < frameCount; ++i)
        frames.append(i);

    // A run that was stopped, or a folder that has grown: the rest is what is wanted.
    prepareModelRun();
    const QSet<int> looked = predictionStore->lookedAt(autoAnnotator->runKey());
    if (!looked.isEmpty()) {
        QList<int> left;
        for (int frame : std::as_const(frames)) {
            if (!looked.contains(frame))
                left.append(frame);
        }
        QMessageBox box(QMessageBox::Question, tr("Run Model"),
                        left.isEmpty() ? tr("This model has looked at all %1 images already.").arg(frameCount)
                                       : tr("This model has looked at %1 of %2 images already.")
                                             .arg(frameCount - left.size()).arg(frameCount),
                        QMessageBox::Cancel, this);
        box.setObjectName(QStringLiteral("goOnWithRun"));
        box.setInformativeText(tr("Looking again replaces its results that you have not accepted yet."));
        QPushButton *goOn = left.isEmpty() ? nullptr : box.addButton(tr("The %1 Left").arg(left.size()), QMessageBox::AcceptRole);
        QPushButton *again = box.addButton(tr("All Again"), QMessageBox::DestructiveRole);
        box.setDefaultButton(goOn ? goOn : qobject_cast<QPushButton *>(box.button(QMessageBox::Cancel)));
        box.exec();
        if (box.clickedButton() == again)
            runModelOn(frames);
        else if (goOn && box.clickedButton() == goOn)
            runModelOn(left);
        return;
    }

    // On a long video this is minutes of CPU, so say how long the queue is
    // before starting rather than appearing to hang.
    if (frameCount > 50) {
        const auto reply = QMessageBox::question(
            this, "Run Model",
            QString("Run the model over all %1 frames?\n\n"
                    "This can take a while. You can cancel it from the Predictions panel, "
                    "and nothing is written to your annotations until you accept the results.")
                .arg(frameCount),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
        if (reply != QMessageBox::Yes)
            return;
    }

    runModelOn(frames);
}

void PicAnnotate::onPredictionRunFinished(int framesProcessed, int totalDetections,
                                          const QString &error)
{
    setModelRunUiActive(false);
    predictionPanel->onRunFinished(framesProcessed, totalDetections, error, autoAnnotator->warning());

    // The run may have left the decoder on a different frame than the one on
    // screen; put the display back in step and show whatever landed here.
    displayCurrentFrame();

    // The window for look-alikes says it itself.
    if (!error.isEmpty() && !alikeRunning)
        QMessageBox::warning(this, "Run Model", error);
    else if (const QList<int> unread = autoAnnotator->unreadFrames(); !unread.isEmpty() && !alikeRunning && !runsForAgent)
        showUnread(unread);
}

void PicAnnotate::onPredictionsChangedForFrame(int frameIndex)
{
    // A batch run touches frames the user is not looking at; only redraw the
    // canvas when the change is visible.
    if (frameIndex == project.currentIndex())
        refreshPredictions();
    else
        predictionPanel->refresh();
    framePanel->frameChanged(frameIndex);
}

void PicAnnotate::onAcceptPredictionRequested(int frameIndex, const QString &predictionId)
{
    if (!predictionController->acceptOne(frameIndex, predictionId)) {
        QMessageBox::information(
            this, "Accept Prediction",
            "That prediction could not be accepted.\n\n" + predictionController->whyLeft());
    }
}

void PicAnnotate::onRejectPredictionRequested(int frameIndex, const QString &predictionId)
{
    predictionController->rejectOne(frameIndex, predictionId);
}

void PicAnnotate::onAcceptFramePredictionsRequested(int frameIndex)
{
    const int visible = predictionStore->visibleCount(frameIndex);
    const int taken = predictionController->acceptFrame(frameIndex);

    if (taken < visible) {
        QMessageBox::information(
            this, "Accept Predictions",
            QString("Accepted %1 of %2. The rest stay.\n\n")
                .arg(taken)
                .arg(visible) + predictionController->whyLeft());
    }
}

void PicAnnotate::onAcceptAllPredictionsRequested()
{
    const int visible = predictionStore->totalVisibleCount();
    if (visible == 0) {
        QMessageBox::information(this, "Accept Predictions", "There are no predictions to accept.");
        return;
    }

    const auto reply = QMessageBox::question(
        this, "Accept Predictions",
        QString("Accept %1 prediction(s) across %2 frame(s) as real annotations?\n\n"
                "This is a single undo step.")
            .arg(visible)
            .arg(predictionStore->frames().size()),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
    if (reply != QMessageBox::Yes)
        return;

    const int taken = predictionController->acceptAll();
    if (taken < visible) {
        QMessageBox::information(
            this, "Accept Predictions",
            QString("Accepted %1 of %2. The rest stay.\n\n")
                .arg(taken)
                .arg(visible) + predictionController->whyLeft());
    }
}

void PicAnnotate::onSamToolToggled(bool checked)
{
    if (checked && !project.hasSource()) {
        QMessageBox::information(this, "Segment Anything", "Open a source first.");
        // Back to Select; the group unchecks SAM, which re-enters here with
        // checked == false and switches everything off.
        actionSelectTool->setChecked(true);
        return;
    }

    ui->graphicsView->setDrawMode(checked ? AnnotationGraphicsView::DrawMode::Sam
                                          : AnnotationGraphicsView::DrawMode::None);
    samController->setActive(checked);
}

void PicAnnotate::onSamActiveChanged(bool active)
{
    // The controller turns itself off when the models fail to load, so the
    // action follows it rather than the other way round.
    if (ui->actionSAM_Segment->isChecked() != active) {
        QSignalBlocker blocker(ui->actionSAM_Segment);
        if (active) {
            ui->actionSAM_Segment->setChecked(true);
        } else {
            // Checking Select unchecks SAM through the group, keeping one tool
            // checked; SAM's own handler stays quiet behind the blocker.
            actionSelectTool->setChecked(true);
            ui->graphicsView->setDrawMode(AnnotationGraphicsView::DrawMode::None);
        }
    }
}

void PicAnnotate::onSamPromptChanged(const QVector<QPointF> &positivePoints,
                                     const QVector<QPointF> &negativePoints, const QRectF &box)
{
    SamSegmenter::Prompt prompt;
    prompt.positivePoints = positivePoints;
    prompt.negativePoints = negativePoints;
    prompt.box = box;
    samController->setPrompt(prompt);
}

void PicAnnotate::onSamCommitRequested()
{
    const QVector<QPointF> polygon = samController->previewPolygon();
    if (polygon.size() < 3)
        return;

    const int labelId = labelForNewShape(ShapeType::Polygon);
    if (labelId == -2)
        return;
    if (labelId < 0) {
        QMessageBox::information(this, "Segment Anything",
                                 "Select a label in the Labels panel first — a mask has to be "
                                 "assigned to a class.");
        return;
    }

    if (!labelAllowsType(labelId, ShapeType::Polygon))
        return;
    noteLabelUsed(labelId);

    AnnoShape shape = AnnoShape::makePolygon(polygon, labelId);
    // Tagged as model output even though the user placed every prompt: the
    // geometry came from SAM, and an audit of the dataset should say so.
    shape.setSource(ShapeSource::Predicted);
    shape.setAttribute(QLatin1String(kConfidenceAttribute),
                       static_cast<double>(samController->previewScore()));
    shape.setAttribute(QLatin1String(kModelAttribute), QStringLiteral("sam"));

    annotations->addShape(project.currentIndex(), shape);

    // Clear the prompt so the next object starts clean rather than refining the
    // one just committed.
    ui->graphicsView->clearSamPrompt();
    samController->clearPrompt();
}

void PicAnnotate::onSamCancelled()
{
    samController->clearPrompt();
}

void PicAnnotate::onSamFailed(const QString &message)
{
    QMessageBox::warning(this, "Segment Anything", message);
}

void PicAnnotate::onClassifySelectedShapeTriggered()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, "Classify", "Open a source first.");
        return;
    }

    const int shapeIndex = ui->graphicsView->selectedShapeIndex();
    if (shapeIndex < 0) {
        QMessageBox::information(this, "Classify",
                                 "Select a shape on the canvas or in the annotation list first.");
        return;
    }

    QString error;
    if (!clipController->classifyShapes(project.currentIndex(), {shapeIndex}, &error))
        QMessageBox::warning(this, "Classify", error);
}

void PicAnnotate::onClassifyUnlabelledOnFrameTriggered()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, "Classify", "Open a source first.");
        return;
    }

    QString error;
    if (!clipController->classifyFrame(project.currentIndex(), /*onlyUnlabelled=*/true, &error))
        QMessageBox::information(this, "Classify", error);
}

void PicAnnotate::onClipFinished(int classified, int skipped, const QString &error)
{
    if (!error.isEmpty()) {
        QMessageBox::warning(this, "Classify", error);
        return;
    }

    QString summary = QString("Classified %1 shape%2.")
                          .arg(classified)
                          .arg(classified == 1 ? "" : "s");
    if (skipped > 0) {
        summary += QString("\n\n%1 left unchanged — either already correct, or CLIP was not "
                           "confident enough to pick a class.")
                       .arg(skipped);
    }
    statusBar()->showMessage(summary.section('\n', 0, 0), 5000);

    if (skipped > 0)
        QMessageBox::information(this, "Classify", summary);
}

void PicAnnotate::onRejectAllPredictionsRequested()
{
    if (predictionStore->isEmpty())
        return;

    const auto reply = QMessageBox::question(
        this, "Clear Predictions",
        QString("Discard all %1 prediction(s)?\n\nYour annotations are not affected.")
            .arg(predictionStore->totalCount()),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
    if (reply != QMessageBox::Yes)
        return;

    predictionController->rejectAll();
}

void PicAnnotate::showIoReport(const QString &title, const IoReport &report, const std::function<void()> &check)
{
    QMessageBox box(this);
    box.setWindowTitle(title);

    if (!report.ok) {
        box.setIcon(QMessageBox::Warning);
        box.setText(report.error);
    } else {
        box.setIcon(report.warnings.isEmpty() ? QMessageBox::Information : QMessageBox::Warning);
        box.setText(!report.summary.isEmpty()
                        ? report.summary
                        : QStringLiteral("%1 frames, %2 shapes.").arg(report.frames).arg(report.shapes));
        // A warning sign alone says nothing. A few are shown at once; a long list
        // stays under the details.
        if (report.warnings.size() <= 3)
            box.setInformativeText(report.warnings.join(QStringLiteral("\n\n")));
        else
            box.setInformativeText(tr("%1 warnings are under the details.").arg(report.warnings.size()));
        box.setDetailedText(report.toText());
    }
    QPushButton *readBack = nullptr;
    if (report.ok && check) {
        box.addButton(QMessageBox::Ok);
        readBack = box.addButton(tr("Read It Back"), QMessageBox::ActionRole);
        readBack->setObjectName(QStringLiteral("readExportBack"));
        readBack->setToolTip(tr("Opens the export as another program would, and compares it with the project class by class"));
    }

    box.exec();
    if (readBack && box.clickedButton() == readBack)
        check();
}

bool PicAnnotate::openProjectFile(const QString &filePath)
{
    if (!FileChooser::connectTo(this, filePath))
        return false;
    bool video = false;
    const QString about = Project::sourceIn(filePath, &video);
    if (!(video ? FileChooser::bringHere(this, about) : FileChooser::connectTo(this, about)))
        return false;
    ProjectLoadResult result = project.loadProject(filePath);

    bool relinked = false;
    if (!result.ok && result.sourceMissing) {
        const auto reply = QMessageBox::question(
            this, "Locate Source",
            result.error + "\n\nIt may have been moved or renamed. Locate it now?",
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (reply != QMessageBox::Yes)
            return false;

        const QString start = QFileInfo(filePath).absolutePath();
        QString located;
        if (result.sourceType == "folder") {
            located = FileChooser::getExistingDirectory(this, "Locate Image Folder", start,
                                                        QFileDialog::ShowDirsOnly);
        } else if (result.sourceType == "video") {
            located = FileChooser::getOpenFileName(
                this, "Locate Video", start,
                "Video Files (*.mp4 *.avi *.mov *.mkv);;All Files (*)");
        } else {
            located = FileChooser::getOpenFileName(
                this, "Locate Image", start,
                "Images (*.png *.jpg *.jpeg *.bmp *.tif *.tiff *.webp);;All Files (*)");
        }
        if (located.isEmpty())
            return false;

        result = project.loadProject(filePath, located);
        relinked = result.ok;
    }

    if (!result.ok) {
        QMessageBox::warning(this, "Open Project", result.error);
        return false;
    }

    projectLoaded(filePath, result, relinked);
    return true;
}

void PicAnnotate::projectLoaded(const QString &filePath, const ProjectLoadResult &result, bool relinked)
{
    currentProjectPath = filePath;
    onSourceOpened(result.predictions);

    // A relinked source is only remembered once the project is saved again, so
    // the window has to say there is something to save.
    if (relinked) {
        unsavedOutsideUndo = true;
        updateWindowModifiedState();
    }

    QStringList notes = result.warnings;
    if (result.formatVersion < Project::currentFormatVersion()) {
        notes << QString("Saving will update this project to format %1. A copy of the original "
                         "is kept beside it as %2.v%3.bak.")
                     .arg(Project::currentFormatVersion())
                     .arg(QFileInfo(filePath).fileName())
                     .arg(result.formatVersion);
    }
    if (!notes.isEmpty()) {
        QMessageBox box(this);
        box.setWindowTitle("Open Project");
        box.setIcon(result.warnings.isEmpty() ? QMessageBox::Information : QMessageBox::Warning);
        box.setText(notes.join("\n\n"));
        box.exec();
    }

    offerRecoveryAfterOpen();
}

void PicAnnotate::on_actionOpen_Project_triggered()
{
    if (!confirmDiscardChanges())
        return;

    const QString filePath = FileChooser::getOpenFileName(
        this, "Open Project", RecentPaths::dir(RecentPaths::Projects),
        "PicAnnotate Project (*.json)");
    if (filePath.isEmpty())
        return;
    RecentPaths::remember(RecentPaths::Projects, filePath);

    openProjectFile(filePath);
}

void PicAnnotate::on_actionOpen_Folder_triggered()
{
    if (!confirmDiscardChanges())
        return;

    const QString folderPath = FileChooser::getExistingDirectory(
        this, "Select Folder", RecentPaths::dir(RecentPaths::Images), QFileDialog::ShowDirsOnly);

    if (folderPath.isEmpty()) {
        qDebug() << "No folder selected.";
        return;
    }
    RecentPaths::remember(RecentPaths::Images, folderPath);
    openFolderAsked(folderPath);
}

void PicAnnotate::openFolderAsked(const QString &folderPath)
{
    // Save Directory writes annotations.json into the image folder; opening that
    // folder again should bring those annotations back rather than start empty.
    const QString savedProject = QDir(folderPath).filePath(QStringLiteral("annotations.json"));
    if (QFileInfo::exists(savedProject) && Project::isProjectFile(savedProject)) {
        const auto reply = QMessageBox::question(
            this, "Open Folder",
            "This folder has saved annotations (annotations.json). Open them?",
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (reply == QMessageBox::Yes) {
            openProjectFile(savedProject);
            return;
        }
    }

    openFolderPath(folderPath);
}

DatasetDetector::Result PicAnnotate::detectWithProgress(QWidget *parent, const QString &folder)
{
    DatasetDetector::Result found;
    ProgressRunner::run(parent, tr("Open Folder"), tr("Looking for images and labels..."),
                        [&](const ProgressRunner::Progress &progress) {
                            found = DatasetDetector::detect(folder, progress);
                        });
    return found;
}

bool PicAnnotate::openPlainFolder(const QString &folder)
{
    if (!FileChooser::connectTo(this, folder))
        return false;
    QString error;
    if (!project.openFolder(folder, &error)) {
        QMessageBox::warning(this, tr("Open Folder"), error);
        return false;
    }
    currentProjectPath.clear();
    onSourceOpened();
    offerRecoveryAfterOpen();
    return true;
}

void PicAnnotate::openFolderPath(const QString &folder)
{
    if (!FileChooser::connectTo(this, folder))
        return;
    const DatasetDetector::Result found = detectWithProgress(this, folder);
    if (!found.scan)
        return;   // cancelled
    if (found.sources.isEmpty() && openOtherMedia(folder))
        return;
    if (found.sources.isEmpty()) {
        QMessageBox::warning(this, tr("Open Folder"),
                             tr("There are no images, videos or texts in %1 or the folders below it.")
                                 .arg(RemoteDisk::shown(folder)));
        return;
    }
    // A plain folder of images opens as it always has.
    if (!found.hasLabels() && !found.scan->images().value(QString()).isEmpty()) {
        openPlainFolder(folder);
        return;
    }

    DatasetSummaryDialog summary(found, 0, tr("Open"), this);
    if (!summary.readFirst() || (!summary.opensAtOnce() && summary.exec() != QDialog::Accepted))
        return;
    const IoReport report = openDataset(summary.dataset());
    if (!report.ok) {
        QMessageBox::warning(this, tr("Open Folder"), report.error);
        return;
    }
    const QString images = QLocale().toString(project.frameCount());
    statusBar()->showMessage(report.shapes > 0
                                 ? tr("Opened %1 images with %2 shapes.")
                                       .arg(images, QLocale().toString(report.shapes))
                                 : tr("Opened %1 images.").arg(images),
                             8000);
    offerRecoveryAfterOpen();
}

// The dataset brings its own classes. Adding them to those of whatever was
// open before would mix up the two.
static void dropClassesFor(Project &project, const ImportedDataset &dataset)
{
    if (!dataset.schema.classes().isEmpty() || !dataset.imageClasses.schema.classes().isEmpty()) {
        project.setLabelSchema(LabelSchema());
        project.setImageClasses(ImageClassSet());
    }
}

IoReport PicAnnotate::openDataset(const ImportedDataset &dataset)
{
    const LabelSchema schemaBefore = project.labelSchema();
    const ImageClassSet imageClassesBefore = project.imageClasses();
    dropClassesFor(project, dataset);
    const IoReport report = DatasetImporter::apply(project, dataset, true, true, true);
    if (!report.ok) {
        project.setLabelSchema(schemaBefore);
        project.setImageClasses(imageClassesBefore);
        return report;
    }
    currentProjectPath.clear();
    onSourceOpened();
    if (dataset.schema.classes().isEmpty() && !dataset.imageClasses.schema.classes().isEmpty())
        imageClassDock->raise();
    // Nothing is lost by closing now: the dataset is still on the disk.
    unsavedOutsideUndo = false;
    updateWindowModifiedState();
    return report;
}

void PicAnnotate::on_actionOpen_Image_triggered()
{
    if (!confirmDiscardChanges())
        return;

    const QString fileName = FileChooser::getOpenFileName(this, "Select a File",
                                                          RecentPaths::dir(RecentPaths::Images));
    if (fileName.isEmpty()) {
        qDebug() << "No file selected";
        return;
    }
    RecentPaths::remember(RecentPaths::Images, fileName);
    openImageFile(fileName);
}

bool PicAnnotate::openImageFile(const QString &fileName)
{
    QString error;
    if (!project.openImage(fileName, &error)) {
        QMessageBox::critical(this, "Error", error);
        return false;
    }

    currentProjectPath.clear();
    onSourceOpened();
    offerRecoveryAfterOpen();
    return true;
}

void PicAnnotate::on_actionOpen_Video_triggered()
{
    if (!confirmDiscardChanges())
        return;

    const QString fileName = FileChooser::getOpenFileName(
        this, "Select a Video", RecentPaths::dir(RecentPaths::Videos),
        "Video Files (*.mp4 *.avi *.mov *.mkv)");
    if (fileName.isEmpty()) {
        qDebug() << "No video selected";
        return;
    }
    RecentPaths::remember(RecentPaths::Videos, fileName);
    openVideoFile(fileName);
}

bool PicAnnotate::openVideoFile(const QString &fileName)
{
    QString error;
    // OpenCV reads files of this computer only.
    if (!FileChooser::bringHere(this, fileName))
        return false;
    if (!project.openVideo(fileName, &error)) {
        QMessageBox::critical(this, "Open Video", error);
        return false;
    }

    currentProjectPath.clear();
    onSourceOpened();
    offerRecoveryAfterOpen();
    return true;
}

void PicAnnotate::on_actionOpen_Annotation_triggered()
{
    if (!confirmDiscardChanges())
        return;

    const QString annotationPath = FileChooser::getOpenFileName(
        this, "Select Annotation JSON", RecentPaths::dir(RecentPaths::Annotations),
        "Annotation Files (*.json)");
    if (annotationPath.isEmpty()) {
        qDebug() << "No annotation file selected";
        return;
    }
    RecentPaths::remember(RecentPaths::Annotations, annotationPath);

    // The matching video usually sits beside its annotations, so offer that
    // folder first and only fall back to wherever videos were last picked.
    const QString videoPath = FileChooser::getOpenFileName(
        this, "Select Matching Video", QFileInfo(annotationPath).absolutePath(),
        "Video Files (*.mp4 *.avi *.mov *.mkv)");
    if (videoPath.isEmpty()) {
        qDebug() << "No video selected";
        return;
    }
    RecentPaths::remember(RecentPaths::Videos, videoPath);

    openVideoWithAnnotations(videoPath, annotationPath);
}

bool PicAnnotate::openVideoWithAnnotations(const QString &videoPath, const QString &annotationPath)
{
    const ProjectLoadResult result = project.openDataset(videoPath, annotationPath);
    if (!result.ok) {
        QMessageBox::critical(this, "Open Annotation", result.error);
        return false;
    }

    // The annotation file the user picked is where a later Ctrl+S belongs.
    projectLoaded(annotationPath, result, false);
    return true;
}

void PicAnnotate::on_actionImport_Dataset_triggered()
{
    ImportDatasetDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const IDatasetFormat *format = dialog.selectedFormat();
    ImportOptions options = dialog.options();
    if (!format) {
        importDetected(options);
        return;
    }

    ImportedDataset dataset;
    IoReport report;
    ProgressRunner::run(this, tr("Import %1").arg(format->displayName()), tr("Reading %1 of %2..."),
                        [&](const ProgressRunner::Progress &progress) {
                            options.progress = progress;
                            report = format->importDataset(options, &dataset);
                        });
    options.progress = nullptr;
    if (!report.ok) {
        showIoReport(QStringLiteral("Import %1").arg(format->displayName()), report);
        return;
    }

    // An import that opens the dataset's own folder replaces the open source
    // and everything annotated on it, so that is the moment to offer a save.
    const bool opensNewSource = DatasetImporter::opensNewSource(project, dataset);
    if (opensNewSource && !confirmDiscardChanges())
        return;

    showIoReport(QStringLiteral("Import %1").arg(format->displayName()),
                 applyImportedDataset(dataset, options, format->displayName(), report));
}

void PicAnnotate::importDetected(const ImportOptions &options)
{
    const QFileInfo info(options.path);
    const DatasetDetector::Result found =
        detectWithProgress(this, info.isFile() ? info.absolutePath() : options.path);
    if (!found.scan)
        return;
    if (!found.hasLabels()) {
        QMessageBox::information(this, tr("Import Dataset"),
                                 tr("No labels of a type PicAnnotate can read were found in %1.")
                                     .arg(RemoteDisk::shown(options.path)));
        return;
    }
    int first = 0;
    if (info.isFile()) {
        const QString file = QDir(found.scan->root()).relativeFilePath(info.absoluteFilePath());
        for (int i = 0; i < found.sources.size(); ++i) {
            if (found.sources.at(i).files.contains(file))
                first = i;
        }
    }
    DatasetSummaryDialog summary(found, first, tr("Import"), this);
    if (!summary.readFirst() || summary.exec() != QDialog::Accepted)
        return;
    if (DatasetImporter::opensNewSource(project, summary.dataset()) && !confirmDiscardChanges())
        return;
    const QString name = FormatRegistry::formatById(summary.source().formatId)->displayName();
    showIoReport(QStringLiteral("Import %1").arg(name),
                 applyImportedDataset(summary.dataset(), options, name, summary.report()));
}

IoReport PicAnnotate::applyImportedDataset(const ImportedDataset &dataset,
                                           const ImportOptions &options, const QString &formatName,
                                           const IoReport &read)
{
    const bool opensNewSource = DatasetImporter::opensNewSource(project, dataset);
    IoReport report = read;
    const QString sourceBefore = project.sourcePath();
    const ProjectAnnotationState stateBefore = project.annotationState();

    // The read succeeded; applying it can still fail if the images cannot be
    // matched to frames, so carry the reader's warnings into the result.
    const QStringList readWarnings = report.warnings;
    const LabelSchema schemaBefore = project.labelSchema();
    const ImageClassSet imageClassesBefore = project.imageClasses();
    if (opensNewSource && project.hasSource())
        dropClassesFor(project, dataset);
    report = DatasetImporter::apply(project, dataset, options.replaceExisting,
                                    options.groupTracks);
    report.warnings = readWarnings + report.warnings;
    // What was open stays as it was when the images of the dataset cannot be opened.
    if (!report.ok && project.sourcePath() == sourceBefore) {
        project.setLabelSchema(schemaBefore);
        project.setImageClasses(imageClassesBefore);
        return report;
    }

    const bool sourceChanged = project.sourcePath() != sourceBefore || opensNewSource;
    if (sourceChanged && project.hasSource()) {
        // A different source: the old project file and undo history describe
        // something else now. The imported work exists only in memory, so the
        // window must say it needs saving.
        currentProjectPath.clear();
        onSourceOpened();
        unsavedOutsideUndo = report.ok;
        updateWindowModifiedState();
    } else if (report.ok) {
        // Merged into the open source: one undo step takes the whole import back.
        annotations->recordProjectStateChange(stateBefore, project.annotationState(),
                                              QStringLiteral("Import %1")
                                                  .arg(formatName));
        labelPanel->refresh();
        refreshShapes();
    }

    return report;
}

std::shared_ptr<PaliGemmaMaskEncoder> PicAnnotate::loadMaskEncoder(QString *error) const
{
    const ModelSpec *spec = ModelManager::instance().selectedModel(ModelTask::MaskEncoder);
    const QString path = spec ? ModelManager::instance().localPath(spec->id) : QString();
    if (path.isEmpty())
        return nullptr;
    auto encoder = std::make_shared<PaliGemmaMaskEncoder>();
    return encoder->load(path, error) ? encoder : nullptr;
}

void PicAnnotate::on_actionExport_Dataset_triggered()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, "Export", "Open a source first.");
        return;
    }
    textPanel->commitPending();
    exportProject(project, QString());
}

// `project`: the open one, or an earlier version of it.
void PicAnnotate::exportProject(Project &project, const QString &title)
{
    const bool isOpenOne = &project == &this->project;
    // Text alone is enough for a caption or Q&A dataset.
    if (!project.hasLabels()) {
        QMessageBox::information(this, "Export", "There are no annotations to export.");
        return;
    }

    // PaliGemma "segment" samples need the mask encoder; load it up front so
    // the dialog can say whether segmentation will be written.
    QString encoderError;
    const std::shared_ptr<PaliGemmaMaskEncoder> maskEncoder = loadMaskEncoder(&encoderError);
    if (!encoderError.isEmpty())
        statusBar()->showMessage(tr("PaliGemma mask encoder not loaded: %1").arg(encoderError), 6000);

    ExportDatasetDialog dialog(project.isVideoSource(), this);
    dialog.setMaskEncoderAvailable(maskEncoder != nullptr);
    dialog.setProject(project);
    if (!title.isEmpty())
        dialog.setWindowTitle(title);
    connect(&dialog, &ExportDatasetDialog::trainingWordsRequested, this,
            [this, &dialog, isOpenOne] {
                if (isOpenOne)
                    editTrainingWords(&dialog);
            });
    connect(&dialog, &ExportDatasetDialog::checkRequested, this, [this, &dialog, &project, isOpenOne] {
        if (!isOpenOne) {
            QMessageBox::information(&dialog, tr("Check First"), tr("This looks at the open project. Go back to the version first to check it."));
            return;
        }
        const auto *format = dynamic_cast<const VlmFormat *>(dialog.selectedFormat());
        if (!format)
            return;
        DatasetCheckDialog check([this](const DatasetCheck::Options &o) { return runDatasetCheck(o); },
                                 [&project](int frame) { return project.framePath(frame); }, &dialog);
        const VlmFormat::Model model = format->model();
        check.setExporting(dialog.options(), &model);
        connect(&check, &DatasetCheckDialog::frameRequested, this, &PicAnnotate::showCheckedFrame);
        connect(&check, &DatasetCheckDialog::moveToTrainingRequested, this,
                [this, &check, &dialog, &project](const QVector<QPair<int, int>> &pairs) {
                    trainOnPairs(check.result(), pairs);
                    dialog.setProject(project);
                    check.setExporting(dialog.options());
                    check.check();
                });
        QTimer::singleShot(0, &check, &DatasetCheckDialog::check);
        check.exec();
    });
    if (dialog.exec() != QDialog::Accepted)
        return;

    const IDatasetFormat *format = dialog.selectedFormat();
    if (!format)
        return;

    if (dialog.seriesRule() != project.seriesRule()) {
        project.setSeriesRule(dialog.seriesRule());
        if (isOpenOne) {
            unsavedOutsideUndo = true;
            updateWindowModifiedState();
        }
    }
    ExportOptions options = dialog.options();
    if (maskEncoder) {
        options.vlm.maskTokenizer = [maskEncoder](const QImage &mask64) {
            return maskEncoder->encode(mask64);
        };
    }

    // Files a previous export left in the folder would be trained on alongside
    // the new ones, so they are replaced, but only with the user's say-so.
    const QStringList leftovers = format->filesReplacedByExport(project, options);
    if (!leftovers.isEmpty()) {
        const auto reply = QMessageBox::question(
            this, "Export",
            QString("The output folder holds %1 file(s) from an earlier export under labels/ "
                    "and images/.\n\nThey will be deleted so this dataset does not mix old "
                    "and new labels. Your source images are never deleted.\n\nReplace the "
                    "earlier export?")
                .arg(leftovers.size()),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (reply != QMessageBox::Yes)
            return;
        options.replacePreviousExport = true;
    }

    const std::shared_ptr<void> still = holdProjectStill();
    IoReport report;
    const DatasetRecipe recipe = dialog.recipe();
    ProgressRunner::run(this, tr("Export %1").arg(format->displayName()),
                        tr("Exporting frame %1 of %2..."),
                        [&](const ProgressRunner::Progress &progress) {
                            options.progress = progress;
                            report = recipe.isEmpty() ? format->exportDataset(project, options)
                                                      : DatasetTransform::exportWith(*format, project, options, recipe);
                        });
    if (isOpenOne)
        keepDatasetSplit(report);
    FormatRegistry::sayWhatIsNotHeld(*format, project, options, &report);
    const auto check = [&, changed = !recipe.isEmpty()] {
        ExportCheck::Result result;
        ProgressRunner::run(this, tr("Read It Back"), tr("Looking at file %1 of %2"), [&](const ProgressRunner::Progress &progress) {
            result = ExportCheck::look(project, *format, options, changed, progress);
        });
        showExportCheck(result, changed);
    };
    showIoReport(QStringLiteral("Export %1").arg(format->displayName()), report, format->supportsImport() ? std::function<void()>(check) : std::function<void()>());
    if (report.ok && trainWindow && dynamic_cast<const VlmFormat *>(format))
        trainWindow->setFolder(options.outputDir);
}

void PicAnnotate::showExportCheck(const ExportCheck::Result &result, bool changed)
{
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("exportCheck"));
    dialog.setWindowTitle(tr("What Was Written"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *said = new QLabel(result.text(), &dialog);
    said->setWordWrap(true);
    layout->addWidget(said);
    if (result.ok) {
        auto *table = new QTableWidget(int(result.lines.size()), 4, &dialog);
        table->setHorizontalHeaderLabels({tr("Class"), tr("In the project"), tr("In the files"), tr("Difference")});
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->verticalHeader()->hide();
        for (int row = 0; row < result.lines.size(); ++row) {
            const ExportCheck::Line &line = result.lines.at(row);
            const int more = line.written - line.project;
            const QStringList cells{line.isWhole ? tr("%1 (whole images)").arg(line.name) : line.name.isEmpty() ? tr("no class") : line.name, QString::number(line.project),
                                    QString::number(line.written), more == 0 ? tr("none") : more > 0 ? tr("%1 more").arg(more) : tr("%1 fewer").arg(-more)};
            for (int column = 0; column < cells.size(); ++column) {
                auto *item = new QTableWidgetItem(cells.at(column));
                if (column > 0)
                    item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                if (more != 0 && !changed && column == 3)
                    item->setForeground(QColor(QStringLiteral("#f0b95a")));
                table->setItem(row, column, item);
            }
        }
        table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        layout->addWidget(table);
        QString why;
        if (changed)
            why = tr("This export changed classes, sizes or the number of images on the way, so the numbers may differ.");
        else if (!result.isSame())
            why = tr("What a format has no place for is left out; the report of the export says what. Formats for boxes write outlines as boxes, which counts as the same here.");
        if (!why.isEmpty()) {
            auto *note = new QLabel(why, &dialog);
            note->setWordWrap(true);
            layout->addWidget(note);
        }
        dialog.resize(560, 420);
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
}

std::shared_ptr<void> PicAnnotate::holdProjectStill()
{
    if (frameNavigator->isPlaying())
        frameNavigator->togglePlayback();
    if (trackController->isTracking() || liveTrack->isRunning()) {
        trackController->stop();
        liveTrack->stop();
        statusBar()->showMessage(tr("Tracking has stopped here, because the labels are being read. It can go on from this image."), 8000);
    }
    clipController->cancel();
    return std::make_shared<DraftWriter::Hold>(draftWriter);
}

DatasetCheck::Result PicAnnotate::runDatasetCheck(DatasetCheck::Options options)
{
    textPanel->commitPending();
    if (const auto encoder = loadMaskEncoder())
        options.exporting.vlm.maskTokenizer = [encoder](const QImage &mask) { return encoder->encode(mask); };
    const std::shared_ptr<void> still = holdProjectStill();
    DatasetCheck::Result result;
    // In front of the window that asked, which must stay until the check is done.
    QWidget *parent = QApplication::activeModalWidget();
    if (!parent && checkDialog && checkDialog->isVisible())
        parent = checkDialog;
    ProgressRunner::run(parent ? parent : this, tr("Check Dataset"), tr("Looking at image %1 of %2..."),
                        [&](const ProgressRunner::Progress &progress) {
                            options.exporting.progress = progress;
                            result = DatasetCheck::run(project, options);
                        });
    return result;
}

void PicAnnotate::showCheckedFrame(int frame, const QVector<int> &shapes)
{
    onFrameRequested(frame);
    if (!shapes.isEmpty())
        ui->graphicsView->selectShapes(shapes);
    // Ready to correct it: Delete and the other keys must reach the image and
    // not the list that was clicked.
    if (!QApplication::activeModalWidget()) {
        activateWindow();
        ui->graphicsView->setFocus();
    }
}

void PicAnnotate::trainOnPairs(const DatasetCheck::Result &result, const QVector<QPair<int, int>> &pairs)
{
    project.setDatasetSplit(DatasetCheck::withPairsInTraining(result.split, pairs));
    unsavedOutsideUndo = true;
    updateWindowModifiedState();
}

void PicAnnotate::on_actionCheck_Dataset_triggered()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, tr("Check Dataset"), tr("Open images or a video first."));
        return;
    }
    if (!checkDialog) {
        checkDialog = new DatasetCheckDialog([this](const DatasetCheck::Options &o) { return runDatasetCheck(o); },
                                             [this](int frame) { return project.framePath(frame); }, this);
        checkDialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(checkDialog, &DatasetCheckDialog::frameRequested, this, &PicAnnotate::showCheckedFrame);
        connect(annotations->undoStack(), &QUndoStack::indexChanged, checkDialog, &DatasetCheckDialog::setOutdated);
        connect(labelPanel, &LabelPanel::labelsChanged, checkDialog, &DatasetCheckDialog::setOutdated);
        connect(checkDialog, &DatasetCheckDialog::moveToTrainingRequested, this,
                [this](const QVector<QPair<int, int>> &pairs) {
                    trainOnPairs(checkDialog->result(), pairs);
                    checkDialog->setExporting(checkedExport());
                    checkDialog->check();
                });
    }
    checkDialog->setExporting(checkedExport());
    checkDialog->show();
    checkDialog->raise();
    checkDialog->activateWindow();
    checkDialog->check();
}

// The samples of the last export and the split it would use now.
ExportOptions PicAnnotate::checkedExport() const
{
    ExportOptions options;
    options.vlm.records = ExportDatasetDialog::savedSamples();
    options.vlm.parts = ExportDatasetDialog::savedParts();
    const DatasetSplit &split = project.datasetSplit();
    options.valSplit = split.isEmpty() ? 0.1 : split.val;
    options.testSplit = split.test;
    return options;
}

void PicAnnotate::on_actionTraining_Words_triggered()
{
    if (project.labelSchema().classes().isEmpty()) {
        QMessageBox::information(this, tr("Names and Questions for Training"), tr("The project has no classes yet."));
        return;
    }
    editTrainingWords(this);
}

void PicAnnotate::editTrainingWords(QWidget *parent)
{
    QSet<int> used;
    for (const FrameAnnotations &frame : project.storedFrames()) {
        for (const AnnoShape &shape : frame.shapes())
            used.insert(shape.labelId());
    }
    for (const AnnoTrack &track : std::as_const(project).tracks().tracks())
        used.insert(track.labelId());
    TrainingWordsDialog dialog(project.labelSchema(), project.questionWordings(), used, parent);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const QMap<int, ClassWords> words = dialog.classWords();
    bool changed = !(dialog.questionWordings() == project.questionWordings());
    for (auto it = words.constBegin(); it != words.constEnd(); ++it) {
        const LabelClass *label = project.labelSchema().findClass(it.key());
        if (label && !(label->words == it.value())) {
            project.labelSchema().setClassWords(it.key(), it.value());
            changed = true;
        }
    }
    if (!changed)
        return;
    project.setQuestionWordings(dialog.questionWordings());
    if (checkDialog)
        checkDialog->setOutdated();
    unsavedOutsideUndo = true;
    updateWindowModifiedState();
}

void PicAnnotate::on_actionNext_Frame_triggered()
{
    if (stepInList(1))
        return;
    if (project.next())
        displayCurrentFrame();
}

// With a filter above the list of frames, Next and Previous go through what it shows.
bool PicAnnotate::stepInList(int step)
{
    if (!framePanel->isFiltering())
        return false;
    const int frame = framePanel->shownFrameFrom(project.currentIndex(), step);
    if (frame >= 0)
        onFrameRequested(frame);
    else
        statusBar()->showMessage(step > 0 ? tr("The list has no further image. The filter above it shows only some.")
                                          : tr("The list has no earlier image. The filter above it shows only some."), 4000);
    return true;
}

void PicAnnotate::on_actionPrevious_Frame_triggered()
{
    if (stepInList(-1))
        return;
    if (project.previous())
        displayCurrentFrame();
}

void PicAnnotate::onFrameRequested(int index)
{
    // The tracker goes on from the image that is shown: from another one it would put its box on
    // images that it has never looked at.
    if ((trackController->isTracking() || liveTrack->isRunning()) && index != project.currentIndex()) {
        statusBar()->showMessage(tr("The tracker is going through the images. Stop it first to go to another one."), 5000);
        return;
    }
    if (project.goToFrame(index))
        displayCurrentFrame();
}

void PicAnnotate::on_actionExit_triggered()
{
    // close() rather than quit(), so closeEvent() runs and the layout is saved.
    close();
}

void PicAnnotate::on_actionReset_Layout_triggered()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("MainWindow"));
    settings.remove(QStringLiteral("geometry"));
    settings.remove(QStringLiteral("state"));
    settings.endGroup();

    if (!defaultLayoutGeometry.isEmpty())
        restoreGeometry(defaultLayoutGeometry);
    if (!defaultLayoutState.isEmpty())
        restoreState(defaultLayoutState);
    showMaximized();
}

void PicAnnotate::onDrawToolTriggered()
{
    auto *action = qobject_cast<QAction *>(sender());
    if (!action)
        return;

    // The tool group has already unchecked the previous tool; if that was SAM,
    // its toggled() handler has switched the controller off.
    auto mode = AnnotationGraphicsView::DrawMode::None;
    if (action->isChecked()) {
        if (action == ui->actionRectBox)
            mode = AnnotationGraphicsView::DrawMode::Rect;
        else if (action == ui->actionSquare)
            mode = AnnotationGraphicsView::DrawMode::Square;
        else if (action == ui->actionPolyline)
            mode = AnnotationGraphicsView::DrawMode::Polyline;
        else if (action == ui->actionPolygone)
            mode = AnnotationGraphicsView::DrawMode::Polygon;
        else if (action == ui->actionKeypoint)
            mode = AnnotationGraphicsView::DrawMode::Keypoint;
        else if (action == ui->actionSketlton)
            mode = AnnotationGraphicsView::DrawMode::Skeleton;
    }

    ui->graphicsView->setDrawMode(mode);
}

void PicAnnotate::on_actionZoom_In_triggered()
{
    ui->graphicsView->zoomBy(1.25);
}

void PicAnnotate::on_actionZoom_Out_triggered()
{
    ui->graphicsView->zoomBy(0.8);
}

void PicAnnotate::on_actionFit_Window_triggered()
{
    ui->graphicsView->fitImageInView();
}

void PicAnnotate::on_actionActual_Size_triggered()
{
    ui->graphicsView->zoomToActualSize();
}

void PicAnnotate::updateModelStatus()
{
    const ModelTask task = autoAnnotator->task();
    const ModelSpec *spec = ModelManager::instance().selectedModel(task);
    if (!spec) {
        statusInfo->setModel(tr("No model"),
                             tr("No %1 model is selected. Choose one in AI › Model Manager.")
                                 .arg(modelTaskDisplayName(task).toLower()));
        return;
    }
    const bool available = ModelManager::instance().isAvailable(spec->id);
    statusInfo->setModel(available ? spec->displayName : tr("%1 (missing)").arg(spec->displayName),
                         tr("Model used by Run Model. Models run on: %1.")
                             .arg(executionProviderDisplayName(
                                 ModelManager::instance().preferredProvider())));
}

void PicAnnotate::on_actionShow_Keypoint_Names_toggled(bool checked)
{
    ui->graphicsView->setShowPointNames(checked);
}

void PicAnnotate::on_actionSave_triggered()
{
    // Ctrl+S saves, rather than reopening a dialog every time: the file chooser
    // only appears while the project has no location yet.
    //
    // A large one takes seconds to write: that is done beside the window, which goes on.
    const bool large = project.storedFrames().size() > 5000 || predictionStore->totalCount() > 50000;
    if (large && !currentProjectPath.isEmpty() && !RemoteDisk::isRemote(currentProjectPath) && project.hasSource() && !autoSaveRunning) {
        textPanel->commitPending();
        statusBar()->showMessage(tr("Saving ..."));
        saveBeside(currentProjectPath, true, true);
        return;
    }
    saveProjectOrPromptForPath();
}

void PicAnnotate::on_actionSave_As_triggered()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, "Save As", "Open a source first.");
        return;
    }
    promptForPathAndSave();
}

void PicAnnotate::on_actionSave_Directory_triggered()
{
    if (project.sourceDirectory().isEmpty()) {
        QMessageBox::information(this, "Save", "Open a folder or image first.");
        return;
    }

    const QString filePath = QDir(project.sourceDirectory()).filePath("annotations.json");
    // Saved here earlier, for another image or another time, or written by another program: what
    // is in it is not in what is open now.
    if (QFileInfo::exists(filePath) && QDir::cleanPath(filePath) != QDir::cleanPath(currentProjectPath)
        && QMessageBox::question(this, tr("Save"),
                                 tr("This folder has saved annotations already (annotations.json). Saving would replace them "
                                    "with the ones that are open now.\n\nReplace them? To keep both, choose No and use Save As."),
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    if (saveProjectTo(filePath))
        QMessageBox::information(this, "Save", "Saved to " + filePath);
}

// ---------------------------------------------------------------------------
// Previously inert menu actions
// ---------------------------------------------------------------------------

void PicAnnotate::on_actionEdit_Label_triggered()
{
    if (!project.hasSource())
        return;

    const QVector<int> selected = ui->graphicsView->selectedShapeIndices();
    if (selected.isEmpty()) {
        QMessageBox::information(this, "Edit Label", "Select an annotation first.");
        return;
    }

    const int frameIndex = project.currentIndex();
    const QVector<AnnoShape> shapes = project.resolvedShapes(frameIndex);

    if (selected.size() > 1) {
        // Several shapes: offer the classes that allow every selected type.
        QSet<ShapeType> types;
        for (int index : selected) {
            if (index >= 0 && index < shapes.size())
                types.insert(shapes.at(index).type());
        }
        QStringList names;
        QVector<int> ids;
        for (const LabelClass &label : project.labelSchema().classes()) {
            const bool allowsAll = std::all_of(types.begin(), types.end(),
                                               [&label](ShapeType t) { return label.allows(t); });
            if (allowsAll) {
                names << label.name;
                ids << label.id;
            }
        }
        if (names.isEmpty()) {
            QMessageBox::information(this, "Edit Label",
                                     "No class allows every type of shape selected.");
            return;
        }
        bool ok = false;
        const QString chosen = QInputDialog::getItem(
            this, "Edit Label", tr("Class for the %1 selected shapes:").arg(selected.size()),
            names, 0, false, &ok);
        if (!ok || names.indexOf(chosen) < 0)
            return;
        relabelShapes(selected, ids.at(names.indexOf(chosen)), QStringLiteral("Edit label"));
        ui->graphicsView->selectShapes(selected);
        return;
    }

    const int shapeIndex = selected.first();
    if (shapeIndex >= shapes.size())
        return;

    const AnnoShape &shape = shapes.at(shapeIndex);

    // Only classes this geometry is allowed for: offering the rest would let the
    // user create exactly the state allowedTypes exists to prevent.
    QStringList names;
    QVector<int> ids;
    int currentRow = 0;
    for (const LabelClass &label : project.labelSchema().classes()) {
        if (!label.allows(shape.type()))
            continue;
        if (label.id == shape.labelId())
            currentRow = names.size();
        names << label.name;
        ids << label.id;
    }

    if (names.isEmpty()) {
        QMessageBox::information(
            this, "Edit Label",
            QString("No class allows %1 shapes. Add one, or widen an existing "
                    "class in Edit Class.")
                .arg(shapeTypeName(shape.type())));
        return;
    }

    bool ok = false;
    const QString chosen = QInputDialog::getItem(
        this, "Edit Label",
        QString("Class for this %1:").arg(shapeTypeName(shape.type())),
        names, currentRow, false, &ok);
    if (!ok)
        return;

    const int chosenIndex = names.indexOf(chosen);
    if (chosenIndex < 0)
        return;
    const int newLabelId = ids.at(chosenIndex);
    if (newLabelId == shape.labelId())
        return;

    // A shape index on a frame may resolve to a frame shape or to a track, and
    // relabelling a track means relabelling the track, not pinning a keyframe.
    const ShapeTarget target = project.shapeTargetAt(frameIndex, shapeIndex);
    if (target.isTrackShape()) {
        annotations->setTrackLabel(target.trackId, newLabelId);
    } else {
        AnnoShape updated = shape;
        updated.setLabelId(newLabelId);
        annotations->editShape(frameIndex, shapeIndex, updated, QStringLiteral("Edit label"));
    }
}

void PicAnnotate::on_actionPreferences_triggered()
{
    PreferencesDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    // Both settings groups the dialog writes have live consequences, so they are
    // pushed straight back out rather than waiting for a restart.
    applyAutoSaveSettings();
    applyDisplaySettings();
    applyDetectorSettings();
    updateWindowModifiedState();   // whether predictions count as unsaved may have changed
}

void PicAnnotate::applyDetectorSettings()
{
    autoAnnotator->detectorOptions().confidenceThreshold =
        static_cast<float>(AppSettings::detectorConfidence());
    autoAnnotator->detectorOptions().nmsThreshold =
        static_cast<float>(AppSettings::detectorNmsThreshold());
    autoAnnotator->detectorOptions().inParts = AppSettings::detectorInParts();
}

void PicAnnotate::on_actionAbout_triggered()
{
    const QString ortState = ModelManager::onnxRuntimeAvailable()
                                 ? tr("available")
                                 : tr("not built in (SAM and CLIP are unavailable)");

    const QString details =
        tr("<p><b>Qt</b> %1<br>"
           "<b>OpenCV</b> %2<br>"
           "<b>ONNX Runtime</b> %3</p>"
           "<p>Object tracking uses NanoTrack via OpenCV. Model-assisted "
           "annotation uses YOLO through OpenCV DNN, and SAM and CLIP through "
           "ONNX Runtime.</p>")
            .arg(QLatin1String(QT_VERSION_STR), QLatin1String(CV_VERSION), ortState);
    AboutDialog dialog(details, this);
    dialog.exec();
}

void PicAnnotate::on_actionAuto_Save_toggled(bool checked)
{
    AppSettings::setAutoSaveEnabled(checked);
    applyAutoSaveSettings();
}

void PicAnnotate::on_actionDisplay_RectBox_toggled(bool checked)
{
    AppSettings::setShowShapes(checked);
    ui->graphicsView->setShapesVisible(checked);
}

void PicAnnotate::on_actionDisplay_Label_toggled(bool checked)
{
    AppSettings::setShowShapeLabels(checked);
    ui->graphicsView->setShowShapeLabels(checked);
}

void PicAnnotate::applyDisplaySettings()
{
    // Actions and view set together from one source, so a checkmark can never
    // disagree with what is on the canvas. Signals are blocked because the
    // toggle handlers would otherwise write the value straight back.
    const bool showShapes = AppSettings::showShapes();
    const bool showLabels = AppSettings::showShapeLabels();
    const bool showNames = AppSettings::showKeypointNames();

    {
        QSignalBlocker b1(ui->actionDisplay_RectBox);
        QSignalBlocker b2(ui->actionDisplay_Label);
        QSignalBlocker b3(ui->actionShow_Keypoint_Names);
        ui->actionDisplay_RectBox->setChecked(showShapes);
        ui->actionDisplay_Label->setChecked(showLabels);
        ui->actionShow_Keypoint_Names->setChecked(showNames);
    }

    ui->graphicsView->setShapesVisible(showShapes);
    ui->graphicsView->setShowShapeLabels(showLabels);
    ui->graphicsView->setShowPointNames(showNames);
    ui->graphicsView->setWheelAction(AppSettings::wheelAction());
    ui->graphicsView->setClampToImage(AppSettings::clampShapesToImage());
    project.frameCache().setBudgetBytes(qint64(AppSettings::frameCacheMegabytes()) * 1024 * 1024);
}

// ---------------------------------------------------------------------------
// Enforcing LabelClass::allowedTypes
// ---------------------------------------------------------------------------

void PicAnnotate::updateDrawToolsForLabel(int labelId)
{
    const LabelClass *label = project.labelSchema().findClass(labelId);

    // With no class selected every tool stays available: the shape is created
    // unlabelled, and refusing to draw at all would be worse than allowing it.
    const auto allows = [label](ShapeType type) {
        return !label || label->allows(type);
    };

    struct ToolBinding
    {
        QAction *action;
        ShapeType type;
    };

    QList<ToolBinding> bindings{
        {ui->actionRectBox, ShapeType::Rect},
        {ui->actionSquare, ShapeType::Rect},
        {ui->actionPolyline, ShapeType::Polyline},
        {ui->actionPolygone, ShapeType::Polygon},
        {ui->actionKeypoint, ShapeType::Keypoint},
        {ui->actionSketlton, ShapeType::Skeleton},
        // SAM produces a polygon, so it follows the polygon permission.
        {ui->actionSAM_Segment, ShapeType::Polygon},
    };
    for (QAction *tool : std::as_const(paintTools))
        bindings.append({tool, tool->objectName() == QLatin1String("actionEllipse") ? ShapeType::Ellipse : ShapeType::Polygon});

    bool activeToolDisabled = false;
    for (const ToolBinding &binding : std::as_const(bindings)) {
        const bool enabled = allows(binding.type);
        binding.action->setEnabled(enabled);
        if (enabled) {
            // Null only if a label signal arrives during construction.
            if (actionRegistry)
                actionRegistry->refreshToolTip(binding.action);
        } else {
            binding.action->setToolTip(tr("\"%1\" cannot be drawn as a %2. Widen it in Edit Class.")
                                           .arg(label ? label->name : QString(),
                                                shapeTypeName(binding.type)));
        }
        if (!enabled && binding.action->isChecked())
            activeToolDisabled = true;
    }

    // Back to Select. Checking it does not emit triggered(), so the canvas's
    // draw mode is cleared here too, or it would keep drawing with the old tool.
    if (activeToolDisabled) {
        actionSelectTool->setChecked(true);
        ui->graphicsView->setDrawMode(AnnotationGraphicsView::DrawMode::None);
    }
}

bool PicAnnotate::labelAllowsType(int labelId, ShapeType type)
{
    const LabelClass *label = project.labelSchema().findClass(labelId);
    if (!label || label->allows(type))
        return true;

    statusBar()->showMessage(
        tr("\"%1\" cannot be drawn as a %2.").arg(label->name, shapeTypeName(type)), 4000);
    return false;
}

void PicAnnotate::on_actionClear_Frame_Annotations_triggered()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, "Delete Annotations", "Open a source first.");
        return;
    }

    const int frameIndex = project.currentIndex();
    if (!project.hasAnnotations(frameIndex)) {
        QMessageBox::information(this, "Delete Annotations", "This frame has no annotations.");
        return;
    }

    const auto reply = QMessageBox::question(
        this, "Delete Annotations",
        QString("Delete all annotations on frame %1?").arg(frameIndex + 1),
        QMessageBox::Yes | QMessageBox::No);
    if (reply != QMessageBox::Yes)
        return;

    annotations->clearFrame(frameIndex);
}

void PicAnnotate::onShortcutsTriggered()
{
    ShortcutsDialog dialog(actionRegistry, this);
    dialog.exec();
}

void PicAnnotate::on_actionModel_Manager_triggered()
{
    ModelManagerDialog dialog(this);
    QStringList names;
    for (const LabelClass &label : std::as_const(project).labelSchema().classes())
        names << label.trainingName();
    dialog.setProjectClasses(names);
    dialog.exec();
}

void PicAnnotate::on_actionCreate_Dataset_triggered()
{
    DatasetWizard wizard(this);
    createDatasetWith(&wizard);
}

void PicAnnotate::createDatasetWith(DatasetWizard *given)
{
    DatasetWizard &wizard = *given;
    if (wizard.exec() != QDialog::Accepted)
        return;

    const QString imageDirectory = wizard.imageDirectory();
    if (imageDirectory.isEmpty())
        return;

    if (!openCreatedDataset(imageDirectory))
        return;
    statusBar()->showMessage(QString("Dataset ready — %1 frame(s) from %2 source(s).")
                                 .arg(wizard.report().framesWritten)
                                 .arg(wizard.report().sourcesProcessed),
                             8000);

    if (wizard.shouldAutoAnnotate()) {
        // Straight into the existing batch path, so the results land in the
        // prediction layer and still have to be reviewed before they count.
        predictionDock->raise();
        onRunModelOnAllFramesRequested();
    }
}

bool PicAnnotate::openCreatedDataset(const QString &imageDirectory)
{
    if (!confirmDiscardChanges()) {
        statusBar()->showMessage(tr("The new images are in %1. Open them with File > Open Folder.").arg(QDir::toNativeSeparators(imageDirectory)), 15000);
        return false;
    }
    QString error;
    if (!project.openFolder(imageDirectory, &error)) {
        QMessageBox::warning(this, "Create Dataset",
                             QString("The frames were extracted to\n%1\n\nbut the folder could "
                                     "not be opened: %2")
                                 .arg(imageDirectory, error));
        return false;
    }

    currentProjectPath.clear();
    onSourceOpened();
    return true;
}

void PicAnnotate::onFrameListContextMenu(int frameIndex, const QPoint &globalPos)
{
    if (frameIndex < 0 || frameIndex >= project.frameCount())
        return;

    QMenu menu(this);
    QAction *deleteAction = menu.addAction("Delete Annotations for This Frame");
    deleteAction->setEnabled(project.hasAnnotations(frameIndex));
    const bool isOut = std::as_const(project).annotationsAt(frameIndex).isLeftOut();
    QAction *outAction = menu.addAction(isOut ? tr("Take Back into Exports") : tr("Leave Out of Exports"));

    const QAction *chosen = menu.exec(globalPos);
    if (chosen == outAction)
        leaveOut({frameIndex}, !isOut);
    if (chosen != deleteAction)
        return;

    const auto reply = QMessageBox::question(
        this, "Delete Annotations",
        QString("Delete all annotations on frame %1?").arg(frameIndex + 1),
        QMessageBox::Yes | QMessageBox::No);
    if (reply != QMessageBox::Yes)
        return;

    annotations->clearFrame(frameIndex);
}


void PicAnnotate::onRectDrawn(const QRectF &imageRect)
{
    if (!project.hasSource())
        return;

    const int labelId = labelForNewShape(ShapeType::Rect);
    if (labelId == -2 || !labelAllowsType(labelId, ShapeType::Rect))
        return;

    addDrawnShape(AnnoShape::makeRect(imageRect, labelId));
}

void PicAnnotate::onMultiPointShapeDrawn(ShapeType type, const QVector<QPointF> &points)
{
    if (!project.hasSource() || points.isEmpty())
        return;

    const int labelId = labelForNewShape(type);
    if (labelId == -2 || !labelAllowsType(labelId, type))
        return;

    AnnoShape shape;
    switch (type) {
    case ShapeType::Polygon:
        shape = AnnoShape::makePolygon(points, labelId);
        break;
    case ShapeType::Polyline:
        shape = AnnoShape::makePolyline(points, labelId);
        break;
    case ShapeType::Keypoint:
        shape = AnnoShape::makeKeypoint(points.first(), labelId);
        break;
    case ShapeType::Skeleton:
        shape = AnnoShape::makeSkeleton(points, labelId);
        break;
    case ShapeType::Rect:
    case ShapeType::Ellipse:
        return;
    }

    addDrawnShape(shape);
}

void PicAnnotate::onShapeGeometryChanged(int shapeIndex, const QRectF &imageRect)
{
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    if (shapeIndex < 0 || shapeIndex >= shapes.size())
        return;
    const QRectF was = shapes.at(shapeIndex).rect();
    if (movedTogether(shapeIndex, {was.topLeft(), was.bottomRight()}, {imageRect.topLeft(), imageRect.bottomRight()}))
        return;

    AnnoShape shape = shapes.at(shapeIndex);
    shape.setRect(imageRect);
    // editShape() writes to a track keyframe or to the frame's own shape list,
    // whichever this index resolves to.
    annotations->editShape(project.currentIndex(), shapeIndex, shape,
                           QStringLiteral("Move/resize box"));
}

void PicAnnotate::onShapeRotationChanged(int shapeIndex, double degrees)
{
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    if (shapeIndex < 0 || shapeIndex >= shapes.size())
        return;

    AnnoShape shape = shapes.at(shapeIndex);
    shape.setRotation(degrees);
    annotations->editShape(project.currentIndex(), shapeIndex, shape,
                           QStringLiteral("Rotate box"));
}

void PicAnnotate::onMultiPointShapeGeometryChanged(int shapeIndex, const QVector<QPointF> &points)
{
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    if (shapeIndex < 0 || shapeIndex >= shapes.size())
        return;
    if (movedTogether(shapeIndex, shapes.at(shapeIndex).points(), points))
        return;

    AnnoShape shape = shapes.at(shapeIndex);
    shape.setPoints(points);
    annotations->editShape(project.currentIndex(), shapeIndex, shape,
                           QStringLiteral("Move point"));
}

void PicAnnotate::onShapeVisibilityChanged(int shapeIndex, const QVector<int> &visibility)
{
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    if (shapeIndex < 0 || shapeIndex >= shapes.size())
        return;

    AnnoShape shape = shapes.at(shapeIndex);
    shape.setVisibilityFlags(visibility);
    annotations->editShape(project.currentIndex(), shapeIndex, shape,
                           QStringLiteral("Change point visibility"));
}

void PicAnnotate::onDeleteRequested(const QVector<int> &requested)
{
    const int frameIndex = project.currentIndex();
    // Locked shapes stay: protecting them from a stray Delete is the point.
    const QVector<AnnoShape> shapes = project.resolvedShapes(frameIndex);
    QVector<int> shapeIndices;
    int locked = 0;
    for (int index : requested) {
        if (index >= 0 && index < shapes.size() && shapes.at(index).isLocked())
            ++locked;
        else
            shapeIndices.append(index);
    }
    if (locked > 0)
        statusBar()->showMessage(tr("%n locked shape(s) kept. Unlock them in the Shapes panel to "
                                    "delete.", nullptr, locked), 4000);
    if (shapeIndices.isEmpty())
        return;
    if (shapeIndices.size() == 1) {
        annotations->deleteShape(frameIndex, shapeIndices.first());
        return;
    }
    // Highest index first: each deletion shifts the indices above it.
    QVector<int> sorted = shapeIndices;
    std::sort(sorted.begin(), sorted.end(), std::greater<int>());
    annotations->beginCompound(tr("Delete %1 shapes").arg(sorted.size()));
    for (int index : std::as_const(sorted))
        annotations->deleteShape(frameIndex, index);
    annotations->endCompound();
}

int PicAnnotate::labelForNewShape(ShapeType type)
{
    if (!AppSettings::askClassAfterDrawing())
        return labelPanel->currentLabelId();

    const int chosen = ClassPicker::pick(this, project.labelSchema(), recentLabelIds, type,
                                         labelPanel->currentLabelId(), QCursor::pos());
    if (chosen < 0)
        return -2;   // cancelled: the shape is discarded
    labelPanel->setCurrentLabelId(chosen);
    return chosen;
}

void PicAnnotate::noteLabelUsed(int labelId)
{
    if (labelId < 0)
        return;
    recentLabelIds.removeAll(labelId);
    recentLabelIds.prepend(labelId);
    while (recentLabelIds.size() > 5)
        recentLabelIds.removeLast();
}

int PicAnnotate::relabelShapes(const QVector<int> &shapeIndices, int labelId,
                               const QString &commandText)
{
    const int frameIndex = project.currentIndex();
    const QVector<AnnoShape> shapes = project.resolvedShapes(frameIndex);
    const LabelClass *label = project.labelSchema().findClass(labelId);
    if (!label)
        return shapeIndices.size();

    int skipped = 0;
    QList<int> tracksDone;
    annotations->beginCompound(commandText);
    for (int index : shapeIndices) {
        if (index < 0 || index >= shapes.size())
            continue;
        const AnnoShape &shape = shapes.at(index);
        if (!label->allows(shape.type())) {
            ++skipped;
            continue;
        }
        if (shape.labelId() == labelId)
            continue;
        // A track carries one class for all its frames.
        const ShapeTarget target = project.shapeTargetAt(frameIndex, index);
        if (target.isTrackShape()) {
            if (!tracksDone.contains(target.trackId)) {
                annotations->setTrackLabel(target.trackId, labelId);
                tracksDone.append(target.trackId);
            }
            continue;
        }
        AnnoShape updated = shape;
        updated.setLabelId(labelId);
        annotations->editShape(frameIndex, index, updated, commandText);
    }
    annotations->endCompound();
    noteLabelUsed(labelId);
    return skipped;
}

void PicAnnotate::applyClassKey(int number)
{
    const QVector<int> classes = project.labelSchema().treeOrder();   // as the Labels list has them
    if (number < 1 || number > classes.size()) {
        statusBar()->showMessage(tr("There is no class %1 in the Labels list.").arg(number), 3000);
        return;
    }
    const LabelClass label = *project.labelSchema().findClass(classes.at(number - 1));
    labelPanel->setCurrentLabelId(label.id);

    const QVector<int> selected = ui->graphicsView->selectedShapeIndices();
    if (selected.isEmpty() || !project.hasSource()) {
        statusBar()->showMessage(tr("Current class: %1").arg(label.name), 2000);
        return;
    }
    const QVector<int> keep = selected;
    const int skipped = relabelShapes(selected, label.id, tr("Set class to %1").arg(label.name));
    ui->graphicsView->selectShapes(keep);
    statusBar()->showMessage(
        skipped > 0 ? tr("%1: %2 shape(s) skipped, the class does not allow their type.")
                          .arg(label.name)
                          .arg(skipped)
                    : tr("Set %1 shape(s) to %2.").arg(selected.size()).arg(label.name),
        3000);
}

void PicAnnotate::jumpToUnannotated(int step)
{
    if (!project.hasSource())
        return;
    const int frame = FrameSearch::nextUnannotated(project, project.currentIndex(), step);
    if (frame < 0) {
        statusBar()->showMessage(step > 0 ? tr("No unannotated frame after this one.")
                                          : tr("No unannotated frame before this one."), 3000);
        return;
    }
    onFrameRequested(frame);
}

void PicAnnotate::jumpToKeyframe(int step)
{
    if (!project.hasSource())
        return;
    const int frame = FrameSearch::nextKeyframe(project, project.currentIndex(), step);
    if (frame < 0) {
        statusBar()->showMessage(step > 0 ? tr("No keyframe after this one.")
                                          : tr("No keyframe before this one."), 3000);
        return;
    }
    onFrameRequested(frame);
}

bool PicAnnotate::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == ui->graphicsView && event->type() == QEvent::Resize && imageAdjustPanel
        && imageAdjustPanel->isVisible()) {
        placeImageAdjustPanel();
    }
    if (watched == ui->graphicsView->viewport() && takesDrop(event))
        return true;
    return QMainWindow::eventFilter(watched, event);
}

void PicAnnotate::placeImageAdjustPanel()
{
    const int margin = 12;
    imageAdjustPanel->move(ui->graphicsView->width() - imageAdjustPanel->width() - margin, margin);
}

void PicAnnotate::scheduleTimelineMarkers()
{
    if (timelineMarkersPending)
        return;
    timelineMarkersPending = true;
    QTimer::singleShot(0, this, &PicAnnotate::updateTimelineMarkers);
}

void PicAnnotate::updateTimelineMarkers()
{
    countDrafts();
    timelineMarkersPending = false;
    frameNavigator->setMarkers(FrameSearch::framesWithOwnShapes(project),
                               FrameSearch::allKeyframes(project));
}

QVector<AnnoShape> PicAnnotate::copiesOfSelection() const
{
    QVector<AnnoShape> copies;
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    for (int index : ui->graphicsView->selectedShapeIndices()) {
        if (index < 0 || index >= shapes.size())
            continue;
        // A copy is a plain shape on whatever frame it lands on: no track, and
        // placed by a person.
        AnnoShape shape = shapes.at(index);
        shape.setTrackId(-1);
        shape.setSource(ShapeSource::Manual);
        shape.setLocked(false);
        QVariantMap attributes = shape.attributes();
        attributes.remove(QLatin1String(kOccludedAttribute));
        shape.setAttributes(attributes);
        copies.append(shape);
    }
    return copies;
}

void PicAnnotate::copySelection()
{
    const QVector<AnnoShape> copies = copiesOfSelection();
    if (copies.isEmpty())
        return;
    shapeClipboard = copies;
    clipboardFrame = project.currentIndex();
    clipboardClasses.clear();
    for (const LabelClass &label : std::as_const(project).labelSchema().classes())
        clipboardClasses.insert(label.id, label.name);
    clipboardFromBefore = false;
    statusBar()->showMessage(tr("Copied %1 shape(s).").arg(shapeClipboard.size()), 2000);
}

void PicAnnotate::pasteClipboard()
{
    QVector<AnnoShape> shapes = shapeClipboard;
    QStringList unknown;
    if (clipboardFromBefore) {
        // The number of a class is that of another class in another project, or of none.
        for (AnnoShape &shape : shapes) {
            const QString name = clipboardClasses.value(shape.labelId());
            const LabelClass *label = std::as_const(project).labelSchema().findClassByName(name);
            shape.setLabelId(label && label->allows(shape.type()) ? label->id : -1);
            if (shape.labelId() < 0 && !name.isEmpty() && !unknown.contains(name))
                unknown << name;
        }
    }
    pasteShapes(shapes, clipboardFrame == project.currentIndex(), tr("Paste shapes"));
    if (!unknown.isEmpty()) {
        statusBar()->showMessage(tr("This project has no such class: %1. The pasted shapes have no class yet; give them one with Edit Label.")
                                     .arg(unknown.join(QStringLiteral(", "))), 10000);
    }
}

void PicAnnotate::pasteShapes(const QVector<AnnoShape> &shapes, bool offsetIfOverlapping,
                              const QString &commandText)
{
    if (shapes.isEmpty() || !project.hasSource())
        return;
    const int frameIndex = project.currentIndex();

    // Pasted onto the frame they came from, the copies are nudged so they do
    // not sit exactly on top of the originals; the nudge goes up-left instead
    // when down-right would leave the image.
    QPointF offset;
    if (offsetIfOverlapping) {
        QRectF extent;
        for (const AnnoShape &shape : shapes)
            extent = extent.united(shape.boundingRect());
        const QSize size = project.currentFrame().size();
        offset = QPointF(12, 12);
        if (extent.right() + 12 > size.width() || extent.bottom() + 12 > size.height())
            offset = QPointF(-12, -12);
    }

    const int firstNew = std::as_const(project).annotationsAt(frameIndex).shapes().size();
    QVector<AnnoShape> copies = shapes;
    ShapeEdits::tieAnew(&copies, project.resolvedShapes(frameIndex));
    annotations->beginCompound(commandText);
    for (AnnoShape &shape : copies) {
        shape.setId(QUuid::createUuid().toString(QUuid::WithoutBraces));
        if (!offset.isNull()) {
            if (shape.type() == ShapeType::Rect) {
                shape.setRect(shape.rect().translated(offset));
            } else {
                QVector<QPointF> points = shape.points();
                for (QPointF &point : points)
                    point += offset;
                shape.setPoints(points);
            }
        }
        annotations->addShape(frameIndex, shape);
    }
    annotations->endCompound();

    // Frame shapes come before track shapes, so the new ones are a run starting
    // where the frame's own shapes used to end.
    QVector<int> pasted;
    for (int i = 0; i < shapes.size(); ++i)
        pasted.append(firstNew + i);
    ui->graphicsView->selectShapes(pasted);
}

void PicAnnotate::duplicateSelection()
{
    // Not through the clipboard: duplicating does not replace what Ctrl+V would paste.
    pasteShapes(copiesOfSelection(), true, tr("Duplicate shapes"));
}

void PicAnnotate::convertBoxPolygons()
{
    const int converted = annotations->convertBoxPolygonsToRects();
    if (converted == 0) {
        statusBar()->showMessage(tr("No polygon in this project is just a box's four corners."),
                                 5000);
        return;
    }
    statusBar()->showMessage(tr("Converted %n polygon(s) to boxes. Undo reverts all of them.", "",
                                converted),
                             8000);
}

void PicAnnotate::repeatPreviousFrame()
{
    const int frameIndex = project.currentIndex();
    if (!project.hasSource() || frameIndex <= 0)
        return;
    // The previous frame's own shapes; its tracks already continue onto this one.
    QVector<AnnoShape> shapes = std::as_const(project).annotationsAt(frameIndex - 1).shapes();
    for (AnnoShape &shape : shapes) {
        shape.setSource(ShapeSource::Manual);
        shape.setLocked(false);
    }
    if (shapes.isEmpty()) {
        statusBar()->showMessage(tr("The previous frame has no shapes of its own."), 3000);
        return;
    }
    pasteShapes(shapes, false, tr("Repeat previous frame"));
    statusBar()->showMessage(tr("Copied %1 shape(s) from the previous frame.").arg(shapes.size()),
                             3000);
}

bool PicAnnotate::simpleTrackerFiles(QString *backbone, QString *neckhead, QString *error)
{
    // NanoTrack beside the executable, else the copy built into it. OpenCV's
    // tracker only opens files, so a built-in model is unpacked to the cache once.
    const auto nanoTrackModel = [error](const QString &fileName) {
        const QString beside = ModelManager::programDirectory() + QLatin1Char('/') + fileName;
        if (QFileInfo::exists(beside))
            return beside;
        const QString builtIn = BundledModels::directory() + QLatin1Char('/') + fileName;
        if (!QFileInfo::exists(builtIn))
            return beside;   // so the error names where it was expected
        return BundledModels::onDisk(builtIn, error);
    };
    *backbone = nanoTrackModel(QStringLiteral("nanotrack_backbone_sim.onnx"));
    *neckhead = nanoTrackModel(QStringLiteral("nanotrack_head_sim.onnx"));
    return !backbone->isEmpty() && !neckhead->isEmpty();
}

bool PicAnnotate::startTrackingShape(int shapeIndex, QString *errorOut)
{
    // Stop playback up front rather than relying on trackingStarted to do it, so
    // the playback timer cannot fire once more between here and the run starting.
    frameNavigator->setInteractionEnabled(false);

    QString error, backbone, neckhead;
    if (!simpleTrackerFiles(&backbone, &neckhead, &error)
        || !trackController->setModelPaths(backbone, neckhead, &error)) {
        setTrackingUiActive(false);
        if (errorOut)
            *errorOut = error;
        return false;
    }

    trackController->startTracking(shapeIndex);

    // startTracking() rejects unsuitable shapes and failed tracker init without
    // ever emitting trackingStarted, so the lock has to be released here.
    if (!trackController->isTracking()) {
        setTrackingUiActive(false);
        return false;
    }
    return true;
}

void PicAnnotate::onTrackSelected(int trackId)
{
    // Mirror the panel's selection in the canvas so the two stay in step.
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    for (int i = 0; i < shapes.size(); ++i) {
        if (shapes.at(i).trackId() == trackId) {
            ui->graphicsView->selectShape(i);
            return;
        }
    }
}

void PicAnnotate::onDeleteTrackRequested(int trackId)
{
    const AnnoTrack *track = project.tracks().track(trackId);
    if (!track)
        return;

    const auto reply = QMessageBox::question(
        this, "Delete Track",
        QString("Delete track %1 and all %2 of its keyframes?")
            .arg(trackId).arg(track->keyframeCount()),
        QMessageBox::Yes | QMessageBox::No);
    if (reply != QMessageBox::Yes)
        return;

    annotations->deleteTrack(trackId);
}

void PicAnnotate::onDeleteKeyframeRequested(int trackId, int frameIndex)
{
    annotations->removeTrackKeyframe(trackId, frameIndex);
}

void PicAnnotate::onEndTrackRequested(int trackId, int frameIndex)
{
    annotations->endTrackAt(trackId, frameIndex);
}

void PicAnnotate::onToggleOutsideRequested(int trackId, int frameIndex)
{
    const AnnoTrack *track = project.tracks().track(trackId);
    if (!track)
        return;

    const bool alreadyOutside = track->hasKeyframeAt(frameIndex)
                             && track->keyframes().value(frameIndex).outside;
    annotations->setTrackOutside(trackId, frameIndex, !alreadyOutside);
}

void PicAnnotate::onToggleOccludedRequested(int trackId, int frameIndex)
{
    const AnnoTrack *track = project.tracks().track(trackId);
    if (!track)
        return;

    const bool alreadyOccluded = track->hasKeyframeAt(frameIndex)
                              && track->keyframes().value(frameIndex).occluded;
    annotations->setTrackOccluded(trackId, frameIndex, !alreadyOccluded);
}

