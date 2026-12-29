#include "livetrack.h"

#include "autoannotator.h"
#include "labelmistakes.h"
#include "modelmanager.h"
#include "predictionstore.h"

#include "../core/annotationcontroller.h"
#include "../core/project.h"
#include "../remote/workplace.h"
#include "../trackers/cvimageconvert.h"

#include <QSettings>
#include <QThread>

#include <algorithm>
#include <cmath>

namespace {

const char kGroup[] = "tracks/live/";
constexpr double kUnsure = 0.5;        // from this on nothing is a guess
constexpr double kSameObject = 0.4;    // overlap from which a found box is a known object

double overlap(const QRectF &a, const QRectF &b)
{
    const QRectF both = a & b;
    if (both.isEmpty())
        return 0.0;
    const double shared = both.width() * both.height();
    return shared / (a.width() * a.height() + b.width() * b.height() - shared);
}

// How much of the smaller one lies in the other: a head that is found on a person who has a box.
double covered(const QRectF &a, const QRectF &b)
{
    const QRectF both = a & b;
    const double least = std::min(a.width() * a.height(), b.width() * b.height());
    return both.isEmpty() || least <= 0.0 ? 0.0 : both.width() * both.height() / least;
}

bool byTracking(const TrackKeyframe &keyframe)
{
    return keyframe.shape.source() == ShapeSource::Tracked;
}

} // namespace

// ---- the models ---------------------------------------------------------------------------------

void LiveTrackWorker::configure(const SamVideo::Config &config, const QString &backbone, const QString &neckhead)
{
    m_simple = config.modelId.isEmpty();
    m_backbone = backbone;
    m_neckhead = neckhead;
    m_trackers.clear();
    m_places.clear();
    QString error;
    bool ok = true;
    if (m_simple) {
        m_sam.unload();
        ObjectTracker trial;       // so that a missing file is said before the first frame
        ok = trial.ensureInitialized(backbone, neckhead, &error);
    } else {
        ok = m_sam.load(config, &error);
    }
    emit configured(ok, error);
}

void LiveTrackWorker::begin(int frames)
{
    m_trackers.clear();
    m_places.clear();
    m_image = cv::Mat();
    if (!m_simple)
        m_sam.begin(frames);
}

bool LiveTrackWorker::ask(const LiveAsk &one, SamVideo::Outcome *outcome, QString *error)
{
    if (!m_simple) {
        if (one.fresh) {
            forget(one.object);
            const int place = m_sam.objects();
            if (!m_sam.add(one.box, one.outline, outcome, error))
                return false;
            m_places[one.object] = place;
            return true;
        }
        const auto place = m_places.find(one.object);
        if (place != m_places.end())
            return m_sam.follow(place->second, outcome, error);
        *error = QObject::tr("There is nothing to follow.");
        return false;
    }
    if (one.fresh) {
        std::unique_ptr<ObjectTracker> &tracker = m_trackers[one.object];
        if (!tracker)
            tracker = std::make_unique<ObjectTracker>();
        outcome->box = one.box;
        outcome->sure = 1.0f;
        outcome->visible = true;
        return tracker->ensureInitialized(m_backbone, m_neckhead, error) && tracker->start(m_image, one.box.toAlignedRect(), error);
    }
    const auto tracker = m_trackers.find(one.object);
    if (tracker == m_trackers.end()) {
        *error = QObject::tr("There is nothing to follow.");
        return false;
    }
    if (const auto found = tracker->second->update(m_image)) {
        outcome->box = found->box;
        outcome->sure = found->score;
        outcome->visible = true;
    }
    return true;
}

void LiveTrackWorker::look(quint64 requestId, const cv::Mat &image, const QVector<LiveAsk> &asks)
{
    QString error;
    QVector<SamVideo::Outcome> outcomes;
    bool ok = true;
    if (!image.empty()) {
        m_image = image;
        ok = m_simple || m_sam.look(image, &error);
    }
    for (int i = 0; i < asks.size() && ok; ++i) {
        SamVideo::Outcome outcome;
        ok = ask(asks.at(i), &outcome, &error);
        outcomes.append(outcome);
    }
    if (!ok && error.isEmpty())
        error = QObject::tr("The model gave no answer.");
    emit looked(requestId, outcomes, error);
}

