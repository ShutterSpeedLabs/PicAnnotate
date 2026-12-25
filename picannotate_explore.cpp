// The main window's commands around the whole dataset: exploring it, and its quality.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "ai/imageindex.h"
#include "ai/predictionstore.h"
#include "ai/vlmcheck.h"
#include "core/annotationcontroller.h"
#include "ui/annotationgraphicsview.h"
#include "ui/explorerwindow.h"
#include "ui/framelistpanel.h"

#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>
#include <QUndoStack>

void PicAnnotate::setupExploreCommands()
{
    vlmCheckRun = new VlmCheckRun(&project, this);

    menuDataset = new QMenu(tr("Dataset"), this);
    menuDataset->setObjectName(QStringLiteral("menuDataset"));
    ui->menubar->insertMenu(ui->menuAI->menuAction(), menuDataset);
    const auto command = [this](const QString &text, const char *name, const QString &tip, auto handler) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        action->setToolTip(tip);
        connect(action, &QAction::triggered, this, handler);
        menuDataset->addAction(action);
        return action;
    };
    command(tr("Explore and Search..."), "actionExplore", tr("See all images or objects at once, search them, and change many in one step"),
            [this] { openExplorer(ExplorerWindow::Images); });
    command(tr("Map of Similar Images..."), "actionDataset_Map", tr("Every image as a dot: those that show similar things lie together"),
            [this] { openExplorer(ExplorerWindow::Map); });
    command(tr("Statistics..."), "actionStatistics", tr("How many objects of each class there are, how large they are and where they lie"),
            [this] { openExplorer(ExplorerWindow::Statistics); });
    menuDataset->addSeparator();
    command(tr("Check Quality..."), "actionCheck_Quality", tr("Find blurred, dark, broken and doubled images, and labels that cannot be right"),
            [this] {
                if (openExplorer(ExplorerWindow::Quality) && !explorer->quality())
                    explorer->checkQuality();
            });
    command(tr("Check Quality with AI Models..."), "actionCheck_Quality_AI",
            tr("Have vision-language models look for wrong classes, missing labels and texts that are not true"),
            [this] { openExplorer(ExplorerWindow::AiCheck); });
    menuDataset->addSeparator();
    leaveOutAction = command(tr("Leave This Image Out"), "actionLeave_Out", tr("Exports and training skip it; it stays in the project, and the file is not touched"),
                             [this] { leaveOut({project.currentIndex()}, leaveOutAction->isChecked()); });
    leaveOutAction->setCheckable(true);
}

