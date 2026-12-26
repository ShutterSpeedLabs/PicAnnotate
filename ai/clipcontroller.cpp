#include "clipcontroller.h"

#include "modelmanager.h"

#include "../core/annotationcontroller.h"
#include "../core/project.h"
#include "../trackers/cvimageconvert.h"

#include <QCryptographicHash>
#include <QThread>

void ClipWorker::configure(const ClipClassifier::Config &config,
                           const QVector<ClipClassifier::Candidate> &candidates)
{
    QString error;
    // Reload when the towers, their files or the provider changed.
    if ((!m_classifier.isReady() || m_classifier.loadedKey() != config.key())
        && !m_classifier.load(config, &error)) {
        emit configured(false, error, static_cast<int>(ExecutionProvider::Cpu));
        return;
    }
    const int provider = static_cast<int>(m_classifier.activeProvider());
    if (!m_classifier.setCandidates(candidates, &error)) {
        emit configured(false, error, provider);
        return;
    }
    emit configured(true, QString(), provider);
}

void ClipWorker::classify(quint64 requestId, const cv::Mat &image, const QVector<QRectF> &boxes,
                          const QVector<int> &shapeIndices)
{
    QVector<ClipAssignment> assignments;
    QString error;

    for (int i = 0; i < boxes.size(); ++i) {
        const QVector<ClipClassifier::Score> scores =
            m_classifier.classifyRegion(image, boxes.at(i), &error);
        if (scores.isEmpty())
            continue;

        ClipAssignment assignment;
        assignment.shapeIndex = shapeIndices.value(i, -1);
        assignment.labelId = scores.first().labelId;
        assignment.className = scores.first().className;
        assignment.probability = scores.first().probability;
        assignment.confidence = scores.first().confidence;
        assignments.append(assignment);
    }

    // A per-region failure is not fatal for the batch; only report an error when
    // nothing at all came back.
    emit classified(requestId, assignments, assignments.isEmpty() ? error : QString());
}

void ClipWorker::release()
{
    m_classifier.unload();
}

ClipController::ClipController(Project *project, AnnotationController *annotations,
                               QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_annotations(annotations)
{
    qRegisterMetaType<cv::Mat>("cv::Mat");
    qRegisterMetaType<ClipClassifier::Config>("ClipClassifier::Config");
    qRegisterMetaType<ClipAssignment>("ClipAssignment");
    qRegisterMetaType<QVector<ClipAssignment>>("QVector<ClipAssignment>");
    qRegisterMetaType<ClipClassifier::Candidate>("ClipClassifier::Candidate");
    qRegisterMetaType<QVector<ClipClassifier::Candidate>>("QVector<ClipClassifier::Candidate>");
    qRegisterMetaType<QVector<QRectF>>("QVector<QRectF>");
    qRegisterMetaType<QVector<int>>("QVector<int>");
}

ClipController::~ClipController()
{
    if (m_thread) {
        m_thread->quit();
        if (!m_thread->wait(10000))
            m_thread->terminate();
    }
}

void ClipController::ensureWorker()
{
    if (m_worker)
        return;

    m_thread = new QThread(this);
    m_worker = new ClipWorker;
    m_worker->moveToThread(m_thread);

    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &ClipWorker::configured, this, &ClipController::onConfigured);
    connect(m_worker, &ClipWorker::classified, this, &ClipController::onClassified);

    m_thread->start();
}

QVector<ClipClassifier::Candidate> ClipController::buildCandidates() const
{
    QVector<ClipClassifier::Candidate> candidates;
    for (const LabelClass &label : m_project->labelSchema().classes()) {
        if (label.name.trimmed().isEmpty())
            continue;
        candidates.append({label.id, label.name});
    }
    return candidates;
}

QString ClipController::candidateFingerprint() const
{
    // Ids and names both matter: renaming a class changes its embedding, and
    // removing one changes which ids the results can refer to.
    QCryptographicHash hash(QCryptographicHash::Md5);
    for (const LabelClass &label : m_project->labelSchema().classes()) {
        hash.addData(QByteArray::number(label.id));
        hash.addData(label.name.toUtf8());
    }
    return QString::fromLatin1(hash.result().toHex());
}

void ClipController::invalidateCandidates()
{
    m_configuredFingerprint.clear();
}

void ClipController::setMinimumConfidence(double confidence)
{
    m_minimumConfidence = qBound(0.0, confidence, 1.0);
}

