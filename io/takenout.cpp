#include "takenout.h"

#include "../core/fileio.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

namespace {

QString place() { return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/taken-out/"); }
const QString kNote = QStringLiteral("/.taken-from");

} // namespace

namespace TakenOut {

QString folderFor(const QStringList &files)
{
    QCryptographicHash key(QCryptographicHash::Sha1);
    for (const QString &file : files)
        key.addData((QFileInfo(file).absoluteFilePath() + QString::number(QFileInfo(file).size())).toUtf8());
    return place() + QString::fromLatin1(key.result().toHex().left(16));
}

bool make(const QString &folder, const QStringList &files)
{
    if (!FileIO::makePath(folder))
        return false;
    QStringList full;
    for (const QString &file : files)
        full << QFileInfo(file).absoluteFilePath();
    const QByteArray note = full.join(QLatin1Char('\n')).toUtf8();
    QFile out(folder + kNote);
    if (out.open(QIODevice::ReadOnly) && out.readAll() == note)
        return true;
    out.close();
    return out.open(QIODevice::WriteOnly) && out.write(note) == note.size();
}

QStringList originsOf(const QString &folder)
{
    const QString clean = QDir::cleanPath(folder);
    // The real places: a link in there would lead elsewhere.
    const QString root = QFileInfo(place()).canonicalFilePath();
    if (root.isEmpty() || !clean.startsWith(root + QLatin1Char('/')))
        return {};
    QFile in(root + QLatin1Char('/') + clean.mid(root.size() + 1).section(QLatin1Char('/'), 0, 0) + kNote);
    return in.open(QIODevice::ReadOnly) ? QString::fromUtf8(in.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts) : QStringList();
}

} // namespace TakenOut
