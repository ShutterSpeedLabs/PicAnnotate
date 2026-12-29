// What makes the everyday work shorter: opening what was open before, dropping files on the
// window, finding a command by its name, guides, and moving several shapes at once.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "core/annotationcontroller.h"
#include "core/appsettings.h"
#include "remote/remotedisk.h"
#include "ui/actionregistry.h"
#include "ui/annotationgraphicsview.h"
#include "ui/commandfinder.h"
#include "ui/filechooser.h"
#include "ui/framelistpanel.h"
#include "ui/recentpaths.h"

#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace {

const char kRecent[] = "RecentPaths/opened";
constexpr int kMostRecent = 12;

} // namespace

void PicAnnotate::setupEasier()
{
    menuRecent = new QMenu(tr("Open Recent"), this);
    menuRecent->setObjectName(QStringLiteral("menuOpen_Recent"));
    menuRecent->setToolTipsVisible(true);
    ui->menuFile->insertMenu(ui->actionOpen_Image, menuRecent);
    connect(menuRecent, &QMenu::aboutToShow, this, &PicAnnotate::fillRecent);
    fillRecent();

    // Files that are dropped on the window, the canvas too: it would take them for itself.
    setAcceptDrops(true);
    ui->graphicsView->viewport()->installEventFilter(this);

    const auto command = [this](const QString &text, const char *name, const QString &tip, auto handler) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        action->setToolTip(tip);
        connect(action, &QAction::triggered, this, handler);
        return action;
    };
    QAction *first = ui->menuHelp->actions().value(0);
    ui->menuHelp->insertAction(first, command(tr("Find a Command..."), "actionFind_Command", tr("Type what you want to do, and press Enter"), [this] {
        CommandFinder finder(actionRegistry, this);
        if (finder.exec() == QDialog::Accepted && finder.chosen())
            finder.chosen()->trigger();
    }));
    ui->menuHelp->insertAction(first, command(tr("First Steps"), "actionFirst_Steps", tr("From pictures to a trained model, in a few lines"), [this] { showFirstSteps(); }));
    auto *guides = new QMenu(tr("Guides"), this);
    guides->setObjectName(QStringLiteral("menuGuides"));
    for (const auto &[text, file] : {
             std::pair(tr("Drawing and Tracks"), "DRAWING"), std::pair(tr("Finding Objects, and Checking"), "FINDING_AND_REVIEW"),
             std::pair(tr("Suggested Labels"), "SUGGEST"), std::pair(tr("Datasets: Opening and Exporting"), "DATASETS"),
             std::pair(tr("Quality of a Dataset"), "QUALITY"), std::pair(tr("Training a Detector"), "TRAIN_DETECTOR"),
             std::pair(tr("Data for Vision-Language Models"), "TRAINING_DATA"), std::pair(tr("Texts and Drafts by AI"), "DRAFTS"),
             std::pair(tr("AI Services"), "AI_SERVICES"), std::pair(tr("Sound"), "SOUND"), std::pair(tr("Texts"), "TEXTS"),
             std::pair(tr("Labelling Screens of One's Own"), "SCREENS"), std::pair(tr("Working on Another Computer"), "REMOTE"),
             std::pair(tr("Graphics Cards"), "GRAPHICS_CARDS"), std::pair(tr("AI Agents"), "AGENTS_MCP")}) {
        guides->addAction(text, this, [name = QString::fromLatin1(file)] {
            QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/ShutterSpeedLabs/PicAnnotate/blob/v" APP_VERSION "/docs/%1.md").arg(name)));
        });
    }
    ui->menuHelp->insertMenu(first, guides);
    ui->menuHelp->insertSeparator(first);

    connect(ui->graphicsView, &AnnotationGraphicsView::nudgeRequested, this, &PicAnnotate::moveSelectedShapes);
}

// ---- one menu for all of AI, in groups ----------------------------------------------------------

