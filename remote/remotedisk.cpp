#include "remotedisk.h"

#include "../io/parallelfor.h"

#include "codec.h"
#include "helperfiles.h"
#include "workplace.h"

#include "../core/fileio.h"

#include <QtCore/private/qabstractfileengine_p.h>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QSet>
#include <QStandardPaths>
#include <QThread>
#include <QThreadPool>
#include <QUuid>

#include <atomic>
#include <deque>
#include <memory>

qint64 RemoteDisk::s_mostKept = 20LL << 30;

namespace {

constexpr qint64 kPiece = 1 << 20;
constexpr size_t kAhead = 6;
constexpr qint64 kWhole = 300ll << 20;      // larger ones are read in parts, where they are read
constexpr qint64 kRememberedMs = 20000;
constexpr int kSizesAtOnce = 2000;
constexpr int kFirstSizes = 32;

QString tr(const char *text)
{
    return QCoreApplication::translate("RemoteDisk", text);
}

struct Listing
{
    QVector<RemoteDisk::Entry> entries;
    QHash<QString, qsizetype> byName;
    qint64 when = 0;
    bool there = true;          // or there is no such folder
    bool closed = false;        // or nobody may look into it
};
using ListingPtr = std::shared_ptr<const Listing>;

QMutex s_mutex;
QHash<QString, QString> s_prefixes;                       // "workstation" -> "computer-1"
bool s_prefixesKnown = false;
QHash<QString, ListingPtr> s_listings;                    // by path
// What this program has changed itself since a folder was listed: by folder and name, nothing
// for what is gone. A folder that thousands of files are written to is not listed after each.
QHash<QString, QHash<QString, std::optional<RemoteDisk::Entry>>> s_changes;
QHash<QString, QHash<QString, QSize>> s_sizes;            // folder -> name and time -> size of the image
QHash<QString, std::shared_ptr<QMutex>> s_sizesAsked;     // folder -> whoever asks for them now
QHash<QString, int> s_sizesNext;                          // by folder: how many to ask for the next time
QHash<QString, std::shared_ptr<QMutex>> s_fetching;       // so that nothing is fetched twice at once
std::atomic<qint64> s_fetched{0};
std::atomic_bool s_installed{false};

// The colon of "workstation:/home", or -1. Quick, as it is asked for every path in the program. A
// drive of Windows has one letter, so a computer's name has at least two.
qsizetype colonOf(const QString &path)
{
    const qsizetype at = path.indexOf(QLatin1Char(':'));
    if (at < 2 || (at + 1 < path.size() && path.at(at + 1) != QLatin1Char('/') && path.at(at + 1) != QLatin1Char('\\')))
        return -1;
    return at;
}

QString idFor(const QString &prefix)
{
    QMutexLocker lock(&s_mutex);
    if (!s_prefixesKnown) {
        s_prefixesKnown = true;
        s_prefixes.clear();
        lock.unlock();
        QHash<QString, QString> found;
        const QVector<RemoteComputer> all = RemoteComputers::all();
        // Earlier names stay good, for projects that know them; a name of today comes first.
        for (const RemoteComputer &one : all) {
            for (const QString &name : one.formerNames)
                found.insert(name, one.id);
        }
        for (const RemoteComputer &one : all)
            found.insert(one.id, one.id);
        for (auto it = all.crbegin(); it != all.crend(); ++it)
            found.insert(RemoteDisk::prefixOf(*it), it->id);
        lock.relock();
        s_prefixes = found;
    }
    return s_prefixes.value(prefix.toLower());
}

bool onWindowsThread()
{
    return qApp && QThread::currentThread() == qApp->thread();
}

constexpr int kHastyMs = 25000;     // for one answer, where nobody waits for the line to come back
thread_local RemoteDisk::NoPatience *t_hasty = nullptr;

bool isHasty()
{
    return t_hasty || onWindowsThread();
}

// Whatever does not come from the helper there is about the line.
void noteFailure(const RemoteAnswer &answer)
{
    static const QStringList line{QStringLiteral("gone"), QStringLiteral("late"), QStringLiteral("refused"), QStringLiteral("closing")};
    if (t_hasty && !answer.ok && line.contains(answer.code))
        t_hasty->m_failed = true;
}

RemoteAnswer request(const QString &computerId, const QJsonObject &head, const QVector<QByteArray> &parts = {}, int timeoutMs = 60000)
{
    RemoteAnswer none;
    none.code = QStringLiteral("gone");
    RemoteLink *link = WorkPlace::linkTo(computerId);
    if (!link) {
        none.error = tr("This computer is not in the list any more.");
        return none;
    }
    if (isHasty()) {
        if (link->state() != RemoteLink::State::Ready) {
            // Tried again and again it would knock at a door that stays shut.
            if (!t_hasty || link->mayComeBack())
                link->connectNow();
            none.error = tr("There is no connection to %1 at the moment.").arg(link->computer().name);
            noteFailure(none);
            return none;
        }
        const RemoteAnswer answer = link->finish(link->begin(head, parts, std::min(timeoutMs, kHastyMs), false));
        noteFailure(answer);
        return answer;
    }
    QElapsedTimer waiting;
    waiting.start();
    for (;;) {
        const RemoteAnswer answer = link->call(head, parts, timeoutMs);
        if (answer.ok || answer.code != QLatin1String("gone") || waiting.elapsed() > 30000 || link->about().isEmpty())
            return answer;
        QThread::msleep(500);
    }
}

QJsonObject about(const char *op, const QString &path)
{
    return {{"op", QLatin1String(op)}, {"path", RemoteDisk::nativeOf(path)}};
}

RemoteDisk::Entry entryFrom(const QJsonValue &json)
{
    const QJsonArray row = json.toArray();
    RemoteDisk::Entry entry;
    entry.name = row.at(0).toString();
    entry.folder = row.at(1).toInt() == 1;
    entry.size = row.at(2).toInteger();
    entry.modified = row.at(3).toInteger();
    const int bits = row.at(4).toInt();
    entry.readable = bits & 1;
    entry.writable = bits & 2;
    entry.link = bits & 4;
    entry.hidden = bits & 8;
    return entry;
}

QJsonArray rowsIn(const RemoteAnswer &answer)
{
    return QJsonDocument::fromJson(qUncompress(answer.parts.value(0))).array();
}

// "workstation:/home/anna/a.jpg" -> "workstation:/home/anna"
QString folderOf(const QString &path)
{
    const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));
    const qsizetype colon = path.indexOf(QLatin1Char(':'));
    return slash <= colon + 1 ? path.left(colon + 2) : path.left(slash);
}

QString nameOf(const QString &path)
{
    return path.mid(path.lastIndexOf(QLatin1Char('/')) + 1);
}

// As it is used for a key: one slash after the colon, none at the end.
QString tidy(const QString &path)
{
    const qsizetype colon = colonOf(path);
    if (colon < 0)
        return path;
    QString native = QLatin1Char('/') + QString(path.mid(colon + 1)).replace(QLatin1Char('\\'), QLatin1Char('/'));
    // Two at the beginning would be a computer of its own to Windows.
    while (native.startsWith(QLatin1String("//")))
        native.remove(0, 1);
    return path.left(colon + 1) + QDir::cleanPath(native);
}

