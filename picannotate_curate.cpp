// The main window's commands around which labels are wrong and which images are alike.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "ai/imageindex.h"
#include "ai/labelmistakes.h"
#include "ai/predictioncontroller.h"
#include "core/annotationcontroller.h"
#include "core/shapeedits.h"
#include "ui/annotationgraphicsview.h"
#include "ui/framelistpanel.h"
#include "ui/mistakesdialog.h"
#include "ui/similardialog.h"

#include <QImageReader>
#include <QMessageBox>
#include <QProgressDialog>
#include <QStatusBar>
#include <QUuid>

void PicAnnotate::setupCurateCommands()
{
    mistakeRun = new LabelMistakeRun(&project, this);
    similarImages = new SimilarImages(&project, this);

    const auto command = [this](const QString &text, const char *name, const QString &tip, auto handler) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        action->setToolTip(tip);
        connect(action, &QAction::triggered, this, handler);
        ui->menuAI->insertAction(ui->actionClassify_Shape, action);
    };
    command(tr("Find Label Mistakes..."), "actionFind_Mistakes",
            tr("Have a model look at the labelled images, and see where it disagrees"), [this] { findMistakes(); });
    command(tr("Find Similar Images..."), "actionFind_Similar",
            tr("Images like this one, images that show what you write, or those worth labelling first"), [this] { findSimilar(); });
    ui->menuAI->insertSeparator(ui->actionClassify_Shape);

    connect(mistakeRun, &LabelMistakeRun::started, this, [this](int frames) {
        setModelRunUiActive(true);
        showRunProgress(tr("Find Label Mistakes"), tr("Loading the model..."), frames, [this] { mistakeRun->cancel(); });
    });
    connect(mistakeRun, &LabelMistakeRun::progress, this, [this](int done, int total) {
        moveRunProgress(done, tr("Image %1 of %2").arg(done).arg(total));
    });
    connect(mistakeRun, &LabelMistakeRun::finished, this, [this](const QVector<LabelMistake> &mistakes, const QString &error) {
        const bool stopped = runProgress && runProgress->wasCanceled();
        closeRunProgress();
        setModelRunUiActive(false);
        displayCurrentFrame();
        if (!mistakesDialog || runsForAgent)
            return;
        if (!error.isEmpty()) {
            showModelProblem(tr("Find Label Mistakes"), error, mistakesDialog->settings().task);
            return;
        }
        mistakesDialog->setMistakes(mistakes, rightLabels);
        if (stopped)
            mistakesDialog->setNote(tr("Stopped: only a part of the images was looked at."));
    });

    connect(similarImages, &SimilarImages::started, this, [this](int images) {
        setModelRunUiActive(true);
        if (images > 0)
            showRunProgress(tr("Find Similar Images"), tr("Loading the model..."), images, [this] { similarImages->cancel(); });
    });
    connect(similarImages, &SimilarImages::progress, this, [this](int done, int total) {
        moveRunProgress(done, tr("Looking at the images once: %1 of %2").arg(done).arg(total));
    });
    connect(similarImages, &SimilarImages::finished, this, [this](const QVector<ImageIndex::Match> &matches, const QString &error) {
        const bool stopped = runProgress && runProgress->wasCanceled();
        closeRunProgress();
        setModelRunUiActive(false);
        displayCurrentFrame();
        if (similarAnswer) {
            const auto answer = std::exchange(similarAnswer, nullptr);
            answer(matches, stopped ? tr("Stopped. What was looked at is kept.") : error);
            return;
        }
        if (!similarDialog || runsForAgent)
            return;
        if (stopped) {
            similarDialog->setNote(tr("Stopped. What was looked at is kept; press Find to go on."));
            return;
        }
        if (!error.isEmpty()) {
            showModelProblem(tr("Find Similar Images"), error, ModelTask::ClipImage);
            return;
        }
        similarDialog->setMatches(matches);
        similarDialog->setNote(((matches.isEmpty() ? tr("There is nothing else here.")
                                                   : tr("%n image(s). Click one to go to it.", nullptr, int(matches.size())))
                                + QLatin1Char(' ') + similarImages->warning()).trimmed());
    });
}

// ---- mistakes ---------------------------------------------------------------------------

void PicAnnotate::findMistakes()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, tr("Find Label Mistakes"), tr("Open a source first."));
        return;
    }
    if (mistakesDialog) {
        mistakesDialog->raise();
        mistakesDialog->activateWindow();
        return;
    }
    mistakesDialog = new MistakesDialog(project, this);
    mistakesDialog->setAttribute(Qt::WA_DeleteOnClose);
    connectMistakes();
    mistakesDialog->show();
}