void LiveTrackWorker::forget(int object)
{
    m_trackers.erase(object);
    const auto place = m_places.find(object);
    if (place == m_places.end())
        return;
    m_sam.forget(place->second);
    m_places.erase(place);
}

void LiveTrackWorker::release()
{
    m_sam.unload();
    m_trackers.clear();
    m_places.clear();
    m_image = cv::Mat();
}

// ---- the settings -------------------------------------------------------------------------------

LiveTrackRun::Settings LiveTrackRun::Settings::load()
{
    const QSettings from;
    const auto read = [&from](const char *name, const QVariant &otherwise) { return from.value(QLatin1String(kGroup) + QLatin1String(name), otherwise); };
    Settings s;
    s.model = read("model", s.model).toString();
    s.step = std::clamp(read("step", s.step).toInt(), 1, 1000);
    s.waitMs = std::clamp(read("waitMs", s.waitMs).toInt(), 0, 5000);
    s.pauseWhenLost = read("pauseWhenLost", s.pauseWhenLost).toBool();
    s.pauseWhenNew = read("pauseWhenNew", s.pauseWhenNew).toBool();
    s.lookForNew = std::clamp(read("lookForNew", s.lookForNew).toInt(), 1, 1000);
    s.pauseEvery = std::clamp(read("pauseEvery", s.pauseEvery).toInt(), 0, 100000);
    return s;
}

void LiveTrackRun::Settings::save() const
{
    QSettings to;
    const auto write = [&to](const char *name, const QVariant &value) { to.setValue(QLatin1String(kGroup) + QLatin1String(name), value); };
    write("model", model);
    write("step", step);
    write("waitMs", waitMs);
    write("pauseWhenLost", pauseWhenLost);
    write("pauseWhenNew", pauseWhenNew);
    write("lookForNew", lookForNew);
    write("pauseEvery", pauseEvery);
}

// ---- the run ------------------------------------------------------------------------------------

LiveTrackRun::LiveTrackRun(Project *project, AnnotationController *annotations, PredictionStore *suggestions, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_annotations(annotations)
    , m_suggestions(suggestions)
    , m_found(std::make_unique<PredictionStore>())
    , m_detector(new AutoAnnotator(project, m_found.get(), this))
    , m_settings(Settings::load())
{
    qRegisterMetaType<cv::Mat>("cv::Mat");
    qRegisterMetaType<SamVideo::Config>("SamVideo::Config");
    qRegisterMetaType<QVector<LiveAsk>>("QVector<LiveAsk>");
    qRegisterMetaType<QVector<SamVideo::Outcome>>("QVector<SamVideo::Outcome>");
    m_wait.setSingleShot(true);
    connect(&m_wait, &QTimer::timeout, this, &LiveTrackRun::advance);
    connect(m_detector, &AutoAnnotator::finished, this, [this](int, int, const QString &error) { onNewLookedFor(error); });
}

LiveTrackRun::~LiveTrackRun()
{
    if (m_thread) {
        m_thread->quit();
        if (!m_thread->wait(30000))
            m_thread->terminate();
    }
}

bool LiveTrackRun::canFollow(const AnnoShape &shape, bool simple)
{
    if (shape.isLocked() || shape.attributes().contains(QLatin1String(ShapeAttribute::kObjectGroup)))
        return false;
    if (shape.type() != ShapeType::Rect && (simple || shape.type() != ShapeType::Polygon))
        return false;
    return shape.boundingRect().width() >= 2.0 && shape.boundingRect().height() >= 2.0;
}

QString LiveTrackRun::modelFor(const Settings &settings)
{
    if (!settings.model.isEmpty())
        return settings.model;
    const ModelManager &manager = ModelManager::instance();
    const bool strong = WorkPlace::isAway() ? WorkPlace::provider() != ExecutionProvider::Cpu : manager.preferredProvider() != ExecutionProvider::Cpu;
    const QString small = QStringLiteral("edgetam-video"), large = QStringLiteral("sam2.1-tiny-video");
    for (const QString &id : strong ? QStringList{large, small} : QStringList{small, large}) {
        if (manager.isUsable(id))
            return id;
    }
    return QString();
}

void LiveTrackRun::setSimpleModel(const QString &backbone, const QString &neckhead)
{
    m_backbone = backbone;
    m_neckhead = neckhead;
}

void LiveTrackRun::setSettings(const Settings &settings)
{
    m_settings = settings;
    m_settings.save();
}

void LiveTrackRun::setState(State state)
{
    if (m_state == state)
        return;
    m_state = state;
    emit stateChanged();
}

void LiveTrackRun::ensureWorker()
{
    if (m_worker)
        return;
    m_thread = new QThread(this);
    m_worker = new LiveTrackWorker;
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &LiveTrackWorker::configured, this, [this](bool ok, const QString &error) {
        if (!ok) {
            m_loadedKey.clear();
            if (m_state == State::Loading)
                finish(error);
        }
    });
    connect(m_worker, &LiveTrackWorker::looked, this, &LiveTrackRun::onLooked);
    m_thread->start();
}