void changed(const QString &path, const std::optional<RemoteDisk::Entry> &entry)
{
    const QString plain = tidy(path);
    QMutexLocker lock(&s_mutex);
    s_changes[folderOf(plain)].insert(nameOf(plain), entry);
    // What was below it is something else now.
    if (!entry || entry->folder) {
        s_listings.remove(plain);
        s_changes.remove(plain);
    }
}

ListingPtr listing(const QString &folder, bool afresh, QString *error)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!afresh) {
        QMutexLocker lock(&s_mutex);
        if (const ListingPtr known = s_listings.value(folder); known && now - known->when < kRememberedMs)
            return known;
    }
    const RemoteAnswer answer = request(RemoteDisk::computerOf(folder), about("fs.list", folder));
    auto made = std::make_shared<Listing>();
    made->when = QDateTime::currentMSecsSinceEpoch();
    if (!answer.ok) {
        if (error)
            *error = answer.error;
        made->there = answer.code != QLatin1String("none") && answer.code != QLatin1String("file");
        made->closed = answer.code == QLatin1String("denied");
        // A line that is down says nothing about the folder.
        if (made->there && !made->closed)
            return nullptr;
    } else {
        for (const QJsonValue &row : rowsIn(answer)) {
            const RemoteDisk::Entry one = entryFrom(row);
            // One with a separator in its name could not be reached anyway.
            if (one.name.contains(QLatin1Char('/')) || !RemoteDisk::isInside(one.name, false))
                continue;
            made->byName.insert(one.name, made->entries.size());
            made->entries.append(one);
        }
    }
    QMutexLocker lock(&s_mutex);
    if (s_listings.size() > 400)
        s_listings.clear();
    s_listings.insert(folder, made);
    s_changes.remove(folder);
    return made;
}

QString keyOf(const QString &path, const RemoteDisk::Entry &entry)
{
    const QString all = RemoteDisk::computerOf(path) + QLatin1Char('\n') + RemoteDisk::nativeOf(path) + QLatin1Char('\n') + QString::number(entry.size) + QLatin1Char('\n') + QString::number(entry.modified);
    return QString::fromLatin1(QCryptographicHash::hash(all.toUtf8(), QCryptographicHash::Sha1).toHex());
}

QString keptPath(const QString &path, const RemoteDisk::Entry &entry)
{
    const QString key = keyOf(path, entry);
    // Whoever opens it may go by the ending. The name is another computer's.
    QString suffix = QFileInfo(nameOf(path)).suffix().left(12);
    suffix.removeIf([](QChar c) { return !c.isLetterOrNumber(); });
    return QStringLiteral("%1/%2/%3%4").arg(RemoteDisk::keptFolder(), key.left(2), key, suffix.isEmpty() ? QString() : QLatin1Char('.') + suffix);
}

// Reads a whole file there into one here.
// Files of words and numbers are asked for packed. An older helper sends them as they are.
void mayPack(QJsonObject *head, const QString &path)
{
    static const QSet<QString> texts{QStringLiteral("json"), QStringLiteral("jsonl"), QStringLiteral("ndjson"), QStringLiteral("txt"), QStringLiteral("csv"), QStringLiteral("tsv"), QStringLiteral("xml"), QStringLiteral("yaml"), QStringLiteral("yml")};
    if (texts.contains(path.section(QLatin1Char('.'), -1).toLower()))
        head->insert(QStringLiteral("pack"), true);
}

QByteArray bytesOf(const RemoteAnswer &answer)
{
    const QByteArray bytes = answer.parts.value(0);
    return answer.data[QStringLiteral("packed")].toBool() ? qUncompress(bytes) : bytes;
}

bool download(const QString &path, qint64 size, QIODevice *to, const std::function<bool(qint64)> &progress, QString *error)
{
    RemoteLink *link = WorkPlace::linkTo(RemoteDisk::computerOf(path));
    if (!link) {
        *error = tr("This computer is not in the list any more.");
        return false;
    }
    if (size <= kPiece) {
        QJsonObject head = about("fs.read", path);
        head.insert(QStringLiteral("size"), kPiece);
        mayPack(&head, path);
        const RemoteAnswer answer = request(RemoteDisk::computerOf(path), head);
        const QByteArray whole = bytesOf(answer);
        if (!answer.ok || whole.size() != size) {
            *error = answer.ok ? tr("%1 has changed while it was read.").arg(RemoteDisk::shown(path)) : answer.error;
            return false;
        }
        return to->write(whole) == size && (!progress || progress(size));
    }
    const bool hasty = isHasty();
    // Less at once on the window's thread, so that a slow line is no dead one.
    const int within = onWindowsThread() ? kHastyMs : 60000;
    const size_t most = onWindowsThread() ? 2 : kAhead;
    qint64 at = 0, next = 0;
    RemotePatience patience;
    std::deque<std::shared_ptr<RemoteLink::Pending>> ahead;
    while (at < size) {
        while (ahead.size() < most && next < size && (ahead.empty() || link->state() == RemoteLink::State::Ready)) {
            QJsonObject head = about("fs.read", path);
            head.insert(QStringLiteral("offset"), next);
            head.insert(QStringLiteral("size"), kPiece);
            mayPack(&head, path);
            ahead.push_back(link->begin(head, {}, within, !hasty));
            next += kPiece;
        }
        const RemoteAnswer answer = link->finish(ahead.front());
        ahead.pop_front();
        noteFailure(answer);
        if (!hasty && patience.lasts(answer)) {
            ahead.clear();
            next = at;
            if (progress && !progress(at)) {
                *error = tr("Cancelled.");
                return false;
            }
            QThread::msleep(700);
            continue;
        }
        const QByteArray piece = bytesOf(answer);
        if (!answer.ok || piece.size() != std::min(kPiece, size - at)) {
            *error = answer.ok ? tr("%1 has changed while it was read.").arg(RemoteDisk::shown(path)) : answer.error;
            return false;
        }
        if (to->write(piece) != piece.size()) {
            *error = tr("Could not write here: %1").arg(to->errorString());
            return false;
        }
        patience.arrived();
        at += piece.size();
        if (progress && !progress(at)) {
            *error = tr("Cancelled.");
            return false;
        }
    }
    return true;
}

