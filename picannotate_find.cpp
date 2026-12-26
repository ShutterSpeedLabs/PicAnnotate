// The main window's commands around finding objects: by text, as outlines, as tracks.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "ai/autoannotator.h"
#include "ai/autotrackrun.h"
#include "ai/followrun.h"
#include "ai/modelmanager.h"
#include "ai/outlinerun.h"
#include "ai/textdetector.h"
#include "core/activity.h"
#include "core/annotationcontroller.h"
#include "ui/annotationgraphicsview.h"
#include "ui/findtracksdialog.h"
#include "ui/followdialog.h"
#include "ui/modelmanagerdialog.h"
#include "ui/outlinedialog.h"
#include "ui/predictionpanel.h"
#include "ui/trackpanel.h"

#include <QMessageBox>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QStatusBar>

void PicAnnotate::setupFindCommands()
{
    outlineRun = new OutlineRun(&project, annotations, this);
    autoTrackRun = new AutoTrackRun(&project, annotations, predictionController, this);
    followRun = new FollowRun(&project, annotations, this);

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
    command(tr("Follow with SAM..."), "actionFollow_Shapes",
            tr("Follow the selected boxes or outlines through the video"), [this] { followShapes(); });
    connect(trackPanel, &TrackPanel::followRequested, this, &PicAnnotate::followShapes);
    ui->menuAI->insertSeparator(ui->actionClassify_Shape);

    connect(followRun, &FollowRun::started, this, [this](int frames) {
        setModelRunUiActive(true);
        showRunProgress(tr("Follow with SAM"), tr("Loading SAM..."), frames, [this] { followRun->cancel(); });
    });
    connect(followRun, &FollowRun::progress, this, [this](int done, int total, int visible) {
        moveRunProgress(done, visible > 0 ? tr("Frame %1 of %2").arg(done).arg(total) : tr("Frame %1 of %2: out of sight").arg(done).arg(total));
    });
    connect(followRun, &FollowRun::finished, this, [this](int objects, int frames, const QString &error) {
        closeRunProgress();
        setModelRunUiActive(false);
        displayCurrentFrame();
        if (!error.isEmpty() && !runsForAgent) {
            showModelProblem(tr("Follow with SAM"), error, ModelTask::SamVideo);
            return;
        }
        const QString said = objects > 0 ? tr("%n object(s) followed over %1 frames.", nullptr, objects).arg(frames)
                                         : tr("Nothing was followed: SAM lost sight of it at once.");
        trackPanel->setStatusText(said);
        statusBar()->showMessage(said, 10000);
    });

    // All of them block the window while they run: what they look at must not change.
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
            statusBar()->showMessage(((left > 0 ? tr("%1 boxes became outlines; %2 stayed boxes, as no outline fits them.").arg(outlined).arg(left)
                                               : tr("%1 boxes became outlines.").arg(outlined)) + QLatin1Char(' ') + outlineRun->warning()).trimmed(), 10000);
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

void PicAnnotate::followShapes()
{
    if (project.frameCount() < 2) {
        QMessageBox::information(this, tr("Follow with SAM"), tr("Open a video, or a folder with the frames of one, first."));
        return;
    }
    if (runInProgress)
        return;
    const QVector<AnnoShape> shapes = std::as_const(project).resolvedShapes(project.currentIndex());
    QVector<int> chosen;
    for (int index : ui->graphicsView->selectedShapeIndices()) {
        if (FollowRun::canFollow(shapes.value(index)))
            chosen.append(index);
    }
    if (chosen.isEmpty()) {
        QMessageBox::information(this, tr("Follow with SAM"), tr("Select a box or an outline to follow first. It can be several."));
        return;
    }
    const auto needed = [this] {
        const ModelManager &manager = ModelManager::instance();
        QString why;
        if (manager.isUsable(manager.selectedModelId(ModelTask::SamVideo), &why))
            return true;
        showModelProblem(tr("Follow with SAM"), why, ModelTask::SamVideo);
        return manager.isUsable(manager.selectedModelId(ModelTask::SamVideo));
    };
    if (!needed())
        return;
    // A model that was fetched meanwhile is in the list of the next one.
    for (bool again = true; again;) {
        again = false;
        FollowDialog dialog(project, chosen, this);
        connect(&dialog, &FollowDialog::modelsRequested, &dialog, [this, &dialog, &again] {
            ModelManagerDialog models(&dialog);
            models.showTask(ModelTask::SamVideo);
            models.exec();
            again = true;
            dialog.reject();
        });
        if (dialog.exec() != QDialog::Accepted)
            continue;
        QString error;
        if (!followRun->start(dialog.settings(), &error))
            showModelProblem(tr("Follow with SAM"), error, ModelTask::SamVideo);
        return;
    }
}

void PicAnnotate::showRunProgress(const QString &title, const QString &text, int steps, const std::function<void()> &cancel)
{
    runTitle = title;
    Activity::say(QStringLiteral("work"), title);
    if (runsForAgent)
        return;
    runProgress = new QProgressDialog(text, tr("Stop"), 0, steps, this);
    runBar = new QProgressBar(runProgress);
    runBar->setRange(0, steps);
    runProgress->setBar(runBar);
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
    if (!runTitle.isEmpty())
        Activity::say(QStringLiteral("work"), tr("%1: %2").arg(runTitle, text));
    if (!runProgress || runProgress->wasCanceled())
        return;
    runProgress->setLabelText(text);
    if (runBar)
        runBar->setValue(done);
}

void PicAnnotate::closeRunProgress()
{
    runTitle.clear();
    Activity::say(QStringLiteral("work"), QString());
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
