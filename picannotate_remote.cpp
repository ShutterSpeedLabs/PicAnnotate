// The main window's part in having heavy work done on another computer (see docs/REMOTE.md):
// the command, and what the bar at the bottom says about it.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "ai/autoannotator.h"
#include "ai/draftwriter.h"
#include "ai/modelmanager.h"
#include "ai/samcontroller.h"
#include "core/activity.h"
#include "core/project.h"
#include "remote/computerfacts.h"
#include "remote/remotedisk.h"
#include "remote/workplace.h"
#include "ui/computersdialog.h"
#include "ui/placestatus.h"
#include "ui/recentpaths.h"
#include "core/fileio.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QLabel>
#include <QPointer>
#include <QRegularExpression>
#include <QSettings>
#include <QStatusBar>
#include <QThreadPool>
#include <QVBoxLayout>

namespace {

// Changes whenever the file does.
QString stampOf(qint64 size, qint64 modified) { return QStringLiteral("%1|%2").arg(size).arg(modified); }

QString stampOf(const QString &path)
{
    if (!RemoteDisk::isRemote(path)) {
        const QFileInfo info(path);
        return stampOf(info.size(), info.lastModified().toMSecsSinceEpoch());
    }
    const std::optional<RemoteDisk::Entry> entry = RemoteDisk::stat(path);
    return entry ? stampOf(entry->size, entry->modified) : QString();
}

// Under a name that is free, or that has the stamp of the copy written last. Nothing is
// written as long as the folder cannot be seen: what is in it would not be known.
bool writeCopy(const ProjectSnapshot &snapshot, QString *path, const QString &stamp, QString *error)
{
    const QString folder = path->left(path->lastIndexOf(QLatin1Char('/')));
    const QString name = path->section(QLatin1Char('/'), -1);
    QHash<QString, QString> there;
    if (RemoteDisk::isRemote(folder)) {
        const std::optional<QVector<RemoteDisk::Entry>> list = RemoteDisk::list(folder, error, true);
        if (!list)
            return false;
        for (const RemoteDisk::Entry &one : *list)
            there.insert(one.name.toLower(), stampOf(one.size, one.modified));
    } else {
        if (!FileIO::makePath(folder))
            return false;
        for (const QFileInfo &one : QDir(folder).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot))
            there.insert(one.fileName().toLower(), stampOf(one.size(), one.lastModified().toMSecsSinceEpoch()));
    }
    // "labels (2).json" is followed by "labels (3).json".
    static const QRegularExpression number(QStringLiteral(" \\(\\d+\\)$"));
    const QString base = QFileInfo(name).completeBaseName().remove(number);
    QString chosen = name;
    if (there.contains(name.toLower()) && (stamp.isEmpty() || there.value(name.toLower()) != stamp)) {
        for (int i = 2; there.contains(chosen.toLower()); ++i)
            chosen = QStringLiteral("%1 (%2).json").arg(base).arg(i);
    }
    *path = folder + QLatin1Char('/') + chosen;
    return Project::writeSnapshot(snapshot, *path, error);
}

} // namespace

QString PicAnnotate::ownProjectPath() const
{
    const QString source = project.sourcePath();
    const QString name = source.section(QLatin1Char('/'), -1);
    const QString folder = RecentPaths::ownFolder(QStringLiteral("PicAnnotate projects")) + QLatin1Char('/') + source.section(QLatin1Char(':'), 0, 0);
    FileIO::makePath(folder);
    return folder + QLatin1Char('/') + (name.isEmpty() ? QStringLiteral("project") : QFileInfo(name).completeBaseName()) + QStringLiteral(".json");
}

void PicAnnotate::keepSecondCopy(const QString &filePath)
{
    const bool there = RemoteDisk::isRemote(filePath);
    if (!there && !RemoteDisk::isRemote(project.sourcePath()))
        return;
    // Which file is the copy, and how it was left, stands in the settings: a file of the same
    // name that somebody else has put there, or a copy that somebody has worked on since, is
    // never written over.
    const QString key = QStringLiteral("projectCopies/") + QString::fromLatin1(QCryptographicHash::hash(filePath.toUtf8(), QCryptographicHash::Sha1).toHex());
    const QStringList known = QSettings().value(key).toStringList();
    QString second = known.value(0);
    if (second.isEmpty() || RemoteDisk::isRemote(second) == there)
        second = (there ? QFileInfo(ownProjectPath()).absolutePath() : project.sourceDirectory()) + QLatin1Char('/') + filePath.section(QLatin1Char('/'), -1);
    const QPointer<PicAnnotate> self(this);
    copyPool->start([snapshot = snapshotFor(second), second, key, stamp = known.value(1), self] {
        QString path = second, error;
        const bool ok = writeCopy(snapshot, &path, stamp, &error);
        if (ok)
            QSettings().setValue(key, QStringList{path, stampOf(path)});
        const bool kept = ok && path != second && !stamp.isEmpty();
        QMetaObject::invokeMethod(qApp, [self, ok, kept, path] {
            if (!self)
                return;
            const QString name = RemoteDisk::isRemote(path) ? RemoteComputers::byId(RemoteDisk::computerOf(path)).name : ComputerFacts::name();
            self->statusBar()->showMessage(kept ? tr("Somebody has changed the copy on %1, so it was left as it is. Saved, with a new copy there: %2").arg(name, RemoteDisk::shown(path))
                                           : ok ? tr("Saved, with a copy on %1: %2").arg(name, RemoteDisk::shown(path))
                                                : tr("Saved. The copy on %1 could not be renewed; it is tried again with the next save.").arg(name),
                                           ok && !kept ? 5000 : 12000);
        }, Qt::QueuedConnection);
    });
}