bool sendUp(const QString &local, const QString &path, const std::function<bool(qint64)> &progress, QString *error)
{
    QFile file(local);
    RemoteLink *link = WorkPlace::linkTo(RemoteDisk::computerOf(path));
    if (!file.open(QIODevice::ReadOnly) || !link) {
        *error = link ? tr("Could not read %1.").arg(QDir::toNativeSeparators(local)) : tr("This computer is not in the list any more.");
        return false;
    }
    const qint64 size = file.size();
    QJsonObject head = about("fs.put", path);
    head.insert(QStringLiteral("upload"), QUuid::createUuid().toString(QUuid::WithoutBraces));
    const auto finished = [&](const RemoteAnswer &answer) {
        if (answer.ok)
            changed(path, entryFrom(answer.data[QStringLiteral("entry")]));
        else
            *error = answer.error;
        return answer.ok;
    };
    if (size <= kPiece) {
        head.insert(QStringLiteral("whole"), size);
        return finished(request(RemoteDisk::computerOf(path), head, {file.readAll()})) && (!progress || progress(size));
    }
    const bool hasty = isHasty();
    std::deque<std::pair<std::shared_ptr<RemoteLink::Pending>, qint64>> ahead;
    const int within = onWindowsThread() ? kHastyMs : 60000;
    const size_t most = onWindowsThread() ? 2 : kAhead;
    qint64 next = 0, done = 0;
    RemotePatience patience;
    bool cancelled = false;
    while (done < size) {
        while (ahead.size() < most && next < size && (ahead.empty() || link->state() == RemoteLink::State::Ready)) {
            file.seek(next);
            const QByteArray piece = file.read(kPiece);
            if (piece.isEmpty())
                break;
            head.insert(QStringLiteral("offset"), next);
            ahead.push_back({link->begin(head, {piece}, within, !hasty), piece.size()});
            next += piece.size();
        }
        if (ahead.empty()) {
            *error = tr("Could not read %1.").arg(QDir::toNativeSeparators(local));
            break;
        }
        const RemoteAnswer answer = link->finish(ahead.front().first);
        const qint64 length = ahead.front().second;
        ahead.pop_front();
        if (!answer.ok) {
            // Written to the same place once more, a piece does no harm.
            if (!hasty && patience.lasts(answer)) {
                ahead.clear();
                next = done;
                QThread::msleep(700);
                continue;
            }
            *error = answer.error;
            break;
        }
        patience.arrived();
        done += length;
        if (progress && !progress(done)) {
            cancelled = true;
            *error = tr("Cancelled.");
            break;
        }
    }
    if (done < size || cancelled) {
        for (const auto &one : ahead)
            link->finish(one.first);
        QJsonObject drop = head;
        drop.insert(QStringLiteral("op"), QStringLiteral("fs.drop"));
        link->tell(drop);
        return false;
    }
    head.insert(QStringLiteral("offset"), size);
    head.insert(QStringLiteral("whole"), size);
    return finished(request(RemoteDisk::computerOf(path), head, {QByteArray()}));
}

} // namespace

// ---- paths -----------------------------------------------------------------------------------

QString RemoteDisk::prefixOf(const RemoteComputer &computer)
{
    QString name;
    for (const QChar c : computer.name.simplified())
        name += c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('.') ? c.toLower() : QLatin1Char('-');
    // Words that stand before a colon elsewhere.
    static const QStringList taken{QStringLiteral("http"), QStringLiteral("https"), QStringLiteral("file"), QStringLiteral("qrc"), QStringLiteral("ftp"), QStringLiteral("remote"), QStringLiteral("assets")};
    return name.size() < 2 || taken.contains(name) ? computer.id : name;
}

void RemoteDisk::forgetComputers()
{
    QMutexLocker lock(&s_mutex);
    s_prefixesKnown = false;
}

QString RemoteDisk::computerOf(const QString &path)
{
    const qsizetype colon = colonOf(path);
    return colon < 0 ? QString() : idFor(path.left(colon));
}

bool RemoteDisk::isRemote(const QString &path)
{
    return !computerOf(path).isEmpty();
}

QString RemoteDisk::nativeOf(const QString &path)
{
    const qsizetype colon = colonOf(path);
    if (colon < 0)
        return path;
    QString native = tidy(path).mid(colon + 1);
    // "/C:/Users" is "C:/Users" on Windows.
    if (native.size() >= 3 && native.at(2) == QLatin1Char(':') && native.at(1).isLetter()) {
        native.remove(0, 1);
        if (native.size() == 2)
            native += QLatin1Char('/');
    }
    return native.isEmpty() ? QStringLiteral("/") : native;
}

QString RemoteDisk::pathFor(const QString &computerId, const QString &native)
{
    const RemoteComputer computer = RemoteComputers::byId(computerId);
    QString prefix = prefixOf(computer);
    // Two computers of the same name: the second one goes by its number.
    if (idFor(prefix) != computerId)
        prefix = computerId;
    const QString plain = QString(native).replace(QLatin1Char('\\'), QLatin1Char('/'));
    return tidy(prefix + QLatin1Char(':') + (plain.startsWith(QLatin1Char('/')) ? QString() : QStringLiteral("/")) + plain);
}

bool RemoteDisk::sameComputer(const QString &one, const QString &other)
{
    const QString id = computerOf(one);
    return !id.isEmpty() && id == computerOf(other);
}

QString RemoteDisk::shown(const QString &path)
{
    if (!isRemote(path))
        return QDir::toNativeSeparators(path);
    return tidy(path);
}

RemoteDisk::NoPatience::NoPatience()
    : m_before(std::exchange(t_hasty, this))
{
}

RemoteDisk::NoPatience::~NoPatience()
{
    t_hasty = m_before;
}

// ---- looking and changing ----------------------------------------------------------------------

std::optional<QVector<RemoteDisk::Entry>> RemoteDisk::list(const QString &folder, QString *error, bool afresh)
{
    const QString plain = tidy(folder);
    {
        QMutexLocker lock(&s_mutex);
        afresh = afresh || !s_changes.value(plain).isEmpty();
    }
    const ListingPtr found = listing(plain, afresh, error);
    if (found && found->there && !found->closed)
        return found->entries;
    if (error && error->isEmpty())
        *error = found && found->closed ? tr("Your account there may not look into %1.").arg(shown(folder)) : tr("There is no folder %1.").arg(shown(folder));
    return std::nullopt;
}

std::optional<RemoteDisk::Entry> RemoteDisk::stat(const QString &path, QString *error)
{
    const QString plain = tidy(path);
    if (nativeOf(plain) == QLatin1String("/")) {
        Entry root;
        root.folder = root.readable = true;
        return root;
    }
    const ListingPtr found = listing(folderOf(plain), false, error);
    if (!found)
        return std::nullopt;
    if (found->closed) {
        // One may know a file in a folder that one may not look into.
        const RemoteAnswer answer = request(computerOf(plain), about("fs.stat", plain));
        if (answer.ok)
            return entryFrom(answer.data[QStringLiteral("entry")]);
        if (error)
            *error = answer.error;
        return std::nullopt;
    }
    {
        QMutexLocker lock(&s_mutex);
        if (const auto here = s_changes.constFind(folderOf(plain)); here != s_changes.constEnd()) {
            if (const auto one = here->constFind(nameOf(plain)); one != here->constEnd()) {
                if (!*one && error)
                    *error = tr("There is no %1.").arg(shown(path));
                return *one;
            }
        }
    }
    const auto it = found->byName.constFind(nameOf(plain));
    if (it == found->byName.constEnd()) {
        if (error)
            *error = tr("There is no %1.").arg(shown(path));
        return std::nullopt;
    }
    return found->entries.at(*it);
}

