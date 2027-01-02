#include "helperdisk.h"

#include "codec.h"

#include "../core/fileio.h"
#include "../io/parallelfor.h"
#include "../ui/thumbnails.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStorageInfo>

#include <atomic>
#include <filesystem>

namespace {

constexpr qint64 kMostPiece = 4 << 20;

QString tr(const char *text)
{
    return RemoteHelper::tr(text);
}

// Only whole paths: this program has no folder of its own that a short one could mean.
QString pathIn(const HelperCallPtr &call, const char *key = "path")
{
    const QString path = QDir::cleanPath(call->text(key));
    if (!path.contains(QChar(0)) && QDir::isAbsolutePath(path))
        return path;
    call->refuse(QStringLiteral("path"), tr("\"%1\" is no whole path of a file.").arg(call->text(key)));
    return QString();
}

QJsonArray about(const QString &name, const QFileInfo &info)
{
#ifdef Q_OS_WIN
    const bool hidden = info.isHidden();
#else
    // While a folder is listed on a Mac, Qt does not say it of names with a dot.
    const bool hidden = info.isHidden() || info.fileName().startsWith(QLatin1Char('.'));
#endif
    return {name, info.isDir() ? 1 : 0, info.isDir() ? 0 : info.size(), info.lastModified().toMSecsSinceEpoch(),
            (info.isReadable() ? 1 : 0) | (info.isWritable() ? 2 : 0) | (info.isSymLink() ? 4 : 0) | (hidden ? 8 : 0)};
}

// What there is now, so that the window need not ask for the folder again.
QJsonObject entryOf(const QString &path)
{
    const QFileInfo info(path);
    return {{"entry", about(info.fileName(), info)}};
}

QByteArray packed(const QJsonArray &rows)
{
    // Names repeat a lot: a tenth of the size, for next to no time.
    return qCompress(QJsonDocument(rows).toJson(QJsonDocument::Compact), 1);
}

void places(const HelperCallPtr &call)
{
    QJsonArray list;
    const auto offer = [&list](const char *kind, const QString &path, const QString &name = {}, double freeGb = -1) {
        if (path.isEmpty() || !QFileInfo(path).isDir())
            return;
        for (const QJsonValue &one : list) {
            if (one[QStringLiteral("path")].toString() == path)
                return;
        }
        list.append(QJsonObject{{"kind", QLatin1String(kind)}, {"path", path}, {"name", name}, {"free_gb", freeGb}});
    };
    offer("home", QDir::homePath());
    offer("desktop", QStandardPaths::writableLocation(QStandardPaths::DesktopLocation));
    offer("documents", QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
    offer("pictures", QStandardPaths::writableLocation(QStandardPaths::PicturesLocation));
    offer("videos", QStandardPaths::writableLocation(QStandardPaths::MoviesLocation));
    offer("downloads", QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
    for (const QStorageInfo &disk : QStorageInfo::mountedVolumes()) {
        const QString root = disk.rootPath();
        // Linux mounts dozens of things that are no disk of anybody's.
        static const QRegularExpression inner(QStringLiteral("^/(proc|sys|dev|run/(?!media)|snap|boot|var/(lib|snap)|private/var|System/Volumes)\\b"));
        if (!disk.isReady() || disk.bytesTotal() < (100ll << 20) || inner.match(root).hasMatch())
            continue;
        offer("disk", root, disk.displayName(), double(disk.bytesAvailable()) / 1e9);
    }
    call->answer({{"places", list}, {"windows", QDir::rootPath().contains(QLatin1Char(':'))}});
}

void list(const HelperCallPtr &call)
{
    // The disks of Windows are above its topmost folders.
    if (call->text("path") == QLatin1String("/") && QDir::rootPath().contains(QLatin1Char(':'))) {
        QJsonArray rows;
        for (const QFileInfo &drive : QDir::drives())
            rows.append(QJsonArray{drive.absolutePath().chopped(1), 1, 0, 0, 1});
        call->answer({{"writable", false}}, {packed(rows)});
        return;
    }
    const QString path = pathIn(call);
    if (path.isEmpty())
        return;
    const QFileInfo folder(path);
    if (!folder.isDir()) {
        call->refuse(folder.exists() ? QStringLiteral("file") : QStringLiteral("none"), tr("There is no folder %1.").arg(path));
        return;
    }
    if (!folder.isReadable() || !folder.isExecutable()) {
        call->refuse(QStringLiteral("denied"), tr("Your account there may not look into %1.").arg(path));
        return;
    }
    QJsonArray rows;
    QDirIterator all(path, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    while (all.hasNext()) {
        all.next();
        rows.append(about(all.fileName(), all.fileInfo()));
    }
    call->answer({{"writable", folder.isWritable()}}, {packed(rows)});
}

// All below a folder, for copying it.
void tree(const HelperCallPtr &call)
{
    const QString path = pathIn(call);
    if (path.isEmpty())
        return;
    QJsonArray rows;
    QDirIterator all(path, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden, QDirIterator::Subdirectories);
    const QDir root(path);
    while (all.hasNext()) {
        all.next();
        rows.append(about(root.relativeFilePath(all.filePath()), all.fileInfo()));
        if (rows.size() > 2000000) {
            call->refuse(QStringLiteral("size"), tr("%1 holds more than two million files.").arg(path));
            return;
        }
    }
    call->answer({}, {packed(rows)});
}

void statOne(const HelperCallPtr &call)
{
    const QString path = pathIn(call);
    if (path.isEmpty())
        return;
    const QFileInfo info(path);
    if (!info.exists()) {
        call->refuse(QStringLiteral("none"), tr("There is no %1.").arg(path));
        return;
    }
    call->answer({{"entry", about(info.fileName(), info)}});
}

// Where a path really leads, links followed: whoever may only use some folders must not get
// out of them through one. What does not exist yet hangs on the nearest part that does.
void real(const HelperCallPtr &call)
{
    const QString path = pathIn(call);
    if (path.isEmpty())
        return;
    QString existing = path, rest;
    while (!QFileInfo::exists(existing)) {
        // A link to nothing: whoever writes there makes a file in a place nobody has looked at.
        if (QFileInfo(existing).isSymLink()) {
            call->refuse(QStringLiteral("denied"), tr("%1 is a link that leads nowhere.").arg(existing));
            return;
        }
        const qsizetype slash = existing.lastIndexOf(QLatin1Char('/'));
        if (slash < 0 || QFileInfo(existing).isRoot()) {
            call->refuse(QStringLiteral("none"), tr("There is no %1.").arg(path));
            return;
        }
        rest = existing.mid(slash) + rest;
        existing = existing.left(slash);
        if (existing.isEmpty() || existing.endsWith(QLatin1Char(':')))
            existing += QLatin1Char('/');
    }
    QString found = QFileInfo(existing).canonicalFilePath();
    if (found.isEmpty()) {
        call->refuse(QStringLiteral("denied"), tr("Could not follow %1.").arg(path));
        return;
    }
    if (found.endsWith(QLatin1Char('/')) && rest.startsWith(QLatin1Char('/')))
        found.chop(1);
    call->answer({{"path", found + rest}});
}

void readPart(const HelperCallPtr &call)
{
    const QString path = pathIn(call);
    if (path.isEmpty())
        return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || !file.seek(call->head()[QStringLiteral("offset")].toInteger())) {
        call->refuse(file.exists() ? QStringLiteral("denied") : QStringLiteral("none"), tr("Could not read %1: %2").arg(path, file.errorString()));
        return;
    }
    const QByteArray bytes = file.read(std::clamp<qint64>(call->head()[QStringLiteral("size")].toInteger(kMostPiece), 0, kMostPiece));
    QJsonObject about{{"size", file.size()}, {"modified", QFileInfo(file).lastModified().toMSecsSinceEpoch()}};
    // Labels and tables take a third of the time over a slow line when they are packed.
    if (call->head()[QStringLiteral("pack")].toBool() && bytes.size() > 4096) {
        if (const QByteArray small = qCompress(bytes, 1); small.size() < bytes.size() * 4 / 5) {
            about.insert(QStringLiteral("packed"), true);
            call->answer(about, {small});
            return;
        }
    }
    call->answer(about, {bytes});
}

// Where the parts of a file wait until it is whole: beside it, so that taking its place is
// one step, and nobody ever sees half a file.
// What a link leads to is written, not the link replaced.
QString behind(const QString &path)
{
    const QFileInfo info(path);
    return info.isSymbolicLink() && info.exists() ? info.canonicalFilePath() : path;
}

QString partOf(const QString &path, const HelperCallPtr &call)
{
    static const QRegularExpression plain(QStringLiteral("^[0-9a-f-]{8,40}$"));
    const QString id = call->text("upload");
    const QFileInfo info(path);
    return plain.match(id).hasMatch() ? info.absolutePath() + QStringLiteral("/.picannotate-") + id : QString();
}

bool takePlace(const QString &part, const QString &path, QString *error)
{
    std::error_code failed;
    // An own one would lose the rights that the old one had.
    if (const QFileInfo old(path); old.exists())
        QFile::setPermissions(part, old.permissions());
    std::filesystem::rename(QFileInfo(part).filesystemFilePath(), QFileInfo(path).filesystemFilePath(), failed);
    if (!failed)
        return true;
    *error = QString::fromLocal8Bit(failed.message().c_str());
    QFile::remove(part);
    return false;
}

void put(const HelperCallPtr &call)
{
    const QString asked = pathIn(call);
    if (asked.isEmpty())
        return;
    const QString path = behind(asked);
    const QString part = partOf(path, call);
    QFile file(part);
    const qint64 offset = call->head()[QStringLiteral("offset")].toInteger();
    const QByteArray bytes = call->part(0);
    if (part.isEmpty() || !file.open(QIODevice::ReadWrite) || !file.seek(offset) || file.write(bytes) != bytes.size() || !file.flush()) {
        call->refuse(QStringLiteral("denied"), tr("Could not write %1: %2").arg(path, file.errorString()));
        return;
    }
    file.close();
    // The last one, or the only one, says how large it has to be.
    if (const qint64 size = call->head()[QStringLiteral("whole")].toInteger(-1); size >= 0) {
        QString error;
        if (QFileInfo(part).size() != size) {
            QFile::remove(part);
            call->refuse(QStringLiteral("changed"), tr("%1 did not arrive whole.").arg(path));
            return;
        }
        if (!takePlace(part, path, &error)) {
            call->refuse(QStringLiteral("denied"), tr("Could not write %1: %2").arg(path, error));
            return;
        }
        call->answer(entryOf(asked));
        return;
    }
    call->answer();
}

void drop(const HelperCallPtr &call)
{
    const QString path = pathIn(call);
    if (!path.isEmpty())
        QFile::remove(partOf(behind(path), call));
    if (call->head().contains(QStringLiteral("id")))
        call->answer();
}

void makeFolder(const HelperCallPtr &call)
{
    const QString path = pathIn(call);
    if (path.isEmpty())
        return;
    const bool ok = call->head()[QStringLiteral("parents")].toBool() ? QDir().mkpath(path) : QDir().mkdir(path);
    if (ok)
        call->answer(entryOf(path));
    else
        call->refuse(QFileInfo::exists(path) ? QStringLiteral("there") : QStringLiteral("denied"),
                     QFileInfo::exists(path) ? tr("There is a %1 already.").arg(path) : tr("The folder %1 could not be made.").arg(path));
}

void renameOne(const HelperCallPtr &call)
{
    const QString from = pathIn(call), to = from.isEmpty() ? QString() : pathIn(call, "to");
    if (from.isEmpty() || to.isEmpty())
        return;
    if (QFileInfo::exists(to) && !HelperDisk::isSame(from, to) && !call->head()[QStringLiteral("over")].toBool()) {
        call->refuse(QStringLiteral("there"), tr("There is a %1 already.").arg(to));
        return;
    }
    std::error_code failed;
    std::filesystem::rename(QFileInfo(from).filesystemFilePath(), QFileInfo(to).filesystemFilePath(), failed);
    if (failed)
        call->refuse(QStringLiteral("denied"), tr("%1 could not be renamed: %2").arg(from, QString::fromLocal8Bit(failed.message().c_str())));
    else
        call->answer(entryOf(to));
}

// From one place there to another: nothing has to travel.
void copy(const HelperCallPtr &call)
{
    const QString from = pathIn(call), to = from.isEmpty() ? QString() : pathIn(call, "to");
    if (from.isEmpty() || to.isEmpty())
        return;
    if (QFileInfo::exists(to) && !call->head()[QStringLiteral("over")].toBool()) {
        call->refuse(QStringLiteral("there"), tr("There is a %1 already.").arg(to));
        return;
    }
    std::error_code failed;
    std::filesystem::copy_file(QFileInfo(from).filesystemFilePath(), QFileInfo(to).filesystemFilePath(), std::filesystem::copy_options::overwrite_existing, failed);
    if (failed)
        call->refuse(QStringLiteral("denied"), tr("%1 could not be copied: %2").arg(from, QString::fromLocal8Bit(failed.message().c_str())));
    else
        call->answer(entryOf(to));
}

void removeIt(const HelperCallPtr &call)
{
    const QString path = pathIn(call);
    if (path.isEmpty())
        return;
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink()) {
        call->answer();     // it is gone, which is what was wanted
        return;
    }
    // The topmost folders and somebody's whole home are no slip that could be made good.
    const bool bin = call->head()[QStringLiteral("bin")].toBool();
    if (HelperDisk::isProtected(path, bin)) {
        call->refuse(QStringLiteral("denied"), tr("%1 is not deleted from here.").arg(path));
        return;
    }
    bool ok = false;
    if (bin) {
        ok = QFile::moveToTrash(path);
        if (!ok) {
            call->refuse(QStringLiteral("bin"), tr("%1 cannot be put into the bin there.").arg(path));
            return;
        }
    } else {
        const bool folder = info.isDir() && !info.isSymLink() && !info.isJunction();
        ok = folder && !call->head()[QStringLiteral("all")].toBool() ? QDir().rmdir(path) : HelperDisk::removeAll(path);
    }
    if (ok)
        call->answer();
    else
        call->refuse(QStringLiteral("denied"), tr("%1 could not be deleted.").arg(path));
}

void setTime(const HelperCallPtr &call)
{
    const QString path = pathIn(call);
    if (path.isEmpty())
        return;
    QFile file(path);
    const QDateTime when = QDateTime::fromMSecsSinceEpoch(call->head()[QStringLiteral("modified")].toInteger());
    const bool ok = file.open(QIODevice::ReadWrite) && file.setFileTime(when, QFileDevice::FileModificationTime);
    file.close();
    if (ok)
        call->answer(entryOf(path));
    else
        call->refuse(QStringLiteral("denied"), file.errorString());
}

// A small picture, made there: of a photograph of three megabytes some kilobytes travel.
void thumbnail(const HelperCallPtr &call)
{
    const QString path = pathIn(call);
    if (path.isEmpty())
        return;
    const QSize size(std::clamp(call->head()[QStringLiteral("width")].toInt(), 8, 2000), std::clamp(call->head()[QStringLiteral("height")].toInt(), 8, 2000));
    const QImage image = Thumbnails::load(path, {}, size, RemoteCodec::toRect(call->head()[QStringLiteral("of")]));
    if (image.isNull()) {
        call->refuse(QStringLiteral("image"), tr("%1 is no image that can be read.").arg(path));
        return;
    }
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, image.hasAlphaChannel() ? "PNG" : "JPG", image.hasAlphaChannel() ? -1 : 88);
    call->answer({}, {bytes});
}

// Only the beginning of each file is read for its size.
void sizes(const HelperCallPtr &call)
{
    const QString path = pathIn(call);
    if (path.isEmpty())
        return;
    const QJsonArray names = call->head()[QStringLiteral("names")].toArray();
    QVector<QSize> found(names.size());
    QSize *each = found.data();
    const QDir folder(path);
    parallelFor(int(names.size()), [&](int i) { each[i] = FileIO::imageSize(folder.filePath(names.at(i).toString())); });
    QJsonArray out;
    for (const QSize &one : std::as_const(found)) {
        out.append(one.isValid() ? one.width() : 0);
        out.append(one.isValid() ? one.height() : 0);
    }
    call->answer({}, {packed(out)});
}

// Many small files of one folder with one question, as label files are: each alone would wait
// for its own way there and back. One that is large, or cannot be read, has the size -1.
void together(const HelperCallPtr &call)
{
    constexpr qint64 kSmall = 1 << 20;
    constexpr qint64 kAtMost = 64 << 20;
    const QString path = pathIn(call);
    if (path.isEmpty())
        return;
    const QJsonArray names = call->head()[QStringLiteral("names")].toArray();
    QVector<QByteArray> texts(names.size());
    QVector<qint64> found(names.size(), -1);
    QByteArray *text = texts.data();
    qint64 *size = found.data();
    std::atomic<qint64> all{0};
    const QDir folder(path);
    parallelFor(int(names.size()), [&](int i) {
        const QString name = names.at(i).toString();
        QFile file(folder.filePath(name));
        if (name.contains(QLatin1Char('/')) || name == QLatin1String("..") || !file.open(QIODevice::ReadOnly) || file.size() > kSmall
            || (all += file.size()) > kAtMost) {
            return;
        }
        text[i] = file.readAll();
        size[i] = text[i].size();
    });
    QJsonArray sizes;
    QByteArray joined;
    for (int i = 0; i < found.size(); ++i) {
        sizes.append(found.at(i));
        joined += texts.at(i);
    }
    call->answer({}, {packed(sizes), qCompress(joined, 1)});
}

} // namespace

