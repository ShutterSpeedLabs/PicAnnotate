// The main window's commands around training a detector, and models for classes of images.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "ai/autoannotator.h"
#include "ai/chatserver.h"
#include "ai/clipcontroller.h"
#include "ai/draftwriter.h"
#include "ai/followrun.h"
#include "ai/livetrack.h"
#include "ai/imageclassifier.h"
#include "ai/imageindex.h"
#include "ai/samcontroller.h"
#include "core/annotationcontroller.h"
#include "ui/classifydialog.h"
#include "ui/detectortrainwindow.h"
#include "ui/explorerwindow.h"
#include "ui/textpanel.h"
#include "remote/remotetunnel.h"
#include "remote/workplace.h"

#include <QMenu>
#include <QMessageBox>
#include <QProgressDialog>
#include <QStatusBar>
#include <QUrl>

#include <algorithm>

void PicAnnotate::setupTrainCommands()
{
    imageClassRun = new ImageClassRun(&project, this);
    const auto command = [this](const QString &text, const char *name, const QString &tip, QAction *before, auto handler) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        action->setToolTip(tip);
        connect(action, &QAction::triggered, this, handler);
        ui->menuAI->insertAction(before, action);
        return action;
    };
    QAction *language = findChild<QAction *>(QStringLiteral("actionTrain_Model"));
    command(tr("Train a Detector..."), "actionTrain_Detector",
            tr("Train a model of your own on this project: boxes, outlines, turned boxes, keypoints or classes of images"),
            language ? language : ui->actionModel_Manager, [this] { openDetectorTraining(); });
    command(tr("Classes of Images..."), "actionClassify_Images", tr("Have a model that you trained say what class each image is"),
            ui->actionClassify_Shape, [this] { classifyImages(); });

    connect(imageClassRun, &ImageClassRun::started, this, [this](int frames) {
        setModelRunUiActive(true);
        showRunProgress(tr("Classes of Images"), tr("Loading the model..."), frames, [this] { imageClassRun->cancel(); });
    });
    connect(imageClassRun, &ImageClassRun::progress, this, [this](int done, int total) {
        moveRunProgress(done, tr("Image %1 of %2").arg(done).arg(total));
    });
    connect(imageClassRun, &ImageClassRun::finished, this, [this](const QVector<ImageClassRun::Answer> &answers, const QString &error) {
        closeRunProgress();
        setModelRunUiActive(false);
        displayCurrentFrame();
        if (!classifyDialog || runsForAgent)
            return;
        // What was answered before a problem came up is worth as much as the rest.
        if (error.isEmpty() || !answers.isEmpty())
            classifyDialog->setAnswers(answers);
        classifyDialog->setNote(!error.isEmpty() ? error
                                                 : (tr("%n image(s) looked at. Double-click a class to see its images, the least sure ones first.", nullptr, int(answers.size()))
                                                    + QLatin1Char(' ') + imageClassRun->warning()).trimmed());
    });
}

void PicAnnotate::makeRoomForTraining(const std::function<void()> &then)
{
    // Drafts and a training do not fit on one card: what is being written ends, and the
    // chat model leaves its memory.
    draftWriter->stop();
    draftWriter->release();
    autoAnnotator->release();
    followRun->release();
    liveTrack->release();
    samController->release();
    clipController->release();
    similarImages->release();
    imageClassRun->release();
    const ChatServer::Settings settings = ChatServer::Settings::saved();
    const QString host = QUrl(settings.url).host();
    // The card that is wanted is the one of the computer that trains.
    const bool sameCard = WorkPlace::isAway() ? RemoteTunnel::computerOf(QUrl(settings.url)) == WorkPlace::computerId()
                                              : host == QLatin1String("localhost") || host.startsWith(QLatin1String("127."));
    if (settings.model.isEmpty() || !sameCard) {
        then();
        return;
    }
    auto *server = new ChatServer(this);
    server->unloadModel(settings, [server, then] {
        server->deleteLater();
        then();
    });
}

