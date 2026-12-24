#include "computerfacts.h"

#include <QHostAddress>
#include <QNetworkInterface>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>
#include <QSysInfo>
#include <QTimer>
#include <QUdpSocket>

QString ComputerFacts::name()
{
    // Macs add ".local", which nobody calls their computer.
    QString name = QSysInfo::machineHostName();
    if (name.endsWith(QLatin1String(".local")))
        name.chop(6);
    return name;
}

QString ComputerFacts::address()
{
    // Of several networks (cable, Wi-Fi, those of virtual machines) the one that leads out.
    // "Connecting" with UDP only asks the system for the way; the address is one that is
    // reserved for examples.
    QUdpSocket way;
    way.connectToHost(QHostAddress(QStringLiteral("192.0.2.1")), 9);
    if (way.waitForConnected(200) && !way.localAddress().isLoopback() && way.localAddress().protocol() == QAbstractSocket::IPv4Protocol)
        return way.localAddress().toString();
    for (const QNetworkInterface &one : QNetworkInterface::allInterfaces()) {
        if (!one.flags().testFlag(QNetworkInterface::IsUp) || !one.flags().testFlag(QNetworkInterface::IsRunning) || one.flags().testFlag(QNetworkInterface::IsLoopBack))
            continue;
        for (const QNetworkAddressEntry &entry : one.addressEntries()) {
            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && entry.ip().isPrivateUse())
                return entry.ip().toString();
        }
    }
    return QString();
}

bool ComputerFacts::canAskCard()
{
    static const bool there = !QStandardPaths::findExecutable(QStringLiteral("nvidia-smi")).isEmpty();
    return there;
}

QJsonObject ComputerFacts::readCard(const QString &answer)
{
    const QStringList rows = answer.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    const QStringList cells = rows.value(0).split(QLatin1Char(','));
    bool total = false, used = false;
    const double all = cells.value(1).trimmed().toDouble(&total), taken = cells.value(2).trimmed().toDouble(&used);
    if (cells.size() != 3 || !total || !used || all <= 0)
        return {};
    return {{"card", cells.first().trimmed()}, {"memory_gb", all / 1024.0}, {"memory_used_gb", taken / 1024.0}};
}

void ComputerFacts::askCard(QObject *context, const std::function<void(const QJsonObject &)> &done)
{
    if (!canAskCard()) {
        QTimer::singleShot(0, context, [done] { done({}); });
        return;
    }
    auto *process = new QProcess(context);
    const auto finish = [process, done] {
        process->disconnect();
        const QJsonObject card = process->exitStatus() == QProcess::NormalExit && process->exitCode() == 0 ? readCard(QString::fromUtf8(process->readAllStandardOutput())) : QJsonObject();
        process->deleteLater();
        done(card);
    };
    QObject::connect(process, &QProcess::finished, context, finish);
    QObject::connect(process, &QProcess::errorOccurred, context, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish();
    });
    // A driver that hangs must not hold up whoever asks.
    QTimer::singleShot(5000, process, [process] { process->kill(); });
    process->start(QStringLiteral("nvidia-smi"), {QStringLiteral("--query-gpu=name,memory.total,memory.used"), QStringLiteral("--format=csv,noheader,nounits")});
}