bool PicAnnotate::openExplorer(int page)
{
    if (!project.hasSource()) {
        QMessageBox::information(this, tr("Explore Dataset"), tr("Open images or a video first."));
        return false;
    }
    if (!explorer) {
        ExplorerWindow::Host host;
        host.holdStill = [this] { return holdProjectStill(); };
        host.predictions = [this](int frame) { return predictionStore->visibleCount(frame); };
        host.like = [this](const QString &phrase, const std::function<void(const QSet<int> &, const QString &)> &done) {
            SimilarImages::Question question;
            question.kind = SimilarImages::Question::Kind::Words;
            question.words = phrase;
            question.count = 100;
            askSimilar([this, question](QString *error) { return similarImages->ask(question, error); },
                       [done](const QVector<ImageIndex::Match> &matches, const QString &error) {
                           QSet<int> frames;
                           for (const ImageIndex::Match &match : matches)
                               frames.insert(match.frame);
                           done(frames, error);
                       });
        };
        host.look = [this](const QVector<SimilarImages::Object> &objects, const std::function<void(const ImageIndex *, const QString &)> &done) {
            const bool ofObjects = !objects.isEmpty();
            SimilarImages::Question question;   // any question makes it look at every image
            question.frame = similarImages->frames().value(0);
            question.count = 1;
            askSimilar([this, objects, ofObjects, question](QString *error) {
                           return ofObjects ? similarImages->lookAt(objects, error) : similarImages->ask(question, error);
                       },
                       [this, ofObjects, done](const QVector<ImageIndex::Match> &, const QString &error) {
                           done(ofObjects ? &similarImages->objectIndex() : &similarImages->index(), error);
                       });
        };
        host.change = [this](const DatasetChange &change) { return changeDataset(change); };
        host.setNotes = [this](const ProjectNotes &notes) {
            project.setNotes(notes);
            unsavedOutsideUndo = true;
            updateWindowModifiedState();
        };
        host.findMistakes = [this] { findMistakes(); };
        host.askText = [this](const QString &title, const QString &label, const QStringList &known) {
            bool ok = false;
            const QString text = known.isEmpty() ? QInputDialog::getText(explorer, title, label, QLineEdit::Normal, QString(), &ok)
                                                 : QInputDialog::getItem(explorer, title, label, known, -1, true, &ok);
            return ok ? text.simplified() : QString();
        };
        host.vlm = vlmCheckRun;
        host.scoreRun = [this](ModelTask task, const QList<int> &frames, const std::function<void(const ModelRun &, const QString &)> &done) {
            QString error;
            if (!startScoring(task, frames, done, &error))
                showModelProblem(tr("Scores"), error, task);
        };
        host.allPredictions = [this] { return predictionStore->everything(); };
        host.index = [this]() -> const ImageIndex * { return similarImages->index().isEmpty() ? nullptr : &similarImages->index(); };
        explorer = new ExplorerWindow(project, host, this);
        explorer->setAttribute(Qt::WA_DeleteOnClose);
        connect(explorer, &ExplorerWindow::opened, this, &PicAnnotate::showExplored);
        connect(explorer, &ExplorerWindow::showOnlyRequested, this, [this](const QList<int> &frames, const QString &title) {
            framePanel->showOnly(frames, title);
            ui->dockFiles->show();
            ui->dockFiles->raise();
        });
        connect(annotations->undoStack(), &QUndoStack::indexChanged, explorer, &ExplorerWindow::projectChanged);
    }
    explorer->show();
    explorer->raise();
    explorer->activateWindow();
    explorer->showPage(ExplorerWindow::Page(page));
    return true;
}

void PicAnnotate::askSimilar(const std::function<bool(QString *)> &ask, const std::function<void(const QVector<ImageIndex::Match> &, const QString &)> &done)
{
    QString error;
    if (runInProgress) {
        done({}, tr("Something else is running. Try again when it has finished."));
        return;
    }
    similarAnswer = done;
    if (!ask(&error)) {
        similarAnswer = nullptr;
        done({}, error);
    }
}

void PicAnnotate::showExplored(int frame, const QString &shape)
{
    onFrameRequested(frame);
    const int index = shape.isEmpty() ? -1 : shapeByRef(frame, shape);
    ui->graphicsView->selectShapes(index >= 0 ? QVector<int>{index} : QVector<int>());
}

int PicAnnotate::changeDataset(const DatasetChange &change)
{
    const int changed = change.apply(&project, annotations);
    if (changed > 0) {
        if (change.kind == DatasetChange::Kind::SetPart) {
            unsavedOutsideUndo = true;
            updateWindowModifiedState();
        }
        framePanel->allFramesChanged();
        updateFrameDoneAction();
        refreshImageClassPanel();
    }
    return changed;
}

void PicAnnotate::leaveOut(const QList<int> &frames, bool out)
{
    DatasetChange change;
    change.kind = out ? DatasetChange::Kind::LeaveOut : DatasetChange::Kind::TakeBack;
    change.frames = frames;
    if (changeDataset(change) > 0) {
        statusBar()->showMessage(out ? tr("Left out: exports and training skip this image. Undo takes it back.")
                                     : tr("Taken back in."), 6000);
    }
}

QStringList PicAnnotate::knownTags() const
{
    QStringList tags;
    for (const FrameAnnotations &frame : project.storedFrames()) {
        for (const QString &tag : frame.tags()) {
            if (!tags.contains(tag, Qt::CaseInsensitive))
                tags << tag;
        }
    }
    tags.sort(Qt::CaseInsensitive);
    return tags;
}
