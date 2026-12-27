#include "predictioncontroller.h"

#include "modelmanager.h"

#include "predictionstore.h"

#include "../core/annotationcontroller.h"
#include "../core/project.h"
#include "../trackers/detectionlinker.h"

#include <algorithm>
#include <cmath>
#include <utility>

PredictionController::PredictionController(Project *project, AnnotationController *annotations,
                                           PredictionStore *store, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_annotations(annotations)
    , m_store(store)
{
}

int PredictionController::resolveLabelId(const QString &modelClassName)
{
    if (modelClassName.isEmpty())
        return -1;

    LabelSchema &schema = m_project->labelSchema();

    if (const LabelClass *existing = schema.findClassByAnyName(modelClassName))
        return existing->id;

    if (!m_options.createMissingClasses)
        return -1;

    // ensureClass() is what every dataset importer uses, so a class created for
    // a detection is indistinguishable from one that arrived with a COCO file.
    const int id = schema.ensureClass(modelClassName);
    m_annotations->notifyLabelSchemaChanged();
    return id;
}

void PredictionController::beginAccept()
{
    m_whyLeft.clear();
    m_skeletonClasses.clear();
}

void PredictionController::noteLeft(const QString &why)
{
    if (!m_whyLeft.contains(why))
        m_whyLeft.append(why);
}

bool PredictionController::hasSkeletons(int labelId) const
{
    const QMap<int, FrameAnnotations> &stored = std::as_const(*m_project).storedFrames();
    for (const FrameAnnotations &frame : stored) {
        for (const AnnoShape &shape : frame.shapes()) {
            if (shape.labelId() == labelId && shape.type() == ShapeType::Skeleton)
                return true;
        }
    }
    const QMap<int, AnnoTrack> &tracks = std::as_const(*m_project).tracks().tracks();
    return std::any_of(tracks.cbegin(), tracks.cend(), [labelId](const AnnoTrack &track) {
        return track.labelId() == labelId && track.type() == ShapeType::Skeleton;
    });
}

bool PredictionController::pointsFit(const Prediction &prediction, int labelId)
{
    LabelSchema &schema = m_project->labelSchema();
    const LabelClass *label = schema.findClass(labelId);
    const int given = int(prediction.points.size()), wanted = schema.templateForClass(labelId).pointCount();
    if (!label || wanted == given)
        return true;

    // Without a layout of its own a class uses the usual 17 points, so they are its own as
    // soon as something is labelled with them.
    bool own = schema.findKeypointTemplate(label->keypointTemplateId) || m_skeletonClasses.contains(labelId);
    if (!own && hasSkeletons(labelId)) {
        m_skeletonClasses.insert(labelId);
        own = true;
    }
    if (own) {
        noteLeft(tr("The class \"%1\" has %2 key points, and the model gives %3. Your key points stay as they are. "
                    "To take the ones of the model, give your class another name first.")
                     .arg(label->name).arg(wanted).arg(given));
        return false;
    }

    KeypointTemplate skeleton;
    const ModelRegistry &registry = ModelManager::instance().registry();
    if (const ModelSpec *model = registry.model(prediction.modelId)) {
        if (const LabelSet *names = registry.labelSet(model->labelSetId))
            skeleton = names->skeletons.value(prediction.modelClassName);
    }
    if (skeleton.pointCount() != given) {
        QStringList numbers;
        for (int i = 0; i < given; ++i)
            numbers << QString::number(i + 1);
        skeleton = KeypointTemplate::fromNames(QString(), label->name, numbers);
    }
    // One of that name may belong to another class, which was renamed since.
    const QString name = QStringLiteral("%1-%2").arg(label->name.toLower().simplified().replace(QLatin1Char(' '), QLatin1Char('-'))).arg(given);
    skeleton.id = name;
    for (int i = 2; schema.findKeypointTemplate(skeleton.id) && schema.findKeypointTemplate(skeleton.id)->pointNames != skeleton.pointNames; ++i)
        skeleton.id = QStringLiteral("%1-%2").arg(name).arg(i);
    schema.addKeypointTemplate(skeleton);
    schema.setClassKeypointTemplate(labelId, skeleton.id);
    m_annotations->notifyLabelSchemaChanged();
    return true;
}

bool PredictionController::takeTrack(const Prediction &prediction)
{
    const int labelId = resolveLabelId(prediction.modelClassName);
    if (labelId < 0) {
        noteLeft(tr("The class has no match in the label schema, and \"Create missing classes on accept\" is off."));
        return false;
    }
    DetectionLinker::Object object;
    object.className = prediction.modelClassName;
    object.score = prediction.score;
    QVector<QPair<int, QString>> taken;
    for (int frame : m_store->frames()) {
        for (const Prediction &one : m_store->allPredictions(frame)) {
            if (one.track == prediction.track) {
                object.steps.append({frame, one.box, one.score});
                taken.append({frame, one.id});
            }
        }
    }
    const ProjectAnnotationState before = m_project->annotationState();
    const int trackId = m_project->tracks().createTrack(labelId, ShapeType::Rect);
    AnnoTrack *track = m_project->tracks().track(trackId);
    const double rate = m_project->clipRate() > 0.0 ? m_project->clipRate() : 25.0;
    for (const DetectionLinker::Keyframe &key : DetectionLinker::keyframes(object, 0.05, std::max(3, int(std::lround(rate / 3.0))))) {
        AnnoShape shape = AnnoShape::makeRect(key.rect & QRectF(QPointF(0, 0), QSizeF(m_project->frameSize(key.frame))), labelId);
        shape.setSource(ShapeSource::Tracked);
        shape.setTrackId(trackId);
        shape.setAttribute(QLatin1String(kConfidenceAttribute), std::round(double(object.score) * 1000.0) / 1000.0);
        if (!prediction.modelId.isEmpty())
            shape.setAttribute(QLatin1String(kModelAttribute), prediction.modelId);
        track->setKeyframe(key.frame, shape, key.gone);
    }
    m_annotations->recordProjectStateChange(before, m_project->annotationState(), tr("Accept a track"));
    m_annotations->notifyTracksChanged();
    for (const auto &[frame, id] : std::as_const(taken))
        m_store->remove(frame, id);
    return true;
}

void PredictionController::rejectTrack(const QString &track)
{
    for (int frame : m_store->frames()) {
        for (const Prediction &one : m_store->allPredictions(frame)) {
            if (one.track == track)
                m_store->remove(frame, one.id);
        }
    }
}

bool PredictionController::take(int frame, const Prediction &prediction)
{
    if (!prediction.track.isEmpty())
        return takeTrack(prediction);
    const int labelId = resolveLabelId(prediction.modelClassName);
    if (labelId < 0) {
        noteLeft(tr("The class has no match in the label schema, and \"Create missing classes on accept\" is off."));
        return false;
    }
    if (prediction.isSkeleton() && !pointsFit(prediction, labelId))
        return false;

    Prediction wanted = prediction;
    if (!m_options.preferPolygons && prediction.hasPolygon()) {
        wanted.type = ShapeType::Rect;
        wanted.points = {prediction.box.topLeft(), prediction.box.bottomRight()};
    }
    m_annotations->addShape(frame, wanted.toShape(labelId));
    m_store->remove(frame, prediction.id);
    return true;
}

bool PredictionController::acceptOne(int frame, const QString &id)
{
    beginAccept();
    const Prediction *found = m_store->prediction(frame, id);
    if (!found)
        return false;

    // Copy before mutating the store: accepting removes the entry, which
    // invalidates the pointer.
    const Prediction prediction = *found;
    if (prediction.score < m_store->scoreThreshold() || !take(frame, prediction))
        return false;

    emit accepted(1, 0);
    return true;
}

int PredictionController::acceptFrameInternal(int frame)
{
    int taken = 0;
    for (const Prediction &prediction : m_store->visiblePredictions(frame))
        taken += // gone meanwhile with the rest of its track: not once more
            !m_store->prediction(frame, prediction.id) ? 0 : take(frame, prediction) ? 1 : 0;
    return taken;
}

int PredictionController::acceptFrame(int frame)
{
    beginAccept();
    const int before = m_store->visibleCount(frame);
    if (before == 0)
        return 0;

    m_annotations->beginCompound(
        QStringLiteral("Accept %1 prediction(s) on frame %2").arg(before).arg(frame + 1));
    const int taken = acceptFrameInternal(frame);
    m_annotations->endCompound();

    emit accepted(taken, before - taken);
    return taken;
}

int PredictionController::acceptAll()
{
    beginAccept();
    const int before = m_store->totalVisibleCount();
    if (before == 0)
        return 0;

    // frames() is snapshotted first: accepting removes entries, which would
    // otherwise mutate the map being iterated.
    const QList<int> frames = m_store->frames();

    m_annotations->beginCompound(QStringLiteral("Accept %1 prediction(s)").arg(before));
    int taken = 0;
    for (int frame : frames)
        taken += acceptFrameInternal(frame);
    m_annotations->endCompound();

    emit accepted(taken, before - taken);
    return taken;
}

void PredictionController::rejectOne(int frame, const QString &id)
{
    if (const Prediction *one = m_store->prediction(frame, id); one && !one->track.isEmpty()) {
        rejectTrack(QString(one->track));
        return;
    }
    m_store->remove(frame, id);
}

void PredictionController::rejectFrame(int frame)
{
    QSet<QString> tracks;
    for (const Prediction &one : m_store->allPredictions(frame)) {
        if (!one.track.isEmpty())
            tracks.insert(one.track);
    }
    for (const QString &track : std::as_const(tracks))
        rejectTrack(track);
    m_store->clearFrame(frame);
}

void PredictionController::rejectAll()
{
    m_store->clearAll();
}