bool RemoteDisk::isInside(const QString &name, bool here)
{
    QString plain = name;
#ifdef Q_OS_WIN
    // Here it would name a drive, or a part of a file that nobody sees.
    const bool colon = !here;
#else
    Q_UNUSED(here);
    const bool colon = true;
#endif
    if (colon)
        plain.replace(QLatin1Char(':'), QLatin1Char('_'));
    return HelperFiles::isBelow(plain);
}

QVector<RemoteDisk::Place> RemoteDisk::places(const QString &computerId, QString *error)
{
    QVector<Place> out;
    const RemoteAnswer answer = request(computerId, {{"op", "fs.places"}});
    if (!answer.ok && error)
        *error = answer.error;
    for (const QJsonValue &one : answer.data[QStringLiteral("places")].toArray())
        out.append({one[QStringLiteral("kind")].toString(), pathFor(computerId, one[QStringLiteral("path")].toString()), one[QStringLiteral("name")].toString(), one[QStringLiteral("free_gb")].toDouble(-1)});
    return out;
}

QString RemoteDisk::real(const QString &path)
{
    const RemoteAnswer answer = request(computerOf(path), about("fs.real", path));
    return answer.ok ? pathFor(computerOf(path), answer.data[QStringLiteral("path")].toString()) : QString();
}

QByteArray RemoteDisk::beginning(const QString &path, qint64 most)
{
    QJsonObject head = about("fs.read", path);
    head.insert(QStringLiteral("offset"), 0);
    head.insert(QStringLiteral("size"), most);
    const RemoteAnswer answer = request(computerOf(path), head);
    return answer.ok ? answer.parts.value(0) : QByteArray();
}

void RemoteDisk::forget(const QString &path)
{
    const QString plain = tidy(path);
    QMutexLocker lock(&s_mutex);
    s_listings.remove(plain);
    s_listings.remove(folderOf(plain));
    s_changes.remove(plain);
    s_changes.remove(folderOf(plain));
}

bool RemoteDisk::makeFolder(const QString &path, bool parents, QString *error)
{
    QJsonObject head = about("fs.mkdir", path);
    head.insert(QStringLiteral("parents"), parents);
    const RemoteAnswer answer = request(computerOf(path), head);
    if (answer.ok) {
        changed(path, entryFrom(answer.data[QStringLiteral("entry")]));
        // Those above it may be new too.
        for (QString one = folderOf(tidy(path)); parents && nativeOf(one) != QLatin1String("/"); one = folderOf(one)) {
            if (const std::optional<Entry> there = stat(one); there && there->folder)
                break;
            forget(one);
        }
    } else if (error) {
        *error = answer.error;
    }
    return answer.ok;
}

bool RemoteDisk::rename(const QString &from, const QString &to, QString *error, bool over)
{
    if (!sameComputer(from, to)) {
        if (error)
            *error = tr("The two are on different computers.");
        return false;
    }
    QJsonObject head = about("fs.rename", from);
    head.insert(QStringLiteral("to"), nativeOf(to));
    head.insert(QStringLiteral("over"), over);
    const RemoteAnswer answer = request(computerOf(from), head);
    if (answer.ok) {
        changed(from, std::nullopt);
        changed(to, entryFrom(answer.data[QStringLiteral("entry")]));
    } else if (error) {
        *error = answer.error;
    }
    return answer.ok;
}

bool RemoteDisk::remove(const QString &path, bool bin, bool withContent, QString *error)
{
    QJsonObject head = about("fs.remove", path);
    head.insert(QStringLiteral("bin"), bin);
    head.insert(QStringLiteral("all"), withContent);
    const RemoteAnswer answer = request(computerOf(path), head, {}, 600000);
    if (answer.ok)
        changed(path, std::nullopt);
    else
        forget(path);
    if (!answer.ok && error)
        *error = answer.code == QLatin1String("bin") ? QStringLiteral("bin:") + answer.error : answer.error;
    return answer.ok;
}

bool RemoteDisk::setModified(const QString &path, qint64 when)
{
    QJsonObject head = about("fs.time", path);
    head.insert(QStringLiteral("modified"), when);
    const RemoteAnswer answer = request(computerOf(path), head);
    if (answer.ok)
        changed(path, entryFrom(answer.data[QStringLiteral("entry")]));
    return answer.ok;
}

// ---- content ----------------------------------------------------------------------------------

QString RemoteDisk::keptFolder()
{
    static const QString folder = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/from-others");
    return folder;
}

bool RemoteDisk::isKept(const QString &path)
{
    const std::optional<Entry> entry = stat(path);
    return entry && QFileInfo(keptPath(tidy(path), *entry)).size() == entry->size && QFileInfo::exists(keptPath(tidy(path), *entry));
}

QString RemoteDisk::fetch(const QString &path, QString *error, const std::function<bool(qint64 done)> &progress)
{
    const QString plain = tidy(path);
    QString why;
    bool stopped = false;
    std::function<bool(qint64)> going;
    if (progress)
        going = [&progress, &stopped](qint64 done) { stopped = stopped || !progress(done); return !stopped; };
    // A second try for one that has changed since the folder was listed.
    for (int tries = 0; tries < 2 && !stopped; ++tries) {
        const std::optional<Entry> entry = stat(plain, &why);
        if (!entry || entry->folder) {
            if (why.isEmpty())
                why = tr("%1 is a folder.").arg(shown(plain));
            break;
        }
        const QString here = keptPath(plain, *entry);
        std::shared_ptr<QMutex> own;
        {
            QMutexLocker lock(&s_mutex);
            std::shared_ptr<QMutex> &one = s_fetching[here];
            if (!one)
                one = std::make_shared<QMutex>();
            own = one;
        }
        // Another thread may be fetching it over a line that is dead.
        if (!own->tryLock(isHasty() ? kHastyMs : -1)) {
            why = tr("%1 is still on its way.").arg(shown(plain));
            if (t_hasty)
                t_hasty->m_failed = true;
            break;
        }
        const auto known = qScopeGuard([&here, &own] {
            {
                QMutexLocker lock(&s_mutex);
                s_fetching.remove(here);
            }
            own->unlock();
        });
        const QFileInfo kept(here);
        if (kept.exists() && kept.size() == entry->size) {
            // Used now, so it is not among the first to go.
            if (kept.lastModified().secsTo(QDateTime::currentDateTime()) > 3600) {
                QFile file(here);
                if (file.open(QIODevice::ReadWrite))
                    file.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
            }
            return here;
        }
        QDir().mkpath(kept.absolutePath());
        QSaveFile file(here);
        const bool ok = file.open(QIODevice::WriteOnly) && download(plain, entry->size, &file, going, &why) && file.commit();
        if (ok) {
            if ((s_fetched += entry->size) > (512ll << 20)) {
                s_fetched = 0;
                QThreadPool::globalInstance()->start([] { tidyKept(); });
            }
            return here;
        }
        if (why.isEmpty())
            why = file.errorString();
        forget(plain);
    }
    if (error)
        *error = why;
    return QString();
}

