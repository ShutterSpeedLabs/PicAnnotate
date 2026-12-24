#include "followrun.h"

#include "gputrials.h"
#include "labelmistakes.h"
#include "modelmanager.h"

#include "../core/annotationcontroller.h"
#include "../core/project.h"
#include "../trackers/cvimageconvert.h"
#include "../trackers/detectionlinker.h"

#include "../remote/workplace.h"

#include <QJsonObject>
#include <QDateTime>
#include <QSettings>
#include <QThread>

#include <algorithm>
#include <cmath>

void FollowWorker::configure(const SamVideo::Config &config)
{
    QString error;
    const bool ok = m_sam.load(config, &error);
    emit configured(ok, error);
}

void FollowWorker::begin(int frames)
{
    m_sam.begin(frames);
}

void FollowWorker::look(quint64 requestId, int frame, const cv::Mat &image, const QVector<FollowStart> &starts)
{
    QString error;
    QVector<SamVideo::Outcome> outcomes;
    if (m_sam.look(image, &error)) {
        const int count = starts.isEmpty() ? m_sam.objects() : int(starts.size());
        for (int i = 0; i < count && error.isEmpty(); ++i) {
            SamVideo::Outcome outcome;
            if (starts.isEmpty())
                m_sam.follow(i, &outcome, &error);
            else
                m_sam.add(starts.at(i).box, starts.at(i).outline, &outcome, &error);
            outcomes.append(outcome);
        }
    }
    emit looked(requestId, frame, outcomes, error);
}

void FollowWorker::release()
{
    m_sam.unload();
}

FollowRun::FollowRun(Project *project, AnnotationController *annotations, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_annotations(annotations)
{
    qRegisterMetaType<cv::Mat>("cv::Mat");
    qRegisterMetaType<SamVideo::Config>("SamVideo::Config");
    qRegisterMetaType<QVector<FollowStart>>("QVector<FollowStart>");
    qRegisterMetaType<QVector<SamVideo::Outcome>>("QVector<SamVideo::Outcome>");
}

FollowRun::~FollowRun()
{
    if (m_thread) {
        m_thread->quit();
        if (!m_thread->wait(30000))
            m_thread->terminate();
    }
}

bool FollowRun::canFollow(const AnnoShape &shape)
{
    return (shape.type() == ShapeType::Rect || shape.type() == ShapeType::Polygon) && shape.boundingRect().width() >= 2.0
           && shape.boundingRect().height() >= 2.0;
}

// Where the time that a frame took is kept: each computer has its own.
static QString measuredKey(const QString &modelId)
{
    const QString place = WorkPlace::isAway() ? QLatin1Char('-') + WorkPlace::computerId() : QString();
    const bool onCard = ModelManager::instance().preferredProvider() != ExecutionProvider::Cpu;
    return QStringLiteral("ai/followMs/%1%2%3").arg(modelId, onCard ? QStringLiteral("-card") : QString(), place);
}

double FollowRun::usualMs(const QString &modelId)
{
    const ExecutionProvider provider = ModelManager::instance().preferredProvider();
    const bool onCard = provider != ExecutionProvider::Cpu;
    const double measured = QSettings().value(measuredKey(modelId)).toDouble();
    if (measured > 0.0)
        return measured;
    const double onProcessor = modelId.startsWith(QLatin1String("sam3")) ? 60000.0 : modelId.startsWith(QLatin1String("sam2")) ? 5000.0 : 1300.0;
    // As much faster as the card was with the models that it was tried with: between a
    // laptop's and a workstation's lies a factor of thirty.
    if (WorkPlace::isAway())
        return onProcessor * std::clamp(WorkPlace::about()[QStringLiteral("card_share")].toDouble(1.0), 0.01, 1.0);
    const GpuTrial trial = onCard ? GpuTrials::result(provider) : GpuTrial();
    return trial.cardMs > 0.0 && trial.processorMs > 0.0 ? onProcessor * std::min(1.0, trial.cardMs / trial.processorMs) : onProcessor;
}

void FollowRun::ensureWorker()
{
    if (m_worker)
        return;
    m_thread = new QThread(this);
    m_worker = new FollowWorker;
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &FollowWorker::configured, this, [this](bool ok, const QString &error) {
        if (!ok) {
            m_loadedKey.clear();
            stop(error);
        } else {
            m_startedAt = QDateTime::currentMSecsSinceEpoch();
            sendFrames();
        }
    });
    connect(m_worker, &FollowWorker::looked, this, &FollowRun::onLooked);
    m_thread->start();
}