QString LiveTrackRun::nameOf(int trackId) const
{
    const AnnoTrack *track = std::as_const(*m_project).tracks().track(trackId);
    const LabelClass *label = track ? std::as_const(*m_project).labelSchema().findClass(track->labelId()) : nullptr;
    return label ? tr("%1 (track %2)").arg(label->name).arg(trackId) : tr("track %1").arg(trackId);
}

// Which objects of this frame are followed from here, and which of them the models have to be
// told about anew.
bool LiveTrackRun::gather(const QStringList &only, QString *error)
{
    const int frame = m_project->currentIndex();
    const bool simple = m_settings.model == QLatin1String(kSimple) || modelFor(m_settings) == QLatin1String(kSimple);
    const auto wanted = [&](const AnnoShape &shape) {
        return canFollow(shape, simple) && (only.isEmpty() || only.contains(LabelMistakes::refOf(shape)));
    };
    const QVector<AnnoShape> before = std::as_const(*m_project).resolvedShapes(frame);
    if (std::none_of(before.cbegin(), before.cend(), wanted) && !std::any_of(m_objects.cbegin(), m_objects.cend(), [](const auto &one) { return one.second.lost; })) {
        const bool outlines = simple && std::any_of(before.cbegin(), before.cend(), [](const AnnoShape &s) { return canFollow(s, false); });
        *error = outlines ? tr("The simple tracker follows boxes only. Choose a SAM model for outlines.")
                          : tr("There is no box and no outline on this frame that can be followed. Draw one first.");
        return false;
    }
    // Which ones, before single shapes become tracks: their references change with that.
    QSet<int> tracks;
    QSet<QString> single;
    for (const AnnoShape &shape : before) {
        if (!wanted(shape))
            continue;
        if (shape.trackId() >= 0 && std::as_const(*m_project).tracks().track(shape.trackId()))
            tracks.insert(shape.trackId());
        else
            single.insert(shape.id());
    }
    if (!single.isEmpty())
        openStep();
    for (const QString &id : std::as_const(single)) {
        const QVector<AnnoShape> now = std::as_const(*m_project).resolvedShapes(frame);
        for (int i = 0; i < now.size(); ++i) {
            if (now.at(i).id() != id)
                continue;
            if (const int track = m_annotations->promoteToTrack(frame, i); track >= 0)
                tracks.insert(track);
            break;
        }
    }

    // What the models know already goes on as it is, unless somebody has changed it. On another
    // frame than the one that they have seen last, all begins anew.
    const bool sameFrame = frame == m_looked;
    if (!sameFrame)
        m_objects.clear();
    std::map<int, Object> next;
    m_asks.clear();
    const QRectF image(QPointF(0, 0), QSizeF(m_project->frameSize(frame)));
    for (const AnnoShape &shape : std::as_const(*m_project).resolvedShapes(frame)) {
        if (shape.trackId() < 0 || !tracks.contains(shape.trackId()))
            continue;
        const auto known = std::find_if(m_objects.cbegin(), m_objects.cend(), [&](const auto &one) { return one.second.track == shape.trackId(); });
        const bool same = known != m_objects.cend() && !known->second.lost && known->second.shape.points() == shape.points()
                          && known->second.shape.rotation() == shape.rotation();
        const int number = known != m_objects.cend() ? known->first : m_nextObject++;
        Object &object = next[number];
        if (same)
            object = known->second;
        object.track = shape.trackId();
        object.shape = shape;
        object.lost = false;
        object.unsure = same && object.unsure;
        if (same)
            continue;
        LiveAsk one;
        one.object = number;
        one.fresh = true;
        one.box = shape.boundingRect() & image;
        one.outline = shape.type() == ShapeType::Polygon ? shape.points() : QVector<QPointF>();
        if (one.box.width() < 1.0 || one.box.height() < 1.0) {
            next.erase(number);     // outside of the image nothing is seen
            continue;
        }
        m_asks.append(one);
    }
    // Those that were lost go on being looked for, unless the user says that they have left.
    for (const auto &[number, object] : m_objects) {
        if (object.lost && !next.count(number) && std::as_const(*m_project).tracks().track(object.track)
            && std::none_of(next.cbegin(), next.cend(), [track = object.track](const auto &one) { return one.second.track == track; }))
            next[number] = object;
        else if (!next.count(number) && m_worker)
            QMetaObject::invokeMethod(m_worker, "forget", Qt::QueuedConnection, Q_ARG(int, number));
    }
    m_objects = std::move(next);
    if (!m_objects.empty())
        return true;
    *error = tr("There is nothing to follow.");
    return false;
}

