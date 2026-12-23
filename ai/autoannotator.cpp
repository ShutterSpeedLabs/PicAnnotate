#include "autoannotator.h"

#include "modelmanager.h"
#include "predictionstore.h"

#include "../core/project.h"
#include "../trackers/cvimageconvert.h"

#include <QThread>

#include <algorithm>

void DetectionWorker::configure(const ModelSpec &spec, const QString &modelPath,
                                const QStringList &classNames, int provider, const SamSegmenter::Config &outlines)
{
    QString error;
    m_detector = Detector::forModel(spec);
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
        detections = m_detector->detect(image, options, &error);
    if (m_outliner.isReady() && error.isEmpty()
        && std::any_of(detections.cbegin(), detections.cend(), [](const Detection &d) { return !d.hasPolygon(); })
        && m_outliner.setImage(image, &error)) {
        for (Detection &one : detections) {
            if (one.hasPolygon())
                continue;
            // Where SAM finds no good outline the box stays.
            QString why;
            if (const auto outline = m_outliner.outlineOf(one.box, &why))
                one.polygon = outline->polygon;
        }
    }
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
    if (task != ModelTask::Detection && task != ModelTask::Segmentation && task != ModelTask::TextDetection)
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
    if (m_task == ModelTask::TextDetection)
        parts << m_options.phrases.join(QStringLiteral(", "));
    return parts.join(QStringLiteral(" | "));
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
        const QImage frame = m_project->frameAt(frameIndex);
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
        QMetaObject::invokeMethod(m_worker, "detect", Qt::QueuedConnection,
                                  Q_ARG(quint64, m_inFlight.last()), Q_ARG(int, frameIndex),
                                  Q_ARG(cv::Mat, qImageToBgrMat(frame)), Q_ARG(DetectorOptions, m_options));
    }
    if (m_inFlight.isEmpty()) {
        stop(QString());
        return;
    }
    if (m_sent < m_queue.size())
        m_project->frameCache().prefetch(m_queue.mid(m_sent, 2));
}

void AutoAnnotator::onDetected(quint64 requestId, int frameIndex,
                               const QVector<Detection> &detections, const QString &error)
{
    if (!m_running || m_inFlight.isEmpty() || requestId != m_inFlight.first())
        return;
    m_inFlight.removeFirst();

    if (!error.isEmpty()) {
        stop(error);
        return;
    }

    QVector<Prediction> predictions;
    predictions.reserve(detections.size());
    for (const Detection &detection : detections) {
        Prediction prediction;
        prediction.box = detection.box;
        prediction.score = detection.score;
        prediction.modelClassIndex = detection.classIndex;
        prediction.modelClassName = detection.className;
        prediction.modelId = m_activeModelId;

        if (detection.hasPolygon() && !m_dropOutlines) {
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
    const int processed = m_done;
    const int detections = m_detectionCount;
    m_queue.clear();
    m_inFlight.clear();   // whatever the worker still returns is dropped

    emit finished(processed, detections, error);
}