bool FollowRun::start(const Settings &settings, QString *error)
{
    if (m_running) {
        *error = tr("A model run is already in progress.");
        return false;
    }
    const int frames = m_project->frameCount();
    if (settings.from < 0 || settings.from >= frames || settings.to < 0 || settings.to >= frames || settings.from == settings.to) {
        *error = tr("There is no other frame to follow to.");
        return false;
    }
    m_objects.clear();
    QVector<FollowStart> starts;
    for (const AnnoShape &shape : std::as_const(*m_project).resolvedShapes(settings.from)) {
        if (!settings.shapes.contains(LabelMistakes::refOf(shape)) || !canFollow(shape))
            continue;
        m_objects.append({shape, {}});
        // Outside of the image SAM sees nothing.
        const QRectF image(QPointF(0, 0), QSizeF(m_project->frameSize(settings.from)));
        starts.append({shape.boundingRect() & image, shape.type() == ShapeType::Polygon ? shape.points() : QVector<QPointF>()});
        if (starts.last().box.isEmpty()) {
            starts.removeLast();
            m_objects.removeLast();
        }
    }
    if (m_objects.isEmpty()) {
        *error = tr("Select a box or an outline to follow first.");
        return false;
    }
    SamVideo::Config config;
    if (!SamVideo::resolveConfig(&config, error))
        return false;

    m_settings = settings;
    m_modelId = config.modelId;
    m_queue.clear();
    const int step = settings.to > settings.from ? 1 : -1;
    for (int frame = settings.from; frame != settings.to + step; frame += step)
        m_queue.append(frame);
    m_sent = 0;
    m_done = 0;
    m_inFlight.clear();
    m_cancelled = false;
    m_running = true;
    ensureWorker();
    emit started(int(m_queue.size()));

    QMetaObject::invokeMethod(m_worker, "begin", Qt::QueuedConnection, Q_ARG(int, int(m_queue.size())));
    // The first image goes along before anything else is asked.
    const QString key = config.key();
    if (key == m_loadedKey) {
        m_startedAt = QDateTime::currentMSecsSinceEpoch();
        QMetaObject::invokeMethod(this, [this] { sendFrames(); }, Qt::QueuedConnection);
        return true;
    }
    m_loadedKey = key;
    QMetaObject::invokeMethod(m_worker, "configure", Qt::QueuedConnection, Q_ARG(SamVideo::Config, config));
    QMetaObject::invokeMethod(m_worker, "begin", Qt::QueuedConnection, Q_ARG(int, int(m_queue.size())));
    return true;
}

void FollowRun::sendFrames()
{
    if (!m_running)
        return;
    if (m_cancelled) {
        stop(QString());
        return;
    }
    constexpr int kWithWorker = 2;
    while (m_inFlight.size() < kWithWorker && m_sent < m_queue.size()) {
        const int frame = m_queue.at(m_sent);
        const QImage image = m_project->frameAt(frame);
        if (image.isNull()) {
            // What comes after a gap in the pictures can still be the same object, but
            // without the first frame there is nothing to follow.
            if (m_sent == 0) {
                stop(tr("The frame could not be decoded."));
                return;
            }
            ++m_sent;
            ++m_done;
            continue;
        }
        QVector<FollowStart> starts;
        if (m_sent == 0) {
            const QRectF bounds(QPointF(0, 0), QSizeF(image.size()));
            for (const Object &object : std::as_const(m_objects))
                starts.append({object.shape.boundingRect() & bounds,
                               object.shape.type() == ShapeType::Polygon ? object.shape.points() : QVector<QPointF>()});
        }
        ++m_sent;
        m_inFlight.append(m_nextRequestId++);
        QMetaObject::invokeMethod(m_worker, "look", Qt::QueuedConnection, Q_ARG(quint64, m_inFlight.last()), Q_ARG(int, frame),
                                  Q_ARG(cv::Mat, qImageToBgrMat(image)), Q_ARG(QVector<FollowStart>, starts));
    }
    if (m_inFlight.isEmpty()) {
        stop(QString());
        return;
    }
    if (m_sent < m_queue.size())
        m_project->frameCache().prefetch(m_queue.mid(m_sent, 2));
}

void FollowRun::onLooked(quint64 requestId, int frame, const QVector<SamVideo::Outcome> &outcomes, const QString &error)
{
    if (!m_running || m_inFlight.isEmpty() || requestId != m_inFlight.first())
        return;
    m_inFlight.removeFirst();
    if (!error.isEmpty() || outcomes.size() != m_objects.size()) {
        stop(error.isEmpty() ? tr("The model gave no answer.") : error);
        return;
    }
    int visible = 0;
    for (int i = 0; i < outcomes.size(); ++i) {
        m_objects[i].outcomes.insert(frame, outcomes.at(i));
        visible += outcomes.at(i).visible ? 1 : 0;
    }
    ++m_done;
    emit progress(m_done, int(m_queue.size()), visible);
    sendFrames();
}

void FollowRun::cancel()
{
    m_cancelled = true;
}

void FollowRun::abort()
{
    if (!m_running)
        return;
    m_objects.clear();   // they belong to another source now
    stop(tr("Stopped: a different source was opened."));
}

void FollowRun::release()
{
    if (m_running || !m_worker)
        return;
    m_loadedKey.clear();
    QMetaObject::invokeMethod(m_worker, "release", Qt::QueuedConnection);
}

void FollowRun::stop(const QString &error)
{
    if (!m_running)
        return;
    m_running = false;
    m_inFlight.clear();
    m_queue.clear();
    if (m_done >= 4 && m_startedAt > 0) {
        const double each = double(QDateTime::currentMSecsSinceEpoch() - m_startedAt) / m_done / (0.5 + 0.5 * std::max(1, int(m_objects.size())));
        QSettings().setValue(measuredKey(m_modelId), std::round(each));
    }
    const int objects = m_done > 1 ? apply() : 0;
    m_objects.clear();
    emit finished(objects, m_done, error);
}

