#include "autotrackrun.h"

#include "autoannotator.h"
#include "predictioncontroller.h"

#include "../core/annotationcontroller.h"
#include "../core/project.h"
#include "modelmanager.h"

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
    const int every = std::max(1, settings.every);
    for (int frame = settings.from; frame <= settings.to; frame += every)
        frames.append(frame);
    if (frames.last() != settings.to)
        frames.append(settings.to);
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
    QList<int> looked;
    const int every = std::max(1, m_settings.every);
    for (int frame = m_settings.from; frame <= m_settings.to; ++frame) {
        // Frames that nobody has looked at say nothing about what is on them.
        if ((frame - m_settings.from) % every != 0 && frame != m_settings.to)
            continue;
        // To the linker, what was looked at are neighbours, however far apart they are.
        QVector<DetectionLinker::Box> &boxes = frames[int(looked.size())];
        looked.append(frame);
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
    options.patience = std::clamp(int(std::lround(rate / every)), 3, 90);
    options.leastBoxes = std::max(2, int(std::lround(m_settings.leastSeconds * rate / every)));
    QVector<DetectionLinker::Object> objects = DetectionLinker::link(frames, options);
    for (DetectionLinker::Object &object : objects) {
        for (DetectionLinker::Step &step : object.steps)
            step.frame = looked.value(step.frame);
    }

    const ProjectAnnotationState before = m_project->annotationState();
    const TrackTimeline earlier = m_project->tracks();
    int added = 0;
    for (const DetectionLinker::Object &object : objects) {
        if (isKnown(object, earlier)) {
            ++*known;
            continue;
        }
        if (m_settings.suggestTo) {
            suggestTrack(object, ++added);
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
    if (added > 0 && !m_settings.suggestTo) {
        m_annotations->recordProjectStateChange(before, m_project->annotationState(), tr("Find %n track(s)", nullptr, added));
        m_annotations->notifyTracksChanged();
    }
    return added;
}

// A box on every frame where the object is in sight: between those that were looked at, in a
// straight line.
void AutoTrackRun::suggestTrack(const DetectionLinker::Object &object, int number)
{
    Prediction one;
    one.modelClassName = m_settings.names.value(object.className, object.className);
    one.score = object.score;
    one.modelId = ModelManager::instance().selectedModelId(m_settings.task);
    // Not the number of a track from an earlier run over another part.
    one.track = QStringLiteral("%1-%2-%3").arg(m_settings.from).arg(m_settings.to).arg(number);
    const double rate = m_project->clipRate() > 0.0 ? m_project->clipRate() : 25.0;
    const int hidden = std::max(2 * std::max(1, m_settings.every), int(std::lround(rate * 0.5)));
    const auto put = [&](int frame, const QRectF &box) {
        const QRectF inside = box & QRectF(QPointF(0, 0), QSizeF(m_project->frameSize(frame)));
        if (inside.width() < 1.0 || inside.height() < 1.0)
            return;
        Prediction here = one;
        here.box = inside;
        here.points = {inside.topLeft(), inside.bottomRight()};
        m_settings.suggestTo->setFramePredictions(frame, m_settings.suggestTo->allPredictions(frame) + QVector<Prediction>{here});
    };
    for (qsizetype i = 0; i < object.steps.size(); ++i) {
        const DetectionLinker::Step &now = object.steps.at(i);
        put(now.frame, now.rect);
        if (i + 1 == object.steps.size())
            break;
        const DetectionLinker::Step &next = object.steps.at(i + 1);
        if (next.frame - now.frame > hidden)
            continue;    // out of sight
        for (int frame = now.frame + 1; frame < next.frame; ++frame) {
            const double t = double(frame - now.frame) / (next.frame - now.frame);
            put(frame, QRectF(now.rect.topLeft() * (1 - t) + next.rect.topLeft() * t, now.rect.size() * (1 - t) + next.rect.size() * t));
        }
    }
}
