#include "imageindex.h"

#include "modelmanager.h"
#include "patientframes.h"

#include "../core/project.h"
#include "../trackers/cvimageconvert.h"

#include "../remote/remotemodel.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFloat16>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace {

constexpr quint32 kMagic = 0x50414958;   // "PAIX"
constexpr quint32 kVersion = 1;

float product(const float *a, const float *b, int length)
{
    float sum = 0.0f;
    for (int i = 0; i < length; ++i)
        sum += a[i] * b[i];
    return sum;
}

} // namespace

void ImageIndex::clear()
{
    m_length = 0;
    m_frames.clear();
    m_rowOf.clear();
    m_stamps.clear();
    m_values.clear();
}

void ImageIndex::set(int frame, const QVector<float> &vector, const QString &stamp)
{
    if (vector.isEmpty() || (m_length > 0 && vector.size() != m_length))
        return;
    m_length = int(vector.size());
    int at = m_rowOf.value(frame, -1);
    if (at < 0) {
        at = int(m_frames.size());
        m_rowOf.insert(frame, at);
        m_frames.append(frame);
        m_stamps.append(QString());
        m_values.resize(m_values.size() + size_t(m_length));
    }
    m_stamps[at] = stamp;
    std::copy(vector.cbegin(), vector.cend(), m_values.begin() + std::ptrdiff_t(at) * m_length);
}

bool ImageIndex::isCurrent(int frame, const QString &stamp) const
{
    const int at = m_rowOf.value(frame, -1);
    return at >= 0 && m_stamps.at(at) == stamp;
}

QVector<float> ImageIndex::vectorOf(int frame) const
{
    const int at = m_rowOf.value(frame, -1);
    return at < 0 ? QVector<float>() : QVector<float>(row(at), row(at) + m_length);
}

QVector<ImageIndex::Match> ImageIndex::like(const QVector<float> &vector, int count, const QSet<int> &without) const
{
    QVector<Match> all;
    if (vector.size() != m_length)
        return all;
    all.reserve(size());
    for (int i = 0; i < size(); ++i) {
        if (!without.contains(m_frames.at(i)))
            all.append({m_frames.at(i), product(row(i), vector.constData(), m_length)});
    }
    const auto wanted = std::min(qsizetype(std::max(0, count)), all.size());
    std::partial_sort(all.begin(), all.begin() + wanted, all.end(), [](const Match &a, const Match &b) {
        return a.likeness != b.likeness ? a.likeness > b.likeness : a.frame < b.frame;
    });
    all.resize(wanted);
    return all;
}

QList<int> ImageIndex::mostDifferent(int count, const QSet<int> &known) const
{
    QList<int> chosen;
    if (isEmpty())
        return chosen;
    // For each image how close the closest one is that is known or chosen already.
    std::vector<float> closest(size_t(size()), -std::numeric_limits<float>::infinity());
    const auto take = [&](int index) {
        for (int i = 0; i < size(); ++i)
            closest[size_t(i)] = std::max(closest[size_t(i)], product(row(i), row(index), m_length));
    };
    QList<int> knownRows;
    for (int i = 0; i < size(); ++i) {
        if (known.contains(m_frames.at(i)))
            knownRows.append(i);
    }
    // A few hundred say what is there already as well as all of them do.
    constexpr int kMostKnown = 400;
    const int step = std::max(1, int((knownRows.size() + kMostKnown - 1) / kMostKnown));
    for (int i = 0; i < knownRows.size(); i += step)
        take(knownRows.at(i));

    QSet<int> done(knownRows.cbegin(), knownRows.cend());
    if (knownRows.isEmpty()) {
        // To begin with, the most ordinary one: the closest to all others together.
        std::vector<float> middle(size_t(m_length), 0.0f);
        for (int i = 0; i < size(); ++i) {
            for (int k = 0; k < m_length; ++k)
                middle[size_t(k)] += row(i)[k];
        }
        int best = 0;
        float bestLikeness = -std::numeric_limits<float>::infinity();
        for (int i = 0; i < size(); ++i) {
            const float likeness = product(row(i), middle.data(), m_length);
            if (likeness > bestLikeness) {
                bestLikeness = likeness;
                best = i;
            }
        }
        if (count > 0) {
            chosen.append(m_frames.at(best));
            done.insert(best);
            take(best);
        }
    }
    while (chosen.size() < count) {
        int best = -1;
        for (int i = 0; i < size(); ++i) {
            if (!done.contains(i) && (best < 0 || closest[size_t(i)] < closest[size_t(best)]))
                best = i;
        }
        if (best < 0)
            break;
        chosen.append(m_frames.at(best));
        done.insert(best);
        take(best);
    }
    return chosen;
}

