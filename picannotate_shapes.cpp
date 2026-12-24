// The main window's commands for shapes that belong together, tracks, and quicker work.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "core/annotationcontroller.h"
#include "core/shapeedits.h"
#include "ui/annotationgraphicsview.h"
#include "ui/fieldwalkbar.h"
#include "ui/framelistpanel.h"
#include "ui/trackpanel.h"

#include <QActionGroup>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QSettings>
#include <QStatusBar>
#include <QTimer>

#include <algorithm>

namespace {

const char kSnapKey[] = "canvas/snapToNeighbours";
const char kOneEachKey[] = "canvas/nextImageAfterShape";

} // namespace

void PicAnnotate::setupShapeCommands()
{
    const auto command = [this](QMenu *menu, const QString &text, const char *name, const QString &tip, auto handler) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        action->setToolTip(tip);
        connect(action, &QAction::triggered, this, handler);
        if (menu)
            menu->addAction(action);
        return action;
    };

    // ---- tools -----------------------------------------------------------------------
    using Mode = AnnotationGraphicsView::DrawMode;
    const auto tool = [this](const QString &text, const char *name, const QString &tip, Mode mode) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        action->setStatusTip(tip);
        action->setCheckable(true);
        toolGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, action, mode] {
            if (action->isChecked())
                ui->graphicsView->setDrawMode(mode);
        });
        return action;
    };
    QAction *scissors = tool(tr("Scissors"), "actionScissors",
                             tr("Click along an object: the line follows its edge from click to click. Click the first point, double-click or "
                                "Enter to finish; Backspace takes a click back."), Mode::Scissors);
    paintTools.append(scissors);
    QAction *cut = tool(tr("Cut in Two"), "actionCut_Line",
                        tr("Click a line across an object, double-click or Enter at its end: two objects are left."), Mode::CutLine);
    ui->menuAnnotate->insertAction(ui->actionPolyline, scissors);
    ui->toolBarTools->insertAction(ui->actionPolyline, scissors);
    ui->menuAnnotate->insertAction(ui->actionKeypoint, cut);
    ui->toolBarTools->insertAction(ui->actionKeypoint, cut);
    connect(ui->graphicsView, &AnnotationGraphicsView::cutLineDrawn, this, &PicAnnotate::cutAlong);
    connect(ui->graphicsView, &AnnotationGraphicsView::ellipseDrawn, this, [this](const QRectF &rect) {
        const int labelId = project.hasSource() ? labelForNewShape(ShapeType::Ellipse) : -2;
        if (labelId == -2 || !labelAllowsType(labelId, ShapeType::Ellipse))
            return;
        annotations->addShape(project.currentIndex(), AnnoShape::makeEllipse(rect, labelId));
        noteLabelUsed(labelId);
    });
    connect(ui->graphicsView, &AnnotationGraphicsView::curveDrawn, this,
            [this](ShapeType type, const QVector<QPointF> &points, const QVector<QPointF> &curve) {
                const int labelId = project.hasSource() ? labelForNewShape(type) : -2;
                if (labelId == -2 || !labelAllowsType(labelId, type))
                    return;
                AnnoShape shape = type == ShapeType::Polygon ? AnnoShape::makePolygon(points, labelId) : AnnoShape::makePolyline(points, labelId);
                shape.setCurve(curve);
                annotations->addShape(project.currentIndex(), shape);
                noteLabelUsed(labelId);
            });
    connect(ui->graphicsView, &AnnotationGraphicsView::curveChanged, this,
            [this](int index, const QVector<QPointF> &points, const QVector<QPointF> &curve) {
                const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
                if (index < 0 || index >= shapes.size())
                    return;
                AnnoShape shape = shapes.at(index);
                shape.setPoints(points);
                shape.setCurve(curve);
                annotations->editShape(project.currentIndex(), index, shape, tr("Bend outline"));
            });

    // ---- what belongs together ---------------------------------------------------------
    auto *arrange = new QMenu(tr("Arrange"), this);
    arrange->setObjectName(QStringLiteral("menuArrange"));
    arrange->setToolTipsVisible(true);
    command(arrange, tr("Group"), "actionGroup", tr("The selected objects belong together; they stay objects of their own"),
            [this] { groupSelection(true); });
    command(arrange, tr("Ungroup"), "actionUngroup", tr("Take the selected objects out of their group"), [this] { groupSelection(false); });
    command(arrange, tr("Select the Whole Group"), "actionSelect_Group", tr("Select everything in the group of the selected object"), [this] {
        const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
        QSet<int> groups;
        for (int index : ui->graphicsView->selectedShapeIndices())
            groups.insert(shapes.value(index).attributes().value(QLatin1String(kTogetherAttribute)).toInt());
        groups.remove(0);
        QVector<int> all;
        for (int i = 0; i < shapes.size(); ++i) {
            if (groups.contains(shapes.at(i).attributes().value(QLatin1String(kTogetherAttribute)).toInt()))
                all.append(i);
        }
        if (!all.isEmpty())
            ui->graphicsView->selectShapes(all);
    });
    arrange->addSeparator();
    command(arrange, tr("Link..."), "actionLink", tr("Say how the first selected object belongs to the second: \"rides\", \"holds\""),
            [this] { linkSelection(); });
    command(arrange, tr("Remove Links"), "actionUnlink", tr("Take the links of the selected objects away"), [this] { removeLinks(); });
    arrange->addSeparator();
    command(arrange, tr("To the Front"), "actionTo_Front", tr("Over all others where they overlap; mask images show the one in front"),
            [this] { orderSelection(true); });
    command(arrange, tr("To the Back"), "actionTo_Back", tr("Under all others where they overlap"), [this] { orderSelection(false); });
    arrange->addSeparator();
    command(arrange, tr("Partly Hidden"), "actionPartly_Hidden", tr("Something is in front of the object; drawn with dashes. Again to take it back"),
            [this] { toggleMark(kOccludedAttribute, tr("partly hidden")); });
    command(arrange, tr("Cut Off by the Edge"), "actionTruncated", tr("The object goes on beyond the edge of the image. Again to take it back"),
            [this] { toggleMark(kTruncatedAttribute, tr("cut off")); });
    QAction *anchor = findChild<QAction *>(QStringLiteral("actionConvert_Box_Polygons"));
    ui->menuEdit->insertMenu(anchor, arrange);
    auto *ahead = command(nullptr, tr("Copy to Other Images..."), "actionCopy_Ahead",
                          tr("Copies the selected shapes to the next images, or to those before"), [this] { copyAhead(); });
    ui->menuEdit->insertAction(findChild<QAction *>(QStringLiteral("actionRepeat_Previous")), ahead);

    // ---- while drawing -------------------------------------------------------------------
    ui->menuAnnotate->addSeparator();
    snapAction = command(ui->menuAnnotate, tr("Snap to Neighbours"), "actionSnap",
                         tr("New outlines take over the line of those beside them, without a gap"), [this] {
                             ui->graphicsView->setSnapping(snapAction->isChecked());
                             QSettings().setValue(QLatin1String(kSnapKey), snapAction->isChecked());
                         });
    snapAction->setCheckable(true);
    snapAction->setChecked(QSettings().value(QLatin1String(kSnapKey), false).toBool());
    ui->graphicsView->setSnapping(snapAction->isChecked());
    oneEachAction = command(ui->menuAnnotate, tr("Next Image after Each Shape"), "actionOne_Each",
                            tr("For images with one object each: when it is drawn, the next image comes by itself"),
                            [this] { QSettings().setValue(QLatin1String(kOneEachKey), oneEachAction->isChecked()); });
    oneEachAction->setCheckable(true);
    oneEachAction->setChecked(QSettings().value(QLatin1String(kOneEachKey), false).toBool());
    // By any tool; not for what was pasted, tracked or accepted.
    const auto drawn = [this] {
        if (oneEachAction->isChecked())
            QTimer::singleShot(0, this, [this] { on_actionNext_Frame_triggered(); });
    };
    connect(ui->graphicsView, &AnnotationGraphicsView::rectDrawn, this, drawn);
    connect(ui->graphicsView, &AnnotationGraphicsView::ellipseDrawn, this, drawn);
    connect(ui->graphicsView, &AnnotationGraphicsView::curveDrawn, this, drawn);
    connect(ui->graphicsView, &AnnotationGraphicsView::multiPointShapeDrawn, this, drawn);
    command(ui->menuAnnotate, tr("Fill in Fields..."), "actionFill_Fields",
            tr("Goes from object to object and asks for each empty field; number keys answer"), [this] { startFieldWalk(); });

    fieldWalkBar = new FieldWalkBar(this);
    connect(fieldWalkBar, &FieldWalkBar::moved, this, &PicAnnotate::stepFieldWalk);
    connect(fieldWalkBar, &FieldWalkBar::closed, fieldWalkBar, &FieldWalkBar::end);
    connect(fieldWalkBar, &FieldWalkBar::answered, this, [this](const QVariant &value) {
        const FieldStep step = fieldSteps.value(fieldStep);
        const int index = step.frame < 0 ? -1 : shapeByRef(step.frame, step.shape);
        if (index >= 0)
            setShapeField(step.frame, {index}, step.field, value);
        stepFieldWalk(1);
    });

    // ---- the view ---------------------------------------------------------------------------
    auto *turn = new QMenu(tr("Turn the View"), this);
    turn->setObjectName(QStringLiteral("menuTurn"));
    command(turn, tr("Turn Right"), "actionTurn_Right", tr("By 90 degrees; the image and its labels stay as they are"), [this] { turnView(90.0); });
    command(turn, tr("Turn Left"), "actionTurn_Left", tr("By 90 degrees; the image and its labels stay as they are"), [this] { turnView(-90.0); });
    command(turn, tr("Turn by..."), "actionTurn_By", tr("Any angle"), [this] {
        bool ok = false;
        const double angle = QInputDialog::getDouble(this, tr("Turn the View"), tr("Degrees, clockwise:"), ui->graphicsView->viewRotation(), -360, 360, 1, &ok);
        if (ok)
            ui->graphicsView->setViewRotation(angle);
    });
    command(turn, tr("Upright"), "actionTurn_Upright", tr("As the image is"), [this] { ui->graphicsView->setViewRotation(0.0); });
    ui->menuView->insertMenu(ui->actionDisplay_RectBox, turn);

    // ---- tracks ----------------------------------------------------------------------------------
    connect(trackPanel, &TrackPanel::editRequested, this, &PicAnnotate::editTracks);
}

