#include "autotrackrun.h"

#include "autoannotator.h"
#include "predictioncontroller.h"

#include "../core/annotationcontroller.h"
#include "../core/project.h"
#include "../trackers/detectionlinker.h"

#include <algorithm>
#include <cmath>

namespace {

double overlap(const QRectF &a, const QRectF &b)
{
    const QRectF both = a & b;
    const double shared = both.isValid() ? both.width() * both.height() : 0.0;
    return shared / std::max(1.0, a.width() * a.height() + b.width() * b.height() - shared);
}

// Whether one of the project's tracks follows this object already.
bool isKnown(const DetectionLinker::Object &object, const TrackTimeline &tracks)
{
    for (const AnnoTrack &track : tracks.tracks()) {
        int together = 0, same = 0;
        for (const DetectionLinker::Step &step : object.steps) {
            const std::optional<AnnoShape> shape = track.shapeAt(step.frame);
            if (!shape)
                continue;
            ++together;
            same += overlap(shape->boundingRect(), step.rect) > 0.5 ? 1 : 0;
        }
        if (same * 2 > together && same * 2 > object.steps.size())
            return true;
    }
    return false;
}

} // namespace

AutoTrackRun::AutoTrackRun(Project *project, AnnotationController *annotations, PredictionController *predictions,
                           QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_annotations(annotations)
    , m_predictions(predictions)
    , m_detector(new AutoAnnotator(project, &m_found, this))
{
    connect(m_detector, &AutoAnnotator::progress, this, &AutoTrackRun::progress);
    connect(m_detector, &AutoAnnotator::finished, this, &AutoTrackRun::onDetected);
}

bool AutoTrackRun::start(const Settings &settings, QString *error)
{
    if (m_running) {
        *error = tr("A model run is already in progress.");
        return false;
    }
    if (settings.to <= settings.from || settings.from < 0 || settings.to >= m_project->frameCount()) {
        *error = tr("Tracks need at least two frames.");
        return false;
    }
    m_settings = settings;
    m_found.clearAll();
    m_detector->setTask(settings.task);
    DetectorOptions &options = m_detector->detectorOptions();
    options = DetectorOptions();
    options.confidenceThreshold = std::min(0.1f, settings.score * 0.5f);   // the unsure ones too, see DetectionLinker
    options.phrases = settings.phrases;
    QList<int> frames;
    for (int frame = settings.from; frame <= settings.to; ++frame)
        frames.append(frame);
    m_running = true;
    emit started(int(frames.size()));
    if (!m_detector->runOnFrames(frames, error)) {
        m_running = false;
        return false;
    }
    return true;
}

void AutoTrackRun::cancel()
{
    m_detector->cancel();
}

void AutoTrackRun::abort()
{
    m_detector->abort();
}

void AutoTrackRun::onDetected(int, int, const QString &error)
{
    int known = 0;
    const int tracks = error.isEmpty() ? addTracks(&known) : 0;
    m_found.clearAll();
    m_running = false;
    m_detector->release();   // found once and not again soon
    emit finished(tracks, known, error);
}

int AutoTrackRun::addTracks(int *known)
{
    QMap<int, QVector<DetectionLinker::Box>> frames;
    for (int frame = m_settings.from; frame <= m_settings.to; ++frame) {
        QVector<DetectionLinker::Box> &boxes = frames[frame];
        for (const Prediction &one : m_found.allPredictions(frame)) {
            if (m_settings.onlyClasses.isEmpty() || m_settings.onlyClasses.contains(one.modelClassName, Qt::CaseInsensitive))
                boxes.append({one.box, one.score, one.modelClassName});
        }
    }
    const double rate = m_project->clipRate() > 0.0 ? m_project->clipRate() : 25.0;
    DetectionLinker::Options options;
    options.sure = m_settings.score;
    options.unsure = std::min(0.1f, m_settings.score * 0.5f);
    options.beginning = std::min(0.95f, m_settings.score + 0.1f);
    options.patience = std::clamp(int(std::lround(rate)), 5, 90);
    options.leastBoxes = std::max(2, int(std::lround(m_settings.leastSeconds * rate)));
    const QVector<DetectionLinker::Object> objects = DetectionLinker::link(frames, options);

    const ProjectAnnotationState before = m_project->annotationState();
    const TrackTimeline earlier = m_project->tracks();
    int added = 0;
    for (const DetectionLinker::Object &object : objects) {
        if (isKnown(object, earlier)) {
            ++*known;
            continue;
        }
        const int labelId = m_predictions->resolveLabelId(object.className);
        if (labelId < 0)
            continue;
        const int trackId = m_project->tracks().createTrack(labelId, ShapeType::Rect);
        AnnoTrack *track = m_project->tracks().track(trackId);
        for (const DetectionLinker::Keyframe &key :
             DetectionLinker::keyframes(object, m_settings.tolerance, std::max(3, int(std::lround(rate / 3.0))))) {
            AnnoShape shape = AnnoShape::makeRect(key.rect & QRectF(QPointF(0, 0), QSizeF(m_project->frameSize(key.frame))), labelId);
            shape.setSource(ShapeSource::Tracked);
            shape.setTrackId(trackId);
            shape.setAttribute(QLatin1String(kConfidenceAttribute), std::round(double(object.score) * 1000.0) / 1000.0);
            track->setKeyframe(key.frame, shape, key.gone);
        }
        ++added;
    }
    if (added > 0) {
        m_annotations->recordProjectStateChange(before, m_project->annotationState(), tr("Find %n track(s)", nullptr, added));
        m_annotations->notifyTracksChanged();
    }
    return added;
}
