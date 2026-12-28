#include "graphicscards.h"

#include <QDir>
#include <QFile>
#include <QLocale>
#include <QObject>
#include <QRegularExpression>
#include <QSettings>
#include <QStringList>
#include <QSysInfo>

#include <algorithm>

#ifdef Q_OS_MACOS
#include <sys/sysctl.h>
#endif

namespace {

GraphicsCard::Maker makerOf(uint vendor)
{
    switch (vendor) {
    case 0x10de: return GraphicsCard::Maker::Nvidia;
    case 0x8086: return GraphicsCard::Maker::Intel;
    case 0x1002:
    case 0x1022: return GraphicsCard::Maker::Amd;
    case 0x106b: return GraphicsCard::Maker::Apple;
    default:     return GraphicsCard::Maker::Other;
    }
}

#ifdef Q_OS_WIN
QVector<GraphicsCard> systemList()
{
    QVector<GraphicsCard> cards;
    // The class of display adapters. Reading it needs no rights.
    QSettings adapters(QStringLiteral("HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class\\"
                                      "{4d36e968-e325-11ce-bfc1-08002be10318}"), QSettings::NativeFormat);
    static const QRegularExpression number(QStringLiteral("^\\d{4}$"));
    static const QRegularExpression vendor(QStringLiteral("VEN_([0-9A-F]{4})"), QRegularExpression::CaseInsensitiveOption);
    const QStringList groups = adapters.childGroups();
    for (const QString &group : groups) {
        if (!number.match(group).hasMatch())
            continue;
        const auto value = [&](const char *key) {
            return adapters.value(group + QLatin1Char('/') + QLatin1String(key)).toString();
        };
        // Screens over the network and the like have no maker's number.
        const QRegularExpressionMatch match = vendor.match(value("MatchingDeviceId"));
        if (!match.hasMatch() || value("DriverDesc").isEmpty())
            continue;
        GraphicsCard card;
        card.name = value("DriverDesc").trimmed();
        card.maker = makerOf(match.captured(1).toUInt(nullptr, 16));
        card.driver = value("DriverVersion");
        card.driverDate = QDate::fromString(value("DriverDate"), QStringLiteral("M-d-yyyy"));
        cards.append(card);
    }
    return cards;
}
#elif defined(Q_OS_MACOS)
QVector<GraphicsCard> systemList()
{
    char chip[256] = {};
    size_t size = sizeof(chip) - 1;
    if (sysctlbyname("machdep.cpu.brand_string", chip, &size, nullptr, 0) != 0)
        return {};
    GraphicsCard card;
    card.name = QString::fromUtf8(chip).trimmed();
    // On an Intel Mac this is the processor and says nothing about the card.
    if (!card.name.startsWith(QLatin1String("Apple")))
        return {};
    card.maker = GraphicsCard::Maker::Apple;
    card.driver = QStringLiteral("macOS ") + QSysInfo::productVersion();
    return {card};
}
#else
QString firstLine(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readLine()).trimmed() : QString();
}

