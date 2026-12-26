#include "samcontroller.h"

#include "modelmanager.h"

#include "../core/project.h"
#include "../trackers/cvimageconvert.h"

#include <QThread>

void SamWorker::configure(const SamSegmenter::Config &config)
{
    QString error;
    const bool ok = m_segmenter.load(config, &error);
    emit configured(ok, error, static_cast<int>(m_segmenter.activeProvider()));
}

void SamWorker::encode(quint64 encodeId, const cv::Mat &image)
{
    QString error;
    const bool ok = m_segmenter.setImage(image, &error);
    // The encoder may have left the graphics card for the CPU on its first run (see
    // OnnxSession::run()), so say where it ran.
    emit encoded(encodeId, ok, error, static_cast<int>(m_segmenter.activeProvider()));
}

void SamWorker::decode(quint64 requestId, const SamSegmenter::Prompt &prompt,
                       double polygonEpsilon)
{
    QString error;
    const std::optional<SamSegmenter::Result> result =
        m_segmenter.segment(prompt, polygonEpsilon, &error);

    if (!result) {
        emit decoded(requestId, false, {}, QRectF(), 0.0f, error);
        return;
    }
    emit decoded(requestId, true, result->polygon, result->box, result->score, QString());
}

void SamWorker::release()
{
    m_segmenter.unload();
}

SamController::SamController(Project *project, QObject *parent)
    : QObject(parent)
    , m_project(project)
{
    qRegisterMetaType<cv::Mat>("cv::Mat");
    qRegisterMetaType<SamSegmenter::Prompt>("SamSegmenter::Prompt");
    qRegisterMetaType<SamSegmenter::Config>("SamSegmenter::Config");

    // A different model or provider picked in the Model Manager applies at
    // once, not after a restart.
    ModelManager &manager = ModelManager::instance();
    connect(&manager, &ModelManager::selectionChanged, this, [this](ModelTask task) {
        if (task == ModelTask::SamEncoder || task == ModelTask::SamDecoder)
            reloadModels();
    });
    connect(&manager, &ModelManager::preferredProviderChanged, this,
            &SamController::reloadModels);
    connect(&manager, &ModelManager::availabilityChanged, this, [this](const QString &id) {
        if (m_configured && (id == m_config.encoderId || id == m_config.decoderId))
            reloadModels();
    });
    qRegisterMetaType<QVector<QPointF>>("QVector<QPointF>");
}

SamController::~SamController()
{
    if (m_thread) {
        m_thread->quit();
        // An encode can take a few seconds on a big ViT-B model, so give it
        // room before resorting to terminate().
        if (!m_thread->wait(10000))
            m_thread->terminate();
    }
}

void SamController::ensureWorker()
{
    if (m_worker)
        return;

    m_thread = new QThread(this);
    m_worker = new SamWorker;
    m_worker->moveToThread(m_thread);

    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &SamWorker::configured, this, &SamController::onConfigured);
    connect(m_worker, &SamWorker::encoded, this, &SamController::onEncoded);
    connect(m_worker, &SamWorker::decoded, this, &SamController::onDecoded);

    m_thread->start();
}

void SamController::setActive(bool active)
{
    if (m_active == active)
        return;

    m_active = active;
    emit activeChanged(active);

    if (!active) {
        clearPrompt();
        emit statusChanged(QString());
        return;
    }

    ensureWorker();

    if (!m_configured) {
        if (!m_configuring)
            startConfigure();
        return;
    }

    requestEncode();
}

void SamController::startConfigure()
{
    SamSegmenter::Config config;
    QString error;
    QString warning;
    if (!SamSegmenter::resolveConfig(&config, &error, &warning)) {
        m_active = false;
        emit activeChanged(false);
        emit statusChanged(QString());
        setBusy();
        emit failed(error);
        return;
    }
    if (!warning.isEmpty())
        emit failed(warning);

    m_config = config;
    m_configuring = true;
    m_reconfigureWanted = false;
    emit statusChanged(tr("Loading SAM models..."));
    setBusy();
    QMetaObject::invokeMethod(m_worker, "configure", Qt::QueuedConnection,
                              Q_ARG(SamSegmenter::Config, config));
}

