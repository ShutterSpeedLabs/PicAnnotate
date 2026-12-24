// The main window's side of the painting tools: what a stroke does to which outline.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "core/annotationcontroller.h"
#include "io/maskpaint.h"
#include "ui/annotationgraphicsview.h"
#include "ui/labelpanel.h"

#include <QActionGroup>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPainterPath>
#include <QPolygonF>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStatusBar>
#include <QToolBar>

#include <algorithm>
#include <cmath>

using MaskPaint::Rings;

namespace {

const char kBrushKey[] = "canvas/brushRadius";

QString groupOf(const AnnoShape &shape)
{
    return shape.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString();
}

} // namespace

void PicAnnotate::setupPaintCommands()
{
    // ---- the tools ----------------------------------------------------------------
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
        paintTools.append(action);
        return action;
    };
    QAction *ellipse = tool(tr("Ellipse"), "actionEllipse", tr("Drag to draw an ellipse; hold Shift for a circle."), Mode::Ellipse);
    QAction *brush = tool(tr("Brush"), "actionBrush",
                          tr("Paint an outline. With one selected, the stroke is added to it. Right button or Alt: take away. "
                             "[ and ] or Shift+wheel: size. Ctrl+click: choose another outline. Esc: begin a new one."), Mode::Brush);
    QAction *eraser = tool(tr("Eraser"), "actionEraser",
                           tr("Take away from the selected outline, or from the one that you begin on. [ and ] or Shift+wheel: size."),
                           Mode::Eraser);
    QAction *wand = tool(tr("Magic Wand"), "actionWand",
                         tr("Click to take the area of one colour; hold and pull right to take more. Right button or Alt: take away."),
                         Mode::Wand);
    ui->menuAnnotate->insertAction(ui->actionPolygone, ellipse);
    ui->toolBarTools->insertAction(ui->actionPolygone, ellipse);
    for (QAction *action : {brush, eraser, wand}) {
        ui->menuAnnotate->insertAction(ui->actionKeypoint, action);
        ui->toolBarTools->insertAction(ui->actionKeypoint, action);
    }

    // The size of the brush, where the tools are, while there is a brush.
    auto *sizeWidget = new QWidget(ui->toolBarTools);
    auto *row = new QHBoxLayout(sizeWidget);
    row->setContentsMargins(6, 0, 6, 0);
    row->addWidget(new QLabel(tr("Size:"), sizeWidget));
    brushSize = new QSpinBox(sizeWidget);
    brushSize->setObjectName(QStringLiteral("brushSize"));
    brushSize->setRange(1, 1000);
    brushSize->setSuffix(tr(" px"));
    brushSize->setKeyboardTracking(false);
    brushSize->setToolTip(tr("How wide the brush is, in pixels of the image. [ and ], or Shift with the wheel."));
    row->addWidget(brushSize);
    QAction *sizeAction = ui->toolBarTools->insertWidget(ui->actionKeypoint, sizeWidget);
    sizeAction->setVisible(false);
    for (QAction *action : {brush, eraser})
        connect(action, &QAction::toggled, this, [sizeAction, brush, eraser] { sizeAction->setVisible(brush->isChecked() || eraser->isChecked()); });
    connect(brushSize, &QSpinBox::valueChanged, this, [this](int size) { ui->graphicsView->setBrushRadius(size / 2.0); });
    connect(ui->graphicsView, &AnnotationGraphicsView::brushRadiusChanged, this, [this](double radius) {
        const QSignalBlocker blocker(brushSize);
        brushSize->setValue(std::max(1, qRound(radius * 2.0)));
        QSettings().setValue(QLatin1String(kBrushKey), radius);
    });
    ui->graphicsView->setBrushRadius(QSettings().value(QLatin1String(kBrushKey), 12.0).toDouble());
    {
        const QSignalBlocker blocker(brushSize);
        brushSize->setValue(qRound(ui->graphicsView->brushRadius() * 2.0));
    }

    connect(ui->graphicsView, &AnnotationGraphicsView::strokePainted, this, [this](const QVector<QPointF> &path, double radius, bool erase) {
        const QSize image = project.frameSize(project.currentIndex());
        paint([&](const Rings &rings) { return MaskPaint::painted(rings, path, radius, erase, image); }, erase, path,
              erase ? tr("Erase") : tr("Paint"));
    });
    connect(ui->graphicsView, &AnnotationGraphicsView::regionPicked, this, [this](const Rings &region, bool takeAway, const QPointF &at) {
        const QSize image = project.frameSize(project.currentIndex());
        paint([&](const Rings &rings) {
            return MaskPaint::combined(rings, region, takeAway ? MaskPaint::Combine::TakeAway : MaskPaint::Combine::Add, image);
        }, takeAway, {at}, takeAway ? tr("Take away an area") : tr("Add an area"));
    });

    // ---- commands for outlines that are there -----------------------------------------
    auto *menu = new QMenu(tr("Outlines"), this);
    menu->setObjectName(QStringLiteral("menuOutlines"));
    const auto command = [this, menu](const QString &text, const char *name, const QString &tip, auto handler) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        action->setToolTip(tip);
        connect(action, &QAction::triggered, this, handler);
        menu->addAction(action);
    };
    menu->setToolTipsVisible(true);
    command(tr("Join"), "actionOutlines_Join", tr("Makes one object of the selected outlines"), [this] { joinOutlines(); });
    command(tr("Cut Out"), "actionOutlines_Cut", tr("Takes the smaller selected outlines out of the largest; they stay as they are"),
            [this] { cutOutlines(); });
    command(tr("Fill Holes"), "actionOutlines_Fill", tr("Closes the holes in the selected outlines"), [this] { fillOutlines(); });
    command(tr("Simplify..."), "actionOutlines_Simplify", tr("Takes points away that hardly change the selected outlines"),
            [this] { simplifyOutlines(); });
    menu->addSeparator();
    command(tr("Make Curved"), "actionOutlines_Curve",
            tr("A smooth curve through the points of the selected outlines. Double-click a point to make it a corner or a curve."),
            [this] { bendOutlines(true); });
    command(tr("Make Straight"), "actionOutlines_Straight", tr("Straight lines from point to point again"), [this] { bendOutlines(false); });
    command(tr("Turn into Polygon"), "actionOutlines_Polygon", tr("Selected ellipses and curves become polygons that look the same"),
            [this] { turnIntoPolygons(); });
    ui->menuEdit->insertMenu(findChild<QAction *>(QStringLiteral("actionConvert_Box_Polygons")), menu);
}

