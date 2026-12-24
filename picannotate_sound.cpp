// The main window's commands around sound: the window for recordings, and speaking instead of
// typing.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "ui/dictation.h"
#include "ui/soundwindow.h"

#include <QMenu>
#include <QStatusBar>

void PicAnnotate::setupSoundCommands()
{
    const auto command = [this](QMenu *menu, QAction *before, const QString &text, const char *name, const QString &tip, auto handler) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        action->setToolTip(tip);
        connect(action, &QAction::triggered, this, handler);
        menu->insertAction(before, action);
        return action;
    };
    QAction *after = findChild<QAction *>(QStringLiteral("actionPublic_Datasets"));
    command(ui->menuFile, after, tr("Recordings..."), "actionRecordings", tr("Label sound: what is heard from when to when, who speaks, and what is said"), [this] { openSound(); });
    videoSoundAction = command(ui->menuFile, after, tr("Sound of This Video..."), "actionVideo_Sound", tr("Label what is heard in the video that is open"), [this] {
        if (openSound() && project.isVideoSource() && soundWindow->project().count() == 0)
            soundWindow->openFile(project.sourcePath());
    });
    connect(ui->menuFile, &QMenu::aboutToShow, this, [this] { videoSoundAction->setEnabled(project.isVideoSource()); });

    dictation = new Dictation(this);
    connect(dictation, &Dictation::setupWanted, this, [this] { SoundWindow::editServer(QApplication::activeWindow() ? QApplication::activeWindow() : this); });
    connect(dictation, &Dictation::problem, this, [this](const QString &text) { statusBar()->showMessage(text, 8000); });
    // The key itself is caught by Dictation, in every window.
    command(ui->menuEdit, nullptr, tr("Speak Instead of Typing\tF9"), "actionSpeak", tr("Click into a text field, press F9, speak, and press F9 again"), [this] { dictation->toggle(); });
    command(ui->menuAI, findChild<QAction *>(QStringLiteral("actionAI_Services")), tr("Speech Server..."), "actionSpeech_Server", tr("The model that writes down recordings and what you say"),
            [this] { SoundWindow::editServer(this); });
}

bool PicAnnotate::openSound()
{
    if (!soundWindow) {
        soundWindow = new SoundWindow(this);
        soundWindow->setAttribute(Qt::WA_DeleteOnClose);
    }
    soundWindow->show();
    soundWindow->raise();
    soundWindow->activateWindow();
    return true;
}
