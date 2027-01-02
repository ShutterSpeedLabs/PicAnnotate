#include "labelmistakes.h"

#include "autoannotator.h"
#include "modelmanager.h"

#include "../core/project.h"
#include "../io/imageobjects.h"

#include <algorithm>
#include <cmath>

namespace {

double area(const QRectF &r)
{
    return std::max(0.0, r.width()) * std::max(0.0, r.height());
}

double shared(const QRectF &a, const QRectF &b)
{
    const QRectF both = a & b;
    return both.isValid() ? area(both) : 0.0;
}

double overlap(const QRectF &a, const QRectF &b)
{
    const double both = shared(a, b);
    return both / std::max(1e-6, area(a) + area(b) - both);
}

} // namespace

QString LabelMistake::key() const
{
    // The model's boxes move by a pixel from run to run.
    const QPointF middle = found.box.center();
    return QStringLiteral("%1/%2/%3/%4,%5").arg(int(kind)).arg(frame).arg(shape)
        .arg(shape.isEmpty() ? qRound(middle.x() / 16.0) : 0).arg(shape.isEmpty() ? qRound(middle.y() / 16.0) : 0);
}

QString LabelMistakes::refOf(const AnnoShape &shape)
{
    return shape.ref();
}

QVector<LabelMistake> LabelMistakes::onFrame(int frame, const QVector<AnnoShape> &shapes, const QVector<Prediction> &found,
                                             const std::function<int(const QString &)> &labelOf, const QSet<int> &known,
                                             const Options &options, const QSize &imageSize)
{
    constexpr double kSameObject = 0.3;     // less in common, and it is another object
    constexpr double kSamePlace = 0.6;      // for two classes on one object

    struct Label { const AnnoShape *shape; QRectF box; int match = -1; double fits = 0.0; };
    QVector<Label> labels;
    QVector<QRectF> crowds;
    for (const ImageObject &object : ImageObject::of(shapes)) {
        const AnnoShape &shape = object.first();
        if (shape.type() != ShapeType::Rect && shape.type() != ShapeType::Polygon)
            continue;
        if (object.isCrowd())
            crowds.append(object.box(imageSize));
        else
            labels.append({&shape, object.box(imageSize)});
    }
    // What the project has no class for is not its business.
    struct Seen { const Prediction *one; int labelId; bool taken = false; };
    QVector<Seen> seen;
    for (const Prediction &one : found) {
        const int labelId = labelOf(one.modelClassName);
        if (labelId >= 0)
            seen.append({&one, labelId});
    }

    // Each label and what was found of its class, the closest pairs first.
    struct Pair { double fits; int label, seen; };
    QVector<Pair> pairs;
    for (int l = 0; l < labels.size(); ++l) {
        for (int s = 0; s < seen.size(); ++s) {
            const double fits = seen.at(s).labelId == labels.at(l).shape->labelId() ? overlap(labels.at(l).box, seen.at(s).one->box) : 0.0;
            if (fits >= kSameObject)
                pairs.append({fits, l, s});
        }
    }
    std::stable_sort(pairs.begin(), pairs.end(), [](const Pair &a, const Pair &b) { return a.fits > b.fits; });
    for (const Pair &pair : std::as_const(pairs)) {
        if (labels.at(pair.label).match >= 0 || seen.at(pair.seen).taken)
            continue;
        labels[pair.label].match = pair.seen;
        labels[pair.label].fits = pair.fits;
        seen[pair.seen].taken = true;
    }

    QVector<LabelMistake> out;
    for (const Label &label : std::as_const(labels)) {
        const double side = std::min(label.box.width(), label.box.height());
        LabelMistake one;
        one.frame = frame;
        one.shape = refOf(*label.shape);
        one.labelId = label.shape->labelId();
        if (label.match >= 0) {
            const Prediction &match = *seen.at(label.match).one;
            // A pixel counts for much on a small object, for the model and for people.
            const double wanted = side < 32.0 ? 0.45 : 0.65;
            if (label.fits < wanted && match.score >= options.sure && side >= options.leastSide) {
                one.kind = LabelMistake::Kind::Loose;
                one.found = match;
                one.likely = double(match.score) * std::min(1.0, 0.4 + (wanted - label.fits));
                out.append(one);
            }
            continue;
        }
        if (side < options.leastSide)
            continue;
        int other = -1;
        bool half = false;   // something of its class is there that fits badly
        for (int s = 0; s < seen.size(); ++s) {
            const double fits = overlap(label.box, seen.at(s).one->box);
            if (seen.at(s).labelId == one.labelId)
                half = half || fits >= 0.15 || shared(label.box, seen.at(s).one->box) > 0.6 * area(label.box);
            else if (fits >= kSamePlace && seen.at(s).one->score >= options.sure
                     && (other < 0 || seen.at(s).one->score > seen.at(other).one->score))
                other = s;
        }
        if (other >= 0) {
            seen[other].taken = true;
            one.kind = LabelMistake::Kind::OtherClass;
            one.found = *seen.at(other).one;
            one.likely = one.found.score;
            out.append(one);
        } else if (!half && known.contains(one.labelId)) {
            // What a person marked as hidden a model often does not see.
            const bool hidden = label.shape->attributes().value(QLatin1String(kOccludedAttribute)).toBool();
            one.kind = LabelMistake::Kind::NothingThere;
            one.likely = std::clamp(side / 100.0, 0.1, 1.0) * (hidden ? 0.25 : 0.7);
            out.append(one);
        }
    }
    for (const Seen &one : std::as_const(seen)) {
        if (one.taken || one.one->score < options.sure)
            continue;
        const QRectF &box = one.one->box;
        const auto covers = [&box](const QRectF &other) { return shared(box, other) > 0.5 * area(box); };
        const bool labelled = std::any_of(labels.cbegin(), labels.cend(),
                                          [&](const Label &label) { return overlap(label.box, box) >= kSameObject
                                                                           || (label.shape->labelId() == one.labelId && covers(label.box)); });
        if (labelled || std::any_of(crowds.cbegin(), crowds.cend(), covers))
            continue;
        LabelMistake missing;
        missing.kind = LabelMistake::Kind::Missing;
        missing.frame = frame;
        missing.labelId = one.labelId;
        missing.found = *one.one;
        missing.likely = one.one->score;
        out.append(missing);
    }
    return out;
}