void RemoteDisk::tidyKept()
{
    struct Kept { QString path; qint64 size; qint64 used; };
    QVector<Kept> all;
    qint64 sum = 0;
    QDirIterator files(keptFolder(), QDir::Files, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const QFileInfo file(files.next());
        all.append({file.absoluteFilePath(), file.size(), file.lastModified().toMSecsSinceEpoch()});
        sum += file.size();
    }
    if (sum <= s_mostKept)
        return;
    std::sort(all.begin(), all.end(), [](const Kept &a, const Kept &b) { return a.used < b.used; });
    // A little below the limit, so that not every new file begins this again.
    for (const Kept &one : std::as_const(all)) {
        if (sum <= s_mostKept / 10 * 9)
            break;
        if (QFile::remove(one.path))
            sum -= one.size;
    }
}

bool RemoteDisk::upload(const QString &local, const QString &path, QString *error)
{
    QString why;
    const bool ok = sendUp(local, tidy(path), {}, &why);
    if (!ok && error)
        *error = why;
    return ok;
}

QImage RemoteDisk::thumbnail(const QString &path, const QSize &size, const QRectF &part)
{
    QJsonObject head = about("fs.thumb", path);
    head.insert(QStringLiteral("width"), size.width());
    head.insert(QStringLiteral("height"), size.height());
    head.insert(QStringLiteral("of"), RemoteCodec::fromRect(part));
    return QImage::fromData(request(computerOf(path), head).parts.value(0));
}

QSize RemoteDisk::imageSize(const QString &path)
{
    const QString plain = tidy(path), folder = folderOf(plain), name = nameOf(plain);
    ListingPtr found = listing(folder, false, nullptr);
    // One that was written a moment ago.
    if (found && !found->byName.contains(name) && stat(plain))
        found = listing(folder, true, nullptr);
    if (!found || !found->byName.contains(name))
        return QSize();
    const auto keyFor = [&found](qsizetype i) { return found->entries.at(i).name + QLatin1Char('\n') + QString::number(found->entries.at(i).modified); };
    const qsizetype at = found->byName.value(name);
    // One question at a time for a folder: several threads would all ask for the same two thousand.
    std::shared_ptr<QMutex> asking;
    {
        QMutexLocker lock(&s_mutex);
        if (const QHash<QString, QSize> &known = s_sizes[folder]; known.contains(keyFor(at)))
            return known.value(keyFor(at));
        std::shared_ptr<QMutex> &one = s_sizesAsked[folder];
        if (!one)
            one = std::make_shared<QMutex>();
        asking = one;
    }
    QMutexLocker turn(asking.get());
    QStringList names, keys;
    {
        QMutexLocker lock(&s_mutex);
        const QHash<QString, QSize> &known = s_sizes[folder];
        if (const auto it = known.constFind(keyFor(at)); it != known.constEnd())
            return *it;
        // Whoever wants the size of one mostly wants that of all, one after the other.
        static const QSet<QString> images{QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("bmp"), QStringLiteral("tif"), QStringLiteral("tiff"), QStringLiteral("webp")};
        // Not of thousands at once, though: on a hard disk that takes as many turns of it, and
        // most often only one image is looked at. The more is asked, the more is taken.
        int &most = s_sizesNext[folder];
        most = most == 0 ? kFirstSizes : std::min(most * 4, kSizesAtOnce);
        names << name;
        keys << keyFor(at);
        for (qsizetype i = 0; i < found->entries.size() && names.size() < most; ++i) {
            const Entry &one = found->entries.at((at + 1 + i) % found->entries.size());
            const qsizetype index = (at + 1 + i) % found->entries.size();
            if (!one.folder && index != at && images.contains(one.name.section(QLatin1Char('.'), -1).toLower()) && !known.contains(keyFor(index))) {
                names << one.name;
                keys << keyFor(index);
            }
        }
    }
    QJsonObject head = about("fs.sizes", folder);
    head.insert(QStringLiteral("names"), QJsonArray::fromStringList(names));
    const RemoteAnswer answer = request(computerOf(folder), head, {}, 120000);
    if (!answer.ok)
        return QSize();
    const QJsonArray sizes = rowsIn(answer);
    QMutexLocker lock(&s_mutex);
    QHash<QString, QSize> &known = s_sizes[folder];
    for (qsizetype i = 0; i < keys.size() && 2 * i + 1 < sizes.size(); ++i)
        known.insert(keys.at(i), QSize(sizes.at(2 * i).toInt(), sizes.at(2 * i + 1).toInt()));
    const QSize size = known.value(keys.first());
    return size.isEmpty() ? QSize() : size;
}

bool RemoteDisk::learnSizes(const QStringList &paths, const std::function<bool(int, int)> &progress)
{
    constexpr int kTogether = 250;      // so that somebody who waits sees it go on
    struct Part { QString folder; QStringList names, keys; };
    QVector<Part> parts;
    QHash<QString, int> open;
    for (const QString &path : paths) {
        const QString plain = tidy(path), folder = folderOf(plain), name = nameOf(plain);
        const ListingPtr found = listing(folder, false, nullptr);
        if (!found || !found->byName.contains(name))
            continue;
        const QString key = name + QLatin1Char('\n') + QString::number(found->entries.at(found->byName.value(name)).modified);
        {
            QMutexLocker lock(&s_mutex);
            if (s_sizes[folder].contains(key))
                continue;
        }
        if (!open.contains(folder) || parts.at(open.value(folder)).names.size() >= kTogether) {
            open.insert(folder, int(parts.size()));
            parts.append({folder, {}, {}});
        }
        Part &part = parts[open.value(folder)];
        part.names << name;
        part.keys << key;
    }
    return parallelFor(int(parts.size()), [&parts = std::as_const(parts)](int i) {
        const Part &part = parts.at(i);
        QJsonObject head = about("fs.sizes", part.folder);
        head.insert(QStringLiteral("names"), QJsonArray::fromStringList(part.names));
        const RemoteAnswer answer = request(computerOf(part.folder), head, {}, 120000);
        if (!answer.ok)
            return;     // asked for one by one then
        const QJsonArray sizes = rowsIn(answer);
        QMutexLocker lock(&s_mutex);
        QHash<QString, QSize> &known = s_sizes[part.folder];
        for (qsizetype k = 0; k < part.keys.size() && 2 * k + 1 < sizes.size(); ++k)
            known.insert(part.keys.at(k), QSize(sizes.at(2 * k).toInt(), sizes.at(2 * k + 1).toInt()));
    }, progress);
}

