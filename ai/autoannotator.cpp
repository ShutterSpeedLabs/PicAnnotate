#include "autoannotator.h"

#include "modelmanager.h"
#include "partwise.h"
#include "patientframes.h"
#include "predictionstore.h"

#include "../core/project.h"
#include "../trackers/cvimageconvert.h"
#include "../remote/remotemodel.h"
#include "../remote/workplace.h"

#include <QThreadPool>
#include <QThread>

#include <algorithm>

void DetectionWorker::configure(const ModelSpec &chosen, const QString &modelPath,
                                const QStringList &classNames, int provider, const SamSegmenter::Config &outlines)
{
    QString error;
    ModelSpec spec = chosen;
    if (spec.family.isEmpty())
        spec.family = Detector::familyOf(modelPath);
    m_detector = Detector::forModel(spec);
    m_input = spec.inputSize;
    m_detector->setProvider(static_cast<ExecutionProvider>(provider));
    bool ok = m_detector->load(spec, modelPath, classNames, &error);
    if (outlines.encoderPath.isEmpty())
        m_outliner.unload();
    else
        ok = ok && m_outliner.load(outlines, &error);
    emit configured(ok, error);
}

void DetectionWorker::detect(quint64 requestId, int frameIndex, const cv::Mat &image,
                             const DetectorOptions &options)
{
    QString error;
    QVector<Detection> detections;
    if (m_detector)
        detections = options.inParts ? Partwise::detect(m_detector.get(), m_input, image, options, &error) : m_detector->detect(image, options, &error);
    if (m_detector && !m_detector->warning().isEmpty())
        emit warned(m_detector->warning());
    if (m_outliner.isReady() && error.isEmpty()
        && std::any_of(detections.cbegin(), detections.cend(), [](const Detection &d) { return !d.hasPolygon(); })
        && m_outliner.setImage(image, &error)) {
        for (Detection &one : detections) {
            if (one.hasPolygon() || !one.keypoints.isEmpty() || one.isTurned())
                continue;
            // Where SAM finds no good outline the box stays.
            QString why;
            if (const auto outline = m_outliner.outlineOf(one.box, &why))
                one.polygon = outline->polygon;
        }
    }
    emit detected(requestId, frameIndex, detections, error);
}

void DetectionWorker::detectFile(quint64 requestId, int frameIndex, const QString &path, const DetectorOptions &options)
{
    QString error;
    const QVector<Detection> detections = m_detector ? m_detector->detectFile(path, options, &error) : QVector<Detection>();
    if (m_detector && !m_detector->warning().isEmpty())
        emit warned(m_detector->warning());
    emit detected(requestId, frameIndex, detections, error);
}

void DetectionWorker::release()
{
    m_detector.reset();
    m_outliner.unload();
}

AutoAnnotator::AutoAnnotator(Project *project, PredictionStore *store, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_store(store)
    , m_frames(new PatientFrames(project, this))
{
    // Queued connections copy their arguments through the metatype system, so
    // every type crossing the thread boundary has to be registered first.
    qRegisterMetaType<cv::Mat>("cv::Mat");
    qRegisterMetaType<Detection>("Detection");
    qRegisterMetaType<QVector<Detection>>("QVector<Detection>");
    qRegisterMetaType<DetectorOptions>("DetectorOptions");
    qRegisterMetaType<SamSegmenter::Config>("SamSegmenter::Config");
    qRegisterMetaType<ModelSpec>("ModelSpec");
}

AutoAnnotator::~AutoAnnotator()
{
    if (m_thread) {
        m_thread->quit();
        // It ends after the frame it is on; finding by text on a processor takes some
        // seconds for one.
        if (!m_thread->wait(30000))
            m_thread->terminate();
    }
}

void AutoAnnotator::setTask(ModelTask task)
{
    if (task != ModelTask::Detection && task != ModelTask::Segmentation && task != ModelTask::TextDetection
        && task != ModelTask::ExampleDetection)
        return;
    if (m_task == task)
        return;

    m_task = task;
    // Force a reconfigure: the loaded graph belongs to the other task.
    m_activeModelKey.clear();
}

void AutoAnnotator::ensureWorker()
{
    if (m_worker)
        return;

    m_thread = new QThread(this);
    m_worker = new DetectionWorker;
    m_worker->moveToThread(m_thread);

    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &DetectionWorker::configured, this, &AutoAnnotator::onConfigured);
    connect(m_worker, &DetectionWorker::detected, this, &AutoAnnotator::onDetected);
    connect(m_worker, &DetectionWorker::warned, this, [this](const QString &warning) { m_warning = warning; });

    m_thread->start();
}