bool ImageIndex::save(const QString &path, const QString &model, const std::function<QString(int)> &nameOf) const
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    QDataStream out(&file);
    out.setVersion(QDataStream::Qt_6_0);
    out << kMagic << kVersion << model << qint32(m_length) << qint32(size());
    std::vector<qfloat16> half(static_cast<size_t>(m_length));
    for (int i = 0; i < size(); ++i) {
        qFloatToFloat16(half.data(), row(i), m_length);
        out << nameOf(m_frames.at(i)) << m_stamps.at(i);
        out.writeRawData(reinterpret_cast<const char *>(half.data()), int(half.size() * sizeof(qfloat16)));
    }
    return out.status() == QDataStream::Ok && file.commit();
}

bool ImageIndex::load(const QString &path, const QString &model, const std::function<int(const QString &)> &frameOf)
{
    clear();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    QDataStream in(&file);
    in.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0, version = 0;
    QString madeWith;
    qint32 length = 0, count = 0;
    in >> magic >> version;
    if (magic != kMagic || version != kVersion)
        return false;
    in >> madeWith >> length >> count;
    if (madeWith != model || length < 1 || length > 65536 || count < 0)
        return false;
    std::vector<qfloat16> half(static_cast<size_t>(length));
    QVector<float> vector(length);
    for (int i = 0; i < count && in.status() == QDataStream::Ok; ++i) {
        QString name, stamp;
        in >> name >> stamp;
        const int bytes = int(half.size() * sizeof(qfloat16));
        if (in.readRawData(reinterpret_cast<char *>(half.data()), bytes) != bytes)
            break;
        const int frame = frameOf(name);
        if (frame < 0)
            continue;
        qFloatFromFloat16(vector.data(), half.data(), length);
        set(frame, vector, stamp);
    }
    return true;
}

// ---- the thread that looks -----------------------------------------------------------

void ImageIndexWorker::configure(const ClipClassifier::Config &config)
{
    QString error;
    const bool ok = m_clip.load(config, &error);
    emit configured(ok, error);
}

void ImageIndexWorker::look(quint64 requestId, int frame, const cv::Mat &image)
{
    QString error;
    const std::optional<QVector<float>> vector = m_clip.embedImage(image, &error);
    emit looked(requestId, frame, vector.value_or(QVector<float>()), error);
}

void ImageIndexWorker::lookFile(quint64 requestId, int frame, const QString &path)
{
    QString error;
    const std::optional<QVector<float>> vector = m_clip.embedFile(path, &error);
    emit looked(requestId, frame, vector.value_or(QVector<float>()), error);
}

void ImageIndexWorker::read(quint64 requestId, const QString &words)
{
    QString error;
    const std::optional<QVector<float>> vector = m_clip.embedClassName(words, &error);
    emit wordsRead(requestId, vector.value_or(QVector<float>()), error);
}

void ImageIndexWorker::release()
{
    m_clip.unload();
}

// ---- questions ------------------------------------------------------------------------

SimilarImages::SimilarImages(Project *project, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_frames(new PatientFrames(project, this))
{
    qRegisterMetaType<cv::Mat>("cv::Mat");
    qRegisterMetaType<ClipClassifier::Config>("ClipClassifier::Config");
    qRegisterMetaType<QVector<float>>("QVector<float>");
    qRegisterMetaType<QVector<ImageIndex::Match>>("QVector<ImageIndex::Match>");
}

SimilarImages::~SimilarImages()
{
    if (m_thread) {
        m_thread->quit();
        if (!m_thread->wait(10000))
            m_thread->terminate();
    }
}

void SimilarImages::ensureWorker()
{
    if (m_worker)
        return;
    m_thread = new QThread(this);
    m_worker = new ImageIndexWorker;
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &ImageIndexWorker::configured, this, [this](bool ok, const QString &error) {
        if (!ok) {
            m_loadedKey.clear();
            stop({}, error);
        } else {
            sendNext();
        }
    });
    connect(m_worker, &ImageIndexWorker::looked, this, &SimilarImages::onLooked);
    connect(m_worker, &ImageIndexWorker::wordsRead, this, &SimilarImages::onWordsRead);
    m_thread->start();
}