bool LiveTrackRun::start(const QStringList &only, QString *error)
{
    if (isRunning()) {
        *error = tr("Tracking is at work already.");
        return false;
    }
    const int frame = m_project->currentIndex();
    if (frame < 0 || frame + 1 >= m_project->frameCount()) {
        *error = tr("There is no other frame to follow to.");
        return false;
    }
    const QString model = modelFor(m_settings);
    if (model.isEmpty()) {
        *error = tr("No model for following in a video is here yet. Get one in the Model Manager, or choose the simple tracker.");
        return false;
    }
    SamVideo::Config config;
    if (model != QLatin1String(kSimple) && !SamVideo::resolveConfig(&config, error, model))
        return false;
    const QString key = model == QLatin1String(kSimple) ? model : config.key();
    const bool goesOn = m_state == State::Paused && key == m_loadedKey && frame == m_looked;
    if (!goesOn) {
        m_objects.clear();
        m_looked = -1;
    }
    settleSuggestions();
    if (m_state == State::Idle) {
        m_frames = 0;
        m_refused.clear();
        m_detectorWorks = true;
    }
    if (!gather(only, error)) {
        closeStep();
        return false;
    }
    m_pauseWanted = false;
    m_sincePause = 0;
    m_pendingLost.clear();
    ensureWorker();
    setState(goesOn ? State::Running : State::Loading);
    if (key != m_loadedKey) {
        emit said(tr("Loading the model..."));
        m_loadedKey = key;
        QMetaObject::invokeMethod(m_worker, "configure", Qt::QueuedConnection, Q_ARG(SamVideo::Config, config), Q_ARG(QString, m_backbone), Q_ARG(QString, m_neckhead));
    }
    if (goesOn && m_asks.isEmpty()) {
        waitThenGoOn();
        return true;
    }
    cv::Mat image;
    if (!goesOn) {
        const QImage picture = m_project->currentFrame();
        if (picture.isNull()) {
            finish(tr("The frame could not be decoded."));
            *error = tr("The frame could not be decoded.");
            return false;
        }
        image = qImageToBgrMat(picture);
        QMetaObject::invokeMethod(m_worker, "begin", Qt::QueuedConnection, Q_ARG(int, m_project->frameCount() - frame));
    }
    send(frame, image, m_asks);
    return true;
}

void LiveTrackRun::send(int frame, const cv::Mat &image, const QVector<LiveAsk> &asks)
{
    m_target = frame;
    m_asks = asks;
    QMetaObject::invokeMethod(m_worker, "look", Qt::QueuedConnection, Q_ARG(quint64, ++m_request), Q_ARG(cv::Mat, image), Q_ARG(QVector<LiveAsk>, asks));
}

int LiveTrackRun::nextOwnFrame(int after) const
{
    int nearest = -1;
    for (const auto &one : m_objects) {
        const AnnoTrack *track = std::as_const(*m_project).tracks().track(one.second.track);
        if (!track)
            continue;
        for (auto it = track->keyframes().upperBound(after); it != track->keyframes().cend(); ++it) {
            if (nearest >= 0 && it.key() >= nearest)
                break;
            if (!byTracking(it.value())) {
                nearest = it.key();
                break;
            }
        }
    }
    return nearest;
}

