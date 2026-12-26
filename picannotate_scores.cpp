// The main window's commands around how good a model is, how far two people agree, and
// finding more of what is selected.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "ai/autoannotator.h"
#include "ai/labelcomparison.h"
#include "ai/modelmanager.h"
#include "ai/predictioncontroller.h"
#include "ai/scorerun.h"
#include "core/annotationcontroller.h"
#include "trackers/cvimageconvert.h"
#include "ui/annotationgraphicsview.h"
#include "ui/explorerwindow.h"
#include "ui/mistakesdialog.h"
#include "ui/predictionpanel.h"
#include "ui/progressrunner.h"
#include "ui/recentpaths.h"
#include "ui/filechooser.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QStatusBar>

void PicAnnotate::setupScoreCommands()
{
    scoreRun = new ScoreRun(&project, this);
    const auto command = [this](const QString &text, const char *name, const QString &tip, auto handler) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        action->setToolTip(tip);
        connect(action, &QAction::triggered, this, handler);
        return action;
    };
    QAction *scores = command(tr("Scores of a Model..."), "actionScores",
                              tr("Average precision, wrong classes and missed objects of a model on your images, and the images it is least sure of"),
                              [this] { openExplorer(ExplorerWindow::Scores); });
    QAction *compare = command(tr("Compare with Other Labels..."), "actionCompare_Labels",
                               tr("How far another person's labels for the same images agree with yours, and every difference"),
                               [this] { compareLabels(); });
    menuDataset->insertAction(leaveOutAction, scores);
    menuDataset->insertAction(leaveOutAction, compare);
    menuDataset->insertSeparator(leaveOutAction);
    QAction *more = command(tr("Find More Like These..."), "actionFind_Alike",
                            tr("The selected objects are the examples: a model finds others like them, without words or training"),
                            [this] { findAlike(); });
    ui->menuAI->insertAction(ui->actionClassify_Shape, more);

    connect(scoreRun, &ScoreRun::started, this, [this](int frames) {
        setModelRunUiActive(true);
        showRunProgress(tr("Scores"), tr("Loading the model..."), frames, [this] { scoreRun->cancel(); });
    });
    connect(scoreRun, &ScoreRun::progress, this, [this](int done, int total) {
        moveRunProgress(done, tr("Image %1 of %2").arg(done).arg(total));
    });
    connect(scoreRun, &ScoreRun::finished, this, [this](const ModelRun &run, const QString &error) {
        closeRunProgress();
        setModelRunUiActive(false);
        displayCurrentFrame();
        if (!scoreRun->warning().isEmpty())
            statusBar()->showMessage(scoreRun->warning(), 10000);
        if (const auto answer = std::exchange(scoreAnswer, nullptr))
            answer(run, error);
    });
    // A run for look-alikes is one like any other; its window tells what came of it.
    connect(autoAnnotator, &AutoAnnotator::finished, this, [this](int frames, int found, const QString &error) {
        if (!alikeRunning)
            return;
        alikeRunning = false;
        autoAnnotator->setTask(predictionPanel->selectedTask());
        autoAnnotator->detectorOptions().confidenceThreshold = float(alikeThresholdBefore);
        autoAnnotator->detectorOptions().examples.clear();   // whole images
        if (!alikeDialog)
            return;
        alikeDialog->setRunning(false);
        const QString said = found > 0 ? tr("%n found", nullptr, found) + tr(" on %n image(s). Accept or reject them in the Predictions panel.", nullptr, frames)
                                       : tr("Nothing like it was found on %n image(s).", nullptr, frames);
        alikeDialog->setNote(!error.isEmpty() ? error : autoAnnotator->warning().isEmpty() ? said : said + QStringLiteral("<br>") + autoAnnotator->warning());
        if (found > 0) {
            predictionDock->show();
            predictionDock->raise();
        }
    });
}

bool PicAnnotate::startScoring(ModelTask task, const QList<int> &frames, const std::function<void(const ModelRun &, const QString &)> &done, QString *error)
{
    if (runInProgress) {
        *error = tr("Something else is running. Try again when it has finished.");
        return false;
    }
    scoreAnswer = done;
    ScoreRun::Settings settings;
    settings.task = task;
    settings.frames = frames;
    if (!scoreRun->start(settings, error)) {
        scoreAnswer = nullptr;
        closeRunProgress();
        setModelRunUiActive(false);
        return false;
    }
    return true;
}