// ---- outlines ------------------------------------------------------------------------------------

void PicAnnotate::bendOutlines(bool curved)
{
    const int frame = project.currentIndex();
    const QVector<AnnoShape> shapes = project.resolvedShapes(frame);
    const QVector<int> selected = ui->graphicsView->selectedShapeIndices();
    int changed = 0;
    annotations->beginCompound(curved ? tr("Make outlines curved") : tr("Make outlines straight"));
    for (int index : selected) {
        AnnoShape shape = shapes.value(index);
        if ((shape.type() != ShapeType::Polygon && shape.type() != ShapeType::Polyline) || isShapeLocked(shape))
            continue;
        shape.setCurve(curved ? AnnoShape::smoothCurve(shape.points(), shape.type() == ShapeType::Polygon) : QVector<QPointF>());
        if (shape.curve() == shapes.at(index).curve())
            continue;
        annotations->editShape(frame, index, shape, tr("Bend outline"));
        ++changed;
    }
    annotations->endCompound();
    ui->graphicsView->selectShapes(selected);
    if (changed == 0)
        statusBar()->showMessage(tr("Select polygons or lines first."), 4000);
}

void PicAnnotate::turnIntoPolygons()
{
    const int frame = project.currentIndex();
    const QVector<AnnoShape> shapes = project.resolvedShapes(frame);
    const QVector<int> selected = ui->graphicsView->selectedShapeIndices();
    int changed = 0;
    annotations->beginCompound(tr("Turn into polygons"));
    for (int index : selected) {
        const AnnoShape shape = shapes.value(index);
        if ((shape.type() != ShapeType::Ellipse && !shape.isCurved()) || shape.trackId() >= 0 || isShapeLocked(shape))
            continue;
        annotations->editShape(frame, index, shape.plain(), tr("Turn into polygon"));
        ++changed;
    }
    annotations->endCompound();
    ui->graphicsView->selectShapes(selected);
    if (changed == 0)
        statusBar()->showMessage(tr("Select an ellipse or a curved outline first. On tracks the kind of shape stays."), 5000);
}

