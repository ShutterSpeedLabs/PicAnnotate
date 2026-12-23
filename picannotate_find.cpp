// The main window's commands around finding objects: by text, as outlines, as tracks.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "ai/autoannotator.h"
#include "ai/autotrackrun.h"
#include "ai/modelmanager.h"
#include "ai/outlinerun.h"
#include "ai/textdetector.h"
#include "core/annotationcontroller.h"
#include "ui/annotationgraphicsview.h"
#include "ui/findtracksdialog.h"
#include "ui/modelmanagerdialog.h"
#include "ui/outlinedialog.h"
#include "ui/predictionpanel.h"
#include "ui/trackpanel.h"

#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QStatusBar>

void PicAnnotate::setupFindCommands()
{
    outlineRun = new OutlineRun(&project, annotations, this);
    autoTrackRun = new AutoTrackRun(&project, annotations, predictionController, this);

    const auto command = [this](const QString &text, const char *name, const QString &tip, auto handler) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        action->setToolTip(tip);
        connect(action, &QAction::triggered, this, handler);
        ui->menuAI->insertAction(ui->actionClassify_Shape, action);
        return action;
    };
    command(tr("Find by Text..."), "actionFind_By_Text",
            tr("Write what to look for, and a model finds it on the images"), [this] { showFindByText(); });
    command(tr("Boxes to Outlines..."), "actionBoxes_To_Outlines",
            tr("Have SAM trace the objects in boxes that are there already"), [this] { makeOutlines(); });
    command(tr("Find Tracks..."), "actionFind_Tracks",
            tr("Find the objects of a video and follow each of them"), [this] { findTracks(); });
    ui->menuAI->insertSeparator(ui->actionClassify_Shape);

    // Both block the window while they run: what they look at must not change.
    connect(outlineRun, &OutlineRun::started, this, [this](int frames) {
        setModelRunUiActive(true);
        showRunProgress(tr("Boxes to Outlines"), tr("Loading SAM..."), frames, [this] { outlineRun->cancel(); });
    });
    connect(outlineRun, &OutlineRun::progress, this, [this](int done, int total, int outlined) {
        moveRunProgress(done, tr("Image %1 of %2: %3 outlines").arg(done).arg(total).arg(outlined));
    });
    connect(outlineRun, &OutlineRun::finished, this, [this](int outlined, int left, const QString &error) {
        closeRunProgress();
        setModelRunUiActive(false);
        displayCurrentFrame();
        if (!error.isEmpty() && !runsForAgent)
            showModelProblem(tr("Boxes to Outlines"), error, ModelTask::SamEncoder);
        else
            statusBar()->showMessage(left > 0 ? tr("%1 boxes became outlines; %2 stayed boxes, as no outline fits them.").arg(outlined).arg(left)
                                              : tr("%1 boxes became outlines.").arg(outlined), 10000);
    });
    connect(autoTrackRun, &AutoTrackRun::started, this, [this](int frames) {
        setModelRunUiActive(true);
        showRunProgress(tr("Find Tracks"), tr("Loading the model..."), frames, [this] { autoTrackRun->cancel(); });
    });
    connect(autoTrackRun, &AutoTrackRun::progress, this, [this](int done, int total, int boxes) {
        moveRunProgress(done, tr("Frame %1 of %2: %3 boxes").arg(done).arg(total).arg(boxes));
    });
    connect(autoTrackRun, &AutoTrackRun::finished, this, [this](int tracks, int known, const QString &error) {
        const bool stopped = runProgress && runProgress->wasCanceled();
        closeRunProgress();
        setModelRunUiActive(false);
        displayCurrentFrame();
        if (!error.isEmpty() && !stopped && !runsForAgent) {
            showModelProblem(tr("Find Tracks"), error, ModelTask::Detection);
            return;
        }
        QString said = stopped ? tr("Stopped; no tracks were added.")
                       : tracks > 0 ? tr("%n track(s) were added.", nullptr, tracks)
                                    : tr("No new tracks were found.");
        if (known > 0)
            said += QLatin1Char(' ') + tr("%n object(s) had a track already.", nullptr, known);
        trackPanel->setStatusText(said);
        statusBar()->showMessage(said, 10000);
    });
}