bool AutoAnnotator::resolveModel(ModelSpec *spec, QString *path, QStringList *classNames,
                                 QString *error) const
{
    const ModelManager &manager = ModelManager::instance();

    const ModelSpec *selected = manager.selectedModel(m_task);
    if (!selected) {
        if (error) {
            *error = tr("No %1 model is registered. Open the Model Manager to add one.")
                         .arg(modelTaskDisplayName(m_task).toLower());
        }
        return false;
    }

    QString reason;
    if (!manager.isUsable(selected->id, &reason)) {
        if (error)
            *error = reason;
        return false;
    }

    *spec = *selected;
    *path = manager.localPath(selected->id);
    *classNames = manager.registry().classNamesFor(*selected);
    return true;
}

QString AutoAnnotator::runKey() const
{
    QStringList parts{modelTaskToString(m_task), ModelManager::instance().selectedModelId(m_task),
                      QString::number(double(m_options.confidenceThreshold), 'f', 2)};
    if (m_outlines)
        parts << QStringLiteral("outlines");
    if (m_options.inParts)
        parts << QStringLiteral("in parts");
    if (m_task == ModelTask::TextDetection)
        parts << m_options.phrases.join(QStringLiteral(", "));
    if (m_task == ModelTask::ExampleDetection) {
        for (const DetectionExample &one : m_options.examples)
            parts << QStringLiteral("%1%2 %3 %4 %5 %6").arg(one.counter ? QStringLiteral("not ") : QString(), one.className).arg(int(one.box.x()))
                         .arg(int(one.box.y())).arg(int(one.box.width())).arg(int(one.box.height()));
    }
    return parts.join(QStringLiteral(" | "));
}

QString AutoAnnotator::warning() const
{
    const QString left = m_frames->said();
    return m_warning.isEmpty() ? left : left.isEmpty() ? m_warning : m_warning + QLatin1Char(' ') + left;
}

QList<int> AutoAnnotator::unreadFrames() const
{
    QList<int> frames = m_frames->leftOutFrames();
    std::sort(frames.begin(), frames.end());
    return frames;
}

bool AutoAnnotator::runOnFrame(int frameIndex, QString *error)
{
    return runOnFrames({frameIndex}, error);
}

bool AutoAnnotator::runOnFrames(const QList<int> &frames, QString *error)
{
    if (m_running) {
        if (error)
            *error = tr("A model run is already in progress.");
        return false;
    }
    if (frames.isEmpty()) {
        if (error)
            *error = tr("No frames to run on.");
        return false;
    }
    if (!m_project->hasSource()) {
        if (error)
            *error = tr("Open a source first.");
        return false;
    }

    ModelSpec spec;
    QString path;
    QStringList classNames;
    if (m_task == ModelTask::TextDetection && m_options.phrases.isEmpty()) {
        if (error)
            *error = tr("Write what to look for first, such as \"forklift, yellow helmet\".");
        return false;
    }
    if (m_task == ModelTask::ExampleDetection
        && std::none_of(m_options.examples.cbegin(), m_options.examples.cend(), [](const DetectionExample &one) { return !one.counter; })) {
        if (error)
            *error = tr("Show an example first: select an object on the image.");
        return false;
    }
    if (!resolveModel(&spec, &path, &classNames, error))
        return false;
    SamSegmenter::Config outlines;
    // SAM 3 draws them itself.
    const bool own = spec.family == QLatin1String("sam3");
    if (m_outlines && !own && !SamSegmenter::resolveConfig(&outlines, error))
        return false;
    m_dropOutlines = own && !m_outlines;

    ensureWorker();

    m_queue = frames;
    m_runKey = runKey();
    m_sent = 0;
    m_done = 0;
    m_inFlight.clear();
    m_detectionCount = 0;
    m_running = true;
    m_cancelled = false;
    m_warning.clear();
    m_frames->begin([this] { sendFrames(); });

    emit started(m_queue.size());

    const int provider = static_cast<int>(ModelManager::instance().preferredProvider());
    const QString modelKey = QStringList{spec.id, QString::number(provider), ModelManager::fileStamp(path),
                                         classNames.join(QLatin1Char('|')),
                                         m_outlines ? outlines.key() : QString()}
                                 .join(QLatin1Char('\n'));
    if (m_activeModelKey == modelKey) {
        // Already loaded on the worker; go straight to the first frame.
        sendFrames();
        return true;
    }

    m_awaitingConfigure = true;
    m_activeModelId = spec.id;
    m_activeModelKey = modelKey;
    QMetaObject::invokeMethod(m_worker, "configure", Qt::QueuedConnection,
                              Q_ARG(ModelSpec, spec), Q_ARG(QString, path),
                              Q_ARG(QStringList, classNames), Q_ARG(int, provider),
                              Q_ARG(SamSegmenter::Config, outlines));
    return true;
}

