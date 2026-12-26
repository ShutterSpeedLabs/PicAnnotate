#include "remotemodel.h"

#include "remotedisk.h"
#include "remoteimages.h"
#include "workplace.h"

#include "../ai/modelspec.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QMutex>
#include <QSet>
#include <QThread>
#include <QUuid>

#include <deque>
#include <utility>

namespace {

constexpr qint64 kPiece = 1 << 20;     // small enough that a click with SAM fits in between
constexpr size_t kAhead = 6;           // under way at the same time
const QString kThere = QStringLiteral("remote:");

QString tr(const char *text)
{
    return QCoreApplication::translate("RemoteModel", text);
}

struct Known
{
    QJsonObject spec;           // the other side only takes what it does not know
    QJsonObject labels;
    QVector<QPair<QString, QString>> files;     // here, and its name there
    QString name;
};

QMutex s_mutex;
QHash<QString, QString> s_ids;          // file -> id
QHash<QString, Known> s_known;          // id -> what to send
QHash<QString, QPair<QString, QString>> s_hashes;   // file -> its stamp, its fingerprint
QHash<QString, QSet<QString>> s_sent;   // computer -> images it was sent and probably still has

QString stampOf(const QFileInfo &file)
{
    return QStringLiteral("%1 %2").arg(file.size()).arg(file.lastModified().toMSecsSinceEpoch());
}

} // namespace

// ---- files ----------------------------------------------------------------------------------

QString sha256OfFile(const QString &path)
{
    const QString stamp = stampOf(QFileInfo(path));
    {
        QMutexLocker lock(&s_mutex);
        if (const auto known = s_hashes.value(path); known.first == stamp)
            return known.second;
    }
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
        return QString();
    const QString result = QString::fromLatin1(hash.result().toHex());
    QMutexLocker lock(&s_mutex);
    s_hashes.insert(path, {stamp, result});
    return result;
}

bool sendRemoteFile(RemoteLink *link, const QString &path, const QString &to, const QString &name, const QString &sha256,
                    const std::function<bool(qint64, qint64)> &progress, QString *error)
{
    QFile file(path);
    if (sha256.isEmpty() || !file.open(QIODevice::ReadOnly)) {
        *error = tr("Could not read %1.").arg(QDir::toNativeSeparators(path));
        return false;
    }
    const qint64 size = file.size();
    const QJsonObject head{{"to", to}, {"name", name}, {"sha256", sha256}, {"size", size}};
    const auto request = [&head](const char *op, qint64 offset) {
        QJsonObject out = head;
        out.insert(QStringLiteral("op"), QLatin1String(op));
        if (offset >= 0)
            out.insert(QStringLiteral("offset"), offset);
        return out;
    };
    RemotePatience patience;
    int spoilt = 0;                 // times that it arrived otherwise than it left
    qint64 at = -1;                 // what the other side has; -1: that has to be asked
    qint64 known = 0;               // the same, as it was the last time
    qint64 next = 0;                // what is sent next
    struct Sent
    {
        std::shared_ptr<RemoteLink::Pending> pending;
        qint64 end = 0;
    };
    std::deque<Sent> ahead;
    for (;;) {
        RemoteAnswer answer;
        qint64 expected = -1;
        if (at < 0) {
            answer = link->call(request("put.look", -1));
        } else {
            // Without a connection each of them would wait for one by itself.
            while (ahead.empty() ? next < size || size == 0 : ahead.size() < kAhead && next < size && link->state() == RemoteLink::State::Ready) {
                if (!file.seek(next)) {
                    *error = tr("Could not read %1.").arg(QDir::toNativeSeparators(path));
                    return false;
                }
                const QByteArray piece = file.read(kPiece);
                if (piece.isEmpty() && size > 0) {
                    *error = tr("%1 changed while it was sent.").arg(QDir::toNativeSeparators(path));
                    return false;
                }
                ahead.push_back({link->begin(request("put", next), {piece}), next + piece.size()});
                next += piece.size();
            }
            answer = link->finish(ahead.front().pending);
            expected = ahead.front().end;
            ahead.pop_front();
        }
        if (!answer.ok) {
            // The line broke, or a piece was lost: it knows how much it has.
            if (patience.lasts(answer) || (answer.code == QLatin1String("changed") && spoilt++ < 3)) {
                if (progress && !progress(known, size)) {
                    *error = tr("Cancelled.");
                    return false;
                }
                at = -1;
                ahead.clear();
                QThread::msleep(500);
                continue;
            }
            *error = answer.error;
            return false;
        }
        if (answer.data[QStringLiteral("done")].toBool())
            return true;
        const qint64 before = std::exchange(at, answer.data[QStringLiteral("have")].toInteger());
        if (before >= 0 && at > before)
            patience.arrived();
        if (at > size)
            at = 0;
        known = at;
        if (at != expected) {
            // It begins somewhere else than was thought: those that are under way are for nothing.
            for (const Sent &one : ahead)
                link->finish(one.pending);
            ahead.clear();
            next = at;
        }
        if (progress && !progress(at, size)) {
            *error = tr("Cancelled.");
            return false;
        }
    }
}