void PicAnnotate::cutAlong(const QVector<QPointF> &line)
{
    const int frame = project.currentIndex();
    const QVector<AnnoShape> shapes = project.resolvedShapes(frame);
    // The selected objects, or else the one the line goes across.
    QVector<int> which = ui->graphicsView->selectedShapeIndices();
    const bool chosen = !which.isEmpty();
    if (!chosen) {
        for (int i = int(shapes.size()) - 1; i >= 0; --i) {
            if (ui->graphicsView->isShapeShown(i))
                which.append(i);
        }
    }
    int cut = 0;
    QStringList ids;
    annotations->beginCompound(tr("Cut in two"));
    std::sort(which.begin(), which.end(), std::greater<int>());
    for (int index : std::as_const(which)) {
        const AnnoShape shape = shapes.value(index);
        if ((shape.type() != ShapeType::Polygon && !shape.isBoxLike()) || shape.trackId() >= 0 || isShapeLocked(shape))
            continue;
        const auto parts = ShapeEdits::cutRing(shape.outline(), line);
        if (!parts)
            continue;
        QVector<AnnoShape> both;
        for (const QVector<QPointF> &ring : {parts->first, parts->second}) {
            AnnoShape one = shape.plain();
            one.setType(ShapeType::Polygon);
            one.setRotation(0.0);
            one.setPoints(ring);
            // A box cut straight across is two boxes.
            if (shape.type() == ShapeType::Rect) {
                if (const std::optional<AnnoShape> box = one.asBoxIfRectangular(3.0))
                    one = *box;
            }
            both.append(one);
        }
        annotations->editShape(frame, index, both.at(0), tr("Cut in two"));
        AnnoShape second = both.at(1).type() == ShapeType::Rect ? AnnoShape::makeRect(both.at(1).rect(), shape.labelId())
                                                               : AnnoShape::makePolygon(both.at(1).points(), shape.labelId());
        QVariantMap attributes = shape.attributes();
        attributes.remove(QLatin1String(ShapeAttribute::kObjectGroup));   // it is an object of its own now
        second.setAttributes(attributes);
        second.setSource(shape.source());
        annotations->addShape(frame, second);
        ids << shape.id() << second.id();
        ++cut;
        if (!chosen)
            break;
    }
    annotations->endCompound();
    if (cut == 0) {
        statusBar()->showMessage(tr("The line has to go across an object, from one side of it to the other. Tracks cannot be cut like this."), 6000);
        return;
    }
    selectShapesById(ids);
}