QList<QVector<int>> PicAnnotate::selectedOutlines(bool *locked) const
{
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    QList<QVector<int>> objects;
    QSet<int> taken;
    for (int index : ui->graphicsView->selectedShapeIndices()) {
        if (index < 0 || index >= shapes.size() || taken.contains(index)
            || (shapes.at(index).type() != ShapeType::Polygon && shapes.at(index).type() != ShapeType::Ellipse))
            continue;
        // The parts of one object go together, whichever of them is selected.
        QVector<int> parts{index};
        const QString group = groupOf(shapes.at(index));
        for (int i = 0; i < shapes.size() && !group.isEmpty(); ++i) {
            if (i != index && shapes.at(i).type() == ShapeType::Polygon && shapes.at(i).labelId() == shapes.at(index).labelId()
                && groupOf(shapes.at(i)) == group)
                parts.append(i);
        }
        std::sort(parts.begin(), parts.end());
        for (int part : std::as_const(parts)) {
            taken.insert(part);
            if (locked && isShapeLocked(shapes.at(part)))
                *locked = true;
        }
        objects.append(parts);
    }
    return objects;
}

bool PicAnnotate::isShapeLocked(const AnnoShape &shape) const
{
    if (shape.trackId() >= 0) {
        const AnnoTrack *track = project.tracks().track(shape.trackId());
        return track && track->isLocked();
    }
    return shape.isLocked();
}