// ---- models of this computer -------------------------------------------------------------------

QString RemoteModels::placeholder(const QString &modelId)
{
    return kThere + modelId;
}

bool RemoteModels::isPlaceholder(const QString &path)
{
    return path.startsWith(kThere);
}

void RemoteModels::remember(const ModelSpec &spec, const LabelSet *labels, const QString &path, bool pinned)
{
    Known known;
    known.name = spec.displayName;
    QString id = spec.id;
    const QFileInfo file(path);
    if (pinned) {
        // Another file under the name of a known model: over there it is one of its own.
        id += QStringLiteral("-") + QString::fromLatin1(QCryptographicHash::hash((path + stampOf(file)).toUtf8(), QCryptographicHash::Sha256).toHex().left(10));
        ModelSpec own = spec;
        own.id = id;
        own.fileName = QStringLiteral("sent/%1/%2").arg(id, file.fileName());
        own.downloadUrl.clear();
        own.companionId.clear();
        known.spec = own.toJson();
        known.files.append({path, own.fileName});
    } else if (!isPlaceholder(path)) {
        known.spec = spec.toJson();
        known.files.append({path, spec.fileName});
    }
    if (labels)
        known.labels = labels->toJson();
    // What lies beside it and belongs to it: further networks, words, large weights.
    const QString there = known.files.isEmpty() ? QString() : known.files.first().second.contains(QLatin1Char('/')) ? known.files.first().second.section(QLatin1Char('/'), 0, -2) + QLatin1Char('/') : QString();
    QStringList beside;
    for (const ModelSpec::ExtraFile &extra : spec.extraFiles)
        beside << extra.fileName;
    beside << file.fileName() + QStringLiteral("_data") << file.fileName() + QStringLiteral(".data");
    beside.removeDuplicates();
    if (!known.files.isEmpty()) {
        for (const QString &name : std::as_const(beside)) {
            const QString one = file.dir().filePath(name);
            if (QFileInfo::exists(one))
                known.files.append({one, there + name});
        }
    }
    QMutexLocker lock(&s_mutex);
    s_ids.insert(path, id);
    s_known.insert(id, known);
}

QString RemoteModels::idOf(const QString &path)
{
    if (isPlaceholder(path))
        return path.mid(kThere.size());
    QMutexLocker lock(&s_mutex);
    return s_ids.value(path);
}

bool RemoteModels::send(RemoteLink *link, const QString &id, QString *error)
{
    Known known;
    {
        QMutexLocker lock(&s_mutex);
        known = s_known.value(id);
    }
    const QString computer = link->computer().name;
    if (known.files.isEmpty()) {
        *error = tr("%1 is not on %2 yet. Download it in AI > Model Manager.").arg(known.name.isEmpty() ? id : known.name, computer);
        return false;
    }
    qint64 total = 0, before = 0;
    for (const auto &file : std::as_const(known.files))
        total += QFileInfo(file.first).size();
    for (const auto &file : std::as_const(known.files)) {
        const auto progress = [&](qint64 done, qint64) {
            WorkPlace::instance().say(tr("Sending %1 to %2: %3 %").arg(known.name, computer).arg(total > 0 ? 100 * (before + done) / total : 0));
            return true;
        };
        if (!sendRemoteFile(link, file.first, QStringLiteral("models"), file.second, sha256OfFile(file.first), progress, error)) {
            WorkPlace::instance().say(QString());
            return false;
        }
        before += QFileInfo(file.first).size();
    }
    WorkPlace::instance().say(QString());
    if (!known.spec.isEmpty()) {
        const RemoteAnswer answer = link->call({{"op", "model.add"}, {"spec", known.spec}, {"labels", known.labels}});
        if (!answer.ok) {
            *error = answer.error;
            return false;
        }
    }
    QMetaObject::invokeMethod(&WorkPlace::instance(), [] { WorkPlace::instance().lookForModels(); }, Qt::QueuedConnection);
    return true;
}