bool ClipController::classifyFrame(int frameIndex, bool onlyUnlabelled, QString *error)
{
    const QVector<AnnoShape> shapes = m_project->resolvedShapes(frameIndex);

    QList<int> indices;
    for (int i = 0; i < shapes.size(); ++i) {
        if (onlyUnlabelled && shapes.at(i).labelId() >= 0)
            continue;
        indices.append(i);
    }

    if (indices.isEmpty()) {
        if (error) {
            *error = onlyUnlabelled
                         ? tr("Every shape on this frame already has a class.")
                         : tr("There are no shapes on this frame to classify.");
        }
        return false;
    }

    return classifyShapes(frameIndex, indices, error);
}

bool ClipController::classifyShapes(int frameIndex, const QList<int> &shapeIndices, QString *error)
{
    // Cancelled while the model was still loading: nothing waits for it, so a
    // new request can take its place.
    const bool loadingForNobody = m_configuring && !m_hasPending;
    const auto busy = [error] {
        if (error)
            *error = tr("A classification run is already in progress.");
        return false;
    };
    if (isBusy() && !loadingForNobody)
        return busy();
    if (shapeIndices.isEmpty()) {
        if (error)
            *error = tr("No shapes were selected.");
        return false;
    }
    if (buildCandidates().isEmpty()) {
        if (error) {
            *error = tr("There are no classes to choose between. Add some in the Labels "
                        "panel first — zero-shot classification scores a region against "
                        "your own class names.");
        }
        return false;
    }

    ensureWorker();

    const QVector<AnnoShape> shapes = m_project->resolvedShapes(frameIndex);
    m_pendingRefs.clear();
    for (int index : shapeIndices) {
        if (index < 0 || index >= shapes.size())
            continue;
        ShapeRef ref;
        ref.shapeId = shapes.at(index).id();
        ref.trackId = shapes.at(index).trackId();
        m_pendingRefs.append(ref);
    }

    m_pendingFrame = frameIndex;
    m_hasPending = true;

    // The model files and provider are part of the fingerprint, so picking
    // another model or provider reloads on the next run rather than after a
    // restart.
    ClipClassifier::Config config;
    if (!ClipClassifier::resolveConfig(&config, error)) {
        m_hasPending = false;
        return false;
    }
    const QString fingerprint = candidateFingerprint() + QLatin1Char('\n') + config.key();
    if (loadingForNobody) {
        if (fingerprint == m_configuredFingerprint) {
            emit statusChanged(tr("Embedding class names..."));
            return true;   // onConfigured() dispatches it
        }
        m_hasPending = false;   // loading something else; ask again after it
        m_pendingRefs.clear();
        return busy();
    }
    if (fingerprint == m_configuredFingerprint)
        return dispatch(error);

    m_configuring = true;
    m_configuredFingerprint = fingerprint;
    m_config = config;
    emit statusChanged(tr("Embedding class names..."));
    QMetaObject::invokeMethod(m_worker, "configure", Qt::QueuedConnection,
                              Q_ARG(ClipClassifier::Config, config),
                              Q_ARG(QVector<ClipClassifier::Candidate>, buildCandidates()));
    return true;
}

void ClipController::onConfigured(bool ok, const QString &error, int provider)
{
    m_configuring = false;

    const ExecutionProvider active = static_cast<ExecutionProvider>(provider);
    m_providerNote = executionProviderDisplayName(active);
    if (ok && active != m_config.provider) {
        m_providerNote = tr("%1, %2 is not available")
                             .arg(m_providerNote, executionProviderDisplayName(m_config.provider));
    }

    if (!ok) {
        // Do not remember a fingerprint that failed, or the next run would skip
        // configuring and classify against nothing.
        m_configuredFingerprint.clear();
        m_hasPending = false;
        m_pendingRefs.clear();
        emit statusChanged(QString());
        emit failed(error);
        return;
    }

    QString dispatchError;
    if (!dispatch(&dispatchError) && !dispatchError.isEmpty())
        emit failed(dispatchError);
}