void LiveTrackRun::advance()
{
    if (!isRunning())
        return;
    if (m_pauseWanted) {
        holdHere(Why::User, tr("Paused. Correct what is wrong, draw what is new, and go on."));
        return;
    }
    const int last = m_project->frameCount() - 1;
    if (m_objects.empty()) {
        holdHere(Why::Lost, tr("Nothing is followed any more."));
        return;
    }
    if (m_looked >= last) {
        holdHere(Why::End, tr("This is the last frame."));
        return;
    }
    int target = std::min(m_looked + m_settings.step, last);
    if (const int own = nextOwnFrame(m_looked); own >= 0)
        target = std::min(target, own);
    // A picture that cannot be read is stepped over.
    QImage picture = m_project->frameAt(target);
    while (picture.isNull() && target < last)
        picture = m_project->frameAt(++target);
    if (picture.isNull()) {
        holdHere(Why::Problem, tr("The next frames could not be decoded."));
        return;
    }
    if (target < last)
        m_project->frameCache().prefetch({std::min(target + m_settings.step, last)});

    const QRectF image(QPointF(0, 0), QSizeF(picture.size()));
    QVector<LiveAsk> asks;
    for (auto it = m_objects.begin(); it != m_objects.end();) {
        const AnnoTrack *track = std::as_const(*m_project).tracks().track(it->second.track);
        const bool own = track && track->hasKeyframeAt(target) && !byTracking(track->keyframe(target));
        if (!track || (own && track->keyframe(target).outside)) {
            // Deleted, or the user has said that it is gone from here on.
            QMetaObject::invokeMethod(m_worker, "forget", Qt::QueuedConnection, Q_ARG(int, it->first));
            it = m_objects.erase(it);
            continue;
        }
        LiveAsk one;
        one.object = it->first;
        if (own) {
            const AnnoShape shape = track->keyframe(target).shape;
            one.fresh = true;
            one.box = shape.boundingRect() & image;
            one.outline = shape.type() == ShapeType::Polygon ? shape.points() : QVector<QPointF>();
        }
        asks.append(one);
        ++it;
    }
    send(target, qImageToBgrMat(picture), asks);
}

void LiveTrackRun::onLooked(quint64 requestId, const QVector<SamVideo::Outcome> &outcomes, const QString &error)
{
    if (requestId != m_request || !isRunning())
        return;
    if (!error.isEmpty() || outcomes.size() != m_asks.size()) {
        finish(error.isEmpty() ? tr("The model gave no answer.") : error);
        return;
    }
    const bool first = m_target == m_project->currentIndex() && (m_looked < 0 || m_looked == m_target);
    m_looked = m_target;
    if (first) {
        for (int i = 0; i < m_asks.size(); ++i) {
            if (const auto object = m_objects.find(m_asks.at(i).object); object != m_objects.end() && m_asks.at(i).fresh)
                noteMargin(&object->second, outcomes.at(i));
        }
        // The models know now what is where; the frame itself is as the user made it.
        setState(State::Running);
        m_shown.start();
        advance();
        return;
    }
    write(m_target, outcomes);
    m_project->goToFrame(m_target);
    m_shown.start();
    emit frameAdvanced(m_target);
    if (isRunning())
        afterFrame();
}

bool LiveTrackRun::isGuess(double sure, bool before, double *usual)
{
    if (*usual <= 0.0)
        *usual = sure;
    const double limit = std::min(kUnsure, 0.5 * *usual);
    const bool guess = sure < (before ? std::min(kUnsure, limit * 1.3) : limit);
    if (!guess)
        *usual = 0.9 * *usual + 0.1 * sure;
    return guess;
}

void LiveTrackRun::noteMargin(Object *object, const SamVideo::Outcome &seen)
{
    if (seen.visible)
        object->usual = double(seen.sure);
    object->margin = QMarginsF();
    object->size = 0.0;
    const QRectF drawn = object->shape.boundingRect();
    // Where the model sees something else than what was drawn, its box says nothing about it.
    if (object->shape.type() != ShapeType::Rect || object->shape.isRotated() || !seen.visible || covered(drawn, seen.box) < 0.6)
        return;
    object->size = std::sqrt(std::max(1.0, seen.box.width() * seen.box.height()));
    object->margin = QMarginsF(seen.box.left() - drawn.left(), seen.box.top() - drawn.top(), drawn.right() - seen.box.right(), drawn.bottom() - seen.box.bottom());
}