void PicAnnotate::groupAiMenu()
{
    const QList<QPair<QString, QStringList>> groups{
        {tr("Find Objects"), {QStringLiteral("actionDetect_On_Frame"), QStringLiteral("actionDetect_On_All_Frames"), QStringLiteral("actionFind_By_Text"),
                              QStringLiteral("actionFind_Alike"), QStringLiteral("actionAI_Find"), QStringLiteral("actionBoxes_To_Outlines"), QString(),
                              QStringLiteral("actionFind_Tracks"), QStringLiteral("actionFollow_Shapes"), QString(),
                              QStringLiteral("actionAccept_All_Predictions"), QStringLiteral("actionClear_Predictions")}},
        {tr("Check Labels"), {QStringLiteral("actionFind_Mistakes"), QStringLiteral("actionFind_Similar"), QString(), QStringLiteral("actionClassify_Shape"),
                              QStringLiteral("actionClassify_Unlabelled"), QStringLiteral("actionClassify_Images")}},
        {tr("Drafts"), {QStringLiteral("actionWrite_Drafts"), QStringLiteral("actionNext_Draft"), QStringLiteral("actionAccept_Drafts"),
                        QStringLiteral("actionDiscard_Drafts"), QStringLiteral("actionDiscard_All_Drafts")}},
        {tr("Train"), {QStringLiteral("actionTrain_Detector"), QStringLiteral("actionTrain_Model"), QStringLiteral("actionCompare_Model"),
                       QStringLiteral("actionMake_Images")}},
        {tr("Models and Computers"), {QStringLiteral("actionModel_Manager"), QStringLiteral("actionComputers"), QStringLiteral("actionAI_Services"),
                                      QStringLiteral("actionImages_Stay_Here"), QStringLiteral("actionSpeech_Server"), QStringLiteral("actionAgents")}}};
    QMenu *all = ui->menuAI;
    QList<QAction *> before = all->actions();
    for (QAction *old : std::as_const(before)) {
        if (old->isSeparator() || old->menu())
            all->removeAction(old);
    }
    QMenu *last = nullptr;
    for (const auto &[title, names] : groups) {
        QMenu *&group = aiGroups[title];
        if (!group) {
            group = new QMenu(title, this);
            group->setToolTipsVisible(true);
        }
        group->clear();
        bool gap = false;
        for (const QString &name : names) {
            QAction *action = name.isEmpty() ? nullptr : findChild<QAction *>(name);
            if (!action) {
                gap = name.isEmpty();
                continue;
            }
            if (gap && !group->isEmpty())
                group->addSeparator();
            gap = false;
            all->removeAction(action);
            group->addAction(action);
        }
        last = group;
    }
    // One that has no place in a group yet is not lost.
    before = all->actions();
    for (QAction *left : std::as_const(before)) {
        if (left->objectName() != QLatin1String("actionSuggest_Labels")) {
            all->removeAction(left);
            last->addAction(left);
        }
    }
    all->addSeparator();
    for (const auto &group : groups)
        all->addMenu(aiGroups.value(group.first));
}

// ---- what was open before -----------------------------------------------------------------------

void PicAnnotate::noteOpened(const QString &path)
{
    if (path.isEmpty())
        return;
    QSettings settings;
    QStringList list = settings.value(QLatin1String(kRecent)).toStringList();
    list.removeAll(path);
    list.prepend(path);
    settings.setValue(QLatin1String(kRecent), QStringList(list.mid(0, kMostRecent)));
}

void PicAnnotate::fillRecent()
{
    menuRecent->clear();
    const QStringList list = QSettings().value(QLatin1String(kRecent)).toStringList();
    for (const QString &path : list) {
        // The name first; the way to it where two have the same. One on another computer may be
        // out of reach now, which is only found out by asking.
        const QString shown = RemoteDisk::isRemote(path) ? RemoteDisk::shown(path) : QDir::toNativeSeparators(path);
        QString name = QFileInfo(path).fileName();
        if (std::count_if(list.cbegin(), list.cend(), [&name](const QString &p) { return QFileInfo(p).fileName() == name; }) > 1)
            name = tr("%1  in  %2").arg(name, QFileInfo(shown).absolutePath());
        QAction *action = menuRecent->addAction(QString(name).replace(QLatin1Char('&'), QLatin1String("&&")), this, [this, path] {
            if (confirmDiscardChanges())
                openAny(path);
        });
        action->setToolTip(shown);
        action->setData(path);
    }
    if (!list.isEmpty()) {
        menuRecent->addSeparator();
        menuRecent->addAction(tr("Forget These"), this, [this] {
            QSettings().remove(QLatin1String(kRecent));
            fillRecent();
        });
    }
    menuRecent->menuAction()->setEnabled(!list.isEmpty());
}