bool ClipController::dispatch(QString *error)
{
    if (!m_hasPending)
        return false;

    const QImage frame = m_project->frameAt(m_pendingFrame);
    if (frame.isNull()) {
        m_hasPending = false;
        if (error)
            *error = tr("This frame could not be decoded.");
        return false;
    }

    const QVector<AnnoShape> shapes = m_project->resolvedShapes(m_pendingFrame);

    QVector<QRectF> boxes;
    QVector<int> indices;
    m_dispatchedRefs.clear();
    for (const ShapeRef &ref : m_pendingRefs) {
        const int index = findShape(shapes, ref);
        if (index < 0)
            continue;
        const QRectF box = shapes.at(index).boundingRect();
        if (box.width() < 2.0 || box.height() < 2.0)
            continue;
        boxes.append(box);
        // The worker echoes this back; it is a slot in m_dispatchedRefs.
        indices.append(m_dispatchedRefs.size());
        m_dispatchedRefs.append(ref);
    }

    if (boxes.isEmpty()) {
        m_hasPending = false;
        if (error)
            *error = tr("None of the selected shapes are big enough to classify.");
        return false;
    }

    m_inFlight = true;
    m_hasPending = false;
    m_dispatchedFrame = m_pendingFrame;
    m_inFlightRequestId = m_nextRequestId++;
    emit statusChanged(tr("Classifying %1 region(s) on %2...").arg(boxes.size()).arg(m_providerNote));

    QMetaObject::invokeMethod(m_worker, "classify", Qt::QueuedConnection,
                              Q_ARG(quint64, m_inFlightRequestId),
                              Q_ARG(cv::Mat, qImageToBgrMat(frame)),
                              Q_ARG(QVector<QRectF>, boxes), Q_ARG(QVector<int>, indices));
    return true;
}

int ClipController::findShape(const QVector<AnnoShape> &shapes, const ShapeRef &ref)
{
    for (int i = 0; i < shapes.size(); ++i) {
        const AnnoShape &shape = shapes.at(i);
        // A track is one object whatever keyframe its shape came from.
        if (ref.trackId >= 0 ? shape.trackId() == ref.trackId
                             : (shape.trackId() < 0 && shape.id() == ref.shapeId))
            return i;
    }
    return -1;
}

void ClipController::release()
{
    if (isBusy() || !m_worker)
        return;
    m_configuredFingerprint.clear();
    QMetaObject::invokeMethod(m_worker, "release", Qt::QueuedConnection);
}

void ClipController::cancel()
{
    m_hasPending = false;
    m_pendingRefs.clear();
    m_dispatchedRefs.clear();
    m_inFlightRequestId = 0;   // the running request's answer is now ignored
    m_inFlight = false;
    emit statusChanged(QString());
}

void ClipController::onClassified(quint64 requestId, const QVector<ClipAssignment> &assignments,
                                  const QString &error)
{
    // A cancelled or superseded request: its shapes may no longer exist.
    if (requestId != m_inFlightRequestId)
        return;

    m_inFlight = false;
    m_inFlightRequestId = 0;
    emit statusChanged(QString());

    if (assignments.isEmpty()) {
        emit finished(0, 0, error);
        if (!error.isEmpty())
            emit failed(error);
        return;
    }

    const int frameIndex = m_dispatchedFrame;
    const QVector<AnnoShape> shapes = m_project->resolvedShapes(frameIndex);

    int skipped = 0;

    // What will change is worked out first: an undo step is added only when
    // something does, and names the number of shapes that did.
    struct Change
    {
        int shapeIndex;
        ClipAssignment assignment;
    };
    QVector<Change> changes;

    for (const ClipAssignment &assignment : assignments) {
        if (assignment.confidence < m_minimumConfidence || assignment.labelId < 0) {
            ++skipped;
            continue;
        }
        // shapeIndex is the slot sent with the request; find where that shape
        // is now, which edits made meanwhile may have changed.
        const int slot = assignment.shapeIndex;
        const int shapeIndex = (slot >= 0 && slot < m_dispatchedRefs.size())
                                   ? findShape(shapes, m_dispatchedRefs.at(slot))
                                   : -1;
        if (shapeIndex < 0) {
            ++skipped;
            continue;
        }

        if (shapes.at(shapeIndex).labelId() == assignment.labelId) {
            // Already right; writing it again would add a no-op undo entry.
            ++skipped;
            continue;
        }
        changes.append({shapeIndex, assignment});
    }

    if (changes.isEmpty()) {
        emit finished(0, skipped, QString());
        return;
    }

    m_annotations->beginCompound(tr("Classify %1 shape(s) with CLIP").arg(changes.size()));
    for (const Change &change : std::as_const(changes)) {
        const ClipAssignment &assignment = change.assignment;
        const int shapeIndex = change.shapeIndex;
        AnnoShape shape = shapes.at(shapeIndex);
        if (shape.trackId() >= 0) {
            // A track carries one label for all its frames; setting it on one
            // frame's shape would be overwritten by the track's own label.
            m_annotations->setTrackLabel(shape.trackId(), assignment.labelId);
            continue;
        }

        shape.setLabelId(assignment.labelId);
        shape.setAttribute(QStringLiteral("clipConfidence"),
                           static_cast<double>(assignment.confidence));

        m_annotations->editShape(frameIndex, shapeIndex, shape,
                                 tr("Classify as %1").arg(assignment.className));
    }

    m_annotations->endCompound();

    emit finished(int(changes.size()), skipped, QString());
}