void SamController::reloadModels()
{
    // Whatever the worker holds was made by the old models.
    m_configured = false;
    m_encodedKey = FrameKey();
    m_encodeInFlight = false;
    m_encodeWanted = false;
    m_encodeId = 0;   // a running encode's result is dropped when it lands
    clearPrompt();

    if (m_configuring) {
        m_reconfigureWanted = true;
        return;
    }
    if (m_active)
        startConfigure();
    else if (m_worker)
        QMetaObject::invokeMethod(m_worker, "release", Qt::QueuedConnection);
    setBusy();
}

void SamController::release()
{
    if (!m_worker || (m_configured && m_activeProvider == ExecutionProvider::Cpu))
        return;
    setActive(false);
    reloadModels();
    // Also those that are being loaded at this moment: the worker takes one thing after the other.
    QMetaObject::invokeMethod(m_worker, "release", Qt::QueuedConnection);
}

void SamController::onConfigured(bool ok, const QString &error, int provider)
{
    m_configuring = false;
    m_configured = ok;
    m_activeProvider = static_cast<ExecutionProvider>(provider);

    if (m_reconfigureWanted) {
        // Loaded models the user has since replaced; load the new ones.
        m_configured = false;
        if (m_active)
            startConfigure();
        else
            setBusy();
        return;
    }

    if (!ok) {
        m_active = false;
        emit activeChanged(false);
        emit statusChanged(QString());
        setBusy();
        emit failed(error);
        return;
    }

    if (m_active)
        requestEncode();
    else
        setBusy();
}

SamController::FrameKey SamController::currentKey() const
{
    FrameKey key;
    key.generation = m_generation;
    key.frame = m_project->hasSource() ? m_project->currentIndex() : -1;
    return key;
}

void SamController::requestEncode()
{
    if (!m_active || !m_configured || !m_project->hasSource())
        return;

    const FrameKey key = currentKey();
    if (!key.isValid())
        return;

    // Already have it.
    if (key == m_encodedKey && !m_encodeInFlight) {
        setBusy();
        return;
    }

    if (m_encodeInFlight) {
        // Never queue a second encode behind the first: by the time it ran the
        // playhead would have moved on again. Remember that the current frame
        // is wanted and decide what to encode when the running one lands.
        m_encodeWanted = key != m_encodingKey;
        return;
    }

    const QImage frame = m_project->currentFrame();
    if (frame.isNull()) {
        emit statusChanged(tr("This frame could not be decoded."));
        return;
    }

    m_encodeInFlight = true;
    m_encodeWanted = false;
    m_encodingKey = key;
    m_encodeId = m_nextEncodeId++;
    setBusy();
    emit statusChanged(tr("Encoding frame %1...").arg(key.frame + 1));

    QMetaObject::invokeMethod(m_worker, "encode", Qt::QueuedConnection,
                              Q_ARG(quint64, m_encodeId), Q_ARG(cv::Mat, qImageToBgrMat(frame)));
}

void SamController::onEncoded(quint64 encodeId, bool ok, const QString &error, int provider)
{
    if (encodeId != m_encodeId)
        return;

    m_activeProvider = static_cast<ExecutionProvider>(provider);

    m_encodeInFlight = false;
    const FrameKey encoded = m_encodingKey;
    m_encodingKey = FrameKey();

    // Whatever the worker holds now is this frame's embedding, or nothing.
    m_encodedKey = ok ? encoded : FrameKey();

    // The playhead moved (or a new source opened) while it ran: encode what is
    // on screen now instead.
    if (m_active && (m_encodeWanted || currentKey() != encoded)) {
        m_encodeWanted = false;
        requestEncode();
        return;
    }

    if (!ok) {
        setBusy();
        emit statusChanged(QString());
        emit failed(error);
        return;
    }

    setBusy();
    // Say where it runs: a silent CPU fallback looks like a slow GPU.
    QString where = executionProviderDisplayName(m_activeProvider);
    if (m_activeProvider != m_config.provider) {
        where = tr("%1 (%2 is not available)")
                    .arg(where, executionProviderDisplayName(m_config.provider));
    }
    emit statusChanged(tr("Ready on %1 — click to segment, Shift+click to exclude, Enter to "
                          "accept.")
                           .arg(where));

    // A prompt set while the encode was in flight is now runnable.
    if (!m_prompt.isEmpty())
        dispatchPrompt();
}

