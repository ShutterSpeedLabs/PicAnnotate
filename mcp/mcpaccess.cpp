#include "mcpaccess.h"

#include "../io/takenout.h"

#include "../remote/remotedisk.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSet>
#include <QSettings>

#include <algorithm>

namespace {

const QString kEnabled = QStringLiteral("agents/enabled");
const QString kPort = QStringLiteral("agents/port");
const QString kNetwork = QStringLiteral("agents/network");
const QString kKey = QStringLiteral("agents/key");
const QString kFolders = QStringLiteral("agents/folders");

#ifdef Q_OS_WIN
constexpr Qt::CaseSensitivity kPathCase = Qt::CaseInsensitive;
#else
constexpr Qt::CaseSensitivity kPathCase = Qt::CaseSensitive;
#endif

// "//server/share" of a path in the network, as Windows writes them; empty for others.
QString shareOf(const QString &clean)
{
    return clean.startsWith(QStringLiteral("//")) ? clean.section(QLatin1Char('/'), 0, 3).toLower() : QString();
}

} // namespace

namespace McpAccess {

bool enabled() { return QSettings().value(kEnabled, false).toBool(); }
void setEnabled(bool on) { QSettings().setValue(kEnabled, on); }

quint16 port()
{
    const int value = QSettings().value(kPort, kDefaultPort).toInt();
    return value >= 1024 && value <= 65535 ? quint16(value) : kDefaultPort;
}
void setPort(quint16 port) { QSettings().setValue(kPort, port); }

bool networkAccess() { return QSettings().value(kNetwork, false).toBool(); }
void setNetworkAccess(bool on) { QSettings().setValue(kNetwork, on); }

QString key()
{
    const QString stored = QSettings().value(kKey).toString();
    return stored.size() == 64 ? stored : newKey();
}

QString newKey()
{
    quint32 words[8];
    QRandomGenerator::system()->fillRange(words);
    const QString made = QString::fromLatin1(
        QByteArray(reinterpret_cast<const char *>(words), sizeof(words)).toHex());
    QSettings().setValue(kKey, made);
    return made;
}

bool keyMatches(const QByteArray &presented)
{
    const QByteArray expected = key().toLatin1();
    int difference = int(presented.size() ^ expected.size());
    for (qsizetype i = 0; i < expected.size(); ++i)
        difference |= expected.at(i) ^ (i < presented.size() ? presented.at(i) : 0);
    return difference == 0;
}

QStringList allowedFolders() { return QSettings().value(kFolders).toStringList(); }
void setAllowedFolders(const QStringList &folders) { QSettings().setValue(kFolders, folders); }

bool isStrangeShare(const QString &path)
{
    const QString share = shareOf(QDir::cleanPath(QDir::fromNativeSeparators(path)));
    if (share.isEmpty())
        return false;
    const QStringList folders = allowedFolders();
    return std::none_of(folders.cbegin(), folders.cend(), [&share](const QString &folder) { return shareOf(QDir::cleanPath(QDir::fromNativeSeparators(folder))) == share; });
}

QString resolved(const QString &path)
{
    if (path.isEmpty() || path.contains(QChar(0)) || path.startsWith(QLatin1Char(':'))
        || path.startsWith(QStringLiteral("qrc:")))
        return {};
    const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(path));
    // On another computer of the user's: links are followed there.
    if (RemoteDisk::isRemote(clean))
        return RemoteDisk::real(clean);
    if (!QFileInfo(clean).isAbsolute())
        return {};
#ifdef Q_OS_WIN
    // Device paths (//./, //?/) bypass normal path rules, and a colon after
    // the drive letter names an alternate data stream of a file.
    if (clean.startsWith(QStringLiteral("//./")) || clean.startsWith(QStringLiteral("//?/"))
        || clean.indexOf(QLatin1Char(':'), 2) >= 0)
        return {};
#endif
    if (isStrangeShare(clean))
        return {};
    // The nearest part that exists decides where the path really leads.
    QString existing = clean;
    QString rest;
    while (!QFileInfo::exists(existing)) {
        // A link to nothing: whoever writes there makes a file in a place nobody has looked at.
        if (QFileInfo(existing).isSymLink())
            return {};
        const int slash = existing.lastIndexOf(QLatin1Char('/'));
        if (slash <= 0)
            return {};
        rest = existing.mid(slash) + rest;
        existing = existing.left(slash);
        if (existing.endsWith(QLatin1Char(':')))
            existing += QLatin1Char('/');
    }
    QString canonical = QFileInfo(existing).canonicalFilePath();
    if (canonical.isEmpty())
        return {};
    if (canonical.endsWith(QLatin1Char('/')) && rest.startsWith(QLatin1Char('/')))
        canonical.chop(1);
    return canonical + rest;
}

