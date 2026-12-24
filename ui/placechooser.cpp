#include "placechooser.h"

#include "../remote/remotecomputer.h"
#include "../remote/remotetunnel.h"

#include <QAction>
#include <QCoreApplication>
#include <QLineEdit>
#include <QMenu>
#include <QStyle>

void offerComputers(QLineEdit *field, int port, const QString &path)
{
    QVector<RemoteComputer> computers;
    for (const RemoteComputer &one : RemoteComputers::all()) {
        if (one.isSetUp())
            computers.append(one);
    }
    if (computers.isEmpty())
        return;
    const auto tr = [](const char *text) { return QCoreApplication::translate("PlaceChooser", text); };
    auto *menu = new QMenu(field);
    const auto offer = [menu, field](const QString &name, const QString &url) {
        QObject::connect(menu->addAction(name), &QAction::triggered, field, [field, url] {
            field->setText(url);
            emit field->editingFinished();
        });
    };
    offer(tr("On this computer"), QStringLiteral("http://localhost:%1%2").arg(port).arg(path));
    for (const RemoteComputer &one : std::as_const(computers))
        offer(tr("On %1").arg(one.name), RemoteTunnel::urlFor(one.id, port, path).toString());
    QAction *open = field->addAction(field->style()->standardIcon(QStyle::SP_ComputerIcon), QLineEdit::TrailingPosition);
    open->setToolTip(tr("On which of your computers the server runs"));
    QObject::connect(open, &QAction::triggered, field, [menu, field] { menu->exec(field->mapToGlobal(QPoint(field->width() - menu->sizeHint().width(), field->height()))); });
}