QList<int> SimilarImages::frames() const
{
    // Neighbours in a video are the same image to CLIP, and there are too many of them.
    const int step = m_project->isVideoSource() ? std::max(1, int(std::lround(m_project->frameRate()))) : 1;
    QList<int> frames;
    for (int frame = 0; frame < m_project->frameCount(); frame += step)
        frames.append(frame);
    return frames;
}

QString SimilarImages::stampOf(int frame) const
{
    if (m_project->isVideoSource())
        return QStringLiteral("frame");
    const QFileInfo file(m_project->framePath(frame));
    return QStringLiteral("%1 %2").arg(file.size()).arg(file.lastModified().toMSecsSinceEpoch());
}

QString SimilarImages::cachePath() const
{
    QString key = QFileInfo(m_project->sourcePath()).absoluteFilePath();
    if (m_project->isVideoSource()) {
        const QFileInfo file(key);
        key += QStringLiteral(" %1 %2").arg(file.size()).arg(file.lastModified().toMSecsSinceEpoch());
    }
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/similar/")
           + QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex()) + QStringLiteral(".index");
}

QString SimilarImages::modelName() const
{
    const ModelManager &manager = ModelManager::instance();
    const QString id = manager.selectedModelId(ModelTask::ClipImage);
    // Not its date: a model that is built in is unpacked anew now and then.
    // One that is on another computer only is the same model, and what it says of an image too.
    const QString path = manager.localPath(id);
    const ModelSpec *spec = manager.registry().model(id);
    return QStringLiteral("%1 %2").arg(id).arg(RemoteModels::isPlaceholder(path) && spec ? spec->downloadBytes : QFileInfo(path).size());
}

void SimilarImages::ensureIndex()
{
    const QString model = modelName();
    const QString path = cachePath();
    if (m_indexOf == path && m_model == model)
        return;
    m_indexOf = path;
    m_model = model;
    m_changed = false;
    QHash<QString, int> frameOf;
    const bool video = m_project->isVideoSource();
    if (!video) {
        for (int frame = 0; frame < m_project->frameCount(); ++frame)
            frameOf.insert(m_project->frameLabel(frame), frame);
    }
    const int count = m_project->frameCount();
    m_index.load(path, model, [&](const QString &name) {
        if (!video)
            return frameOf.value(name, -1);
        const int frame = name.toInt();
        return frame < count ? frame : -1;
    });
}

int SimilarImages::stillToLookAt()
{
    ensureIndex();
    int missing = 0;
    for (int frame : frames())
        missing += m_index.isCurrent(frame, stampOf(frame)) ? 0 : 1;
    return missing;
}

bool SimilarImages::ask(const Question &question, QString *error)
{
    if (m_running) {
        *error = tr("A search is already in progress.");
        return false;
    }
    if (!m_project->hasSource()) {
        *error = tr("Open a source first.");
        return false;
    }
    if (question.kind == Question::Kind::Words && question.words.trimmed().isEmpty()) {
        *error = tr("Write what the images are to show first.");
        return false;
    }
    ClipClassifier::Config config;
    if (!ClipClassifier::resolveConfig(&config, error))
        return false;
    ensureIndex();
    m_objects.clear();
    m_question = question;
    m_queue.clear();
    for (int frame : frames()) {
        if (!m_index.isCurrent(frame, stampOf(frame)))
            m_queue.append(frame);
    }
    // The frame that is shown need not be one of those that take part of a video.
    if (question.kind == Question::Kind::LikeFrame && !m_queue.contains(question.frame)
        && !m_index.isCurrent(question.frame, stampOf(question.frame)))
        m_queue.append(question.frame);
    return begin(error);
}