void PicAnnotate::showRunProgress(const QString &title, const QString &text, int steps, const std::function<void()> &cancel)
{
    if (runsForAgent)
        return;
    runProgress = new QProgressDialog(text, tr("Stop"), 0, steps, this);
    runProgress->setWindowTitle(title);
    runProgress->setWindowModality(Qt::WindowModal);
    runProgress->setMinimumDuration(0);
    runProgress->setAutoClose(false);
    runProgress->setAutoReset(false);
    runProgress->setMinimumWidth(380);
    runProgress->setValue(0);
    connect(runProgress, &QProgressDialog::canceled, this, [this, cancel] {
        // It ends after the image that is being looked at.
        if (runProgress)
            runProgress->setLabelText(tr("Stopping..."));
        cancel();
    });
}

void PicAnnotate::moveRunProgress(int done, const QString &text)
{
    if (!runProgress || runProgress->wasCanceled())
        return;
    runProgress->setLabelText(text);
    runProgress->setValue(done);
}

void PicAnnotate::closeRunProgress()
{
    if (!runProgress)
        return;
    runProgress->hide();
    runProgress->deleteLater();
    runProgress = nullptr;
}

void PicAnnotate::showModelProblem(const QString &title, const QString &problem, ModelTask task)
{
    const ModelManager &manager = ModelManager::instance();
    if (manager.isUsable(manager.selectedModelId(task))) {
        QMessageBox::warning(this, title, problem);
        return;
    }
    // Most likely the model is not here yet: from here to where it can be had.
    QMessageBox box(QMessageBox::Information, title, problem, QMessageBox::Cancel, this);
    QPushButton *open = box.addButton(tr("Open Model Manager"), QMessageBox::AcceptRole);
    box.setDefaultButton(open);
    box.exec();
    if (box.clickedButton() != open)
        return;
    ModelManagerDialog dialog(this);
    dialog.showTask(task);
    dialog.exec();
}

QStringList PicAnnotate::phrasesToFind() const
{
    const QStringList written = TextDetector::phrasesFrom(predictionPanel->phrases());
    if (!written.isEmpty())
        return written;
    // Nothing written: what the project is about, by the names that say what it is.
    QStringList names;
    for (const LabelClass &label : project.labelSchema().classes()) {
        const QString name = label.trainingName();
        if (!name.isEmpty() && !names.contains(name, Qt::CaseInsensitive))
            names.append(name);
    }
    return names;
}

void PicAnnotate::showFindByText()
{
    predictionDock->show();
    predictionDock->raise();
    predictionPanel->startFindByText();
}

void PicAnnotate::makeOutlines()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, tr("Boxes to Outlines"), tr("Open a source first."));
        return;
    }
    if (outlineRun->isRunning() || runInProgress)
        return;
    QStringList selected;
    const QVector<AnnoShape> shapes = std::as_const(project).resolvedShapes(project.currentIndex());
    for (int index : ui->graphicsView->selectedShapeIndices()) {
        if (index >= 0 && index < shapes.size() && shapes.at(index).type() == ShapeType::Rect && shapes.at(index).trackId() < 0)
            selected.append(shapes.at(index).id());
    }
    OutlineDialog dialog(project, selected, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    QString error;
    if (!outlineRun->start(dialog.selection(), &error))
        showModelProblem(tr("Boxes to Outlines"), error, ModelTask::SamEncoder);
}

void PicAnnotate::findTracks()
{
    if (project.frameCount() < 2) {
        QMessageBox::information(this, tr("Find Tracks"), tr("Open a video, or a folder with the frames of one, first."));
        return;
    }
    if (autoTrackRun->isRunning() || runInProgress)
        return;
    FindTracksDialog dialog(project, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const AutoTrackRun::Settings settings = dialog.settings();
    QString error;
    if (!autoTrackRun->start(settings, &error)) {
        closeRunProgress();
        setModelRunUiActive(false);
        showModelProblem(tr("Find Tracks"), error, settings.task);
    }
}