bool isAllowed(const QString &path, QString *error)
{
    const bool strange = isStrangeShare(path);
    const QString target = strange ? QString() : resolved(path);
    if (target.isEmpty() && !strange) {
        if (error && RemoteDisk::isRemote(path))
            *error = QCoreApplication::translate("McpAccess", "\"%1\" is on another computer that cannot be reached now, or there is no such place.").arg(path);
        else if (error)
            *error = QCoreApplication::translate("McpAccess",
                         "\"%1\" is not a full path to a place on this PC.").arg(path);
        return false;
    }
    const QStringList folders = allowedFolders();
    const Qt::CaseSensitivity letters = RemoteDisk::isRemote(target) ? Qt::CaseSensitive : kPathCase;
    for (const QString &folder : strange ? QStringList() : folders) {
        // Another computer need not be asked about a folder that is not on it.
        if (RemoteDisk::computerOf(folder) != RemoteDisk::computerOf(target))
            continue;
        QString root = resolved(folder);
        if (root.isEmpty())
            continue;
        if (target.compare(root, letters) == 0)
            return true;
        if (!root.endsWith(QLatin1Char('/')))
            root += QLatin1Char('/');
        if (target.startsWith(root, letters))
            return true;
    }
    // Images that lay inside a dataset's files belong to whoever may use those files.
    if (const QStringList origins = strange || RemoteDisk::isRemote(target) ? QStringList() : TakenOut::originsOf(target); !origins.isEmpty()
        && std::all_of(origins.cbegin(), origins.cend(), [](const QString &file) { return isAllowed(file); })) {
        return true;
    }
    if (error) {
        *error = folders.isEmpty()
            ? QCoreApplication::translate("McpAccess",
                  "Agents may not use any folder yet, so \"%1\" was refused. Ask the user to add "
                  "its folder in PicAnnotate under AI > Agents (MCP) > Allowed folders.").arg(path)
            : QCoreApplication::translate("McpAccess",
                  "\"%1\" is outside the folders agents may use (%2). Ask the user to add its "
                  "folder in PicAnnotate under AI > Agents (MCP) > Allowed folders.")
                  .arg(path, folders.join(QStringLiteral(", ")));
    }
    return false;
}

bool mayUse(const QString &source, const QStringList &names, QString *error)
{
    if (!isAllowed(source, error))
        return false;
    const QDir base(source);
    QSet<QString> known;
    for (const QString &name : names) {
        // Nearly all of them, and there can be a hundred thousand.
        if (!name.contains(QStringLiteral("..")) && !name.contains(QLatin1Char(':')) && !name.startsWith(QLatin1Char('/')) && !name.startsWith(QLatin1Char('\\')))
            continue;
        const QString target = QDir::cleanPath(base.absoluteFilePath(QDir::fromNativeSeparators(name)));
        const QString folder = target.left(target.lastIndexOf(QLatin1Char('/')) + 1);
        if (known.contains(folder))
            continue;
        known.insert(folder);
        if (!isAllowed(folder, error))
            return false;
    }
    return true;
}

bool mayOpenProject(const QString &file, const QString &source, QString *error)
{
    QFile in(file);
    if (!in.open(QIODevice::ReadOnly))
        return true;
    const QJsonObject root = QJsonDocument::fromJson(in.readAll()).object();
    const bool sound = root.contains(QStringLiteral("picannotate_sound"));
    const QJsonObject said = root[QStringLiteral("source")].toObject();
    if (!sound && said.isEmpty())
        return true;
    QStringList names;
    for (const QJsonValue &one : sound ? root[QStringLiteral("files")].toArray() : said[QStringLiteral("files")].toArray())
        names << (sound ? one[QStringLiteral("name")].toString() : one.toString());
    if (!sound) {
        for (const QJsonValue &one : said[QStringLiteral("missingFiles")].toArray())
            names << one[1].toString();
        names << root[QStringLiteral("orphanFrames")].toObject().keys();
    }
    QString where = source;
    if (where.isEmpty()) {
        // Beside the project first, as whoever opens it does.
        const QString here = QFileInfo(file).absolutePath();
        const QString relative = sound ? root[QStringLiteral("folder_from_here")].toString() : said[QStringLiteral("relativePath")].toString();
        where = relative.isEmpty() && !sound ? QString() : QDir::cleanPath(QDir(here).absoluteFilePath(relative));
        if (where.isEmpty() || (!isStrangeShare(where) && !QFileInfo::exists(where))) {
            where = sound ? root[QStringLiteral("folder")].toString() : said[QStringLiteral("path")].toString();
            // Written on another computer beside its images, it calls them as they are called there.
            if (RemoteDisk::isRemote(here) && !RemoteDisk::isRemote(where))
                where = RemoteDisk::pathFor(RemoteDisk::computerOf(here), where);
            // Whoever opens it says that they are not there any more.
            if (where.isEmpty() || (!isStrangeShare(where) && !QFileInfo::exists(where)))
                return true;
        }
    }
    return mayUse(where, names, error);
}

int levelsAbove(const QString &folder)
{
    QDir dir(folder);
    int levels = 0;
    while (levels < 3 && dir.cdUp() && isAllowed(dir.absolutePath()))
        ++levels;
    return levels;
}

} // namespace McpAccess