void PicAnnotate::openDetectorTraining()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, tr("Train a Detector"), tr("Open the images with their labels first."));
        return;
    }
    if (!detectorTrainWindow) {
        DetectorTrainWindow::Host host;
        host.makeRoom = [this](const std::function<void()> &then) { makeRoomForTraining(then); };
        host.beforeWriting = [this] {
            textPanel->commitPending();
            return holdProjectStill();
        };
        host.keepSplit = [this](const DatasetSplit &split) {
            if (split == project.datasetSplit())
                return;
            project.setDatasetSplit(split);
            unsavedOutsideUndo = true;
            updateWindowModifiedState();
        };
        host.setNotes = [this](const ProjectNotes &notes) {
            project.setNotes(notes);
            unsavedOutsideUndo = true;
            updateWindowModifiedState();
        };
        detectorTrainWindow = new DetectorTrainWindow(project, host, this);
        detectorTrainWindow->setAttribute(Qt::WA_DeleteOnClose);
        connect(detectorTrainWindow, &DetectorTrainWindow::scoreRequested, this, [this] { openExplorer(ExplorerWindow::Scores); });
        connect(detectorTrainWindow, &DetectorTrainWindow::unsureRequested, this, [this] {
            if (openExplorer(ExplorerWindow::Scores))
                statusBar()->showMessage(tr("Make a new run over all images, then press Least Sure Images."), 10000);
        });
        connect(detectorTrainWindow, &DetectorTrainWindow::classifyRequested, this, &PicAnnotate::classifyImages);
    }
    detectorTrainWindow->show();
    detectorTrainWindow->raise();
    detectorTrainWindow->activateWindow();
}

void PicAnnotate::classifyImages()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, tr("Classes of Images"), tr("Open a source first."));
        return;
    }
    if (!classifyDialog) {
        classifyDialog = new ClassifyDialog(project, this);
        classifyDialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(classifyDialog, &ClassifyDialog::runRequested, this, [this] {
            if (runInProgress)
                return;
            QList<int> frames;
            for (int frame = 0; frame < project.frameCount(); ++frame) {
                const bool wanted = classifyDialog->where() == ClassifyDialog::AllImages
                                    || (classifyDialog->where() == ClassifyDialog::ThisImage ? frame == project.currentIndex()
                                                                                           : std::as_const(project).annotationsAt(frame).imageClasses().isEmpty());
                if (wanted)
                    frames << frame;
            }
            QString error;
            if (!imageClassRun->start(frames, &error)) {
                closeRunProgress();
                setModelRunUiActive(false);
                classifyDialog->setNote(error);
            }
        });
        connect(classifyDialog, &ClassifyDialog::lookRequested, this, [this](const QVector<int> &frames, const QString &title, const QHash<int, QString> &notes) {
            if (openExplorer(ExplorerWindow::Images))
                explorer->showThese(frames, title, notes);
        });
        connect(classifyDialog, &ClassifyDialog::takeRequested, this, [this](const QHash<int, QStringList> &classes) {
            const int changed = giveImageClasses(classes);
            classifyDialog->setNote(tr("%n image(s) have a class now that did not have it. Undo takes them all back.", nullptr, changed));
        });
    }
    classifyDialog->show();
    classifyDialog->raise();
    classifyDialog->activateWindow();
}

int PicAnnotate::giveImageClasses(const QHash<int, QStringList> &classes)
{
    ImageClassSet set = std::as_const(project).imageClasses();
    bool added = false;
    for (const QStringList &names : classes) {
        for (const QString &name : names) {
            if (!set.schema.findClassByAnyName(name)) {
                set.schema.ensureClass(name);
                added = true;
            }
        }
    }
    if (added) {
        project.setImageClasses(set);
        unsavedOutsideUndo = true;
        updateWindowModifiedState();
    }
    int changed = 0;
    annotations->beginCompound(tr("Classes for %n image(s)", nullptr, int(classes.size())));
    QList<int> frames = classes.keys();
    std::sort(frames.begin(), frames.end());
    for (int frame : std::as_const(frames)) {
        FrameAnnotations updated = std::as_const(project).annotationsAt(frame);
        QVector<int> ids = set.onlyOne ? QVector<int>() : updated.imageClasses();
        for (const QString &name : classes.value(frame)) {
            const LabelClass *label = set.schema.findClassByAnyName(name);
            if (label && !ids.contains(label->id))
                ids.append(label->id);
        }
        if (ids == updated.imageClasses())
            continue;
        updated.setImageClasses(ids);
        if (updated.status() == ReviewStatus::Unlabeled)
            updated.setStatus(ReviewStatus::InProgress);
        annotations->setFrameAnnotations(frame, updated, tr("Classes of an image"));
        ++changed;
    }
    annotations->endCompound();
    refreshImageClassPanel();
    return changed;
}