bool PicAnnotate::openAny(const QString &path)
{
    if (!FileChooser::connectTo(this, path))
        return false;
    const QFileInfo info(path);
    if (!info.exists()) {
        QMessageBox::information(this, tr("Open"), tr("%1 is not there any more.").arg(RemoteDisk::isRemote(path) ? RemoteDisk::shown(path) : QDir::toNativeSeparators(path)));
        QSettings settings;
        QStringList list = settings.value(QLatin1String(kRecent)).toStringList();
        list.removeAll(path);
        settings.setValue(QLatin1String(kRecent), list);
        return false;
    }
    if (info.isDir()) {
        openFolderAsked(path);
        return true;
    }
    const QString kind = info.suffix().toLower();
    if (kind == QLatin1String("json") && Project::isProjectFile(path))
        return openProjectFile(path);
    if (QStringList{QStringLiteral("mp4"), QStringLiteral("avi"), QStringLiteral("mov"), QStringLiteral("mkv"), QStringLiteral("webm"), QStringLiteral("m4v")}.contains(kind))
        return openVideoFile(path);
    if (QStringList{QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("bmp"), QStringLiteral("tif"), QStringLiteral("tiff"),
                    QStringLiteral("webp")}.contains(kind))
        return openImageFile(path);
    // The labels of a dataset: its folder is what is meant.
    const auto reply = QMessageBox::question(this, tr("Open"), tr("%1 is no picture, no video and no project. Open the folder that it is in?").arg(info.fileName()),
                                             QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    if (reply == QMessageBox::Yes)
        openFolderAsked(info.absolutePath());
    return reply == QMessageBox::Yes;
}

void PicAnnotate::openAtStart(const QString &path)
{
    if (confirmDiscardChanges())
        openAny(path);
}

static QString droppedPath(const QMimeData *data)
{
    for (const QUrl &url : data->urls()) {
        if (url.isLocalFile())
            return url.toLocalFile();
    }
    return QString();
}

bool PicAnnotate::takesDrop(QEvent *event)
{
    if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) {
        auto *drag = static_cast<QDragMoveEvent *>(event);
        if (runInProgress || droppedPath(drag->mimeData()).isEmpty())
            return false;
        drag->setDropAction(Qt::CopyAction);
        drag->accept();
        return true;
    }
    if (event->type() != QEvent::Drop)
        return false;
    auto *drop = static_cast<QDropEvent *>(event);
    const QString path = droppedPath(drop->mimeData());
    if (runInProgress || path.isEmpty())
        return false;
    drop->setDropAction(Qt::CopyAction);
    drop->accept();
    // The program that it comes from waits until this returns.
    QMetaObject::invokeMethod(this, [this, path] {
        if (confirmDiscardChanges())
            openAny(path);
    }, Qt::QueuedConnection);
    return true;
}

void PicAnnotate::dragEnterEvent(QDragEnterEvent *event)
{
    if (!takesDrop(event))
        QMainWindow::dragEnterEvent(event);
}

void PicAnnotate::dropEvent(QDropEvent *event)
{
    if (!takesDrop(event))
        QMainWindow::dropEvent(event);
}

// ---- help ---------------------------------------------------------------------------------------