AnnoShape LiveTrackRun::moved(const Object &object, const SamVideo::Outcome &outcome) const
{
    const AnnoShape &shape = object.shape;
    AnnoShape next = shape;
    if (shape.type() == ShapeType::Polygon) {
        next = AnnoShape::makePolygon(outcome.outline, shape.labelId());
    } else if (shape.isRotated()) {
        // Turned as it was, and as much larger as what is seen of it.
        const QRectF was = shape.boundingRect();
        const double larger = std::sqrt(std::max(1e-6, outcome.box.width() * outcome.box.height()) / std::max(1e-6, was.width() * was.height()));
        QRectF box(0, 0, shape.rect().width() * larger, shape.rect().height() * larger);
        box.moveCenter(outcome.box.center());
        next = AnnoShape::makeRect(box, shape.labelId());
        next.setRotation(shape.rotation());
    } else {
        QRectF box = outcome.box;
        if (object.size > 0.0) {
            // As much more or less as the object has grown or shrunk.
            const double larger = std::sqrt(std::max(1.0, box.width() * box.height())) / object.size;
            const QRectF wide = box.marginsAdded(object.margin * larger);
            if (wide.width() >= 2.0 && wide.height() >= 2.0)
                box = wide;
            const QSizeF image(m_project->frameSize(m_target));
            if (image.width() > 0.0)
                box &= QRectF(QPointF(0, 0), image);
        }
        next = AnnoShape::makeRect(box, shape.labelId());
    }
    QVariantMap attributes = shape.attributes();
    attributes.remove(QLatin1String(kModelAttribute));
    attributes.remove(QLatin1String(kOccludedAttribute));
    attributes.insert(QLatin1String(kConfidenceAttribute), std::round(double(outcome.sure) * 1000.0) / 1000.0);
    next.setAttributes(attributes);
    next.setText(shape.text());
    next.setSource(ShapeSource::Tracked);
    next.setTrackId(shape.trackId());
    return next;
}

void LiveTrackRun::write(int frame, const QVector<SamVideo::Outcome> &outcomes)
{
    AnnotationController::KeyframeChanges changes;
    QStringList lost, unsure;
    for (int i = 0; i < outcomes.size(); ++i) {
        const auto found = m_objects.find(m_asks.at(i).object);
        if (found == m_objects.end())
            continue;
        Object &object = found->second;
        const AnnoTrack *track = std::as_const(*m_project).tracks().track(object.track);
        if (!track)
            continue;
        QMap<int, std::optional<TrackKeyframe>> &here = changes[object.track];
        // What tracking wrote before between the last frame and this one is out of date.
        for (auto it = track->keyframes().upperBound(m_project->currentIndex()); it != track->keyframes().cend() && it.key() < frame; ++it) {
            if (byTracking(it.value()))
                here.insert(it.key(), std::nullopt);
        }
        if (m_asks.at(i).fresh) {
            // The user's own: it stays, and the run goes on from it.
            object.shape = track->keyframe(frame).shape;
            object.lost = object.unsure = false;
            noteMargin(&object, outcomes.at(i));
            continue;
        }
        const SamVideo::Outcome &outcome = outcomes.at(i);
        const bool visible = outcome.visible && (object.shape.type() != ShapeType::Polygon || outcome.outline.size() >= 3);
        if (visible) {
            object.shape = moved(object, outcome);
            here.insert(frame, TrackKeyframe{object.shape, false, false});
            const bool guess = isGuess(double(outcome.sure), object.unsure, &object.usual);
            if (guess && !object.unsure)
                unsure.append(nameOf(object.track));
            object.unsure = guess;
            object.lost = false;
        } else {
            if (!object.lost) {
                AnnoShape gone = object.shape;
                gone.setSource(ShapeSource::Tracked);
                here.insert(frame, TrackKeyframe{gone, true, false});
                lost.append(nameOf(object.track));
            } else if (track->hasKeyframeAt(frame)) {
                here.insert(frame, std::nullopt);
            }
            object.lost = true;
        }
    }
    openStep();
    m_annotations->changeKeyframes(changes, tr("Track objects"));
    // As it is in the project now: that is what a correction is compared with.
    for (auto &one : m_objects) {
        if (const AnnoTrack *track = std::as_const(*m_project).tracks().track(one.second.track)) {
            if (const auto shape = track->shapeAt(frame))
                one.second.shape = *shape;
        }
    }
    ++m_frames;
    ++m_sincePause;
    ++m_sinceSearch;
    m_pendingLost.clear();
    if (!lost.isEmpty()) {
        m_pendingWhy = Why::Lost;
        m_pendingLost = tr("Not seen any more: %1. Has it left the picture, or is it hidden? Going on keeps looking for it.").arg(lost.join(QStringLiteral(", ")));
    } else if (!unsure.isEmpty()) {
        m_pendingWhy = Why::Unsure;
        m_pendingLost = tr("Not sure about: %1. Correct it if it is wrong, and go on.").arg(unsure.join(QStringLiteral(", ")));
    }
    emit said(tr("Frame %1: %2 of %3 objects seen").arg(frame + 1)
                  .arg(std::count_if(m_objects.cbegin(), m_objects.cend(), [](const auto &one) { return !one.second.lost; })).arg(int(m_objects.size())));
}