// ---- together ------------------------------------------------------------------------------------------

bool PicAnnotate::editState(const QString &undoText, const std::function<bool(ProjectAnnotationState &, QString *)> &edit)
{
    const ProjectAnnotationState before = project.annotationState();
    ProjectAnnotationState after = before;
    QString say;
    const bool done = edit(after, &say);
    if (done) {
        const QVector<int> selected = ui->graphicsView->selectedShapeIndices();
        project.restoreAnnotationState(after);
        annotations->recordProjectStateChange(before, after, undoText);
        annotations->notifyTracksChanged();
        framePanel->allFramesChanged();
        ui->graphicsView->selectShapes(selected);
    }
    if (!say.isEmpty())
        statusBar()->showMessage(say, 7000);
    return done;
}

QStringList PicAnnotate::selectedRefs() const
{
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    QStringList refs;
    for (int index : ui->graphicsView->selectedShapeIndices()) {
        if (index >= 0 && index < shapes.size())
            refs << shapes.at(index).ref();
    }
    return refs;
}

void PicAnnotate::groupSelection(bool together)
{
    const QStringList refs = selectedRefs();
    if (refs.size() < (together ? 2 : 1)) {
        statusBar()->showMessage(together ? tr("Select two objects or more first.") : tr("Select an object of the group first."), 4000);
        return;
    }
    editState(together ? tr("Group objects") : tr("Ungroup objects"), [&](ProjectAnnotationState &state, QString *say) {
        if (together) {
            *say = tr("%1 objects are group %2 now.").arg(refs.size()).arg(ShapeEdits::group(&state, project.currentIndex(), refs));
        } else {
            ShapeEdits::ungroup(&state, project.currentIndex(), refs);
        }
        return true;
    });
}