Rings PicAnnotate::ringsOf(const QVector<int> &parts) const
{
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    Rings rings;
    for (int part : parts)
        rings.append(shapes.value(part).outline());   // an ellipse and a curve as what they look like
    return rings;
}

void PicAnnotate::paint(const std::function<Rings(const Rings &)> &change, bool erase, const QVector<QPointF> &path, const QString &text)
{
    if (!project.hasSource())
        return;
    bool locked = false;
    QList<QVector<int>> objects = selectedOutlines(&locked);
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    if (objects.isEmpty() && erase) {
        // The topmost outline that the stroke goes over. A fast hand leaves few points.
        QVector<QPointF> under{path.first()};
        const double step = std::max(1.0, ui->graphicsView->brushRadius() / 2.0);
        for (int i = 1; i < path.size(); ++i) {
            const QPointF way = path.at(i) - path.at(i - 1);
            const int parts = std::max(1, int(std::ceil(std::hypot(way.x(), way.y()) / step)));
            for (int k = 1; k <= parts; ++k)
                under.append(path.at(i - 1) + way * k / parts);
        }
        for (int i = int(shapes.size()) - 1; i >= 0 && objects.isEmpty(); --i) {
            if ((shapes.at(i).type() != ShapeType::Polygon && shapes.at(i).type() != ShapeType::Ellipse) || !ui->graphicsView->isShapeShown(i))
                continue;
            const QPolygonF outline(shapes.at(i).outline());
            if (std::any_of(under.cbegin(), under.cend(), [&outline](const QPointF &p) { return outline.containsPoint(p, Qt::OddEvenFill); })) {
                ui->graphicsView->selectShapes({i});
                objects = selectedOutlines(&locked);
            }
        }
        if (objects.isEmpty()) {
            statusBar()->showMessage(tr("There is no outline here to take from."), 4000);
            return;
        }
    }
    if (locked) {
        statusBar()->showMessage(tr("This outline is locked."), 4000);
        return;
    }
    if (!erase && objects.size() > 1) {
        statusBar()->showMessage(tr("Several objects are selected. Select the one to add to, or press Esc to begin a new one."), 6000);
        return;
    }
    if (objects.isEmpty()) {
        const Rings rings = change({});
        if (rings.isEmpty())
            return;
        const int labelId = labelForNewShape(ShapeType::Polygon);
        if (labelId == -2 || !labelAllowsType(labelId, ShapeType::Polygon))
            return;
        noteLabelUsed(labelId);
        setOutline({}, rings, labelId, text);
        return;
    }
    if (objects.size() > 1)
        annotations->beginCompound(text);
    // From the back: taking a part away moves the numbers of those after it.
    std::sort(objects.begin(), objects.end(), [](const auto &a, const auto &b) { return a.first() > b.first(); });
    QStringList ids;
    for (const QVector<int> &parts : std::as_const(objects)) {
        const Rings before = ringsOf(parts);
        const Rings after = change(before);
        if (after != before)
            ids += setOutline(parts, after, -1, text);
    }
    if (objects.size() > 1) {
        annotations->endCompound();
        selectShapesById(ids);
    }
}