bool RemoteDisk::readTogether(const QString &folder, const QStringList &names, QVector<std::optional<QByteArray>> *texts)
{
    texts->clear();
    texts->resize(names.size());
    QJsonObject head = about("fs.together", tidy(folder));
    head.insert(QStringLiteral("names"), QJsonArray::fromStringList(names));
    const RemoteAnswer answer = request(computerOf(folder), head, {}, 120000);
    if (!answer.ok)
        return false;
    const QJsonArray sizes = rowsIn(answer);
    const QByteArray all = qUncompress(answer.parts.value(1));
    qint64 at = 0;
    for (qsizetype i = 0; i < names.size() && i < sizes.size(); ++i) {
        const qint64 size = sizes.at(i).toInteger(-1);
        if (size < 0)
            continue;
        if (at + size > all.size())
            return false;
        (*texts)[i] = all.mid(at, size);
        at += size;
    }
    return true;
}

// ---- copying ----------------------------------------------------------------------------------

namespace {

bool copyOne(const QString &from, const QString &to, bool over, const std::function<bool(qint64)> &progress, QString *error)
{
    const bool there = RemoteDisk::isRemote(from), thither = RemoteDisk::isRemote(to);
    if (there && RemoteDisk::sameComputer(from, to)) {
        QJsonObject head = about("fs.copy", from);
        head.insert(QStringLiteral("to"), RemoteDisk::nativeOf(to));
        head.insert(QStringLiteral("over"), over);
        const RemoteAnswer answer = request(RemoteDisk::computerOf(from), head, {}, 900000);
        if (answer.ok)
            changed(to, entryFrom(answer.data[QStringLiteral("entry")]));
        else
            *error = answer.error;
        return answer.ok;
    }
    if (!over && (thither ? RemoteDisk::stat(to).has_value() : QFileInfo::exists(to))) {
        *error = tr("There is a %1 already.").arg(RemoteDisk::shown(to));
        return false;
    }
    if (there && !thither) {
        const std::optional<RemoteDisk::Entry> entry = RemoteDisk::stat(from, error);
        if (!entry)
            return false;
        QSaveFile file(to);
        if (!file.open(QIODevice::WriteOnly)) {
            *error = tr("Could not write %1: %2").arg(QDir::toNativeSeparators(to), file.errorString());
            return false;
        }
        if (!download(from, entry->size, &file, progress, error))
            return false;
        file.setFileTime(QDateTime::fromMSecsSinceEpoch(entry->modified), QFileDevice::FileModificationTime);
        if (!file.commit()) {
            *error = tr("Could not write %1: %2").arg(QDir::toNativeSeparators(to), file.errorString());
            return false;
        }
        return true;
    }
    if (thither) {
        // From one other computer to another: by way of this one.
        const QString local = there ? RemoteDisk::fetch(from, error) : from;
        if (local.isEmpty() || !sendUp(local, to, progress, error))
            return false;
        const std::optional<RemoteDisk::Entry> entry = there ? RemoteDisk::stat(from) : std::nullopt;
        RemoteDisk::setModified(to, entry ? entry->modified : QFileInfo(from).lastModified().toMSecsSinceEpoch());
        return true;
    }
    if (over)
        QFile::remove(to);
    QFile source(from);
    if (source.copy(to))
        return true;
    *error = source.errorString();
    return false;
}

} // namespace

bool RemoteDisk::copyFile(const QString &from, const QString &to, bool over, QString *error)
{
    QString why;
    const bool ok = copyOne(tidy(from), tidy(to), over, {}, &why);
    if (!ok && error)
        *error = why;
    return ok;
}

bool RemoteDisk::copyInto(const QStringList &from, const QString &folder, const std::function<bool(const QString &)> &over, const Progress &progress, QString *error)
{
    struct Job { QString from, to; qint64 size; };
    QVector<Job> jobs;
    QStringList folders;
    qint64 total = 0;
    const auto under = [](const QString &base, const QString &name) { return base.endsWith(QLatin1Char('/')) ? base + name : base + QLatin1Char('/') + name; };
    for (const QString &source : from) {
        const QString plain = tidy(source);
        QString name = plain.section(QLatin1Char('/'), -1);
        QString target = under(tidy(folder), name);
        const bool remote = isRemote(plain);
        const std::optional<Entry> entry = remote ? stat(plain, error) : std::nullopt;
        if (remote && !entry)
            return false;
        const bool isFolder = remote ? entry->folder : QFileInfo(plain).isDir();
        if (target == plain) {
            // Into the folder it is in: a second one beside it.
            const qsizetype dot = isFolder ? -1 : name.lastIndexOf(QLatin1Char('.'));
            const QString base = dot > 0 ? name.left(dot) : name, end = dot > 0 ? name.mid(dot) : QString();
            for (int i = 2; QFileInfo::exists(target); ++i)
                target = under(tidy(folder), QStringLiteral("%1 (%2)%3").arg(base).arg(i).arg(end));
        } else if (isFolder && (target + QLatin1Char('/')).startsWith(plain + QLatin1Char('/'))) {
            *error = tr("%1 cannot be copied into itself.").arg(shown(plain));
            return false;
        } else if (QFileInfo::exists(target) && !over(name)) {
            continue;
        }
        if (!isFolder) {
            jobs.append({plain, target, remote ? entry->size : QFileInfo(plain).size()});
            total += jobs.last().size;
            continue;
        }
        folders << target;
        if (remote) {
            const RemoteAnswer answer = request(computerOf(plain), about("fs.tree", plain), {}, 600000);
            if (!answer.ok) {
                *error = answer.error;
                return false;
            }
            for (const QJsonValue &row : rowsIn(answer)) {
                const Entry one = entryFrom(row);
                if (!isInside(one.name, !isRemote(target))) {
                    *error = tr("\"%1\" on %2 has a name that cannot be used here. Rename it there, then copy again. Nothing was copied.")
                                 .arg(one.name, RemoteComputers::byId(computerOf(plain)).name);
                    return false;
                }
                if (one.folder)
                    folders << under(target, one.name);
                else
                    jobs.append({under(plain, one.name), under(target, one.name), one.size});
                total += one.size;
            }
        } else {
            QDirIterator all(plain, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden, QDirIterator::Subdirectories);
            const QDir root(plain);
            while (all.hasNext()) {
                all.next();
                if (all.fileInfo().isDir())
                    folders << under(target, root.relativeFilePath(all.filePath()));
                else
                    jobs.append({all.filePath(), under(target, root.relativeFilePath(all.filePath())), all.fileInfo().size()});
                total += all.fileInfo().size();
            }
        }
    }
    for (const QString &one : std::as_const(folders)) {
        if (!FileIO::makePath(one)) {
            *error = tr("The folder %1 could not be made.").arg(shown(one));
            return false;
        }
    }

    // Some at a time: small files would otherwise wait for each other's way there and back.
    std::atomic<qsizetype> next{0};
    std::atomic<qint64> done{0};
    std::atomic<int> count{0};
    std::atomic_bool stop{false};
    QMutex mutex;
    QString problem;
    const auto work = [&] {
        for (qsizetype i = next++; i < jobs.size() && !stop; i = next++) {
            const Job &job = jobs.at(i);
            qint64 told = 0;
            QString why;
            const bool ok = copyOne(job.from, job.to, true, [&](qint64 now) {
                done += now - told;
                told = now;
                return !stop;
            }, &why);
            if (!ok) {
                QMutexLocker lock(&mutex);
                if (problem.isEmpty())
                    problem = why;
                stop = true;
                return;
            }
            done += job.size - told;
            ++count;
        }
    };
    std::vector<std::unique_ptr<QThread>> threads;
    for (int t = 0; t < std::min<qsizetype>(6, jobs.size()); ++t) {
        threads.emplace_back(QThread::create(work));
        threads.back()->start();
    }
    const auto running = [&threads] { return std::any_of(threads.cbegin(), threads.cend(), [](const auto &one) { return !one->isFinished(); }); };
    while (running()) {
        if (progress && !stop && !progress(tr("%1 of %2 files, %3 of %4 MB").arg(count.load()).arg(jobs.size()).arg(done.load() / 1000000).arg(total / 1000000), total > 0 ? std::min(1.0, double(done) / double(total)) : -1.0)) {
            QMutexLocker lock(&mutex);
            if (problem.isEmpty())
                problem = tr("Cancelled.");
            stop = true;
        }
        QThread::msleep(40);
    }
    for (const auto &one : threads)
        one->wait();
    forget(folder);
    if (!problem.isEmpty()) {
        *error = problem;
        return false;
    }
    return true;
}