bool SimilarImages::lookAt(const QVector<Object> &objects, QString *error)
{
    if (m_running) {
        *error = tr("A search is already in progress.");
        return false;
    }
    ClipClassifier::Config config;
    if (!ClipClassifier::resolveConfig(&config, error))
        return false;
    if (objects.isEmpty()) {
        *error = tr("There are no objects yet.");
        return false;
    }
    m_objects = objects;
    m_question = {Question::Kind::LikeFrame, -1, QString(), 0};
    QHash<QString, int> placeOf;
    for (int i = 0; i < objects.size(); ++i)
        placeOf.insert(objects.at(i).name, i);
    m_objectIndex.load(cachePath() + QStringLiteral(".objects"), modelName(), [&](const QString &name) { return placeOf.value(name, -1); });
    m_queue.clear();
    for (int i = 0; i < objects.size(); ++i) {
        if (!m_objectIndex.isCurrent(i, objects.at(i).name))
            m_queue.append(i);
    }
    return begin(error);
}

bool SimilarImages::begin(QString *error)
{
    ClipClassifier::Config config;
    if (!ClipClassifier::resolveConfig(&config, error))
        return false;
    m_sent = 0;
    m_done = 0;
    m_inFlight.clear();
    m_cancelled = false;
    m_running = true;
    m_frames->begin([this] { sendNext(); });
    ensureWorker();
    emit started(int(m_queue.size()));
    if (m_queue.isEmpty() && m_question.kind != Question::Kind::Words) {
        // Nobody expects the answer before the question has returned.
        QMetaObject::invokeMethod(this, [this] { if (m_running) answer(); }, Qt::QueuedConnection);
        return true;
    }
    const QString key = config.key();
    if (key == m_loadedKey) {
        QMetaObject::invokeMethod(this, [this] { if (m_running) sendNext(); }, Qt::QueuedConnection);
        return true;
    }
    m_loadedKey = key;
    QMetaObject::invokeMethod(m_worker, "configure", Qt::QueuedConnection, Q_ARG(ClipClassifier::Config, config));
    return true;
}

QImage SimilarImages::small(const QImage &image)
{
    return image.width() > 640 ? image.scaledToWidth(448, Qt::SmoothTransformation) : image;
}

void SimilarImages::sendNext()
{
    if (!m_running)
        return;
    if (m_cancelled) {
        stop({}, tr("Cancelled."));
        return;
    }
    constexpr int kWithWorker = 2;
    while (m_inFlight.size() < kWithWorker && m_sent < m_queue.size()) {
        const int place = m_queue.at(m_sent);
        const int frame = m_objects.isEmpty() ? place : m_objects.at(place).frame;
        // An image beside the model need not come here first.
        if (const QString path = m_objects.isEmpty() && !m_project->isVideoSource() ? m_project->framePath(frame) : QString(); !path.isEmpty() && RemoteModel::isBeside(path)) {
            ++m_sent;
            m_inFlight.append(m_nextRequestId++);
            QMetaObject::invokeMethod(m_worker, "lookFile", Qt::QueuedConnection, Q_ARG(quint64, m_inFlight.last()), Q_ARG(int, place), Q_ARG(QString, path));
            continue;
        }
        const std::optional<QImage> read = m_frames->read(frame);
        if (!read) {
            // The computer that it is on does not answer; this comes again by itself.
            if (!m_frames->problem().isEmpty())
                stop({}, m_frames->problem());
            return;
        }
        ++m_sent;
        QImage image = *read;
        if (!m_objects.isEmpty() && !image.isNull()) {
            // Squared and with a little around it, as CLIP knows photographs.
            const QRectF box = m_objects.at(place).box;
            const double side = 1.3 * std::max({box.width(), box.height(), 8.0});
            image = image.copy(QRectF(box.center().x() - side / 2, box.center().y() - side / 2, side, side).toAlignedRect().intersected(image.rect()));
        }
        if (image.isNull()) {
            ++m_done;
            continue;
        }
        m_inFlight.append(m_nextRequestId++);
        QMetaObject::invokeMethod(m_worker, "look", Qt::QueuedConnection, Q_ARG(quint64, m_inFlight.last()), Q_ARG(int, place),
                                  Q_ARG(cv::Mat, qImageToBgrMat(small(image))));
    }
    if (!m_inFlight.isEmpty()) {
        if (m_sent < m_queue.size() && m_objects.isEmpty() && !RemoteModel::isBeside(m_project->framePath(m_queue.at(m_sent))))
            m_project->frameCache().prefetch(m_queue.mid(m_sent, 2));
        return;
    }
    if (m_question.kind == Question::Kind::Words) {
        m_inFlight.append(m_nextRequestId++);
        QMetaObject::invokeMethod(m_worker, "read", Qt::QueuedConnection, Q_ARG(quint64, m_inFlight.last()),
                                  Q_ARG(QString, m_question.words.trimmed()));
        return;
    }
    answer();
}