void LiveTrackRun::afterFrame()
{
    if (m_settings.pauseWhenLost && !m_pendingLost.isEmpty()) {
        holdHere(m_pendingWhy, m_pendingLost);
        return;
    }
    if (m_settings.pauseWhenNew && m_detectorWorks && m_sinceSearch >= m_settings.lookForNew) {
        lookForNew();
        return;
    }
    if (m_settings.pauseEvery > 0 && m_sincePause >= m_settings.pauseEvery) {
        holdHere(Why::Every, tr("%n frame(s) tracked. Have a look, and go on.", nullptr, m_sincePause));
        return;
    }
    waitThenGoOn();
}

void LiveTrackRun::waitThenGoOn()
{
    // What the model took counts: the frame was to be seen all that time.
    const qint64 left = m_settings.waitMs - (m_shown.isValid() ? m_shown.elapsed() : 0);
    m_wait.start(int(std::clamp<qint64>(left, 0, 5000)));
}

// ---- objects that are new in the picture --------------------------------------------------------

void LiveTrackRun::lookForNew()
{
    m_sinceSearch = 0;
    m_found->clearAll();
    m_detector->setTask(ModelTask::Detection);
    m_detector->detectorOptions() = DetectorOptions();
    m_detector->detectorOptions().confidenceThreshold = 0.5f;
    QString error;
    if (!m_detector->runOnFrame(m_looked, &error))
        onNewLookedFor(error);
}

void LiveTrackRun::onNewLookedFor(const QString &error)
{
    if (!isRunning())
        return;
    if (!error.isEmpty()) {
        // Said once; tracking itself does not depend on it.
        m_detectorWorks = false;
        emit said(tr("New objects are not looked for: %1").arg(error));
    }
    const QVector<AnnoShape> shapes = std::as_const(*m_project).resolvedShapes(m_looked);
    const LabelSchema &schema = std::as_const(*m_project).labelSchema();
    QVector<Prediction> fresh;
    for (Prediction one : m_found->allPredictions(m_looked)) {
        const auto label = std::find_if(schema.classes().cbegin(), schema.classes().cend(), [&one](const LabelClass &c) {
            return c.name.compare(one.modelClassName, Qt::CaseInsensitive) == 0 || c.trainingName().compare(one.modelClassName, Qt::CaseInsensitive) == 0;
        });
        if (label == schema.classes().cend())
            continue;
        const auto isThere = [&one](const QRectF &box) { return overlap(box, one.box) > kSameObject || covered(box, one.box) > 0.7; };
        if (std::any_of(shapes.cbegin(), shapes.cend(), [&](const AnnoShape &s) { return isThere(s.boundingRect()); }))
            continue;
        // One that was refused moves on as well: the memory of it goes along.
        const auto refused = std::find_if(m_refused.begin(), m_refused.end(),
                                          [&one](const Refused &r) { return r.name == one.modelClassName && overlap(r.box, one.box) > 0.2; });
        if (refused != m_refused.end()) {
            refused->box = one.box;
            continue;
        }
        one.labelId = label->id;
        one.id = QStringLiteral("live-%1-%2").arg(m_looked).arg(fresh.size());
        fresh.append(one);
    }
    m_found->clearAll();
    if (!fresh.isEmpty() && !m_pauseWanted) {
        m_offered.clear();
        m_offeredOn = m_looked;
        for (const Prediction &one : std::as_const(fresh))
            m_offered.insert(one.id, {one.box, one.modelClassName});
        m_suggestions->setFramePredictions(m_looked, m_suggestions->allPredictions(m_looked) + fresh);
        holdHere(Why::New, tr("%n new object(s), drawn dashed. Enter accepts all, a click one, Delete rejects. Then go on.", nullptr, int(fresh.size())));
        return;
    }
    afterFrame();
}

