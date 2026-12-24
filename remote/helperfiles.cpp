#include "helperfiles.h"

#include "../ai/modelmanager.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QHash>
#include <QRegularExpression>
#include <QSaveFile>

#include <memory>

namespace {

QString tr(const char *text)
{
    return RemoteHelper::tr(text);
}

QString partPath(const QString &sha256)
{
    return RemoteHelper::folder() + QStringLiteral("/incoming/") + sha256;
}

// Where a file goes; empty when it may not go there.
QString targetOf(const HelperCall &call, const QString &sha256)
{
    if (call.text("to") == QLatin1String("store"))
        return HelperFiles::storePath(sha256);
    const QString name = call.text("name");
    if (call.text("to") == QLatin1String("models") && HelperFiles::isBelow(name))
        return ModelManager::downloadDirectory() + QLatin1Char('/') + name;
    return QString();
}

bool isThere(const QString &path, const HelperCall &call)
{
    const QFileInfo info(path);
    return info.isFile() && info.size() == call.head()[QStringLiteral("size")].toInteger(-1);
}

void look(const HelperCallPtr &call)
{
    const QString sha256 = call->text("sha256");
    const QString target = HelperFiles::isSha256(sha256) ? targetOf(*call, sha256) : QString();
    if (target.isEmpty()) {
        call->refuse(QStringLiteral("path"), tr("This file cannot be taken in there."));
        return;
    }
    call->answer({{"done", isThere(target, *call)}, {"have", QFileInfo(partPath(sha256)).size()}});
}

void put(const HelperCallPtr &call)
{
    const QString sha256 = call->text("sha256");
    const QString target = HelperFiles::isSha256(sha256) ? targetOf(*call, sha256) : QString();
    const qint64 size = call->head()[QStringLiteral("size")].toInteger(-1);
    const qint64 offset = call->head()[QStringLiteral("offset")].toInteger(-1);
    if (target.isEmpty() || size < 0 || offset < 0) {
        call->refuse(QStringLiteral("path"), tr("This file cannot be taken in there."));
        return;
    }
    const QString part = partPath(sha256);
    QDir().mkpath(QFileInfo(part).absolutePath());
    QFile file(part);
    if (!file.open(QIODevice::ReadWrite)) {
        call->refuse(QStringLiteral("disk"), tr("Could not write %1.").arg(part));
        return;
    }
    // Something else than what it has: the two begin anew together.
    if (offset > file.size()) {
        call->answer({{"have", file.size()}});
        return;
    }
    file.resize(offset);
    file.seek(offset);
    const QByteArray bytes = call->part(0);
    if (file.write(bytes) != bytes.size() || !file.flush()) {
        call->refuse(QStringLiteral("disk"), tr("Could not write there. Is the disk full?"));
        return;
    }
    // Looked through as it comes: a model of some gigabytes would hold up everything else
    // while it is read once more at the end.
    static QHash<QString, std::shared_ptr<QPair<QCryptographicHash, qint64>>> begun;
    if (offset == 0)
        begun.insert(sha256, std::make_shared<QPair<QCryptographicHash, qint64>>(QCryptographicHash::Sha256, 0));
    const auto known = begun.value(sha256);
    if (known && known->second == offset) {
        known->first.addData(bytes);
        known->second += bytes.size();
    } else {
        begun.remove(sha256);
    }
    if (file.size() < size) {
        call->answer({{"have", file.size()}});
        return;
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (known && known->second == size) {
        hash.swap(known->first);
    } else {
        file.seek(0);
        hash.addData(&file);
    }
    begun.remove(sha256);
    file.close();
    if (file.size() != size || QString::fromLatin1(hash.result().toHex()) != sha256) {
        QFile::remove(part);
        call->refuse(QStringLiteral("changed"), tr("The file did not arrive as it was sent. It is sent again."));
        return;
    }
    QDir().mkpath(QFileInfo(target).absolutePath());
    QFile::remove(target);
    if (!QFile::rename(part, target)) {
        call->refuse(QStringLiteral("disk"), tr("Could not write %1.").arg(target));
        return;
    }
    if (call->text("to") == QLatin1String("models"))
        HelperFiles::noteBrought({target});
    call->answer({{"have", size}, {"done", true}});
}

} // namespace

bool HelperFiles::isBelow(const QString &relative)
{
    if (relative.isEmpty() || relative.size() > 1000 || relative.startsWith(QLatin1Char('/')) || relative.contains(QLatin1Char('\\')) || relative.contains(QLatin1Char(':'))
        || relative.contains(QChar(0)))
        return false;
    for (const QString &step : relative.split(QLatin1Char('/'))) {
        if (step.isEmpty() || step == QLatin1String(".") || step == QLatin1String(".."))
            return false;
    }
    return true;
}

bool HelperFiles::isSha256(const QString &text)
{
    static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
    return hex.match(text).hasMatch();
}

QString HelperFiles::storePath(const QString &sha256)
{
    return QStringLiteral("%1/store/%2/%3").arg(RemoteHelper::folder(), sha256.left(2), sha256);
}

void HelperFiles::noteBrought(const QStringList &paths)
{
    const QStringList before = brought();
    QDir().mkpath(RemoteHelper::folder());
    QFile file(RemoteHelper::folder() + QStringLiteral("/brought.txt"));
    if (!file.open(QIODevice::Append))
        return;
    for (const QString &path : paths) {
        if (!before.contains(path))
            file.write(path.toUtf8() + '\n');
    }
}

QStringList HelperFiles::brought()
{
    QFile file(RemoteHelper::folder() + QStringLiteral("/brought.txt"));
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts) : QStringList();
}

void HelperFiles::answer(RemoteHelper *helper)
{
    helper->handle(QStringLiteral("put.look"), look);
    helper->handle(QStringLiteral("put"), put);
    // Many small ones at once, each whole: asking for each would take longer than sending it.
    helper->handle(QStringLiteral("store.put"), [](const HelperCallPtr &call) {
        const QJsonArray files = call->head()[QStringLiteral("files")].toArray();
        for (qsizetype i = 0; i < files.size(); ++i) {
            const QString sha256 = files.at(i).toString();
            const QByteArray bytes = call->part(int(i));
            if (!isSha256(sha256) || QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) != sha256) {
                call->refuse(QStringLiteral("changed"), tr("A file did not arrive as it was sent."));
                return;
            }
            const QString path = storePath(sha256);
            if (QFileInfo::exists(path))
                continue;
            QDir().mkpath(QFileInfo(path).absolutePath());
            QSaveFile file(path);
            if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
                call->refuse(QStringLiteral("disk"), tr("Could not write there. Is the disk full?"));
                return;
            }
        }
        call->answer();
    });
}