// ---- another set of labels --------------------------------------------------------------

void PicAnnotate::compareLabels()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, tr("Compare with Other Labels"), tr("Open the images with your labels first."));
        return;
    }
    QMessageBox box(QMessageBox::Question, tr("Compare with Other Labels"), tr("Where are the other labels for these images?"), QMessageBox::Cancel, this);
    box.setInformativeText(tr("A PicAnnotate project, a label file such as COCO, or a folder of label files. Nothing in it is changed."));
    QPushButton *file = box.addButton(tr("A File..."), QMessageBox::AcceptRole);
    QPushButton *folder = box.addButton(tr("A Folder..."), QMessageBox::AcceptRole);
    box.exec();
    const QString start = RecentPaths::dir(RecentPaths::Datasets);
    QString path;
    if (box.clickedButton() == file)
        path = FileChooser::getOpenFileName(this, tr("Other Labels"), start, tr("Labels (*.json *.xml *.txt *.csv *.jsonl);;All files (*)"));
    else if (box.clickedButton() == folder)
        path = FileChooser::getExistingDirectory(this, tr("Other Labels"), start);
    if (path.isEmpty())
        return;
    RecentPaths::remember(RecentPaths::Datasets, QFileInfo(path).absolutePath());
    LabelComparison::Result result;
    QString error;
    if (!compareLabelsWith(path, &result, &error)) {
        if (!error.isEmpty())
            QMessageBox::warning(this, tr("Compare with Other Labels"), error);
        return;
    }
    showDifferences(result, QFileInfo(path).fileName());
}

bool PicAnnotate::compareLabelsWith(const QString &path, LabelComparison::Result *result, QString *error)
{
    theirObjects.clear();
    const std::shared_ptr<void> still = holdProjectStill();
    bool ok = false;
    bool stopped = false;
    ProgressRunner::run(this, tr("Compare with Other Labels"), tr("Reading %1 of %2"), [&](const ProgressRunner::Progress &progress) {
        const auto keep = [&](int done, int total) {
            stopped = stopped || !progress(done, total);
            return !stopped;
        };
        Project theirs;
        ok = LabelComparison::read(project, path, &theirs, error, keep);
        if (ok && !stopped) {
            LabelComparison::Options options;
            options.progress = keep;
            *result = LabelComparison::compare(project, theirs, options);
        }
    });
    if (stopped)
        error->clear();
    return ok && !stopped;
}

void PicAnnotate::showDifferences(const LabelComparison::Result &result, const QString &name)
{
    if (mistakesDialog)
        mistakesDialog->close();
    mistakesDialog = new MistakesDialog(project, this);
    mistakesDialog->setAttribute(Qt::WA_DeleteOnClose);
    connectMistakes();
    mistakesDialog->setComparison(result, name);
    mistakesDialog->show();
}

int PicAnnotate::takeTheirs(const QVector<LabelMistake> &differences)
{
    int taken = 0;
    annotations->beginCompound(tr("Take %n label(s) of the other set", nullptr, int(differences.size())));
    for (const LabelMistake &one : differences) {
        // Of a track only its class can be taken; the rest is done in the Tracking panel.
        if (one.shape.startsWith(QLatin1String("track:")) && one.kind == LabelMistake::Kind::NothingThere)
            continue;
        taken += correctMistake(one) ? 1 : 0;
    }
    annotations->endCompound();
    return taken;
}

// ---- more like these ----------------------------------------------------------------------

QVector<LookAlike> PicAnnotate::selectedExamples(bool counter) const
{
    QVector<LookAlike> out;
    const int frame = project.currentIndex();
    const QVector<AnnoShape> shapes = std::as_const(project).resolvedShapes(frame);
    for (int index : ui->graphicsView->selectedShapeIndices()) {
        const AnnoShape shape = shapes.value(index);
        const QRectF box = shape.boundingRect();
        if (box.width() < 4.0 || box.height() < 4.0)
            continue;
        const LabelClass *label = std::as_const(project).labelSchema().findClass(shape.labelId());
        out.append({frame, shape.ref(), box, shape.labelId(), label ? label->name : QString(), counter});
    }
    return out;
}