// ---- an object there ----------------------------------------------------------------------------

int RemoteModel::s_patienceMs = 90000;

RemoteModel::RemoteModel(const QString &kind)
    : m_kind(kind)
    , m_object(QUuid::createUuid().toString(QUuid::WithoutBraces))
    , m_computer(WorkPlace::computerId())
{
}

RemoteModel::~RemoteModel()
{
    if (!m_loaded)
        return;
    if (RemoteLink *link = WorkPlace::linkTo(m_computer); link && link->state() == RemoteLink::State::Ready)
        link->tell({{"op", "model.release"}, {"object", m_object}});
}

bool RemoteModel::load(const QHash<QString, QString> &paths, const QJsonObject &about, QString *error)
{
    m_ids.clear();
    for (auto it = paths.constBegin(); it != paths.constEnd(); ++it) {
        const QString id = RemoteModels::idOf(it.value());
        if (id.isEmpty()) {
            *error = tr("%1 is not in the Model Manager, so it cannot be used on another computer.").arg(QDir::toNativeSeparators(it.value()));
            return false;
        }
        m_ids.insert(it.key(), id);
    }
    m_about = about;
    m_loaded = loadThere(error);
    return m_loaded;
}

bool RemoteModel::loadThere(QString *error)
{
    RemoteLink *link = WorkPlace::linkTo(m_computer);
    if (!link) {
        *error = tr("The other computer is not in the list any more.");
        return false;
    }
    QJsonObject models;
    for (auto it = m_ids.constBegin(); it != m_ids.constEnd(); ++it)
        models.insert(it.key(), it.value());
    const QJsonObject request{{"op", "model.load"}, {"object", m_object}, {"kind", m_kind}, {"models", models}, {"about", m_about}};
    for (int tries = 0; tries < 3; ++tries) {
        const RemoteAnswer answer = link->call(request, {}, 600000);
        if (answer.ok) {
            m_answer = answer.data;
            m_provider = executionProviderFromString(answer.data[QStringLiteral("provider")].toString());
            return true;
        }
        if (answer.code != QLatin1String("models")) {
            *error = answer.error;
            return false;
        }
        for (const QJsonValue &one : answer.data[QStringLiteral("missing")].toArray()) {
            if (!RemoteModels::send(link, one.toString(), error))
                return false;
        }
    }
    *error = tr("The model could not be brought to %1.").arg(link->computer().name);
    return false;
}

std::optional<RemoteAnswer> RemoteModel::ask(const QString &what, const QJsonObject &args, const cv::Mat &image, QString *error, const QVector<cv::Mat> &examples)
{
    return run(what, args, image, examples, {}, error);
}

bool RemoteModel::isBeside(const QString &path)
{
    return WorkPlace::isAway() && RemoteDisk::computerOf(path) == WorkPlace::computerId();
}

std::optional<RemoteAnswer> RemoteModel::askFile(const QString &what, const QJsonObject &args, const QString &path, bool small, QString *error)
{
    QJsonObject asked = args;
    asked.insert(QStringLiteral("image"), QStringLiteral("file"));
    return run(what, asked, {}, {}, {{"key", "file"}, {"file", RemoteDisk::nativeOf(path)}, {"small", small}}, error);
}