void PicAnnotate::showFirstSteps()
{
    QMessageBox box(this);
    box.setObjectName(QStringLiteral("firstSteps"));
    box.setWindowTitle(tr("First Steps"));
    box.setTextFormat(Qt::RichText);
    box.setText(tr("<ol>"
                   "<li><b>Open</b> a folder of pictures or a video: <i>File</i>, or drop it on the window. Labels that lie beside the pictures are found.</li>"
                   "<li><b>Classes</b>: add what you look for in the <i>Labels</i> panel. The keys 1 to 9 choose one.</li>"
                   "<li><b>Draw</b>: <b>R</b> for a box, <b>P</b> for an outline, <b>S</b> to click on an object and have SAM trace it. <b>D</b> goes to the next picture.</li>"
                   "<li><b>A video</b>: mark the first frame, then <i>Track From Here</i> in the <i>Tracking</i> panel. Space pauses; correct, and go on.</li>"
                   "<li><b>Let a model help</b>: <i>AI &gt; Suggest Labels</i>. Suggestions are dashed until you accept them.</li>"
                   "<li><b>Check</b>: <i>Dataset &gt; Check Quality</i> finds what cannot be right.</li>"
                   "<li><b>Use it</b>: <i>File &gt; Export Dataset</i>, or <i>AI &gt; Train &gt; Train a Detector</i>.</li>"
                   "</ol>"
                   "<p>You don't find a command? <i>Help &gt; Find a Command</i>.</p>"));
    box.exec();
}

// ---- several shapes at once ---------------------------------------------------------------------

void PicAnnotate::moveSelectedShapes(const QPointF &by)
{
    const int frame = project.currentIndex();
    const QVector<AnnoShape> shapes = std::as_const(project).resolvedShapes(frame);
    QVector<int> moved;
    QRectF all;
    for (int index : ui->graphicsView->selectedShapeIndices()) {
        if (index < 0 || index >= shapes.size() || shapes.at(index).isLocked())
            continue;
        moved.append(index);
        all |= shapes.at(index).boundingRect();
    }
    if (moved.isEmpty() || runInProgress)
        return;
    // Together, so that they stay as they are to each other: none goes over the edge.
    QPointF way = by;
    if (AppSettings::clampShapesToImage()) {
        const QSizeF image(project.frameSize(frame));
        way.setX(std::clamp(way.x(), std::min(0.0, -all.left()), std::max(0.0, image.width() - all.right())));
        way.setY(std::clamp(way.y(), std::min(0.0, -all.top()), std::max(0.0, image.height() - all.bottom())));
    }
    if (way.isNull())
        return;
    annotations->beginCompound(tr("Move %n shape(s)", nullptr, int(moved.size())));
    for (int index : std::as_const(moved)) {
        AnnoShape shape = shapes.at(index);
        QVector<QPointF> points = shape.points();
        for (QPointF &point : points)
            point += way;
        shape.setPoints(points);
        annotations->editShape(frame, index, shape, tr("Move"));
    }
    annotations->endCompound();
    ui->graphicsView->selectShapes(moved);
}

// One of several selected shapes was dragged: the others go with it.
bool PicAnnotate::movedTogether(int shapeIndex, const QVector<QPointF> &was, const QVector<QPointF> &is)
{
    const QVector<int> selected = ui->graphicsView->selectedShapeIndices();
    if (selected.size() < 2 || !selected.contains(shapeIndex) || was.isEmpty() || was.size() != is.size())
        return false;
    const QPointF way = is.first() - was.first();
    for (qsizetype i = 1; i < is.size(); ++i) {
        const QPointF other = is.at(i) - was.at(i) - way;
        if (std::abs(other.x()) > 1e-3 || std::abs(other.y()) > 1e-3)
            return false;       // it was resized, or a point was pulled
    }
    moveSelectedShapes(way);
    refreshShapes();            // where the edge has kept them back
    return true;
}

// ---- pictures that could not be read ------------------------------------------------------------

void PicAnnotate::showUnread(const QList<int> &frames)
{
    QMessageBox box(QMessageBox::Warning, tr("Run Model"), tr("%n image(s) could not be read.", nullptr, int(frames.size())), QMessageBox::Close, this);
    box.setObjectName(QStringLiteral("unreadImages"));
    QStringList names;
    for (int frame : frames.mid(0, 8))
        names.append(QFileInfo(project.framePath(frame)).fileName());
    if (frames.size() > 8)
        names.append(tr("and %1 more").arg(frames.size() - 8));
    box.setInformativeText(names.join(QLatin1Char('\n')));
    QPushButton *show = box.addButton(tr("Show Them"), QMessageBox::ActionRole);
    box.exec();
    if (box.clickedButton() == show) {
        framePanel->showOnly(frames, tr("Could not be read"));
        onFrameRequested(frames.first());
    }
}