void PicAnnotate::connectMistakes()
{
    connect(mistakesDialog, &MistakesDialog::lookRequested, this, [this] {
        if (runInProgress)
            return;
        setSuggestion(-1, {});
        const LabelMistakeRun::Settings settings = mistakesDialog->settings();
        QString error;
        if (!mistakeRun->start(settings, &error)) {
            closeRunProgress();
            setModelRunUiActive(false);
            showModelProblem(tr("Find Label Mistakes"), error, settings.task);
        }
    });
    connect(mistakesDialog, &MistakesDialog::mistakeSelected, this, &PicAnnotate::showMistake);
    connect(mistakesDialog, &MistakesDialog::takeRequested, this, [this](const LabelMistake &mistake) {
        if (!correctMistake(mistake))
            statusBar()->showMessage(tr("That label has been changed or deleted since."), 5000);
        setSuggestion(-1, {});
        mistakesDialog->removeCurrent();
    });
    connect(mistakesDialog, &MistakesDialog::rightRequested, this, [this](const LabelMistake &mistake) {
        if (!mistakesDialog->comparesLabels())
            rightLabels.insert(mistake.key());
        setSuggestion(-1, {});
        mistakesDialog->removeCurrent();
    });
    connect(mistakesDialog, &MistakesDialog::takeAllRequested, this, [this](const QVector<LabelMistake> &differences) {
        const int taken = takeTheirs(differences);
        setSuggestion(-1, {});
        mistakesDialog->removeListed();
        statusBar()->showMessage(tr("%n label(s) taken over. Undo takes them all back.", nullptr, taken), 8000);
    });
    connect(mistakesDialog, &QObject::destroyed, this, [this] { setSuggestion(-1, {}); });
}

int PicAnnotate::shapeByRef(int frame, const QString &ref) const
{
    const QVector<AnnoShape> shapes = project.resolvedShapes(frame);
    for (int i = 0; i < shapes.size(); ++i) {
        if (LabelMistakes::refOf(shapes.at(i)) == ref)
            return i;
    }
    return -1;
}

void PicAnnotate::setSuggestion(int frame, const Prediction &what)
{
    if (frame < 0 && suggestionFrame < 0)
        return;
    suggestionFrame = frame;
    suggestion = what;
    suggestion.id = QStringLiteral("suggestion");
    refreshPredictions();
}

void PicAnnotate::showMistake(const LabelMistake &mistake)
{
    onFrameRequested(mistake.frame);
    setSuggestion(mistake.kind == LabelMistake::Kind::NothingThere ? -1 : mistake.frame, mistake.found);
    const int index = mistake.shape.isEmpty() ? -1 : shapeByRef(mistake.frame, mistake.shape);
    ui->graphicsView->selectShapes(index >= 0 ? QVector<int>{index} : QVector<int>());
}

bool PicAnnotate::correctMistake(const LabelMistake &mistake)
{
    const int index = mistake.shape.isEmpty() ? -1 : shapeByRef(mistake.frame, mistake.shape);
    if (mistake.kind != LabelMistake::Kind::Missing && index < 0)
        return false;
    const AnnoShape shape = index >= 0 ? project.resolvedShapes(mistake.frame).at(index) : AnnoShape();
    switch (mistake.kind) {
    case LabelMistake::Kind::Missing: {
        const int labelId = mistake.labelId >= 0 ? mistake.labelId : predictionController->resolveLabelId(mistake.found.modelClassName);
        if (labelId < 0)
            return false;
        if (mistake.theirs.points().isEmpty()) {
            annotations->addShape(mistake.frame, mistake.found.toShape(labelId));
        } else {
            // Another person's label as it is, but a shape of its own.
            AnnoShape copy = mistake.theirs;
            copy.setId(QUuid::createUuid().toString(QUuid::WithoutBraces));
            copy.setLabelId(labelId);
            copy.setTrackId(-1);
            // The number that ties its parts may be that of another object here. The parts come
            // one at a time, so what the first one got is kept for the others.
            const QLatin1String objectKey(ShapeAttribute::kObjectGroup);
            const std::pair<int, QString> theirObject(mistake.frame, copy.attributes().value(objectKey).toString());
            if (!theirObject.second.isEmpty()) {
                if (!theirObjects.contains(theirObject)) {
                    QVector<AnnoShape> part{copy};
                    ShapeEdits::tieAnew(&part, project.resolvedShapes(mistake.frame));
                    theirObjects.insert(theirObject, part.first().attributes().value(objectKey).toString());
                }
                copy.setAttribute(objectKey, theirObjects.value(theirObject));
            }
            annotations->addShape(mistake.frame, copy);
        }
        return true;
    }
    case LabelMistake::Kind::OtherClass: {
        const int labelId = predictionController->resolveLabelId(mistake.found.modelClassName);
        if (labelId < 0)
            return false;
        if (shape.trackId() >= 0) {
            annotations->setTrackLabel(shape.trackId(), labelId);
        } else {
            AnnoShape changed = shape;
            changed.setLabelId(labelId);
            annotations->editShape(mistake.frame, index, changed, tr("Correct a class"));
        }
        return true;
    }
    case LabelMistake::Kind::Loose: {
        AnnoShape changed = shape;
        if (!mistake.theirs.points().isEmpty() && mistake.theirs.type() == shape.type()) {
            changed.setPoints(mistake.theirs.points());
            changed.setCurve(mistake.theirs.curve());
            changed.setRotation(mistake.theirs.rotation());
        } else if (shape.type() == ShapeType::Polygon && mistake.found.hasPolygon()) {
            changed.setPoints(mistake.found.points);
        } else if (shape.type() == ShapeType::Rect) {
            changed.setRotation(0.0);
            changed.setRect(mistake.found.box);
        } else {
            // An outline against a box: the box says where, and the outline is redrawn by hand.
            statusBar()->showMessage(tr("An outline cannot be put right with a box. Select it and correct it by hand, or with SAM."), 8000);
            return true;
        }
        annotations->editShape(mistake.frame, index, changed, tr("Correct a box"));
        return true;
    }
    case LabelMistake::Kind::NothingThere:
        annotations->deleteShape(mistake.frame, index);
        return true;
    }
    return false;
}

