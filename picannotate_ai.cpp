// The main window's commands around texts by a model, training one and comparing it.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "ai/autoannotator.h"
#include "ai/chatserver.h"
#include "ai/draftwriter.h"
#include "ai/followrun.h"
#include "ai/gputrials.h"
#include "ai/modelmanager.h"
#include "ai/predictionstore.h"
#include "core/annotationcontroller.h"
#include "ui/annotationgraphicsview.h"
#include "ui/comparedialog.h"
#include "ui/draftsdialog.h"
#include "ui/mediapanel.h"
#include "ui/textpanel.h"
#include "ui/trainwindow.h"

#include <QDockWidget>
#include <QMessageBox>
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>
#include <QStatusBar>
#include <QTimer>

#include <algorithm>

void PicAnnotate::setupAiCommands()
{
    draftWriter = new DraftWriter(&project, annotations, this);

    connect(&GpuTrials::instance(), &GpuTrials::finished, this, [this](ExecutionProvider provider) {
        const GpuTrial trial = GpuTrials::result(provider);
        // What does not work is said in Preferences; only good news is worth a line here.
        if (trial.state == GpuTrial::State::Works)
            statusBar()->showMessage(GpuTrials::describe(provider, trial), 8000);
    });
    connect(&ModelManager::instance(), &ModelManager::preferredProviderChanged, this, &PicAnnotate::updateModelStatus);
    // After the window is there and quiet: a card is tried beside the program.
    QTimer::singleShot(4000, this, [] { ModelManager::instance().tryGraphicsCards(); });

    const auto command = [this](const QString &text, const char *name, const QString &tip, auto handler) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        action->setToolTip(tip);
        connect(action, &QAction::triggered, this, handler);
        ui->menuAI->insertAction(ui->actionModel_Manager, action);
        return action;
    };
    command(tr("Write Drafts with AI..."), "actionWrite_Drafts",
            tr("Have an AI model on this computer or your network write captions, questions and more, for you to check"),
            [this] { openDraftsDialog(); });
    command(tr("Next Draft to Check"), "actionNext_Draft", tr("Go to the next image with a text that a model wrote"),
            [this] { goToNextDraft(); });
    command(tr("Accept Drafts on This Image"), "actionAccept_Drafts", QString(), [this] { acceptDraftsHere(); });
    command(tr("Discard Drafts on This Image"), "actionDiscard_Drafts", QString(), [this] { discardDraftsHere(); });
    command(tr("Discard All Drafts..."), "actionDiscard_All_Drafts", QString(), [this] { discardAllDrafts(); });
    ui->menuAI->insertSeparator(ui->actionModel_Manager);
    command(tr("Train a Model..."), "actionTrain_Model",
            tr("Train a vision-language model on an exported dataset, on this computer"), [this] { openTrainWindow(); });
    command(tr("Compare a Trained Model with the Labels..."), "actionCompare_Model",
            tr("See where a trained model's answers differ from the labels"), [this] { compareModel(); });
    ui->menuAI->insertSeparator(ui->actionModel_Manager);

    connect(textPanel, &TextPanel::nextDraftRequested, this, [this] { goToNextDraft(); });
    connect(textPanel, &TextPanel::acceptDraftsRequested, this, [this] { acceptDraftsHere(); });
    connect(textPanel, &TextPanel::discardDraftsRequested, this, [this] { discardDraftsHere(); });
    connect(draftWriter, &DraftWriter::finished, this, [this] {
        const DraftWriter::Summary &summary = draftWriter->summary();
        if (summary.texts > 0)
            showTextPanel();   // where they are checked
        if (!summary.stopped)
            statusBar()->showMessage(summary.error.isEmpty() ? tr("The drafts are written.") : summary.error, 8000);
    });
}

void PicAnnotate::openDraftsDialog()
{
    if (!draftsDialog) {
        draftsDialog = new DraftsDialog(&project, draftWriter, this);
        connect(draftsDialog, &DraftsDialog::aboutToStart, this, [this] { textPanel->commitPending(); });
        connect(draftsDialog, &DraftsDialog::nextDraftRequested, this, [this] { goToNextDraft(); });
        connect(draftsDialog, &DraftsDialog::classAdded, this, [this] {
            annotations->notifyLabelSchemaChanged();
            unsavedOutsideUndo = true;   // classes are not on the undo stack
            updateWindowModifiedState();
        });
    }
    draftsDialog->refresh();
    draftsDialog->show();
    draftsDialog->raise();
    draftsDialog->activateWindow();
}