int FollowRun::apply()
{
    const ProjectAnnotationState before = m_project->annotationState();
    int followed = 0;
    for (const Object &object : std::as_const(m_objects)) {
        const LabelClass *label = std::as_const(*m_project).labelSchema().findClass(object.shape.labelId());
        const AnnoTrack *existing = object.shape.trackId() >= 0 ? std::as_const(*m_project).tracks().track(object.shape.trackId()) : nullptr;
        if (object.shape.trackId() >= 0 && !existing)
            continue;
        const bool outlines = existing ? existing->type() == ShapeType::Polygon
                                       : m_settings.outlines && (!label || label->allows(ShapeType::Polygon));
        const auto shapeAt = [&](int frame) {
            const SamVideo::Outcome &outcome = object.outcomes[frame];
            AnnoShape shape;
            if (frame == m_settings.from && (object.shape.type() == ShapeType::Polygon) == outlines)
                return object.shape;   // as it was drawn
            if (outlines)
                shape = AnnoShape::makePolygon(outcome.outline, object.shape.labelId());
            else
                shape = AnnoShape::makeRect(outcome.box, object.shape.labelId());
            shape.setAttributes(object.shape.attributes());
            shape.setText(object.shape.text());
            shape.setSource(ShapeSource::Tracked);
            shape.setAttribute(QLatin1String(kConfidenceAttribute), std::round(double(outcome.sure) * 1000.0) / 1000.0);
            return shape;
        };
        // By time, whichever way it was followed. The first frame has to be there: SAM may
        // see nothing in a box that a person drew, and the box counts.
        QMap<int, bool> seen;
        for (auto it = object.outcomes.constBegin(); it != object.outcomes.constEnd(); ++it)
            seen.insert(it.key(), it.value().visible);
        if (seen.isEmpty() || (!seen.value(m_settings.from) && (object.shape.type() == ShapeType::Polygon) != outlines))
            continue;
        seen[m_settings.from] = true;
        if (std::count(seen.cbegin(), seen.cend(), true) < 2)
            continue;   // lost at once

        AnnoTrack *track = nullptr;
        if (existing) {
            track = m_project->tracks().track(object.shape.trackId());
            for (int frame : track->keyframeFrames()) {
                if (frame != m_settings.from && seen.contains(frame))
                    track->removeKeyframe(frame);
            }
        } else {
            FrameAnnotations &frame = m_project->annotationsAt(m_settings.from);
            const int index = frame.indexOfShapeId(object.shape.id());
            if (index < 0)
                continue;
            frame.removeShapeAt(index);
            track = m_project->tracks().track(m_project->tracks().createTrack(object.shape.labelId(), outlines ? ShapeType::Polygon : ShapeType::Rect));
        }
        const auto put = [&](int frame, bool gone, int shapeOf) {
            AnnoShape shape = shapeAt(shapeOf);
            shape.setTrackId(track->id());
            track->setKeyframe(frame, shape, gone);
        };
        if (outlines) {
            int last = -1;
            for (auto it = seen.constBegin(); it != seen.constEnd(); ++it) {
                if (it.value()) {
                    put(it.key(), false, it.key());
                    last = it.key();
                } else if (last >= 0 && last == it.key() - 1 && (std::any_of(std::next(it), seen.constEnd(), [](bool v) { return v; })
                                                                 || track->keyframeAfter(it.key()) >= 0)) {
                    put(it.key(), true, last);   // hidden, until the next keyframe
                }
            }
        } else {
            DetectionLinker::Object path;
            for (auto it = seen.constBegin(); it != seen.constEnd(); ++it) {
                if (it.value())
                    path.steps.append({it.key(), shapeAt(it.key()).boundingRect(), object.outcomes[it.key()].sure});
            }
            const QRectF image(QPointF(0, 0), QSizeF(m_project->frameSize(m_settings.from)));
            for (const DetectionLinker::Keyframe &key : DetectionLinker::keyframes(path, m_settings.tolerance, 2)) {
                const int shapeOf = object.outcomes.contains(key.frame) && seen.value(key.frame) ? key.frame : path.steps.first().frame;
                AnnoShape shape = shapeAt(shapeOf);
                if (key.frame != m_settings.from || shape.type() != ShapeType::Rect)
                    shape.setRect(key.rect & image);
                shape.setTrackId(track->id());
                track->setKeyframe(key.frame, shape, key.gone);
            }
            if (!track->hasKeyframeAt(m_settings.from))
                put(m_settings.from, false, m_settings.from);
        }
        ++followed;
    }
    if (followed > 0) {
        m_annotations->recordProjectStateChange(before, m_project->annotationState(), tr("Follow %n object(s)", nullptr, followed));
        m_annotations->notifyFrameChanged(m_settings.from);
        m_annotations->notifyTracksChanged();
    }
    return followed;
}