// ---- similar images ---------------------------------------------------------------------

QImage PicAnnotate::thumbnailOf(int frame, const QSize &size) const
{
    if (!project.isVideoSource()) {
        // A reader that knows the size it is wanted in reads a photograph many times faster.
        QImageReader reader(project.framePath(frame));
        reader.setAutoTransform(true);
        const QSize full = reader.size();
        if (full.isValid())
            reader.setScaledSize(full.scaled(size, Qt::KeepAspectRatio));
        const QImage image = reader.read();
        if (!image.isNull())
            return image;
    }
    return project.frameAt(frame);
}

void PicAnnotate::findSimilar()
{
    if (project.frameCount() < 2) {
        QMessageBox::information(this, tr("Find Similar Images"), tr("Open a folder of images or a video first."));
        return;
    }
    if (similarDialog) {
        similarDialog->raise();
        similarDialog->activateWindow();
        return;
    }
    similarDialog = new SimilarDialog([this](int frame) { return project.frameLabel(frame); },
                                      [this](int frame, const QSize &size) { return thumbnailOf(frame, size); }, this);
    similarDialog->setAttribute(Qt::WA_DeleteOnClose);
    similarDialog->setClasses(std::as_const(project).imageClasses());
    const int missing = similarImages->stillToLookAt();
    similarDialog->setNote(missing == 0 ? QString()
                                        : tr("%n image(s) have to be looked at once first. That is kept for the next time.", nullptr, missing));
    connect(similarDialog, &SimilarDialog::askRequested, this, [this] {
        if (runInProgress)
            return;
        QString error;
        if (!similarImages->ask(similarDialog->question(project.currentIndex()), &error))
            showModelProblem(tr("Find Similar Images"), error, ModelTask::ClipImage);
    });
    connect(similarDialog, &SimilarDialog::frameRequested, this, &PicAnnotate::onFrameRequested);
    connect(similarDialog, &SimilarDialog::showOnlyRequested, this, [this](const QList<int> &frames, const QString &title) {
        framePanel->showOnly(frames, title);
        ui->dockFiles->show();
        ui->dockFiles->raise();
    });
    connect(similarDialog, &SimilarDialog::classRequested, this, [this](const QList<int> &frames, int classId) {
        const int changed = giveImageClass(frames, classId);
        similarDialog->setNote(tr("%n image(s) have the class now that did not have it.", nullptr, changed));
    });
    similarDialog->show();
}

int PicAnnotate::giveImageClass(const QList<int> &frames, int classId)
{
    const ImageClassSet classes = std::as_const(project).imageClasses();
    const LabelClass *one = classes.schema.findClass(classId);
    if (!one)
        return 0;
    int changed = 0;
    annotations->beginCompound(tr("Image class %1 for %n image(s)", nullptr, int(frames.size())).arg(one->name));
    for (int frame : frames) {
        FrameAnnotations updated = std::as_const(project).annotationsAt(frame);
        if (updated.imageClasses().contains(classId))
            continue;
        updated.setImageClasses(classes.onlyOne ? QVector<int>{classId} : updated.imageClasses() + QVector<int>{classId});
        if (updated.status() == ReviewStatus::Unlabeled)
            updated.setStatus(ReviewStatus::InProgress);
        annotations->setFrameAnnotations(frame, updated, tr("Image class %1").arg(one->name));
        ++changed;
    }
    annotations->endCompound();
    refreshImageClassPanel();
    return changed;
}