void PicAnnotate::countDrafts()
{
    int images = 0;
    const QMap<int, FrameAnnotations> &stored = std::as_const(project).storedFrames();
    for (auto it = stored.begin(); it != stored.end(); ++it)
        images += DraftWriter::draftsOn(std::as_const(project), it.key()) > 0 ? 1 : 0;
    imagesWithDrafts = images;
    showDraftsWaiting();
}

void PicAnnotate::showDraftsWaiting()
{
    const int here = project.currentIndex() >= 0 ? DraftWriter::draftsOn(project, project.currentIndex()) : 0;
    textPanel->setDraftsWaiting(here, imagesWithDrafts);
}

void PicAnnotate::goToNextDraft()
{
    textPanel->commitPending();
    // The first one after this image; at the end, from the start again.
    int first = -1, next = -1;
    const QMap<int, FrameAnnotations> &stored = std::as_const(project).storedFrames();
    for (auto it = stored.begin(); it != stored.end() && next < 0; ++it) {
        if (DraftWriter::draftsOn(std::as_const(project), it.key()) == 0)
            continue;
        if (first < 0)
            first = it.key();
        if (it.key() > project.currentIndex())
            next = it.key();
    }
    const int target = next >= 0 ? next : first;
    if (target < 0) {
        statusBar()->showMessage(tr("There are no drafts to check."), 5000);
        return;
    }
    if (target != project.currentIndex())
        onFrameRequested(target);
    else
        statusBar()->showMessage(tr("This is the only image with drafts to check."), 5000);
    showTextPanel();
}

void PicAnnotate::showTextPanel()
{
    textDock->show();
    textDock->raise();
    // From its top, where the buttons for drafts are.
    if (auto *area = qobject_cast<QScrollArea *>(textDock->widget()))
        area->verticalScrollBar()->setValue(0);
}

// On a laptop's screen the panel is so low that the field for what was just added
// would be out of sight below its edge.
void PicAnnotate::makeRoomToType(QDockWidget *dock, QWidget *field)
{
    auto *area = qobject_cast<QScrollArea *>(dock->widget());
    if (!area)
        return;
    constexpr int kEnough = 300;
    if (!dock->isFloating() && dock->height() < kEnough) {
        // The panels above and below hold lists, which can be shorter.
        QList<QDockWidget *> docks{dock};
        QList<int> heights{dock->height()};
        for (QDockWidget *other : {labelDock, ui->dockFiles, trackDock, predictionDock}) {
            if (other->isFloating() || other->visibleRegion().isEmpty() || dockWidgetArea(other) != dockWidgetArea(dock))
                continue;
            const int least = other == labelDock ? 150 : 200;   // below there is a filter above the list
            const int more = std::clamp(kEnough - heights.first(), 0, std::max(0, other->height() - least));
            heights.first() += more;
            docks.append(other);
            heights.append(other->height() - more);
        }
        resizeDocks(docks, heights, Qt::Vertical);
    }
    // Once the panel has its new height and shows the fields of the new entry.
    QTimer::singleShot(50, area, [area, field = QPointer<QWidget>(field)] {
        if (!field || !area->widget()->isAncestorOf(field))
            return;
        // ensureWidgetVisible() is content with the text cursor.
        QScrollBar *bar = area->verticalScrollBar();
        const int top = field->mapTo(area->widget(), QPoint(0, 0)).y();
        const int lowest = top + field->height() + 8 - area->viewport()->height();
        bar->setValue(std::min(top, std::max(bar->value(), lowest)));
    });
}

void PicAnnotate::acceptDraftsHere()
{
    textPanel->commitPending();
    const int count = project.currentIndex() < 0
                          ? 0 : DraftWriter::acceptDrafts(&project, annotations, project.currentIndex());
    statusBar()->showMessage(count ? tr("%n draft(s) accepted.", nullptr, count)
                                   : tr("There are no drafts on this image."), 5000);
}

void PicAnnotate::discardDraftsHere()
{
    textPanel->commitPending();
    const int count = project.currentIndex() < 0
                          ? 0 : DraftWriter::discardDrafts(&project, annotations, project.currentIndex());
    statusBar()->showMessage(count ? tr("%n draft(s) discarded. Undo brings them back.", nullptr, count)
                                   : tr("There are no drafts on this image."), 5000);
}

