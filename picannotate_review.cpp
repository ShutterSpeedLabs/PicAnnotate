// The main window's commands around checking annotations, and the fields of shapes.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "core/annotationcontroller.h"
#include "core/framesearch.h"
#include "ui/annotationgraphicsview.h"
#include "ui/fieldspanel.h"
#include "ui/reviewbar.h"
#include "ui/textpanel.h"

#include <QInputDialog>
#include <QStatusBar>

void PicAnnotate::setupReviewCommands()
{
    // ---- the strip above the image ---------------------------------------------
    reviewBar = new ReviewBar(this);
    ui->centralLayout->removeWidget(ui->graphicsView);
    ui->centralLayout->addWidget(reviewBar, 0, 0);
    ui->centralLayout->addWidget(ui->graphicsView, 1, 0);
    ui->centralLayout->setRowStretch(1, 1);

    const auto command = [this](const QString &text, const char *name, const QString &tip) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        action->setToolTip(tip);
        ui->menuAnnotate->addAction(action);
        return action;
    };
    ui->menuAnnotate->addSeparator();
    reviewAction = command(tr("Review"), "actionReview",
                           tr("Go through the images that are done, and say of each whether it is right"));
    reviewAction->setCheckable(true);
    connect(reviewAction, &QAction::toggled, this, [this](bool on) {
        reviewOnlyDone = FrameSearch::hasDoneFrames(std::as_const(project));
        updateReviewBar();
        if (on && !isWaitingForReview(project.currentIndex()))
            goToNextToReview();
    });
    connect(command(tr("Needs Fixing..."), "actionNeeds_Fixing", tr("Note down what is wrong on this image")),
            &QAction::triggered, this, [this] { askWhatToFix(); });
    connect(command(tr("Next Image to Fix"), "actionNext_To_Fix", tr("Go to the next image that needs fixing")),
            &QAction::triggered, this, [this] {
                const int next = FrameSearch::nextWithStatus(std::as_const(project), project.currentIndex(), ReviewStatus::NeedsFix);
                if (next >= 0)
                    onFrameRequested(next);
                else
                    statusBar()->showMessage(tr("No image needs fixing."), 5000);
            });

    connect(reviewBar, &ReviewBar::checkedClicked, this, [this] {
        setReviewStatus(project.currentIndex(), ReviewStatus::Checked);
        goToNextToReview();
    });
    connect(reviewBar, &ReviewBar::needsFixClicked, this, [this] {
        const bool wasNoted = std::as_const(project).annotationsAt(project.currentIndex()).status() == ReviewStatus::NeedsFix;
        if (askWhatToFix() && !wasNoted)
            goToNextToReview();
    });
    connect(reviewBar, &ReviewBar::fixedClicked, this,
            [this] { setReviewStatus(project.currentIndex(), ReviewStatus::Completed,
                                     std::as_const(project).annotationsAt(project.currentIndex()).reviewNote()); });
    connect(reviewBar, &ReviewBar::nextClicked, this, &PicAnnotate::goToNextToReview);
    connect(reviewBar, &ReviewBar::closed, reviewAction, [this] { reviewAction->setChecked(false); });

    // ---- the fields of the selected shapes ---------------------------------------
    fieldsPanel = new FieldsPanel(this);
    ui->dockAnnotationsLayout->addWidget(fieldsPanel);
    connect(fieldsPanel, &FieldsPanel::shapeValueChanged, this, &PicAnnotate::onFieldChanged);
    connect(textPanel, &TextPanel::committing, fieldsPanel, &FieldsPanel::commitPending);
    connect(ui->graphicsView, &AnnotationGraphicsView::selectionChanged, this, [this] { refreshFieldsPanel(); });
}

// ---- review ---------------------------------------------------------------------------

bool PicAnnotate::isWaitingForReview(int frame) const
{
    return FrameSearch::isWaitingForReview(project, frame, reviewOnlyDone);
}

void PicAnnotate::updateReviewBar()
{
    if (!reviewBar)
        return;
    const int frame = project.currentIndex();
    if (!project.hasSource() || frame < 0) {
        reviewBar->hide();
        return;
    }
    ReviewBar::Counts counts;
    if (reviewAction->isChecked()) {
        const QMap<int, FrameAnnotations> &stored = std::as_const(project).storedFrames();
        for (auto it = stored.begin(); it != stored.end(); ++it) {
            counts.needsFix += it->status() == ReviewStatus::NeedsFix ? 1 : 0;
            counts.checked += it->status() == ReviewStatus::Checked ? 1 : 0;
        }
        counts.waiting = int(FrameSearch::waitingForReview(std::as_const(project), reviewOnlyDone).size());
    }
    const FrameAnnotations &here = std::as_const(project).annotationsAt(frame);
    counts.hereWaits = isWaitingForReview(frame);
    reviewBar->setState(reviewAction->isChecked(), here.status(), here.reviewNote(), counts);
}