void PicAnnotate::setupRemoteCommands()
{
    auto *action = new QAction(tr("Computers..."), this);
    action->setObjectName(QStringLiteral("actionComputers"));
    action->setToolTip(tr("Have a stronger computer of yours do the heavy work, through SSH"));
    ui->menuAI->insertAction(ui->actionModel_Manager, action);
    connect(action, &QAction::triggered, this, [this] {
        ComputersDialog dialog(this);
        dialog.exec();
        placeStatus->refresh();
    });

    doingNow = new ShortLabel(this);
    doingNow->setObjectName(QStringLiteral("doingNow"));
    doingNow->setMaximumWidth(420);
    statusBar()->addPermanentWidget(doingNow);
    doingNow->hide();
    placeStatus = new PlaceStatus(action, this);
    statusBar()->addPermanentWidget(placeStatus);
    connect(&Activity::instance(), &Activity::changed, this, [this] {
        const QString text = Activity::instance().text();
        doingNow->setText(text);
        doingNow->setToolTip(text);
        doingNow->setVisible(!text.isEmpty());
        doingNow->updateGeometry();
    });

    // What models are doing, whichever window has begun it.
    const auto modelName = [this] {
        const ModelSpec *spec = ModelManager::instance().selectedModel(autoAnnotator->task());
        return spec ? spec->displayName : tr("Model");
    };
    connect(autoAnnotator, &AutoAnnotator::started, this, [modelName](int total) { Activity::say(QStringLiteral("run"), tr("%1, image 1 of %2").arg(modelName()).arg(total)); });
    connect(autoAnnotator, &AutoAnnotator::progress, this, [modelName](int done, int total, int) {
        Activity::say(QStringLiteral("run"), tr("%1, image %2 of %3").arg(modelName()).arg(std::min(done + 1, total)).arg(total));
    });
    connect(autoAnnotator, &AutoAnnotator::finished, this, [] { Activity::say(QStringLiteral("run"), QString()); });
    connect(samController, &SamController::busyChanged, this, [](bool busy) { Activity::say(QStringLiteral("sam"), busy ? tr("SAM looks at the image") : QString()); });
    connect(draftWriter, &DraftWriter::progress, this, [](int done, int total) { Activity::say(QStringLiteral("drafts"), done < total ? tr("drafts, image %1 of %2").arg(done + 1).arg(total) : QString()); });
    connect(draftWriter, &DraftWriter::finished, this, [] { Activity::say(QStringLiteral("drafts"), QString()); });

    WorkPlace &place = WorkPlace::instance();
    connect(&place, &WorkPlace::changed, this, [this] {
        updateModelStatus();
        statusBar()->showMessage(WorkPlace::isAway() ? tr("AI models and trainings run on %1 from now on.").arg(WorkPlace::instance().name()) : tr("AI models and trainings run on this computer again."), 6000);
    });
    connect(&place, &WorkPlace::progress, this, [](const QString &text) { Activity::say(QStringLiteral("sending"), text); });
    // Connected from the start, so that the first click with SAM does not wait for it.
    if (RemoteLink *link = WorkPlace::link())
        link->connectNow();

    // An image of another computer that came after the window had gone on without it.
    project.frameCache().setOnArrived([this](int frame) {
        QMetaObject::invokeMethod(this, [this, frame] {
            if (frame == project.currentIndex() && frame == shownFrame)
                displayCurrentFrame();
        }, Qt::QueuedConnection);
    });
}

void PicAnnotate::showImageIsComing(const QString &path)
{
    QWidget *canvas = ui->graphicsView->viewport();
    auto *note = canvas->findChild<QLabel *>(QStringLiteral("imageIsComing"));
    if (!note && !path.isEmpty()) {
        note = new QLabel(canvas);
        note->setObjectName(QStringLiteral("imageIsComing"));
        note->setAttribute(Qt::WA_TransparentForMouseEvents);
        note->setAlignment(Qt::AlignCenter);
        note->setAutoFillBackground(true);
        note->setMargin(12);
        auto *middle = new QVBoxLayout(canvas);
        middle->setSizeConstraint(QLayout::SetNoConstraint);
        middle->addWidget(note, 0, Qt::AlignCenter);
    }
    if (!path.isEmpty())
        note->setText(tr("This image is still on its way from %1.\nIt is shown as soon as it is here. You can go on with other images.").arg(RemoteComputers::byId(RemoteDisk::computerOf(path)).name));
    if (note)
        note->setVisible(!path.isEmpty());
}