void AutoAnnotator::onConfigured(bool ok, const QString &error)
{
    m_awaitingConfigure = false;

    if (!ok) {
        // Do not remember a model that failed to load, or the next run would
        // skip configuring and detect with nothing loaded.
        m_activeModelId.clear();
        m_activeModelKey.clear();
        stop(error);
        return;
    }

    if (m_cancelled) {
        stop(tr("Cancelled."));
        return;
    }

    sendFrames();
}

void AutoAnnotator::sendFrames()
{
    if (m_cancelled) {
        stop(tr("Cancelled."));
        return;
    }
    constexpr int kWithWorker = 2;
    while (m_inFlight.size() < kWithWorker && m_sent < m_queue.size()) {
        const int frameIndex = m_queue.at(m_sent);
        // An image beside the model need not come here first. SAM's outlines need it here.
        if (const QString path = m_project->isVideoSource() ? QString() : m_project->framePath(frameIndex);
            !m_outlines && !m_options.inParts && m_options.examples.isEmpty() && !path.isEmpty() && RemoteModel::isBeside(path)) {
            ++m_sent;
            m_inFlight.append(m_nextRequestId++);
            QMetaObject::invokeMethod(m_worker, "detectFile", Qt::QueuedConnection, Q_ARG(quint64, m_inFlight.last()), Q_ARG(int, frameIndex), Q_ARG(QString, path),
                                      Q_ARG(DetectorOptions, m_options));
            continue;
        }
        const std::optional<QImage> read = m_frames->read(frameIndex);
        if (!read) {
            // The computer that it is on does not answer; this comes again by itself.
            if (!m_frames->problem().isEmpty())
                stop(m_frames->problem());
            return;
        }
        const QImage &frame = *read;
        ++m_sent;
        if (frame.isNull()) {
            // A frame that will not decode is not a reason to abandon the run; skip
            // it and record nothing for it.
            ++m_done;
            emit progress(m_done, int(m_queue.size()), m_detectionCount);
            if (!m_running)
                return;   // whoever listened stopped it
            continue;
        }
        m_inFlight.append(m_nextRequestId++);
        const cv::Mat image = qImageToBgrMat(frame);
        // To another computer it travels while the one before is still being looked at.
        if (m_inFlight.size() > 1 && WorkPlace::isAway())
            QThreadPool::globalInstance()->start([image] { RemoteModel::sendAhead(image); });
        QMetaObject::invokeMethod(m_worker, "detect", Qt::QueuedConnection,
                                  Q_ARG(quint64, m_inFlight.last()), Q_ARG(int, frameIndex),
                                  Q_ARG(cv::Mat, image), Q_ARG(DetectorOptions, m_options));
    }
    if (m_inFlight.isEmpty()) {
        stop(QString());
        return;
    }
    if (m_sent < m_queue.size() && (m_outlines || !RemoteModel::isBeside(m_project->framePath(m_queue.at(m_sent)))))
        m_project->frameCache().prefetch(m_queue.mid(m_sent, m_project->frameCache().goodLead()));
}