void PicAnnotate::findAlike()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, tr("Find More Like These"), tr("Open a source first."));
        return;
    }
    const QVector<LookAlike> selected = selectedExamples(false);
    if (!alikeDialog) {
        alikeDialog = new LookAlikesDialog([this](const LookAlike &one) {
            const QImage image = project.frameAt(one.frame);
            const double room = 0.1 * std::max(one.box.width(), one.box.height());
            return image.copy(one.box.adjusted(-room, -room, room, room).toAlignedRect() & image.rect())
                .scaled(192, 144, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }, this);
        alikeDialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(alikeDialog, &LookAlikesDialog::addRequested, this, [this](bool counter) {
            const QVector<LookAlike> chosen = selectedExamples(counter);
            if (chosen.isEmpty())
                alikeDialog->setNote(tr("Select an object on the image first; draw a box around it if there is no label yet."));
            else
                alikeDialog->add(chosen);
        });
        connect(alikeDialog, &LookAlikesDialog::findRequested, this, [this] {
            QList<int> frames;
            const int here = project.currentIndex();
            switch (alikeDialog->where()) {
            case LookAlikesDialog::ThisImage: frames << here; break;
            case LookAlikesDialog::NextImages:
                for (int frame = here; frame < std::min(here + 21, project.frameCount()); ++frame)
                    frames << frame;
                break;
            default:
                for (int frame = 0; frame < project.frameCount(); ++frame) {
                    if (alikeDialog->where() == LookAlikesDialog::AllImages
                        || (std::as_const(project).resolvedShapes(frame).isEmpty() && !std::as_const(project).annotationsAt(frame).boxesComplete()))
                        frames << frame;
                }
            }
            QString error;
            if (!startFindingAlike(alikeDialog->examples(), frames, alikeDialog->likeness(), &error)) {
                alikeDialog->setNote(error);
                const ModelManager &manager = ModelManager::instance();
                if (!manager.isUsable(manager.selectedModelId(ModelTask::ExampleDetection)))
                    showModelProblem(tr("Find More Like These"), error, ModelTask::ExampleDetection);
            }
        });
    }
    alikeDialog->add(selected);
    alikeDialog->setNote(alikeDialog->examples().isEmpty() ? tr("Select an object on the image, then press Add the Selected.") : QString());
    alikeDialog->show();
    alikeDialog->raise();
}

bool PicAnnotate::startFindingAlike(const QVector<LookAlike> &examples, const QList<int> &frames, double likeness, QString *error)
{
    if (runInProgress) {
        *error = tr("Something else is running. Try again when it has finished.");
        return false;
    }
    if (frames.isEmpty()) {
        *error = tr("There are no such images.");
        return false;
    }
    QHash<int, cv::Mat> images;
    QVector<DetectionExample> shown;
    QStringList names;
    for (const LookAlike &one : examples) {
        if (!images.contains(one.frame))
            images.insert(one.frame, qImageToBgrMat(project.frameAt(one.frame)));
        DetectionExample example;
        example.image = images.value(one.frame);
        example.box = one.box;
        for (const AnnoShape &shape : std::as_const(project).resolvedShapes(one.frame)) {
            if (shape.ref() != one.shape)
                example.others.append(shape.boundingRect());
        }
        // Of an object without a class more objects without one cannot be made.
        example.className = one.className.isEmpty() ? tr("object") : one.className;
        if (!names.contains(example.className))
            names << example.className;
        example.classIndex = int(names.indexOf(example.className));
        example.counter = one.counter;
        shown.append(example);
    }
    autoAnnotator->setTask(ModelTask::ExampleDetection);
    autoAnnotator->setMakesOutlines(predictionPanel->wantsOutlines());
    alikeThresholdBefore = double(autoAnnotator->detectorOptions().confidenceThreshold);
    autoAnnotator->detectorOptions().examples = shown;
    autoAnnotator->detectorOptions().confidenceThreshold = float(likeness);
    alikeRunning = true;
    if (alikeDialog) {
        alikeDialog->setRunning(true);
        alikeDialog->setNote(tr("Looking. On a processor this takes some seconds for each image."));
    }
    const bool ok = autoAnnotator->runOnFrames(frames, error);
    if (!ok) {
        alikeRunning = false;
        autoAnnotator->detectorOptions().confidenceThreshold = float(alikeThresholdBefore);
        autoAnnotator->setTask(predictionPanel->selectedTask());
        if (alikeDialog)
            alikeDialog->setRunning(false);
        return false;
    }
    if (predictionStore->scoreThreshold() > likeness)
        predictionStore->setScoreThreshold(likeness);
    return true;
}
