// The main window's commands around AI services: which there are, boxes and classes from
// them, and projects whose images stay here.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "ai/spending.h"
#include "ai/aiservices.h"
#include "core/annotationcontroller.h"
#include "ui/aifinddialog.h"
#include "ui/aiservicesdialog.h"
#include "ui/classifydialog.h"
#include "ui/makeimagesdialog.h"

#include <QLocale>
#include <QApplication>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>

// A service has cost as much as the user allowed for one run.
void PicAnnotate::askAboutCost(double spent, double limit)
{
    // Nobody is there who could answer: an agent never spends more than was allowed.
    if (runsForAgent) {
        Spending::instance().stop();
        return;
    }
    QMessageBox box(QMessageBox::Question, tr("AI Services"),
                    tr("This run has cost %1 US dollars so far. That is your limit of %2 dollars.").arg(spent, 0, 'f', 2).arg(limit, 0, 'f', 2),
                    QMessageBox::NoButton, QApplication::activeModalWidget() ? QApplication::activeModalWidget() : this);
    box.setObjectName(QStringLiteral("costLimitReached"));
    box.setInformativeText(tr("What is done is kept. Nothing is sent while this window is open."));
    QPushButton *on = box.addButton(tr("Go On for Another %1 Dollars").arg(limit, 0, 'f', 2), QMessageBox::AcceptRole);
    box.setDefaultButton(box.addButton(tr("Stop Here"), QMessageBox::RejectRole));
    box.exec();
    if (box.clickedButton() == on)
        Spending::instance().goOn();
    else
        Spending::instance().stop();
}

void PicAnnotate::setupServiceCommands()
{
    connect(&Spending::instance(), &Spending::reached, this, &PicAnnotate::askAboutCost);
    findRun = new VlmFindRun(&project, predictionStore, this);
    const auto command = [this](const QString &text, const char *name, const QString &tip, QAction *before, auto handler) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        action->setToolTip(tip);
        connect(action, &QAction::triggered, this, handler);
        ui->menuAI->insertAction(before, action);
        return action;
    };
    command(tr("Boxes and Classes by an AI Model..."), "actionAI_Find", tr("A vision-language model, on your own computers or at a service, looks for what you name"),
            ui->actionClassify_Shape, [this] { openAiFind(); });
    command(tr("New Training Images..."), "actionMake_Images", tr("Have an image model on your computer make images of rare cases, or new surroundings for labelled objects"),
            ui->actionModel_Manager, [this] {
        if (!project.hasSource()) {
            QMessageBox::information(this, tr("New Training Images"), tr("Open images first."));
            return;
        }
        MakeImagesDialog dialog(project, this);
        dialog.exec();
    });
    command(tr("AI Services..."), "actionAI_Services", tr("AI models on your computers and on the internet, with your own keys"), ui->actionModel_Manager, [this] {
        AiServicesDialog dialog(this);
        dialog.exec();
    });

    stayHereAction = new QAction(tr("Images Stay Here"), this);
    stayHereAction->setObjectName(QStringLiteral("actionImages_Stay_Here"));
    stayHereAction->setCheckable(true);
    stayHereAction->setToolTip(tr("Lock this project: its images are never sent to a service on the internet, whatever is switched on"));
    connect(stayHereAction, &QAction::triggered, this, [this](bool on) {
        if (!on && QMessageBox::question(this, tr("Images Stay Here"), tr("Unlock this project? Services on the internet that are switched on can then be given its images.")) != QMessageBox::Yes) {
            stayHereAction->setChecked(true);
            return;
        }
        ProjectNotes notes = project.notes();
        notes.imagesStayHere = on;
        project.setNotes(notes);
        unsavedOutsideUndo = true;
        updateWindowModifiedState();
        takeProjectLock();
        statusBar()->showMessage(on ? tr("Locked: the images of this project stay on your own computers.") : tr("The project is not locked any more."), 6000);
    });
    menuDataset->addAction(stayHereAction);

    connect(findRun, &VlmFindRun::started, this, [this](int frames) {
        setModelRunUiActive(true);
        showRunProgress(tr("Asking the AI Model"), tr("Image 1 of %1. The first one can take longer.").arg(frames), frames, [this] { findRun->stop(); });
    });
    connect(findRun, &VlmFindRun::progress, this, [this](int done, int total) { moveRunProgress(done, tr("Image %1 of %2").arg(std::min(done + 1, total)).arg(total)); });
    connect(findRun, &VlmFindRun::finished, this, [this] {
        closeRunProgress();
        setModelRunUiActive(false);
        showFindResult();
    });
    takeProjectLock();
}

void PicAnnotate::takeProjectLock()
{
    const bool locked = std::as_const(project).notes().imagesStayHere;
    AiServices::setLocked(locked);
    if (stayHereAction)
        stayHereAction->setChecked(locked);
}

void PicAnnotate::openAiFind()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, tr("Boxes and Classes by an AI Model"), tr("Open images first."));
        return;
    }
    if (!aiFindDialog) {
        aiFindDialog = new AiFindDialog(project, this);
        aiFindDialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(aiFindDialog, &AiFindDialog::runRequested, this, [this] {
            const VlmFindRun::Setup setup = aiFindDialog->setup();
            setup.server.save();
            QString error;
            if (!findRun->start(aiFindDialog->frames(), setup, &error))
                aiFindDialog->setNote(error);
        });
    }
    aiFindDialog->refresh();
    aiFindDialog->show();
    aiFindDialog->raise();
}

void PicAnnotate::showFindResult()
{
    const VlmFindRun::Summary &summary = findRun->summary();
    QStringList said;
    if (!summary.error.isEmpty())
        said << tr("Ended early: %1").arg(summary.error);
    else if (summary.stopped)
        said << tr("Stopped.");
    if (findRun->setup().boxes)
        said << tr("%1 found on %n image(s). Accept or reject them in the Predictions panel.", nullptr, summary.images - summary.failed).arg(summary.found);
    else
        said << tr("%1 of %n image(s) got a class.", nullptr, summary.images - summary.failed).arg(summary.found);
    if (summary.cost > 0.0)
        said << tr("It cost %1 US dollars.").arg(summary.cost, 0, 'f', summary.cost < 0.01 ? 4 : 2);
    if (!summary.problems.isEmpty())
        said << summary.problems.mid(0, 3).join(QStringLiteral("; ")) + QLatin1Char('.');
    if (aiFindDialog)
        aiFindDialog->setNote(said.join(QLatin1Char(' ')));
    else
        statusBar()->showMessage(said.join(QLatin1Char(' ')), 10000);
    if (findRun->setup().boxes)
        return;
    // Classes are looked at in the same window as those of one's own model.
    QVector<ImageClassRun::Answer> answers;
    for (auto it = findRun->imageClasses().constBegin(); it != findRun->imageClasses().constEnd(); ++it) {
        ImageClassRun::Answer answer;
        answer.frame = it.key();
        for (const QString &name : it.value())
            answer.classes.append({name, 1.0f});
        answers.append(answer);
    }
    if (answers.isEmpty())
        return;
    std::sort(answers.begin(), answers.end(), [](const ImageClassRun::Answer &a, const ImageClassRun::Answer &b) { return a.frame < b.frame; });
    classifyImages();
    if (classifyDialog) {
        classifyDialog->setAnswers(answers);
        classifyDialog->setNote(tr("From %1. It does not say how sure it is.").arg(findRun->setup().server.model));
    }
}