void PicAnnotate::linkSelection()
{
    const QStringList refs = selectedRefs();
    if (refs.size() != 2) {
        QMessageBox::information(this, tr("Link"), tr("Select two objects first: click the one, then Ctrl+click the other."));
        return;
    }
    const auto nameOf = [this](const QString &ref) {
        const int index = shapeByRef(project.currentIndex(), ref);
        const LabelClass *label = std::as_const(project).labelSchema().findClass(project.resolvedShapes(project.currentIndex()).value(index).labelId());
        return label ? label->name : tr("object");
    };
    QStringList names;
    for (const FrameAnnotations &frame : std::as_const(project).storedFrames()) {
        for (const ShapeLink &link : frame.links()) {
            if (!names.contains(link.name))
                names << link.name;
        }
    }
    for (const QString &usual : {tr("rides"), tr("holds"), tr("part of")}) {
        if (!names.contains(usual))
            names << usual;
    }
    // Both ways, as nobody can see which one was selected first.
    QInputDialog dialog(this);
    dialog.setWindowTitle(tr("Link"));
    dialog.setLabelText(tr("%1 ... %2. Write what belongs between, or begin with < for the other way round:").arg(nameOf(refs.at(0)), nameOf(refs.at(1))));
    dialog.setComboBoxItems(names);
    dialog.setComboBoxEditable(true);
    if (dialog.exec() != QDialog::Accepted)
        return;
    QString name = dialog.textValue().simplified();
    const bool other = name.startsWith(QLatin1Char('<'));
    if (other)
        name = name.mid(1).simplified();
    if (name.isEmpty())
        return;
    FrameAnnotations updated = std::as_const(project).annotationsAt(project.currentIndex());
    QVector<ShapeLink> links = updated.links();
    const ShapeLink link{refs.at(other ? 1 : 0), refs.at(other ? 0 : 1), name};
    if (links.contains(link))
        return;
    links.append(link);
    updated.setLinks(links);
    annotations->setFrameAnnotations(project.currentIndex(), updated, tr("Link objects"));
}

void PicAnnotate::removeLinks()
{
    const QStringList refs = selectedRefs();
    FrameAnnotations updated = std::as_const(project).annotationsAt(project.currentIndex());
    QVector<ShapeLink> links = updated.links();
    const auto gone = links.removeIf([&refs](const ShapeLink &link) { return refs.contains(link.from) || refs.contains(link.to); });
    if (gone == 0) {
        statusBar()->showMessage(tr("The selected objects have no links."), 4000);
        return;
    }
    updated.setLinks(links);
    annotations->setFrameAnnotations(project.currentIndex(), updated, tr("Remove links"));
}

void PicAnnotate::refreshLinks()
{
    const int frame = project.currentIndex();
    QVector<AnnotationGraphicsView::LinkLine> lines;
    if (frame >= 0) {
        for (const ShapeLink &link : std::as_const(project).annotationsAt(frame).links())
            lines.append({shapeByRef(frame, link.from), shapeByRef(frame, link.to), link.name});
    }
    ui->graphicsView->setLinks(lines);
}

void PicAnnotate::orderSelection(bool front)
{
    const int frame = project.currentIndex();
    const QVector<AnnoShape> shapes = project.resolvedShapes(frame);
    const QVector<int> selected = ui->graphicsView->selectedShapeIndices();
    if (selected.isEmpty()) {
        statusBar()->showMessage(tr("Select a shape first."), 4000);
        return;
    }
    int edge = 0;
    for (int i = 0; i < shapes.size(); ++i) {
        if (!selected.contains(i))
            edge = front ? std::max(edge, shapes.at(i).order()) : std::min(edge, shapes.at(i).order());
    }
    setShapeField(frame, selected, QLatin1String(kOrderAttribute), front ? edge + 1 : edge - 1);
    ui->graphicsView->selectShapes(selected);
}

void PicAnnotate::toggleMark(const char *attribute, const QString &name)
{
    const int frame = project.currentIndex();
    const QVector<AnnoShape> shapes = project.resolvedShapes(frame);
    const QVector<int> selected = ui->graphicsView->selectedShapeIndices();
    if (selected.isEmpty()) {
        statusBar()->showMessage(tr("Select a shape first."), 4000);
        return;
    }
    const bool on = !std::all_of(selected.begin(), selected.end(), [&](int index) {
        return shapes.value(index).attributes().value(QLatin1String(attribute)).toBool();
    });
    annotations->beginCompound(tr("Mark as %1").arg(name));
    for (int index : selected) {
        const AnnoShape shape = shapes.value(index);
        // What a track says about being hidden counts from a keyframe on.
        if (shape.trackId() >= 0 && qstrcmp(attribute, kOccludedAttribute) == 0) {
            annotations->setTrackOccluded(shape.trackId(), frame, on);
            continue;
        }
        AnnoShape changed = shape;
        QVariantMap attributes = shape.attributes();
        if (on)
            attributes.insert(QLatin1String(attribute), true);
        else
            attributes.remove(QLatin1String(attribute));
        changed.setAttributes(attributes);
        annotations->editShape(frame, index, changed, tr("Mark as %1").arg(name));
    }
    annotations->endCompound();
    ui->graphicsView->selectShapes(selected);
    statusBar()->showMessage(on ? tr("Marked as %1.").arg(name) : tr("No longer marked as %1.").arg(name), 4000);
}