LabelMistakeRun::LabelMistakeRun(Project *project, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_detector(new AutoAnnotator(project, &m_found, this))
{
    qRegisterMetaType<QVector<LabelMistake>>("QVector<LabelMistake>");
    connect(m_detector, &AutoAnnotator::progress, this, [this](int done, int total, int) { emit progress(done, total); });
    connect(m_detector, &AutoAnnotator::finished, this, [this](int, int, const QString &error) {
        // Only what the detector looked at: a frame that could not be read has no mistakes.
        const QSet<int> looked = m_found.lookedAt(m_detector->runKey());
        for (int frame : std::as_const(m_settings.frames)) {
            if (looked.contains(frame) && (error.isEmpty() || m_cancelled))
                compare(frame);
        }
        std::stable_sort(m_mistakes.begin(), m_mistakes.end(),
                         [](const LabelMistake &a, const LabelMistake &b) { return a.likely > b.likely; });
        const QVector<LabelMistake> mistakes = m_mistakes;
        m_mistakes.clear();
        m_found.clearAll();
        m_running = false;
        m_detector->release();
        emit finished(mistakes, m_cancelled ? QString() : error);
    });
}

QList<int> LabelMistakeRun::labelledFrames(const Project &project)
{
    QSet<int> frames;
    for (int frame : project.tracks().coveredFrames())
        frames.insert(frame);
    const auto &stored = project.storedFrames();
    for (auto it = stored.constBegin(); it != stored.constEnd(); ++it) {
        if (it.value().status() != ReviewStatus::Skipped && (!it.value().isEmpty() || it.value().boxesComplete()))
            frames.insert(it.key());
    }
    QList<int> sorted(frames.cbegin(), frames.cend());
    std::sort(sorted.begin(), sorted.end());
    return sorted;
}

QSet<int> LabelMistakeRun::knownClasses(const Project &project, ModelTask task)
{
    QSet<int> known;
    if (task == ModelTask::TextDetection) {
        for (const LabelClass &label : project.labelSchema().classes())
            known.insert(label.id);
        return known;
    }
    const ModelManager &manager = ModelManager::instance();
    if (const ModelSpec *model = manager.selectedModel(task)) {
        const QStringList names = manager.registry().classNamesFor(*model);
        for (const QString &name : names) {
            if (const LabelClass *label = project.labelSchema().findClassByAnyName(name))
                known.insert(label->id);
        }
    }
    return known;
}

bool LabelMistakeRun::start(const Settings &settings, QString *error)
{
    if (m_running) {
        *error = tr("A model run is already in progress.");
        return false;
    }
    m_settings = settings;
    if (m_settings.frames.isEmpty())
        m_settings.frames = labelledFrames(*m_project);
    if (m_settings.frames.isEmpty()) {
        *error = tr("There are no labels to check yet.");
        return false;
    }
    m_known = knownClasses(*m_project, settings.task);
    if (m_known.isEmpty()) {
        *error = tr("The detector knows none of your classes. Look by the names of the classes instead.");
        return false;
    }
    m_mistakes.clear();
    m_found.clearAll();
    m_cancelled = false;
    m_detector->setTask(settings.task);
    DetectorOptions &options = m_detector->detectorOptions();
    options = DetectorOptions();
    // Also what the model is unsure of: a label where it sees at least something is
    // not doubted.
    options.confidenceThreshold = settings.task == ModelTask::TextDetection ? 0.15f : 0.1f;
    if (settings.task == ModelTask::TextDetection) {
        for (const LabelClass &label : m_project->labelSchema().classes())
            options.phrases << label.trainingName();
        options.phrases.removeAll(QString());
        options.phrases.removeDuplicates();
    }
    m_running = true;
    emit started(int(m_settings.frames.size()));
    if (!m_detector->runOnFrames(m_settings.frames, error)) {
        m_running = false;
        return false;
    }
    return true;
}

void LabelMistakeRun::cancel()
{
    m_cancelled = true;
    m_detector->cancel();
}

void LabelMistakeRun::abort()
{
    m_detector->abort();
}

void LabelMistakeRun::compare(int frame)
{
    const Project &project = *m_project;
    m_mistakes += LabelMistakes::onFrame(frame, project.resolvedShapes(frame), m_found.allPredictions(frame),
                                         [&project](const QString &name) {
                                             const LabelClass *label = project.labelSchema().findClassByAnyName(name);
                                             return label ? label->id : -1;
                                         },
                                         m_known, m_settings.options, project.frameSize(frame));
}