bool HelperDisk::isProtected(const QString &path, bool bin)
{
    const QString plain = QDir::cleanPath(path);
    const QString home = QDir::cleanPath(QDir::homePath());
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    constexpr Qt::CaseSensitivity letters = Qt::CaseInsensitive;
#else
    constexpr Qt::CaseSensitivity letters = Qt::CaseSensitive;
#endif
    // Whatever the home folder is in goes with it.
    return plain.isEmpty() || QDir(plain).isRoot() || QFileInfo(plain).isRoot() || !QDir::isAbsolutePath(plain) || home.compare(plain, letters) == 0
           || home.startsWith(plain + QLatin1Char('/'), letters) || (!bin && plain.count(QLatin1Char('/')) < 2);
}

bool HelperDisk::isSame(const QString &one, const QString &other)
{
    if (one.compare(other, Qt::CaseInsensitive) != 0)
        return false;
    std::error_code failed;
    return std::filesystem::equivalent(QFileInfo(one).filesystemFilePath(), QFileInfo(other).filesystemFilePath(), failed) && !failed;
}

bool HelperDisk::removeAll(const QString &path)
{
    const QFileInfo info(path);
    if (info.isDir() && !info.isSymLink() && !info.isJunction()) {
        bool ok = true;
        for (const QFileInfo &one : QDir(path).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot))
            ok = removeAll(one.absoluteFilePath()) && ok;
        return ok && QDir().rmdir(path);
    }
    // A link to a folder is one of its own on Windows, and goes as an empty folder does.
    if (info.isJunction() || (info.isSymLink() && info.isDir()))
        return QDir().rmdir(path) || QFile::remove(path);
    if (QFile::remove(path))
        return true;
    // Files that may only be read, as Git has them.
    return !info.isSymLink() && !(info.permissions() & QFile::WriteUser) && QFile::setPermissions(path, info.permissions() | QFile::WriteUser) && QFile::remove(path);
}

HelperDisk::HelperDisk(RemoteHelper *helper)
    : QObject(helper)
    , m_helper(helper)
{
    m_pool.setMaxThreadCount(std::clamp(QThread::idealThreadCount(), 4, 12));
    handle("fs.places", places);
    handle("fs.list", list);
    handle("fs.tree", tree);
    handle("fs.stat", statOne);
    handle("fs.real", real);
    handle("fs.read", readPart);
    handle("fs.put", put);
    handle("fs.drop", drop);
    handle("fs.mkdir", makeFolder);
    handle("fs.rename", renameOne);
    handle("fs.copy", copy);
    handle("fs.remove", removeIt);
    handle("fs.time", setTime);
    handle("fs.thumb", thumbnail);
    handle("fs.sizes", sizes);
    handle("fs.together", together);
}

HelperDisk::~HelperDisk()
{
    m_pool.clear();
    m_pool.waitForDone(10000);
}

void HelperDisk::handle(const char *op, void (*work)(const HelperCallPtr &))
{
    m_helper->handle(QLatin1String(op), [this, work](const HelperCallPtr &call) { m_pool.start([work, call] { work(call); }); });
}