void PicAnnotate::copyAhead()
{
    const QStringList refs = selectedRefs();
    if (refs.isEmpty()) {
        QMessageBox::information(this, tr("Copy to Other Images"), tr("Select the shapes to copy first."));
        return;
    }
    const int frame = project.currentIndex();
    const int after = project.frameCount() - 1 - frame;
    bool ok = false;
    const int count = QInputDialog::getInt(this, tr("Copy to Other Images"),
                                           tr("To how many of the next images? A number below zero copies to those before."),
                                           std::min(10, std::max(after, 1)), -frame, std::max(after, 0), 1, &ok);
    if (!ok || count == 0)
        return;
    editState(tr("Copy shapes to other images"), [&](ProjectAnnotationState &state, QString *say) {
        const int made = ShapeEdits::copyAhead(&state, frame, refs, count, project.frameCount());
        *say = made > 0 ? tr("%n shape(s) copied.", nullptr, made) : tr("Nothing was copied: the shapes are there already, or belong to a track.");
        return made > 0;
    });
}

// ---- tracks ------------------------------------------------------------------------------------------------

void PicAnnotate::editTracks(const QString &what)
{
    const int frame = project.currentIndex();
    const int trackId = trackPanel->selectedTrackId();
    if (what == QLatin1String("boxes")) {
        makeTrackOfBoxes();
        return;
    }
    if (trackId < 0) {
        statusBar()->showMessage(tr("Choose a track in the list first."), 4000);
        return;
    }
    if (what == QLatin1String("split")) {
        editState(tr("Cut track %1").arg(trackId), [&](ProjectAnnotationState &state, QString *say) {
            QString why;
            const int id = ShapeEdits::splitTrack(&state, trackId, frame, &why);
            *say = id >= 0 ? tr("From this image on it is track %1.").arg(id) : why;
            return id >= 0;
        });
        return;
    }
    // The other one is asked for by number and class.
    QStringList names;
    QVector<int> ids;
    for (const AnnoTrack &track : std::as_const(project).tracks().tracks()) {
        if (track.id() == trackId)
            continue;
        const LabelClass *label = std::as_const(project).labelSchema().findClass(track.labelId());
        names << tr("%1 #%2, images %3 to %4").arg(label ? label->name : tr("no class")).arg(track.id()).arg(track.firstFrame() + 1).arg(track.lastFrame() + 1);
        ids << track.id();
    }
    if (ids.isEmpty()) {
        statusBar()->showMessage(tr("There is no other track."), 4000);
        return;
    }
    const bool join = what == QLatin1String("join");
    bool ok = false;
    const QString chosen = QInputDialog::getItem(this, join ? tr("Join Tracks") : tr("Swap Tracks"),
                                                 join ? tr("Track %1 goes on as:").arg(trackId) : tr("From this image on, track %1 changes places with:").arg(trackId),
                                                 names, 0, false, &ok);
    if (!ok)
        return;
    const int other = ids.at(int(names.indexOf(chosen)));
    editState(join ? tr("Join tracks") : tr("Swap tracks"), [&](ProjectAnnotationState &state, QString *say) {
        return join ? ShapeEdits::joinTracks(&state, trackId, other, say) : ShapeEdits::swapTracks(&state, trackId, other, frame, say);
    });
}

