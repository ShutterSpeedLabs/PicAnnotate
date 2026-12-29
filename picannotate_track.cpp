// Tracking while the user watches: LiveTrackRun, its part of the Tracking panel and the canvas.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "ai/labelmistakes.h"
#include "ai/livetrack.h"
#include "ai/modelmanager.h"
#include "ai/predictioncontroller.h"
#include "ai/predictionstore.h"
#include "core/annotationcontroller.h"
#include "remote/workplace.h"
#include "ui/annotationgraphicsview.h"
#include "ui/framenavigator.h"
#include "ui/modelmanagerdialog.h"
#include "ui/trackpanel.h"

#include <QApplication>
#include <QMessageBox>
#include <QStatusBar>

void PicAnnotate::setupLiveTracking()
{
    liveTrack = new LiveTrackRun(&project, annotations, predictionStore, this);
    trackPanel->setLiveSettings(liveTrack->settings());
    showLiveModels();
    trackPanel->setLiveSettings(liveTrack->settings());    // the model is in the list only now

    connect(trackPanel, &TrackPanel::liveRequested, this, &PicAnnotate::toggleLiveTracking);
    connect(trackPanel, &TrackPanel::liveStopRequested, liveTrack, &LiveTrackRun::stop);
    connect(trackPanel, &TrackPanel::liveSettingsChanged, liveTrack, &LiveTrackRun::setSettings);
    connect(trackPanel, &TrackPanel::moreModelsRequested, this, [this] {
        ModelManagerDialog dialog(this);
        dialog.showTask(ModelTask::SamVideo);
        dialog.exec();
        showLiveModels();
        trackPanel->setLiveSettings(liveTrack->settings());
    });
    connect(trackPanel, &TrackPanel::lostHasLeft, liveTrack, &LiveTrackRun::hasLeft);
    connect(trackPanel, &TrackPanel::lostIsHere, this, [this](int trackId) {
        liveTrack->placeHere(trackId);
        onTrackSelected(trackId);       // to be moved at once
        ui->graphicsView->setFocus();
    });
    const auto modelsChanged = [this] {
        showLiveModels();
        trackPanel->setLiveSettings(liveTrack->settings());
    };
    connect(&ModelManager::instance(), &ModelManager::availabilityChanged, this, modelsChanged);
    connect(&WorkPlace::instance(), &WorkPlace::stateChanged, this, modelsChanged);

    connect(liveTrack, &LiveTrackRun::said, trackPanel, &TrackPanel::setStatusText);
    connect(liveTrack, &LiveTrackRun::frameAdvanced, this, &PicAnnotate::displayCurrentFrame);
    connect(liveTrack, &LiveTrackRun::stateChanged, this, &PicAnnotate::showLiveState);
    connect(liveTrack, &LiveTrackRun::paused, this, [this](LiveTrackRun::Why why, const QString &text) {
        ui->graphicsView->setClickTakesPredictions(why == LiveTrackRun::Why::New);
        if (why != LiveTrackRun::Why::User)
            ui->graphicsView->setFocus();
        statusBar()->showMessage(text, 10000);
    });
    connect(liveTrack, &LiveTrackRun::finished, this, [this](int, int, const QString &error) {
        if (!error.isEmpty())
            showModelProblem(tr("Tracking"), error, ModelTask::SamVideo);
    });

    connect(ui->graphicsView, &AnnotationGraphicsView::touchedWhileWatching, liveTrack, &LiveTrackRun::pause);
    connect(ui->graphicsView, &AnnotationGraphicsView::spaceTapped, this, [this] {
        if (liveTrack->isActive())
            toggleLiveTracking();
    });
    connect(ui->graphicsView, &AnnotationGraphicsView::predictionClicked, this,
            [this](const QString &id) { onAcceptPredictionRequested(project.currentIndex(), id); });
    connect(ui->graphicsView, &AnnotationGraphicsView::predictionsAnswered, this, [this](bool taken) {
        if (taken)
            onAcceptFramePredictionsRequested(project.currentIndex());
        else
            predictionController->rejectFrame(project.currentIndex());
    });
}

void PicAnnotate::showLiveModels()
{
    const ModelManager &manager = ModelManager::instance();
    const auto shortName = [](const ModelSpec &spec) { return spec.displayName.section(QStringLiteral(" — "), 0, 0); };
    QVector<QPair<QString, QString>> models;
    QString automatic;
    const QString chosen = LiveTrackRun::modelFor(LiveTrackRun::Settings());
    for (const ModelSpec &spec : manager.registry().modelsForTask(ModelTask::SamVideo)) {
        if (!manager.isUsable(spec.id))
            continue;
        models.append({shortName(spec), spec.id});
        if (spec.id == chosen)
            automatic = shortName(spec);
    }
    trackPanel->setLiveModels(models, automatic);
}

void PicAnnotate::showLiveState()
{
    QVector<QPair<int, QString>> lost;
    for (int id : liveTrack->lostTracks()) {
        const AnnoTrack *track = std::as_const(project).tracks().track(id);
        const LabelClass *label = track ? std::as_const(project).labelSchema().findClass(track->labelId()) : nullptr;
        lost.append({id, tr("%1, track %2").arg(label ? label->name : tr("no class")).arg(id)});
    }
    trackPanel->setLive(liveTrack->state(), lost);
    const bool running = liveTrack->isRunning();
    ui->graphicsView->setOnlyWatching(running);
    if (running || !liveTrack->isActive())
        ui->graphicsView->setClickTakesPredictions(false);
    if (running != runInProgress)
        setTrackingUiActive(running);
}

void PicAnnotate::toggleLiveTracking()
{
    if (liveTrack->isRunning()) {
        liveTrack->pause();
        return;
    }
    startLiveTracking({});
}

void PicAnnotate::startLiveTracking(const QStringList &only)
{
    if (!project.hasSource() || project.frameCount() < 2) {
        QMessageBox::information(this, tr("Tracking"), tr("Open a video, or a folder with the frames of one, first."));
        return;
    }
    if (runInProgress)
        return;
    if (frameNavigator->isPlaying())
        frameNavigator->togglePlayback();
    // What is half drawn is not on the frame yet: it would be forgotten here.
    ui->graphicsView->finishDrawing();
    QString error, backbone, neckhead;
    if (LiveTrackRun::modelFor(liveTrack->settings()) == QLatin1String(LiveTrackRun::kSimple) && !simpleTrackerFiles(&backbone, &neckhead, &error)) {
        QMessageBox::warning(this, tr("Tracking"), error);
        return;
    }
    liveTrack->setSimpleModel(backbone, neckhead);
    if (!liveTrack->start(only, &error)) {
        if (LiveTrackRun::modelFor(liveTrack->settings()).isEmpty())
            showModelProblem(tr("Tracking"), error, ModelTask::SamVideo);
        else
            QMessageBox::information(this, tr("Tracking"), error);
    }
}

void PicAnnotate::onStartTrackingRequested()
{
    const QVector<AnnoShape> shapes = std::as_const(project).resolvedShapes(project.currentIndex());
    QStringList only;
    for (int index : ui->graphicsView->selectedShapeIndices()) {
        if (index >= 0 && index < shapes.size())
            only.append(LabelMistakes::refOf(shapes.at(index)));
    }
    if (only.isEmpty()) {
        QMessageBox::information(this, tr("Tracking"), tr("Select a box or an outline first. It can be several."));
        return;
    }
    startLiveTracking(only);
}