QStringList PicAnnotate::setOutline(const QVector<int> &parts, const Rings &rings, int labelId, const QString &text)
{
    const int frame = project.currentIndex();
    const QVector<AnnoShape> shapes = project.resolvedShapes(frame);
    QStringList ids;
    annotations->beginCompound(text);
    if (parts.isEmpty()) {
        // A new object, in one part or more.
        const QString group = rings.size() > 1 ? freeObjectGroup(shapes) : QString();
        for (const QVector<QPointF> &ring : rings) {
            AnnoShape shape = AnnoShape::makePolygon(ring, labelId);
            if (!group.isEmpty())
                shape.setAttribute(QLatin1String(ShapeAttribute::kObjectGroup), group);
            annotations->addShape(frame, shape);
            ids << shape.id();
        }
    } else if (shapes.at(parts.first()).trackId() >= 0) {
        // A track has one outline on a frame.
        if (rings.isEmpty()) {
            statusBar()->showMessage(tr("Nothing would be left of it. Press Delete to take the object off this frame."), 6000);
        } else {
            AnnoShape shape = shapes.at(parts.first()).plain();
            shape.setPoints(rings.first());
            annotations->editShape(frame, parts.first(), shape, text);
            if (rings.size() > 1)
                statusBar()->showMessage(tr("The outline of a track has one part: the largest one was kept."), 6000);
        }
        ids << QStringLiteral("track:%1").arg(shapes.at(parts.first()).trackId());
    } else {
        QString group = groupOf(shapes.at(parts.first()));
        if (rings.size() > 1 && group.isEmpty())
            group = freeObjectGroup(shapes);
        const auto withGroup = [&](AnnoShape shape) {
            QVariantMap attributes = shape.attributes();
            if (rings.size() > 1)
                attributes.insert(QLatin1String(ShapeAttribute::kObjectGroup), group);
            else
                attributes.remove(QLatin1String(ShapeAttribute::kObjectGroup));
            shape.setAttributes(attributes);
            return shape;
        };
        for (int i = 0; i < rings.size(); ++i) {
            if (i < parts.size()) {
                AnnoShape shape = shapes.at(parts.at(i)).plain();
                shape.setPoints(rings.at(i));
                annotations->editShape(frame, parts.at(i), withGroup(shape), text);
                ids << shape.id();
            } else {
                // What was split off is of the same object: the same class and fields.
                const AnnoShape &whole = shapes.at(parts.first());
                AnnoShape shape = AnnoShape::makePolygon(rings.at(i), whole.labelId());
                shape.setAttributes(whole.attributes());
                shape.setSource(whole.source());
                annotations->addShape(frame, withGroup(shape));
                ids << shape.id();
            }
        }
        for (int i = int(parts.size()) - 1; i >= rings.size(); --i)
            annotations->deleteShape(frame, parts.at(i));
    }
    annotations->endCompound();
    selectShapesById(ids);
    return ids;
}

QString PicAnnotate::freeObjectGroup(const QVector<AnnoShape> &shapes)
{
    int highest = 0;
    for (const AnnoShape &shape : shapes)
        highest = std::max(highest, groupOf(shape).toInt());
    return QString::number(highest + 1);
}

void PicAnnotate::selectShapesById(const QStringList &ids)
{
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    QVector<int> indices;
    for (int i = 0; i < shapes.size(); ++i) {
        const QString id = shapes.at(i).trackId() >= 0 ? QStringLiteral("track:%1").arg(shapes.at(i).trackId()) : shapes.at(i).id();
        if (ids.contains(id))
            indices.append(i);
    }
    ui->graphicsView->selectShapes(indices);
}

// ---- commands ---------------------------------------------------------------------------

bool PicAnnotate::outlinesFor(const QString &title, int least, QList<QVector<int>> *objects)
{
    bool locked = false;
    *objects = selectedOutlines(&locked);
    if (objects->size() < least) {
        QMessageBox::information(this, title, least > 1 ? tr("Select two or more outlines first.") : tr("Select an outline first."));
        return false;
    }
    if (locked) {
        QMessageBox::information(this, title, tr("One of them is locked."));
        return false;
    }
    // The largest first.
    std::stable_sort(objects->begin(), objects->end(), [this](const QVector<int> &a, const QVector<int> &b) {
        return MaskPaint::areaOf(ringsOf(a)) > MaskPaint::areaOf(ringsOf(b));
    });
    return true;
}