void SimilarImages::onLooked(quint64 requestId, int frame, const QVector<float> &vector, const QString &error)
{
    if (!m_running || m_inFlight.isEmpty() || requestId != m_inFlight.first())
        return;
    m_inFlight.removeFirst();
    if (PatientFrames::isUnreadable(error)) {
        m_frames->leaveOut(m_objects.isEmpty() ? frame : m_objects.at(frame).frame);
        ++m_done;
        emit progress(m_done, int(m_queue.size()));
        sendNext();
        return;
    }
    if (!error.isEmpty()) {
        stop({}, error);
        return;
    }
    if (m_objects.isEmpty())
        m_index.set(frame, vector, stampOf(frame));
    else
        m_objectIndex.set(frame, vector, m_objects.at(frame).name);
    m_changed = true;
    ++m_done;
    // A long look is not lost when the computer goes down.
    if (m_done % 2000 == 0)
        saveIndex();
    emit progress(m_done, int(m_queue.size()));
    sendNext();
}

void SimilarImages::onWordsRead(quint64 requestId, const QVector<float> &vector, const QString &error)
{
    if (!m_running || m_inFlight.isEmpty() || requestId != m_inFlight.first())
        return;
    m_inFlight.removeFirst();
    stop(error.isEmpty() ? m_index.like(vector, m_question.count) : QVector<ImageIndex::Match>(), error);
}

void SimilarImages::answer()
{
    QVector<ImageIndex::Match> matches;
    if (!m_objects.isEmpty()) {
        stop(matches, QString());
        return;
    }
    if (m_question.kind == Question::Kind::LikeFrame) {
        matches = m_index.like(m_index.vectorOf(m_question.frame), m_question.count, {m_question.frame});
    } else {
        QSet<int> labelled;
        for (int frame : m_project->annotatedFrameIndices())
            labelled.insert(frame);
        // Of a video the frame next to a labelled one takes part, and not itself.
        const int step = m_project->isVideoSource() ? std::max(1, int(std::lround(m_project->frameRate()))) : 1;
        QSet<int> known;
        for (int frame : std::as_const(labelled))
            known.insert(frame / step * step);
        for (int frame : m_index.mostDifferent(m_question.count, known))
            matches.append({frame, 0.0f});
    }
    stop(matches, QString());
}

void SimilarImages::release()
{
    if (m_running || !m_worker)
        return;
    m_loadedKey.clear();
    QMetaObject::invokeMethod(m_worker, "release", Qt::QueuedConnection);
}

QString SimilarImages::warning() const
{
    return m_frames->said();
}

void SimilarImages::cancel()
{
    m_cancelled = true;
}

void SimilarImages::abort()
{
    if (!m_objects.isEmpty())
        m_changed = false;   // under the name of the new source it would be wrong
    stop({}, tr("Stopped: a different source was opened."));
    m_objects.clear();
    m_objectIndex.clear();
    m_index.clear();
    m_indexOf.clear();
}

void SimilarImages::saveIndex()
{
    if (!m_changed)
        return;
    if (!m_objects.isEmpty()) {
        m_objectIndex.save(cachePath() + QStringLiteral(".objects"), modelName(), [this](int place) { return m_objects.at(place).name; });
        m_changed = false;
        return;
    }
    const bool video = m_project->isVideoSource();
    m_index.save(m_indexOf, m_model, [&](int frame) { return video ? QString::number(frame) : m_project->frameLabel(frame); });
    m_changed = false;
}

void SimilarImages::stop(const QVector<ImageIndex::Match> &matches, const QString &error)
{
    if (!m_running)
        return;
    m_running = false;
    m_frames->end();
    m_inFlight.clear();
    m_queue.clear();
    // The project may be another one by now, whose names would be written.
    if (!m_objects.isEmpty() || cachePath() == m_indexOf)
        saveIndex();
    emit finished(matches, error);
}
