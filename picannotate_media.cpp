// The main window's commands around folders that hold something else than images: videos, which
// stay videos or become images, and texts, which have a window of their own.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "core/project.h"
#include "core/textproject.h"
#include "ui/datasetwizard.h"
#include "ui/filechooser.h"
#include "ui/textwindow.h"
#include "ui/videosdialog.h"

#include <QDir>
#include <QDockWidget>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>

void PicAnnotate::setupMediaCommands()
{
    auto *texts = new QAction(tr("Texts..."), this);
    texts->setObjectName(QStringLiteral("actionTexts"));
    texts->setToolTip(tr("Questions with answers about a folder of texts, to fine-tune a language model with"));
    connect(texts, &QAction::triggered, this, [this] { openTexts(QString()); });
    ui->menuFile->insertAction(findChild<QAction *>(QStringLiteral("actionPublic_Datasets")), texts);

    videoList = new VideoList(this);
    videosDock = new QDockWidget(tr("Videos"), this);
    videosDock->setObjectName(QStringLiteral("dockVideos"));
    videosDock->setWidget(videoList);
    addDockWidget(Qt::LeftDockWidgetArea, videosDock);
    videosDock->hide();
    connect(videoList, &VideoList::wanted, this, [this](const QString &path) { openVideoOfFolder(path); });
    ui->menuView->addAction(videosDock->toggleViewAction());
}

bool PicAnnotate::openTexts(const QString &folder)
{
    if (!textWindow) {
        textWindow = new TextWindow(this);
        textWindow->setAttribute(Qt::WA_DeleteOnClose);
    }
    textWindow->show();
    textWindow->raise();
    textWindow->activateWindow();
    return folder.isEmpty() || textWindow->openFolder(folder);
}

// A folder without images: what is in it instead. False when there is nothing that can be used.
bool PicAnnotate::openOtherMedia(const QString &folder)
{
    const QStringList videos = VideoList::videosIn(folder);
    if (!videos.isEmpty()) {
        VideosDialog dialog(folder, videos, this);
        if (dialog.exec() != QDialog::Accepted)
            return true;
        if (dialog.keepsVideos()) {
            videoList->setFolder(folder, videos);
            videosDock->show();
            videosDock->raise();
            openVideoOfFolder(videoList->first());
            return true;
        }
        for (const QString &video : videos) {
            // OpenCV reads files of this computer only.
            if (!FileChooser::bringHere(this, video))
                return true;
        }
        DatasetWizard wizard(this);
        wizard.addVideos(videos);
        createDatasetWith(&wizard);
        return true;
    }
    if (!TextProject::textsIn(folder).isEmpty()) {
        openTexts(folder);
        return true;
    }
    return false;
}

bool PicAnnotate::openVideoOfFolder(const QString &path)
{
    if (path.isEmpty() || (project.isVideoSource() && QFileInfo(project.sourcePath()) == QFileInfo(path)) || !confirmDiscardChanges()) {
        videoList->setCurrent(project.isVideoSource() ? project.sourcePath() : QString());
        return false;
    }
    // Where it was left off.
    bool ok = false;
    if (const QString saved = VideoList::projectOf(path); !saved.isEmpty()) {
        ok = openProjectFile(saved);
    } else if (FileChooser::bringHere(this, path)) {
        QString error;
        ok = project.openVideo(path, &error);
        if (ok) {
            currentProjectPath.clear();
            onSourceOpened();
            offerRecoveryAfterOpen();
        } else {
            QMessageBox::warning(this, tr("Open Video"), error);
        }
    }
    videoList->setCurrent(project.isVideoSource() ? project.sourcePath() : QString());
    return ok;
}