std::optional<RemoteAnswer> RemoteModel::run(const QString &what, const QJsonObject &args, const cv::Mat &image, const QVector<cv::Mat> &examples, const QJsonObject &file, QString *error)
{
    RemoteLink *link = WorkPlace::linkTo(m_computer);
    if (!m_loaded || !link) {
        *error = tr("The model is not loaded.");
        return std::nullopt;
    }
    struct Shown
    {
        QString key;
        cv::Mat image;
        bool send = false;
        bool exact = false;
    };
    QVector<Shown> shown;
    const auto show = [&](const cv::Mat &one) {
        const QString key = RemoteImages::fingerprint(one);
        if (std::none_of(shown.cbegin(), shown.cend(), [&key](const Shown &other) { return other.key == key; })) {
            QMutexLocker lock(&s_mutex);
            shown.append({key, one, !s_sent.value(m_computer).contains(key), false});
        }
        return key;
    };
    QJsonObject asked = args;
    if (!image.empty())
        asked.insert(QStringLiteral("image"), show(image));
    if (!examples.isEmpty()) {
        QJsonArray keys;
        const uchar *last = nullptr;
        QString lastKey;
        for (const cv::Mat &one : examples) {
            // Several examples are often on one image, which is not looked through again.
            if (one.data != last)
                lastKey = show(one);
            last = one.data;
            keys.append(lastKey);
        }
        asked.insert(QStringLiteral("examples"), keys);
    }

    const qint64 turn = ++m_turn;
    QElapsedTimer waiting;
    int loads = 0;
    for (int tries = 0; tries < 40; ++tries) {
        QJsonArray images;
        QVector<QByteArray> parts;
        if (!file.isEmpty())
            images.append(file);
        for (Shown &one : shown) {
            QJsonObject about{{"key", one.key}};
            if (one.send) {
                QString kind;
                parts.append(RemoteImages::packed(one.image, one.exact, &kind));
                about.insert(QStringLiteral("kind"), kind);
            }
            images.append(about);
        }
        const RemoteAnswer answer = link->call({{"op", "model.run"}, {"object", m_object}, {"what", what}, {"args", asked}, {"images", images}, {"turn", turn}}, parts, 900000);
        if (answer.ok) {
            QMutexLocker lock(&s_mutex);
            QSet<QString> &sent = s_sent[m_computer];
            if (sent.size() > 100000)
                sent.clear();
            for (const Shown &one : std::as_const(shown))
                sent.insert(one.key);
            m_provider = executionProviderFromString(answer.data[QStringLiteral("provider")].toString());
            return answer;
        }
        const QString key = answer.data[QStringLiteral("key")].toString();
        if (answer.code == QLatin1String("image") || answer.code == QLatin1String("pixels")) {
            for (Shown &one : shown) {
                if (one.key != key)
                    continue;
                one.exact = one.exact || answer.code == QLatin1String("pixels");
                one.send = true;
            }
            continue;
        }
        if (answer.code == QLatin1String("unknown") && loads++ < 3) {
            if (!loadThere(error))
                return std::nullopt;
            if (m_restore && !m_restoring) {
                m_restoring = true;
                const bool back = m_restore(error);
                m_restoring = false;
                if (!back)
                    return std::nullopt;
            }
            continue;
        }
        if (answer.code == QLatin1String("gone")) {
            // The line is gone, not the helper. A laptop that wakes up needs some seconds.
            // One that has never been there is not waited for, nor one that the user has
            // turned away from.
            if (!waiting.isValid())
                waiting.start();
            if (waiting.elapsed() < s_patienceMs && !link->about().isEmpty() && WorkPlace::computerId() == m_computer) {
                QThread::msleep(700);
                continue;
            }
        }
        *error = answer.error;
        return std::nullopt;
    }
    *error = tr("%1 did not take the image.").arg(link->computer().name);
    return std::nullopt;
}

void RemoteModel::sendAhead(const cv::Mat &image)
{
    RemoteLink *link = WorkPlace::link();
    if (!link || link->state() != RemoteLink::State::Ready || image.empty())
        return;
    const QString computer = WorkPlace::computerId();
    const QString key = RemoteImages::fingerprint(image);
    {
        QMutexLocker lock(&s_mutex);
        if (s_sent.value(computer).contains(key))
            return;
        s_sent[computer].insert(key);
    }
    QString kind;
    const QByteArray bytes = RemoteImages::packed(image, false, &kind);
    link->tell({{"op", "image"}, {"key", key}, {"kind", kind}}, {bytes});
}