// ---- Qt's file system ---------------------------------------------------------------------------

namespace {

class RemoteFileIterator : public QAbstractFileEngineIterator
{
public:
    RemoteFileIterator(const QString &path, QDirListing::IteratorFlags filters, const QStringList &names, const QVector<RemoteDisk::Entry> &entries)
        : QAbstractFileEngineIterator(path, filters, names)
        , m_entries(entries)
    {
    }
    bool advance() override { return ++m_at < m_entries.size(); }
    QString currentFileName() const override { return m_entries.at(m_at).name; }

private:
    QVector<RemoteDisk::Entry> m_entries;
    qsizetype m_at = -1;
};

class RemoteFileEngine : public QAbstractFileEngine
{
public:
    explicit RemoteFileEngine(const QString &path) : m_path(tidy(path)) {}
    ~RemoteFileEngine() override
    {
        if (m_file)
            RemoteFileEngine::close();
    }

    bool open(QIODevice::OpenMode mode, std::optional<QFile::Permissions>) override
    {
        QString why;
        if (std::exchange(m_stay, false))
            return refuse(QFile::RenameError, tr("%1 could not be renamed.").arg(RemoteDisk::shown(m_path)));
        const std::optional<RemoteDisk::Entry> entry = RemoteDisk::stat(m_path, &why);
        if (entry && entry->folder)
            return refuse(QFile::OpenError, tr("%1 is a folder.").arg(RemoteDisk::shown(m_path)));
        if (!(mode & QIODevice::WriteOnly)) {
            if (!entry)
                return refuse(QFile::OpenError, why);
            if (entry->size > kWhole && !RemoteDisk::isKept(m_path)) {
                m_inParts = true;
                m_size = entry->size;
                m_at = 0;
                return true;
            }
            const QString here = RemoteDisk::fetch(m_path, &why);
            if (here.isEmpty())
                return refuse(QFile::OpenError, why);
            m_file = std::make_unique<QFile>(here);
            return m_file->open(QIODevice::ReadOnly | QIODevice::Unbuffered) || refuse(QFile::OpenError, m_file->errorString());
        }
        if ((mode & QIODevice::NewOnly) && entry)
            return refuse(QFile::OpenError, tr("There is a %1 already.").arg(RemoteDisk::shown(m_path)));
        if ((mode & QIODevice::ExistingOnly) && !entry)
            return refuse(QFile::OpenError, why);
        if (entry && !entry->writable)
            return refuse(QFile::PermissionsError, tr("Your account there may not write %1.").arg(RemoteDisk::shown(m_path)));
        // Written here first, and sent when it is closed.
        const QString folder = RemoteDisk::keptFolder() + QStringLiteral("/writing");
        QDir().mkpath(folder);
        const QString here = folder + QLatin1Char('/') + QUuid::createUuid().toString(QUuid::WithoutBraces);
        const bool keep = entry && !(mode & QIODevice::Truncate) && (mode & (QIODevice::Append | QIODevice::ReadOnly));
        if (keep) {
            const QString now = RemoteDisk::fetch(m_path, &why);
            if (now.isEmpty() || !QFile::copy(now, here))
                return refuse(QFile::OpenError, why);
        }
        m_file = std::make_unique<QFile>(here);
        if (!m_file->open(QIODevice::ReadWrite | QIODevice::Unbuffered))
            return refuse(QFile::OpenError, m_file->errorString());
        if (mode & QIODevice::Append)
            m_file->seek(m_file->size());
        m_writing = true;
        m_mode = mode;
        return true;
    }

    bool close() override
    {
        if (m_inParts) {
            m_inParts = false;
            m_piece.clear();
            return true;
        }
        if (!m_file)
            return false;
        const std::unique_ptr<QFile> file = std::move(m_file);
        file->close();
        if (!std::exchange(m_writing, false))
            return true;
        QString why;
        const bool ok = RemoteDisk::upload(file->fileName(), m_path, &why);
        file->remove();
        if (!ok)
            refuse(QFile::WriteError, why);
        return ok;
    }

    bool flush() override { return m_inParts || (m_file && m_file->flush()); }
    qint64 size() const override
    {
        if (m_inParts)
            return m_size;
        if (m_file)
            return m_file->size();
        const std::optional<RemoteDisk::Entry> entry = RemoteDisk::stat(m_path);
        return entry ? entry->size : 0;
    }
    qint64 pos() const override { return m_inParts ? m_at : m_file ? m_file->pos() : 0; }
    bool seek(qint64 to) override
    {
        if (m_inParts) {
            m_at = to;
            return to >= 0 && to <= m_size;
        }
        return m_file && m_file->seek(to);
    }
    bool isSequential() const override { return false; }
    bool setSize(qint64 size) override { return m_file && m_writing && m_file->resize(size); }

    qint64 read(char *data, qint64 most) override
    {
        if (!m_inParts)
            return m_file ? m_file->read(data, most) : -1;
        qint64 done = 0;
        while (done < most && m_at < m_size) {
            if (m_at < m_from || m_at >= m_from + m_piece.size()) {
                QJsonObject head = about("fs.read", m_path);
                m_from = m_at;
                head.insert(QStringLiteral("offset"), m_from);
                head.insert(QStringLiteral("size"), 4 << 20);
                mayPack(&head, m_path);
                const RemoteAnswer answer = request(RemoteDisk::computerOf(m_path), head);
                m_piece = bytesOf(answer);
                if (!answer.ok || m_piece.isEmpty()) {
                    refuse(QFile::ReadError, answer.error);
                    return done > 0 ? done : -1;
                }
            }
            const qint64 some = std::min(most - done, m_from + m_piece.size() - m_at);
            memcpy(data + done, m_piece.constData() + (m_at - m_from), size_t(some));
            done += some;
            m_at += some;
        }
        return done;
    }
    qint64 readLine(char *data, qint64 most) override
    {
        // One character less than there is room for, as in Qt's own.
        qint64 done = 0;
        while (done < most - 1 && read(data + done, 1) == 1) {
            if (data[done++] == '\n')
                break;
        }
        return done;
    }
    qint64 write(const char *data, qint64 length) override
    {
        if (!m_file || !m_writing)
            return -1;
        if (m_mode & QIODevice::Append)
            m_file->seek(m_file->size());
        return m_file->write(data, length);
    }