// Before going on: what was offered and not taken is not asked about again.
void LiveTrackRun::settleSuggestions()
{
    if (m_offeredOn < 0)
        return;
    const QVector<AnnoShape> shapes = std::as_const(*m_project).resolvedShapes(m_offeredOn);
    for (auto it = m_offered.cbegin(); it != m_offered.cend(); ++it) {
        m_suggestions->remove(m_offeredOn, it.key());
        if (std::none_of(shapes.cbegin(), shapes.cend(), [&](const AnnoShape &s) { return overlap(s.boundingRect(), it->box) > kSameObject; }))
            m_refused.append(it.value());
    }
    m_offered.clear();
    m_offeredOn = -1;
}

// ---- pausing and ending -------------------------------------------------------------------------

void LiveTrackRun::openStep()
{
    if (m_stepOpen)
        return;
    m_stepOpen = true;
    m_annotations->beginCompound(tr("Track objects"));
}

void LiveTrackRun::closeStep()
{
    if (!m_stepOpen)
        return;
    m_stepOpen = false;
    m_annotations->endCompound();
}

void LiveTrackRun::holdHere(Why why, const QString &text)
{
    m_wait.stop();
    m_pauseWanted = false;
    closeStep();
    setState(State::Paused);
    emit said(text);
    emit paused(why, text);
}

void LiveTrackRun::pause()
{
    if (!isRunning())
        return;
    m_pauseWanted = true;
    if (m_wait.isActive()) {
        m_wait.stop();
        advance();
    }
}

void LiveTrackRun::stop()
{
    finish(QString());
}

void LiveTrackRun::abort()
{
    if (m_state == State::Idle)
        return;
    m_offeredOn = -1;       // those are of another source now
    m_offered.clear();
    m_detector->abort();
    finish(QString());
}

void LiveTrackRun::finish(const QString &error)
{
    if (m_state == State::Idle)
        return;
    m_wait.stop();
    ++m_request;            // an answer on its way belongs to nobody
    if (m_detector->isRunning())
        m_detector->cancel();
    settleSuggestions();
    closeStep();
    const int objects = int(m_objects.size()), frames = m_frames;
    m_objects.clear();
    m_looked = -1;
    m_pauseWanted = false;
    setState(State::Idle);
    emit said(!error.isEmpty() ? error : frames > 0 ? tr("%n frame(s) tracked.", nullptr, frames) : tr("Stopped"));
    emit finished(objects, frames, error);
}

void LiveTrackRun::release()
{
    if (isActive())
        return;
    m_detector->release();
    if (!m_worker)
        return;
    m_loadedKey.clear();
    QMetaObject::invokeMethod(m_worker, "release", Qt::QueuedConnection);
}

QList<int> LiveTrackRun::lostTracks() const
{
    QList<int> tracks;
    for (const auto &one : m_objects) {
        if (one.second.lost)
            tracks.append(one.second.track);
    }
    return tracks;
}

void LiveTrackRun::hasLeft(int trackId)
{
    if (m_state != State::Paused)
        return;
    for (auto it = m_objects.begin(); it != m_objects.end(); ++it) {
        if (it->second.track != trackId || !it->second.lost)
            continue;
        QMetaObject::invokeMethod(m_worker, "forget", Qt::QueuedConnection, Q_ARG(int, it->first));
        m_objects.erase(it);
        emit stateChanged();
        return;
    }
}

void LiveTrackRun::placeHere(int trackId)
{
    if (m_state != State::Paused)
        return;
    for (const auto &one : m_objects) {
        if (one.second.track != trackId || !one.second.lost)
            continue;
        AnnoShape shape = one.second.shape;
        shape.setSource(ShapeSource::Manual);
        AnnotationController::KeyframeChanges changes;
        changes[trackId].insert(m_project->currentIndex(), TrackKeyframe{shape, false, false});
        m_annotations->changeKeyframes(changes, tr("Place it here"));
        emit stateChanged();
        return;
    }
}