void PicAnnotate::joinOutlines()
{
    QList<QVector<int>> objects;
    if (!outlinesFor(tr("Join"), 2, &objects))
        return;
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    for (const QVector<int> &parts : std::as_const(objects)) {
        if (shapes.at(parts.first()).trackId() >= 0) {
            QMessageBox::information(this, tr("Join"), tr("Outlines of tracks cannot be joined: each of them is another object."));
            return;
        }
    }
    const QSize image = project.frameSize(project.currentIndex());
    Rings all = ringsOf(objects.first());
    QVector<int> others;
    for (int i = 1; i < objects.size(); ++i) {
        all = MaskPaint::combined(all, ringsOf(objects.at(i)), MaskPaint::Combine::Add, image);
        others += objects.at(i);
    }
    // All shapes together are the parts of the new object; those that are too many go.
    // The largest stays the first, so its class, fields and text are those that count.
    std::sort(others.begin(), others.end());
    const int classId = shapes.at(objects.first().first()).labelId();
    const int frame = project.currentIndex();
    annotations->beginCompound(tr("Join outlines"));
    const QStringList kept = setOutline(objects.first(), all, classId, tr("Join outlines"));
    QStringList gone;
    for (int index : std::as_const(others))
        gone << shapes.at(index).id();
    const QVector<AnnoShape> now = project.resolvedShapes(frame);
    for (int i = int(now.size()) - 1; i >= 0; --i) {
        if (now.at(i).trackId() < 0 && gone.contains(now.at(i).id()))
            annotations->deleteShape(frame, i);
    }
    annotations->endCompound();
    selectShapesById(kept);
}

bool PicAnnotate::cutOutlines()
{
    QList<QVector<int>> objects;
    if (!outlinesFor(tr("Cut Out"), 2, &objects))
        return false;
    const QSize image = project.frameSize(project.currentIndex());
    Rings rings = ringsOf(objects.first());
    for (int i = 1; i < objects.size(); ++i)
        rings = MaskPaint::combined(rings, ringsOf(objects.at(i)), MaskPaint::Combine::TakeAway, image);
    if (rings.isEmpty()) {
        if (!runsForAgent)
            QMessageBox::information(this, tr("Cut Out"), tr("Nothing would be left of the larger one."));
        return false;
    }
    setOutline(objects.first(), rings, -1, tr("Cut out"));
    return true;
}

void PicAnnotate::fillOutlines()
{
    QList<QVector<int>> objects;
    if (!outlinesFor(tr("Fill Holes"), 1, &objects))
        return;
    const QSize image = project.frameSize(project.currentIndex());
    std::sort(objects.begin(), objects.end(), [](const auto &a, const auto &b) { return a.first() > b.first(); });
    QStringList ids;
    annotations->beginCompound(tr("Fill holes"));
    for (const QVector<int> &parts : std::as_const(objects))
        ids += setOutline(parts, MaskPaint::filled(ringsOf(parts), image), -1, tr("Fill holes"));
    annotations->endCompound();
    selectShapesById(ids);
}

void PicAnnotate::simplifyOutlines()
{
    QList<QVector<int>> objects;
    if (!outlinesFor(tr("Simplify"), 1, &objects))
        return;
    bool ok = false;
    const double tolerance = QInputDialog::getDouble(this, tr("Simplify"),
                                                     tr("How far the new outline may be from the old one, in pixels:"), 1.5, 0.1, 100.0, 1, &ok);
    if (!ok)
        return;
    const auto [before, after] = simplifySelected(tolerance);
    statusBar()->showMessage(tr("%1 points became %2.").arg(before).arg(after), 6000);
}

std::pair<int, int> PicAnnotate::simplifySelected(double tolerance)
{
    int before = 0, after = 0;
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    annotations->beginCompound(tr("Simplify outlines"));
    for (const QVector<int> &parts : selectedOutlines()) {
        for (int part : parts) {
            AnnoShape shape = shapes.at(part).plain();
            before += int(shape.points().size());
            shape.setPoints(MaskPaint::simplified(shape.points(), tolerance));
            after += int(shape.points().size());
            annotations->editShape(project.currentIndex(), part, shape, tr("Simplify outlines"));
        }
    }
    annotations->endCompound();
    return {before, after};
}
