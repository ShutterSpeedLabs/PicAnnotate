// AI > Suggest Labels: one window for everything that models can suggest.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "ai/classproposer.h"
#include "core/activity.h"
#include "core/annotationcontroller.h"
#include "ai/draftwriter.h"
#include "ai/predictioncontroller.h"
#include "ai/predictionstore.h"
#include "ai/suggestrun.h"
#include "remote/workplace.h"
#include "ui/classifydialog.h"
#include "ui/predictionpanel.h"
#include "ui/suggestdialog.h"

#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>

#include <algorithm>

void PicAnnotate::setupSuggestCommands()
{
    suggestRun = new SuggestRun(&project, annotations, predictionStore, predictionController, this);
    classProposer = new ClassProposer(&project, this);
    auto *action = new QAction(tr("Suggest Labels..."), this);
    action->setObjectName(QStringLiteral("actionSuggest_Labels"));
    action->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+G")));
    action->setToolTip(tr("Have AI models suggest boxes, outlines, tracks, texts and classes for all images"));
    connect(action, &QAction::triggered, this, [this] { openSuggest(); });
    ui->menuAI->insertAction(ui->menuAI->actions().value(0), action);
    ui->menuAI->insertSeparator(ui->menuAI->actions().value(1));

    connect(classProposer, &ClassProposer::progress, this, [this](int done, int total) {
        if (suggestDialog)
            suggestDialog->showProgress(tr("Looking at what is there"), done, total);
    });
    connect(classProposer, &ClassProposer::finished, this, [this](const ClassProposer::Proposal &proposal) {
        if (!suggestDialog)
            return;
        suggestDialog->setRunning(false);
        suggestDialog->showProposal(proposal);
    });
    connect(suggestRun, &SuggestRun::progress, this, [this](const QString &what, int done, int total) {
        if (suggestDialog)
            suggestDialog->showProgress(what, done, total);
        Activity::say(QStringLiteral("suggest"), tr("%1, image %2 of %3").arg(what).arg(std::min(done + 1, total)).arg(total));
    });
    connect(suggestRun, &SuggestRun::finished, this, [this] { suggestEnded(); });
}

void PicAnnotate::openSuggest()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, tr("Suggest Labels"), tr("Open images or a video first."));
        return;
    }
    if (!suggestDialog) {
        suggestDialog = new SuggestDialog(project, this);
        suggestDialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(suggestDialog, &SuggestDialog::proposeRequested, this, [this](const ChatServer::Settings &server, const QString &about) {
            QString error;
            if (classProposer->start(server, about, 20, &error))
                suggestDialog->setRunning(true, true);
            else
                suggestDialog->say(error, true);
        });
        connect(suggestDialog, &SuggestDialog::runRequested, this, [this](const QList<int> &frames) { startSuggesting(frames); });
        connect(suggestDialog, &SuggestDialog::pauseRequested, this, [this] {
            if (classProposer->isRunning()) {
                classProposer->stop();
                suggestDialog->setRunning(false);
                suggestDialog->say(tr("Stopped."));
            }
            suggestRun->pause();
        });
        connect(suggestDialog, &SuggestDialog::acceptImageRequested, this, [this] { acceptSuggestedImage(); });
        connect(suggestDialog, &SuggestDialog::nextRequested, this, [this] { nextSuggested(); });
        connect(suggestDialog, &QObject::destroyed, this, [this] {
            classProposer->stop();
            suggestRun->pause();
        });
    }
    suggestDialog->show();
    suggestDialog->raise();
    suggestDialog->activateWindow();
    suggestDialog->refresh();
}

void PicAnnotate::startSuggesting(const QList<int> &frames)
{
    if (runInProgress) {
        suggestDialog->say(tr("Another model is running. Wait until it has finished."), true);
        return;
    }
    // The computer is for this run; afterwards everything else runs where it did.
    placeBeforeSuggest = WorkPlace::computerId();
    if (suggestDialog->computer() != placeBeforeSuggest)
        WorkPlace::instance().setComputer(suggestDialog->computer());
    suggestedFrames = frames;
    QString error;
    if (!suggestRun->start(frames, suggestDialog->plan(), &error)) {
        if (WorkPlace::computerId() != placeBeforeSuggest)
            WorkPlace::instance().setComputer(placeBeforeSuggest);
        suggestDialog->say(error, true);
        return;
    }
    setModelRunUiActive(true);
    suggestDialog->setRunning(true);
}

void PicAnnotate::suggestEnded()
{
    Activity::say(QStringLiteral("suggest"), QString());
    setModelRunUiActive(false);
    if (WorkPlace::computerId() != placeBeforeSuggest)
        WorkPlace::instance().setComputer(placeBeforeSuggest);
    const SuggestRun::Summary summary = suggestRun->summary();
    const QList<int> left = suggestRun->left();
    if (project.hasSource())
        displayCurrentFrame();
    if (suggestDialog) {
        QList<int> done = suggestedFrames;
        done.removeIf([&](int frame) { return left.contains(frame); });
        suggestDialog->setRunning(false);
        suggestDialog->noteFinished(done);
        suggestDialog->showSummary(summary, int(left.size()));
    }
    // Classes of images are looked at in the window that also shows those of one's own model.
    QVector<ImageClassRun::Answer> answers;
    for (auto it = suggestRun->imageClasses().constBegin(); it != suggestRun->imageClasses().constEnd(); ++it) {
        ImageClassRun::Answer answer;
        answer.frame = it.key();
        for (const QString &name : it.value())
            answer.classes.append({name, 1.0f});
        if (!answer.classes.isEmpty())
            answers.append(answer);
    }
    if (answers.isEmpty())
        return;
    std::sort(answers.begin(), answers.end(), [](const ImageClassRun::Answer &a, const ImageClassRun::Answer &b) { return a.frame < b.frame; });
    classifyImages();
    if (classifyDialog) {
        classifyDialog->setAnswers(answers);
        classifyDialog->setNote(tr("Suggested by %1. It does not say how sure it is.").arg(suggestRun->plan().server.model));
    }
}

void PicAnnotate::acceptSuggestedImage()
{
    const int frame = project.currentIndex();
    if (frame < 0)
        return;
    annotations->beginCompound(tr("Accept the suggestions for an image"));
    const int objects = predictionController->acceptFrame(frame);
    const int texts = DraftWriter::acceptDrafts(&project, annotations, frame);
    annotations->endCompound();
    displayCurrentFrame();
    if (suggestDialog)
        suggestDialog->say(objects + texts > 0 ? tr("Accepted: %1 objects and %2 texts. Undo takes them back.").arg(objects).arg(texts) : tr("There is nothing to accept on this image."));
    if (objects + texts > 0)
        nextSuggested();
}

void PicAnnotate::nextSuggested()
{
    const int count = project.frameCount();
    for (int k = 1; k <= count; ++k) {
        const int frame = (project.currentIndex() + k) % count;
        if (predictionStore->visibleCount(frame) > 0 || DraftWriter::draftsOn(project, frame) > 0) {
            onFrameRequested(frame);
            predictionDock->show();
            return;
        }
    }
    if (suggestDialog)
        suggestDialog->say(tr("Nothing is left to check."));
}