void PicAnnotate::setReviewStatus(int frame, ReviewStatus status, const QString &note)
{
    if (!project.hasSource() || frame < 0)
        return;
    textPanel->commitPending();
    FrameAnnotations updated = std::as_const(project).annotationsAt(frame);
    if (status == ReviewStatus::Checked || status == ReviewStatus::Completed)
        updated.markDone(true, !project.tracks().tracksOnFrame(frame).isEmpty());
    updated.setStatus(status);
    updated.setReviewNote(note);
    annotations->setFrameAnnotations(frame, updated, status == ReviewStatus::Checked    ? tr("Mark image checked")
                                                     : status == ReviewStatus::NeedsFix ? tr("Mark image for fixing")
                                                                                        : tr("Mark image fixed"));
}

bool PicAnnotate::askWhatToFix()
{
    const int frame = project.currentIndex();
    if (!project.hasSource() || frame < 0)
        return false;
    bool ok = false;
    const QString note = QInputDialog::getMultiLineText(
        this, tr("Needs Fixing"), tr("What is wrong on %1? Whoever opens the image sees this.").arg(project.frameLabel(frame)),
        std::as_const(project).annotationsAt(frame).reviewNote(), &ok);
    if (ok)
        setReviewStatus(frame, ReviewStatus::NeedsFix, note.trimmed());
    return ok;
}

void PicAnnotate::goToNextToReview()
{
    const int next = FrameSearch::nextToReview(std::as_const(project), project.currentIndex(), reviewOnlyDone);
    if (next >= 0 && next != project.currentIndex())
        onFrameRequested(next);
    else if (next < 0)
        statusBar()->showMessage(reviewOnlyDone ? tr("All images that are done are checked.") : tr("All images are checked."), 8000);
    updateReviewBar();
}

// ---- fields ----------------------------------------------------------------------------

void PicAnnotate::refreshFieldsPanel()
{
    if (!fieldsPanel)
        return;
    const QVector<AnnoShape> shapes = std::as_const(project).resolvedShapes(project.currentIndex());
    QVector<AnnoShape> selected;
    for (int index : ui->graphicsView->selectedShapeIndices()) {
        if (index >= 0 && index < shapes.size())
            selected.append(shapes.at(index));
    }
    // Of one class: others have other fields.
    const bool same = std::all_of(selected.cbegin(), selected.cend(),
                                  [&](const AnnoShape &shape) { return shape.labelId() == selected.first().labelId(); });
    const LabelClass *label = selected.isEmpty() || !same ? nullptr
                                                          : std::as_const(project).labelSchema().findClass(selected.first().labelId());
    fieldsPanel->setShapes(label, selected, project.currentIndex());
}

void PicAnnotate::onFieldChanged(int frame, const QStringList &shapes, const QString &field, const QVariant &value)
{
    if (!project.hasSource() || frame < 0 || frame >= project.frameCount())
        return;
    // Found by their ids: the selection may already be on others, or on another image.
    const QVector<AnnoShape> there = std::as_const(project).resolvedShapes(frame);
    QVector<int> indices;
    for (int i = 0; i < there.size(); ++i) {
        if (shapes.contains(there.at(i).id()))
            indices.append(i);
    }
    if (indices.isEmpty())
        return;
    const QVector<int> selected = ui->graphicsView->selectedShapeIndices();
    setShapeField(frame, indices, field, value);
    if (frame == project.currentIndex())
        ui->graphicsView->selectShapes(selected);
}

void PicAnnotate::setShapeField(int frame, const QVector<int> &indices, const QString &field, const QVariant &value)
{
    const QVector<AnnoShape> shapes = project.resolvedShapes(frame);
    annotations->beginCompound(tr("Set %1").arg(field));
    for (int index : indices) {
        if (index < 0 || index >= shapes.size())
            continue;
        const LabelClass *label = std::as_const(project).labelSchema().findClass(shapes.at(index).labelId());
        const ClassField *known = label ? label->field(field) : nullptr;
        const ShapeTarget target = project.shapeTargetAt(frame, index);
        // What stays the same is said once for the whole track.
        if (target.isTrackShape() && !(known && known->mayChange)) {
            annotations->setTrackAttribute(target.trackId, field, value);
            continue;
        }
        AnnoShape updated = shapes.at(index);
        QVariantMap values = updated.attributes();
        if (value.isValid())
            values.insert(field, value);
        else
            values.remove(field);
        if (values == updated.attributes())
            continue;
        updated.setAttributes(values);
        annotations->editShape(frame, index, updated, tr("Set %1").arg(field));
    }
    annotations->endCompound();
}