bool SamController::acceptsPrompts() const
{
    // An encode in flight will replace the worker's embedding before any decode
    // queued behind it runs, so prompts wait for it.
    return m_active && m_configured && !m_encodeInFlight && m_encodedKey.isValid()
           && m_encodedKey == currentKey();
}

void SamController::setPrompt(const SamSegmenter::Prompt &prompt)
{
    m_prompt = prompt;

    if (prompt.isEmpty()) {
        clearPrompt();
        return;
    }

    if (!acceptsPrompts()) {
        // Not encoded yet. onEncoded() picks the prompt back up.
        return;
    }

    dispatchPrompt();
}

void SamController::dispatchPrompt()
{
    if (m_decodeInFlight) {
        // Coalesce rather than queue: by the time a backlog drained, every
        // entry but the last would already be stale.
        m_queuedPrompt = m_prompt;
        return;
    }

    m_decodeInFlight = true;
    m_latestRequestId = m_nextRequestId++;
    setBusy();

    QMetaObject::invokeMethod(m_worker, "decode", Qt::QueuedConnection,
                              Q_ARG(quint64, m_latestRequestId),
                              Q_ARG(SamSegmenter::Prompt, m_prompt),
                              Q_ARG(double, m_polygonEpsilon));
}

void SamController::onDecoded(quint64 requestId, bool ok, const QVector<QPointF> &polygon,
                              const QRectF &box, float score, const QString &error)
{
    Q_UNUSED(box);
    m_decodeInFlight = false;

    // Ignore a result the user has already superseded.
    const bool stale = requestId != m_latestRequestId;

    if (m_queuedPrompt) {
        const SamSegmenter::Prompt queued = *m_queuedPrompt;
        m_queuedPrompt.reset();
        m_prompt = queued;
        dispatchPrompt();
        return;
    }

    setBusy();

    if (stale)
        return;

    if (!ok) {
        m_previewPolygon.clear();
        m_previewScore = 0.0f;
        emit previewCleared();
        if (!error.isEmpty())
            emit statusChanged(error);
        return;
    }

    m_previewPolygon = polygon;
    m_previewScore = score;
    emit previewChanged(polygon, score);
    emit statusChanged(tr("Mask score %1 — Enter to accept, Esc to clear.")
                           .arg(static_cast<double>(score), 0, 'f', 2));
}

void SamController::clearPrompt()
{
    m_prompt = SamSegmenter::Prompt();
    m_queuedPrompt.reset();
    // Bump the id so an in-flight decode's result is discarded when it lands.
    m_latestRequestId = m_nextRequestId++;

    if (!m_previewPolygon.isEmpty()) {
        m_previewPolygon.clear();
        m_previewScore = 0.0f;
        emit previewCleared();
    }
}

void SamController::onCurrentFrameChanged()
{
    if (!m_active)
        return;

    clearPrompt();
    requestEncode();
}

void SamController::onSourceChanged()
{
    ++m_generation;
    m_encodedKey = FrameKey();
    m_encodeWanted = m_encodeInFlight;
    clearPrompt();
}

void SamController::setPolygonEpsilon(double epsilon)
{
    m_polygonEpsilon = qBound(0.0005, epsilon, 0.05);
}

void SamController::setBusy()
{
    const bool busy = isBusy();
    if (busy == m_lastBusy)
        return;
    m_lastBusy = busy;
    emit busyChanged(busy);
}