    bool remove() override { return change([this](QString *why) { return RemoteDisk::remove(m_path, false, false, why); }, QFile::RemoveError); }
    bool copy(const QString &to) override
    {
        return !m_stay && RemoteDisk::isRemote(to) && change([this, &to](QString *why) { return RemoteDisk::copyFile(m_path, to, false, why); }, QFile::CopyError);
    }
    bool rename(const QString &to) override
    {
        // Refused, QFile copies the file over the one that is there and deletes this one: it
        // does not find out about files of other computers. So it gets nothing to copy.
        m_stay = !RemoteDisk::sameComputer(m_path, to) || !change([this, &to](QString *why) { return RemoteDisk::rename(m_path, to, why); }, QFile::RenameError);
        return !m_stay;
    }
    bool renameOverwrite(const QString &to) override
    {
        return RemoteDisk::sameComputer(m_path, to) && change([this, &to](QString *why) { return RemoteDisk::rename(m_path, to, why, true); }, QFile::RenameError);
    }
    bool mkdir(const QString &name, bool parents, std::optional<QFile::Permissions>) const override
    {
        QString why;
        const std::optional<RemoteDisk::Entry> there = RemoteDisk::stat(name);
        return (parents && there && there->folder) || RemoteDisk::makeFolder(name, parents, &why);
    }
    bool rmdir(const QString &name, bool) const override
    {
        QString why;
        return RemoteDisk::remove(name, false, false, &why);
    }
    bool setPermissions(uint) override { return true; }     // those there stay as they are
    bool setFileTime(const QDateTime &when, QFile::FileTime which) override { return which == QFile::FileModificationTime && RemoteDisk::setModified(m_path, when.toMSecsSinceEpoch()); }

    bool caseSensitive() const override { return true; }
    bool isRelativePath() const override { return false; }
    FileFlags fileFlags(FileFlags wanted) const override
    {
        if (wanted & Refresh)
            RemoteDisk::forget(m_path);
        const std::optional<RemoteDisk::Entry> entry = RemoteDisk::stat(m_path);
        if (!entry)
            return {};
        FileFlags flags;
        if (wanted & PermsMask) {
            if (entry->readable)
                flags |= FileFlags(ReadOwnerPerm | ReadUserPerm);
            if (entry->writable)
                flags |= FileFlags(WriteOwnerPerm | WriteUserPerm);
            if (entry->folder)
                flags |= FileFlags(ExeOwnerPerm | ExeUserPerm);
        }
        if (wanted & TypesMask)
            flags |= entry->folder ? DirectoryType : FileType;
        if (wanted & FlagsMask) {
            flags |= ExistsFlag;
            if (entry->hidden)
                flags |= HiddenFlag;
            if (RemoteDisk::nativeOf(m_path) == QLatin1String("/"))
                flags |= RootFlag;
        }
        return flags;
    }
    QByteArray id() const override { return m_path.toUtf8(); }
    QString fileName(FileName which) const override
    {
        switch (which) {
        case BaseName:
            return nameOf(m_path);
        case PathName:
        case AbsolutePathName:
        case CanonicalPathName:
            return folderOf(m_path);
        case CanonicalName:
            return RemoteDisk::stat(m_path) ? m_path : QString();
        case DefaultName:
        case AbsoluteName:
            return m_path;
        default:
            return QString();
        }
    }
    uint ownerId(FileOwner) const override { return uint(-2); }
    QString owner(FileOwner) const override { return QString(); }
    QDateTime fileTime(QFile::FileTime) const override
    {
        const std::optional<RemoteDisk::Entry> entry = RemoteDisk::stat(m_path);
        return entry ? QDateTime::fromMSecsSinceEpoch(entry->modified) : QDateTime();
    }
    void setFileName(const QString &path) override { m_path = tidy(path); }

    IteratorUniquePtr beginEntryList(const QString &path, QDirListing::IteratorFlags filters, const QStringList &names) override
    {
        return std::make_unique<RemoteFileIterator>(path, filters, names, RemoteDisk::list(path, nullptr).value_or(QVector<RemoteDisk::Entry>()));
    }

private:
    bool refuse(QFile::FileError error, const QString &why)
    {
        setError(error, why.isEmpty() ? tr("The other computer did not answer.") : why);
        return false;
    }
    template <typename Work> bool change(const Work &work, QFile::FileError error)
    {
        QString why;
        return work(&why) || refuse(error, why);
    }

    QString m_path;
    std::unique_ptr<QFile> m_file;
    bool m_writing = false;
    bool m_stay = false;        // renaming was refused just now
    QIODevice::OpenMode m_mode;
    // One that is too large to be fetched as a whole.
    bool m_inParts = false;
    qint64 m_size = 0, m_at = 0, m_from = 0;
    QByteArray m_piece;
};

class RemoteFileEngineHandler : public QAbstractFileEngineHandler
{
public:
    std::unique_ptr<QAbstractFileEngine> create(const QString &path) const override
    {
        if (colonOf(path) < 0 || !RemoteDisk::isRemote(path))
            return nullptr;
        return std::make_unique<RemoteFileEngine>(path);
    }
};

} // namespace

void RemoteDisk::install()
{
    if (s_installed.exchange(true))
        return;
    // Lives as long as the program: files may be closed at its very end.
    new RemoteFileEngineHandler;
    // What a crash has left. Another window may be writing at this moment.
    const QDateTime old = QDateTime::currentDateTime().addDays(-1);
    for (const QFileInfo &one : QDir(keptFolder() + QStringLiteral("/writing")).entryInfoList(QDir::Files)) {
        if (one.lastModified() < old)
            QFile::remove(one.absoluteFilePath());
    }
}

// ---- whole or not at all -------------------------------------------------------------------------

SaveFile::SaveFile(const QString &path, QObject *parent)
    : QSaveFile(parent)
    , m_path(path)
{
    if (RemoteDisk::isRemote(path)) {
        const QString folder = RemoteDisk::keptFolder() + QStringLiteral("/writing");
        QDir().mkpath(folder);
        m_here = folder + QLatin1Char('/') + QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    setFileName(m_here.isEmpty() ? path : m_here);
}

SaveFile::~SaveFile()
{
    if (!m_here.isEmpty()) {
        cancelWriting();
        QFile::remove(m_here);
    }
}

bool SaveFile::commit()
{
    if (!QSaveFile::commit())
        return false;
    return m_here.isEmpty() || RemoteDisk::upload(m_here, m_path, &m_problem);
}