void AutoAnnotator::onDetected(quint64 requestId, int frameIndex,
                               const QVector<Detection> &detections, const QString &error)
{
    if (!m_running || m_inFlight.isEmpty() || requestId != m_inFlight.first())
        return;
    m_inFlight.removeFirst();

    if (PatientFrames::isUnreadable(error)) {
        m_frames->leaveOut(frameIndex);
        ++m_done;
        emit progress(m_done, int(m_queue.size()), m_detectionCount);
        if (m_running)
            sendFrames();
        return;
    }
    if (!error.isEmpty()) {
        stop(error);
        return;
    }

    QVector<Prediction> predictions;
    predictions.reserve(detections.size());
    // More of the same is wanted, not what is labelled already; the example itself first
    // of all.
    QVector<QRectF> labelled;
    if (m_task == ModelTask::ExampleDetection) {
        for (const AnnoShape &shape : std::as_const(*m_project).resolvedShapes(frameIndex))
            labelled.append(shape.boundingRect());
    }
    for (const Detection &detection : detections) {
        if (std::any_of(labelled.cbegin(), labelled.cend(), [&detection](const QRectF &box) {
                const QRectF both = box.intersected(detection.box);
                const double shared = both.isEmpty() ? 0.0 : both.width() * both.height();
                return shared > 0.5 * (box.width() * box.height() + detection.box.width() * detection.box.height() - shared);
            }))
            continue;
        Prediction prediction;
        prediction.box = detection.box;
        prediction.score = detection.score;
        prediction.modelClassIndex = detection.classIndex;
        prediction.modelClassName = detection.className;
        prediction.modelId = m_activeModelId;

        if (!detection.keypoints.isEmpty()) {
            prediction.type = ShapeType::Skeleton;
            prediction.points = detection.keypoints;
            for (float sure : detection.keypointScores)
                prediction.visibility.append(int(sure >= 0.5f ? PointVisibility::Visible : sure >= 0.2f ? PointVisibility::Occluded : PointVisibility::NotLabeled));
        } else if (detection.isTurned()) {
            prediction.type = ShapeType::Rect;
            prediction.points = {detection.turned.topLeft(), detection.turned.bottomRight()};
            prediction.rotation = detection.rotation;
        } else if (detection.hasPolygon() && !m_dropOutlines) {
            prediction.type = ShapeType::Polygon;
            prediction.points = detection.polygon;
        } else {
            prediction.type = ShapeType::Rect;
            prediction.points = {detection.box.topLeft(), detection.box.bottomRight()};
        }

        predictions.append(prediction);
    }

    m_store->setFramePredictions(frameIndex, predictions);
    m_store->noteLookedAt(frameIndex, m_runKey);
    m_detectionCount += predictions.size();

    ++m_done;
    emit progress(m_done, int(m_queue.size()), m_detectionCount);
    if (m_running)
        sendFrames();
}

void AutoAnnotator::cancel()
{
    if (!m_running)
        return;

    m_cancelled = true;
    // The frame that is being looked at still comes back; sendFrames() sees the flag
    // and stops there rather than trying to interrupt an inference mid-call.
}

void AutoAnnotator::release()
{
    if (m_running || !m_worker)
        return;
    m_activeModelKey.clear();
    QMetaObject::invokeMethod(m_worker, "release", Qt::QueuedConnection);
}

void AutoAnnotator::abort()
{
    if (!m_running)
        return;

    m_cancelled = true;
    stop(tr("Stopped: a different source was opened."));
}

void AutoAnnotator::stop(const QString &error)
{
    if (!m_running)
        return;

    m_running = false;
    m_awaitingConfigure = false;
    m_frames->end();
    const int processed = m_done - m_frames->leftOut();
    const int detections = m_detectionCount;
    m_queue.clear();
    m_inFlight.clear();   // whatever the worker still returns is dropped

    emit finished(processed, detections, error);
}
