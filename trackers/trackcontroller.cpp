#include "trackcontroller.h"
#include "cvimageconvert.h"

#include "../core/annotationcontroller.h"
#include "../core/annoshape.h"
#include "../core/frameannotations.h"
#include "../core/project.h"

#include <QTimer>

namespace {
constexpr int kTrackIntervalMs = 50;
}

TrackController::TrackController(Project *project, AnnotationController *annotations, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_annotations(annotations)
    , m_timer(new QTimer(this))
{
    connect(m_timer, &QTimer::timeout, this, &TrackController::onTimerTick);
}

bool TrackController::setModelPaths(const QString &backboneModelPath, const QString &neckheadModelPath, QString *error)
{
    return m_tracker.ensureInitialized(backboneModelPath, neckheadModelPath, error);
}

bool TrackController::isTracking() const
{
    return m_timer->isActive();
}

void TrackController::startTracking(int shapeIndex)
{
    if (!m_project->hasSource())
        return;

    // Starting a second run without stopping the first would nest undo macros
    // and leave the old one open forever.
    if (isTracking())
        stop();

    const int frameIndex = m_project->currentIndex();
    const QVector<AnnoShape> shapes = m_project->resolvedShapes(frameIndex);
    if (shapeIndex < 0 || shapeIndex >= shapes.size())
        return;

    const AnnoShape shape = shapes.at(shapeIndex);
    if (shape.type() != ShapeType::Rect) {
        emit statusChanged(QStringLiteral("Only boxes can be tracked."));
        return;
    }

    const QImage frame = m_project->currentFrame();
    if (frame.isNull()) {
        emit statusChanged(QStringLiteral("Stopped: current frame could not be decoded"));
        return;
    }

    // Initialise the tracker before touching the project, so a failure leaves no
    // half-created track behind.
    QString error;
    if (!m_tracker.start(qImageToBgrMat(frame), shape.rect().toRect(), &error)) {
        emit statusChanged(error);
        return;
    }

    const ShapeTarget target = m_project->shapeTargetAt(frameIndex, shapeIndex);
    if (!target.isTrackShape() && !target.isFrameShape()) {
        emit statusChanged(QStringLiteral("Could not start a track for that shape."));
        return;
    }

    // Everything the run produces lands on one track, so a shape drawn as a
    // plain box becomes a track before the first step. That and the run's
    // per-frame keyframes are one undo step, which gives the plain box back;
    // without it a 500-frame run would need 500 presses of Ctrl+Z.
    m_annotations->beginCompound(QStringLiteral("Track object"));
    m_compoundOpen = true;
    m_trackId = m_annotations->promoteToTrack(frameIndex, shapeIndex);
    m_shape = shape;

    m_timer->start(kTrackIntervalMs);
    emit trackingStarted(m_trackId);
    emit statusChanged(QStringLiteral("Tracking on track %1...").arg(m_trackId));
}

void TrackController::stop()
{
    const bool wasRunning = m_timer->isActive() || m_compoundOpen;
    m_timer->stop();

    if (m_compoundOpen) {
        m_annotations->endCompound();
        m_compoundOpen = false;
    }

    // Only announce a stop for a run that was actually going, so pressing Stop
    // while idle does not churn the UI state.
    if (wasRunning)
        emit trackingStopped();

    emit statusChanged("Stopped");
}

AnnoShape TrackController::followed(const AnnoShape &shape, const QRectF &box)
{
    AnnoShape next = AnnoShape::makeRect(box, shape.labelId());
    QVariantMap attributes = shape.attributes();
    attributes.remove(QLatin1String(kConfidenceAttribute));
    attributes.remove(QLatin1String(kModelAttribute));
    next.setAttributes(attributes);
    next.setText(shape.text());
    next.setRotation(shape.rotation());
    next.setSource(ShapeSource::Tracked);
    return next;
}

void TrackController::onTimerTick()
{
    stepForward();
}

void TrackController::stepForward()
{
    if (!m_project->next()) {
        stop();
        emit statusChanged("Stopped: end of frames");
        return;
    }

    const QImage frame = m_project->currentFrame();
    if (frame.isNull()) {
        stop();
        emit frameAdvanced(m_project->currentIndex());
        emit statusChanged(QStringLiteral("Stopped: frame could not be decoded"));
        return;
    }

    const auto result = m_tracker.update(qImageToBgrMat(frame));

    if (!result) {
        stop();
        emit frameAdvanced(m_project->currentIndex());
        emit statusChanged("Stopped: lost track");
        return;
    }

    // Decide before writing: a box the tracker is unsure of would otherwise be
    // saved as this frame's keyframe and then have to be found and deleted.
    if (result->score < kAutoStopScoreThreshold) {
        stop();
        emit frameAdvanced(m_project->currentIndex());
        emit statusChanged(QString("Stopped: low confidence (%1)").arg(result->score, 0, 'f', 2));
        return;
    }

    // A frame that has a keyframe already keeps what that says; only the place is new.
    const int frameIndex = m_project->currentIndex();
    const AnnoTrack *track = m_project->tracks().track(m_trackId);
    m_shape = followed(track && track->hasKeyframeAt(frameIndex) ? track->keyframe(frameIndex).shape : m_shape, result->box);
    m_annotations->setTrackKeyframe(m_trackId, frameIndex, m_shape, QStringLiteral("Track step"));

    emit frameAdvanced(m_project->currentIndex());
}