void PicAnnotate::makeTrackOfBoxes()
{
    const int frame = project.currentIndex();
    const QStringList refs = selectedRefs();
    if (refs.size() != 1 || refs.first().startsWith(QLatin1String("track:"))) {
        QMessageBox::information(this, tr("Track from Shapes"),
                                 tr("Select one shape that is on no track yet. The shapes of the same class that follow it on the next images become one track."));
        return;
    }
    editState(tr("Make a track of shapes"), [&](ProjectAnnotationState &state, QString *say) {
        const QVector<QPair<int, QString>> chain = ShapeEdits::following(state, frame, refs.first(), project.frameCount());
        QString why;
        const int id = ShapeEdits::gather(&state, chain, &why);
        *say = id >= 0 ? tr("%1 shapes are track %2 now, up to image %3.").arg(chain.size()).arg(id).arg(chain.last().first + 1)
                       : chain.size() < 2 ? tr("On the next images there is no shape of this class at about the same place.") : why;
        return id >= 0;
    });
}

// ---- the view -----------------------------------------------------------------------------------------------

void PicAnnotate::turnView(double by)
{
    ui->graphicsView->setViewRotation(ui->graphicsView->viewRotation() + by);
}

// ---- filling in fields ---------------------------------------------------------------------------------------

void PicAnnotate::startFieldWalk()
{
    fieldSteps.clear();
    QSet<QString> tracksDone;
    // From the image that is shown, and round from the start again.
    QList<int> frames = std::as_const(project).annotatedFrameIndices();
    const auto here = std::lower_bound(frames.begin(), frames.end(), project.currentIndex());
    std::rotate(frames.begin(), here, frames.end());
    for (int frame : std::as_const(frames)) {
        if (std::as_const(project).annotationsAt(frame).isLeftOut())
            continue;
        for (const AnnoShape &shape : project.resolvedShapes(frame)) {
            const LabelClass *label = std::as_const(project).labelSchema().findClass(shape.labelId());
            if (!label || label->fields.isEmpty() || (shape.trackId() >= 0 && tracksDone.contains(shape.ref())))
                continue;
            for (const ClassField &field : label->fields) {
                // Those that depend on another are asked for when that one has its answer.
                if (!field.accepted(shape.attributes().value(field.name)).isValid() && (field.applies(shape.attributes()) || !field.onlyWhen.isEmpty()))
                    fieldSteps.append({frame, shape.ref(), field.name});
            }
            if (shape.trackId() >= 0)
                tracksDone.insert(shape.ref());
        }
    }
    if (fieldSteps.isEmpty()) {
        QMessageBox::information(this, tr("Fill in Fields"),
                                 tr("Every field has a value, or no class has fields yet. Edit a class in the Labels panel to add some."));
        return;
    }
    if (ui->centralLayout->indexOf(fieldWalkBar) < 0)
        ui->centralLayout->addWidget(fieldWalkBar, 2, 0);
    fieldStep = -1;
    stepFieldWalk(1);
}

void PicAnnotate::stepFieldWalk(int by)
{
    for (fieldStep += by; fieldStep >= 0 && fieldStep < fieldSteps.size(); fieldStep += by) {
        const FieldStep &step = fieldSteps.at(fieldStep);
        const int index = shapeByRef(step.frame, step.shape);
        if (index < 0)
            continue;   // deleted since
        const AnnoShape shape = project.resolvedShapes(step.frame).at(index);
        const LabelClass *label = std::as_const(project).labelSchema().findClass(shape.labelId());
        const ClassField *field = label ? label->field(step.field) : nullptr;
        if (field && field->applies(shape.attributes())) {
            showFieldWalk();
            return;
        }
    }
    if (fieldStep < 0) {
        fieldStep = 0;
        return;
    }
    fieldWalkBar->end();
    statusBar()->showMessage(tr("That was the last one."), 5000);
}

void PicAnnotate::showFieldWalk()
{
    const FieldStep step = fieldSteps.at(fieldStep);
    if (project.currentIndex() != step.frame)
        onFrameRequested(step.frame);
    const int index = shapeByRef(step.frame, step.shape);
    const AnnoShape shape = project.resolvedShapes(step.frame).value(index);
    const LabelClass *label = std::as_const(project).labelSchema().findClass(shape.labelId());
    ui->graphicsView->selectShapes({index});
    ui->graphicsView->ensureShapeVisible(index);
    const ClassField field = *label->field(step.field);
    fieldWalkBar->ask(tr("%1 on %2").arg(label->name, project.frameLabel(step.frame)), field, field.accepted(shape.attributes().value(field.name)), fieldStep,
                      int(fieldSteps.size()));
}
