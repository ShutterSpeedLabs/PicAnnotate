#ifndef COMPUTERFACTS_H
#define COMPUTERFACTS_H

#include <QJsonObject>
#include <QString>

#include <functional>

class QObject;

// What can be told of the computer that this program runs on: here for the window, on
// another one for the helper that is asked about it.
namespace ComputerFacts {

QString name();
// The address in the home or office network, "192.168.1.20"; empty without a network.
// Nothing is sent for it.
QString address();
// The memory of an NVIDIA card as {"card", "memory_gb", "memory_used_gb"}, from the
// driver's own program; empty where that is missing. `done` comes later.
void askCard(QObject *context, const std::function<void(const QJsonObject &)> &done);
bool canAskCard();
QJsonObject readCard(const QString &answer);

} // namespace ComputerFacts

#endif // COMPUTERFACTS_H