void PicAnnotate::discardAllDrafts()
{
    textPanel->commitPending();
    int drafts = 0, images = 0;
    const QMap<int, FrameAnnotations> &stored = std::as_const(project).storedFrames();
    for (auto it = stored.begin(); it != stored.end(); ++it) {
        const int here = DraftWriter::draftsOn(std::as_const(project), it.key());
        drafts += here;
        images += here > 0 ? 1 : 0;
    }
    if (drafts == 0) {
        statusBar()->showMessage(tr("There are no drafts to check."), 5000);
        return;
    }
    if (QMessageBox::question(this, tr("Discard All Drafts"),
                              tr("Remove %1 drafts from %2 images? Accepted and corrected texts stay. Undo brings the "
                                 "drafts back.").arg(drafts).arg(images)) != QMessageBox::Yes) {
        return;
    }
    DraftWriter::discardDrafts(&project, annotations, -1);
}

void PicAnnotate::refreshMediaPanel()
{
    MediaPanel::Source source;
    source.frames = project.hasSource() ? project.frameCount() : 0;
    source.video = project.isVideoSource();
    source.rate = project.clipRate();
    source.current = project.currentIndex();
    mediaPanel->setContents(source, std::as_const(project).mediaTexts());
}

void PicAnnotate::openTrainWindow()
{
    if (!trainWindow) {
        trainWindow = new TrainWindow([this](const std::function<void()> &then) {
            // Drafts and a training do not fit on one card: what is being written ends,
            // and the chat model leaves its memory.
            draftWriter->stop();
            autoAnnotator->release();
            followRun->release();
            const ChatServer::Settings settings = ChatServer::Settings::saved();
            const QString host = QUrl(settings.url).host();
            if (settings.model.isEmpty() || (host != QLatin1String("localhost") && !host.startsWith(QLatin1String("127.")))) {
                then();
                return;
            }
            auto *server = new ChatServer(this);
            server->unloadModel(settings, [server, then] {
                server->deleteLater();
                then();
            });
        }, this);
        connect(trainWindow, &TrainWindow::exportRequested, this, &PicAnnotate::on_actionExport_Dataset_triggered);
        connect(trainWindow, &TrainWindow::compareRequested, this, &PicAnnotate::compareModel);
    }
    trainWindow->show();
    trainWindow->raise();
    trainWindow->activateWindow();
}

void PicAnnotate::compareModel(const QString &answers)
{
    if (!project.hasSource()) {
        QMessageBox::information(this, tr("Compare a Trained Model"), tr("Open the project that the model was trained on first."));
        return;
    }
    textPanel->commitPending();
    if (!compareDialog) {
        compareDialog = new CompareDialog(
            [this](const QString &path) {
                textPanel->commitPending();
                return ModelAnswers::compare(project, path);
            },
            [this](int frame) { return project.frameLabel(frame); }, this);
        compareDialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(compareDialog, &CompareDialog::imageRequested, this, &PicAnnotate::showComparedImage);
        connect(compareDialog, &CompareDialog::frameRequested, this, [this](int frame) {
            onFrameRequested(frame);
            textDock->show();
            textDock->raise();
        });
    }
    compareDialog->show();
    compareDialog->raise();
    compareDialog->activateWindow();
    compareDialog->open(answers);
}

void PicAnnotate::showComparedImage(const ModelAnswers::Image &image)
{
    // What the model found besides the labels, as predictions: drawn dashed, and
    // accepted with the same keys and buttons as those of a detector.
    QVector<Prediction> predictions;
    const auto add = [&](int index) {
        const ModelAnswers::Found &found = image.found.at(index);
        Prediction one;
        one.box = found.box;
        one.points = {found.box.topLeft(), found.box.bottomRight()};
        one.score = 1.0f;
        // Accepting goes by the class's name in the project, which may not be the one
        // it is trained with.
        const LabelClass *label = std::as_const(project).labelSchema().findClass(found.labelId);
        one.modelClassName = label ? label->name : found.label;
        one.labelId = found.labelId;
        one.modelId = QStringLiteral("trained-model");
        predictions.append(one);
    };
    for (int index : image.extra)
        add(index);
    for (const auto &pair : image.otherClass)
        add(pair.second);
    predictionStore->setFramePredictions(image.frame, predictions);
    QVector<int> shapes = image.missed;
    for (const auto &pair : image.otherClass)
        shapes.append(pair.first);
    showCheckedFrame(image.frame, shapes);
}