QVector<GraphicsCard> systemList()
{
    QVector<GraphicsCard> cards;
    // NVIDIA's driver tells the names of its cards.
    QStringList nvidiaNames;
    const QDir nvidia(QStringLiteral("/proc/driver/nvidia/gpus"));
    const QStringList gpus = nvidia.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &gpu : gpus) {
        QFile file(nvidia.filePath(gpu + QStringLiteral("/information")));
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
        for (const QString &line : lines) {
            if (line.startsWith(QLatin1String("Model:")))
                nvidiaNames.append(line.section(QLatin1Char(':'), 1).trimmed());
        }
    }

    const QDir drm(QStringLiteral("/sys/class/drm"));
    static const QRegularExpression isCard(QStringLiteral("^card\\d+$"));
    const QStringList entries = drm.entryList(QDir::Dirs | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &entry : entries) {
        if (!isCard.match(entry).hasMatch())
            continue;
        const QString device = drm.filePath(entry) + QStringLiteral("/device/");
        bool ok = false;
        const uint vendor = firstLine(device + QStringLiteral("vendor")).toUInt(&ok, 16);
        if (!ok)
            continue;
        GraphicsCard card;
        card.maker = makerOf(vendor);
        const QString number = firstLine(device + QStringLiteral("device"));
        switch (card.maker) {
        case GraphicsCard::Maker::Nvidia:
            card.name = nvidiaNames.isEmpty() ? QStringLiteral("NVIDIA graphics (%1)").arg(number) : nvidiaNames.takeFirst();
            card.driver = firstLine(QStringLiteral("/sys/module/nvidia/version"));
            break;
        case GraphicsCard::Maker::Intel:
            card.name = QStringLiteral("Intel graphics (%1)").arg(number);
            break;
        case GraphicsCard::Maker::Amd:
            card.name = QStringLiteral("AMD graphics (%1)").arg(number);
            break;
        default:
            card.name = QStringLiteral("Graphics %1:%2").arg(firstLine(device + QStringLiteral("vendor")), number);
            break;
        }
        // The other drivers are part of the kernel.
        if (card.driver.isEmpty())
            card.driver = QStringLiteral("Linux ") + QSysInfo::kernelVersion();
        cards.append(card);
    }
    // Without a screen NVIDIA's driver may leave out the first list.
    for (const QString &name : std::as_const(nvidiaNames))
        cards.append({name, GraphicsCard::Maker::Nvidia, firstLine(QStringLiteral("/sys/module/nvidia/version")), QDate()});
    return cards;
}
#endif

} // namespace

QString GraphicsCard::describe() const
{
    if (driver.isEmpty())
        return name;
    if (!driverDate.isValid())
        return QObject::tr("%1 (driver %2)").arg(name, driver);
    return QObject::tr("%1 (driver %2 of %3)").arg(name, driver, QLocale::c().toString(driverDate, QStringLiteral("MMMM yyyy")));
}

const QVector<GraphicsCard> &GraphicsCards::list()
{
    static const QVector<GraphicsCard> cards = withoutOldDrivers(systemList());
    return cards;
}

QVector<GraphicsCard> GraphicsCards::withoutOldDrivers(const QVector<GraphicsCard> &cards)
{
    QVector<GraphicsCard> kept = cards;
    kept.removeIf([&cards](const GraphicsCard &card) {
        return std::any_of(cards.cbegin(), cards.cend(), [&card](const GraphicsCard &other) {
            return other.name == card.name && other.driver != card.driver && other.driverDate.isValid() && card.driverDate.isValid() && other.driverDate > card.driverDate;
        });
    });
    return kept;
}

bool GraphicsCards::has(GraphicsCard::Maker maker)
{
    const QVector<GraphicsCard> &cards = list();
    return std::any_of(cards.begin(), cards.end(), [maker](const GraphicsCard &card) { return card.maker == maker; });
}

QString GraphicsCards::fingerprint(const QVector<GraphicsCard> &cards)
{
    QStringList parts;
    for (const GraphicsCard &card : cards)
        parts.append(card.name + QLatin1Char('|') + card.driver);
    parts.sort();
    return parts.join(QLatin1Char(';'));
}

QString GraphicsCards::fingerprint()
{
    return fingerprint(list());
}

QString GraphicsCards::risk(const QVector<GraphicsCard> &cards, const QDate &today)
{
    // Seen on an Intel Iris Xe with a driver of 2022: 17 frozen screens in a week.
    constexpr int kTooOld = 3;   // years
    for (const GraphicsCard &card : cards) {
        if (card.driverDate.isValid() && card.driverDate.addYears(kTooOld) < today) {
            return QObject::tr("The driver of %1 is from %2. Such old drivers can freeze the screen when models run on the "
                               "card, so it is not tried by itself. Update the driver first.")
                .arg(card.name, QLocale::c().toString(card.driverDate, QStringLiteral("MMMM yyyy")));
        }
    }
    return QString();
}

QString GraphicsCards::risk()
{
    return risk(list(), QDate::currentDate());
}
