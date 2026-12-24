// The main window's part in having heavy work done on another computer (see docs/REMOTE.md):
// the command, and the switch in the status bar.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "remote/workplace.h"
#include "ui/computersdialog.h"

#include <QActionGroup>
#include <QLabel>
#include <QMenu>
#include <QStatusBar>
#include <QToolButton>

void PicAnnotate::setupRemoteCommands()
{
    auto *action = new QAction(tr("Computers..."), this);
    action->setObjectName(QStringLiteral("actionComputers"));
    action->setToolTip(tr("Have a stronger computer of yours do the heavy work, through SSH"));
    ui->menuAI->insertAction(ui->actionModel_Manager, action);
    connect(action, &QAction::triggered, this, [this] {
        ComputersDialog dialog(this);
        dialog.exec();
        showWorkPlace();
    });

    remoteProgress = new QLabel(this);
    statusBar()->addPermanentWidget(remoteProgress);
    remoteProgress->hide();
    placeButton = new QToolButton(this);
    placeButton->setObjectName(QStringLiteral("placeButton"));
    placeButton->setAutoRaise(true);
    placeButton->setPopupMode(QToolButton::InstantPopup);
    placeButton->setMenu(new QMenu(placeButton));
    statusBar()->addPermanentWidget(placeButton);
    connect(placeButton->menu(), &QMenu::aboutToShow, this, [this, action] {
        QMenu *menu = placeButton->menu();
        menu->clear();
        menu->addSection(tr("Heavy work is done on"));
        const QString now = WorkPlace::computerId();
        auto *group = new QActionGroup(menu);
        const auto offer = [&](const QString &name, const QString &id) {
            QAction *place = menu->addAction(name);
            place->setCheckable(true);
            place->setChecked(id == now);
            group->addAction(place);
            connect(place, &QAction::triggered, this, [id] { WorkPlace::instance().setComputer(id); });
        };
        offer(tr("This computer"), QString());
        for (const RemoteComputer &one : RemoteComputers::all()) {
            if (one.isSetUp())
                offer(one.card.isEmpty() ? one.name : QStringLiteral("%1 (%2)").arg(one.name, one.card), one.id);
        }
        menu->addSeparator();
        if (RemoteLink *link = WorkPlace::link(); link && link->state() == RemoteLink::State::Failed)
            connect(menu->addAction(tr("Connect Again")), &QAction::triggered, link, [link] { link->connectNow(); });
        menu->addAction(action);
    });

    WorkPlace &place = WorkPlace::instance();
    connect(&place, &WorkPlace::changed, this, [this] {
        showWorkPlace();
        updateModelStatus();
        statusBar()->showMessage(WorkPlace::isAway() ? tr("AI models and trainings run on %1 from now on.").arg(WorkPlace::instance().name()) : tr("AI models and trainings run on this computer again."), 6000);
    });
    connect(&place, &WorkPlace::stateChanged, this, &PicAnnotate::showWorkPlace);
    connect(&place, &WorkPlace::progress, this, [this](const QString &text) {
        remoteProgress->setText(text);
        remoteProgress->setVisible(!text.isEmpty());
    });
    showWorkPlace();
    // Connected from the start, so that the first click with SAM does not wait for it.
    if (RemoteLink *link = WorkPlace::link())
        link->connectNow();
}

void PicAnnotate::showWorkPlace()
{
    // Whoever has no other computer is not bothered with it.
    bool some = WorkPlace::isAway();
    for (const RemoteComputer &one : RemoteComputers::all())
        some = some || one.isSetUp();
    placeButton->setVisible(some);
    const RemoteLink *link = WorkPlace::link();
    if (!link) {
        placeButton->setText(tr("This computer"));
        placeButton->setToolTip(tr("AI models and trainings run here. Click to choose another computer."));
        placeButton->setStyleSheet(QString());
        return;
    }
    const QString name = WorkPlace::instance().name();
    switch (link->state()) {
    case RemoteLink::State::Ready:
        placeButton->setText(QStringLiteral("\u25CF ") + name);
        placeButton->setToolTip(tr("AI models and trainings run on %1.").arg(name));
        placeButton->setStyleSheet(QStringLiteral("color: #12A594;"));
        break;
    case RemoteLink::State::Failed:
        placeButton->setText(tr("%1: no connection").arg(name));
        placeButton->setToolTip(link->problem());
        placeButton->setStyleSheet(QStringLiteral("color: #f0b95a;"));
        break;
    default:
        placeButton->setText(tr("%1: connecting ...").arg(name));
        placeButton->setToolTip(QString());
        placeButton->setStyleSheet(QString());
        break;
    }
}
