#include "suggestrun.h"

#include "autoannotator.h"
#include "classproposer.h"
#include "modelmanager.h"

#include "../core/project.h"

#include <QTimer>

#include <algorithm>
#include <cmath>

SuggestRun::SuggestRun(Project *project, AnnotationController *annotations, PredictionStore *store, PredictionController *predictions, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_store(store)
    , m_annotator(new AutoAnnotator(project, &m_found, this))
    , m_tracker(new AutoTrackRun(project, annotations, predictions, this))
    , m_seeing(new VlmFindRun(project, &m_found, this))
    , m_writer(new DraftWriter(project, annotations, this))
{
    m_found.setScoreThreshold(0.0);
    connect(m_annotator, &AutoAnnotator::progress, this, [this](int done, int, int) { say(m_plan.outlines ? tr("Looking for objects and their outlines") : tr("Looking for objects"), done); });
    connect(m_annotator, &AutoAnnotator::finished, this, [this](int, int, const QString &error) { takeObjects(error); });
    connect(m_tracker, &AutoTrackRun::progress, this, [this](int done, int total, int) { emit progress(tr("Looking for objects in the video"), done, total); });
    connect(m_tracker, &AutoTrackRun::finished, this, [this](int tracks, int, const QString &error) {
        if (!m_running)
            return;
        m_summary.tracks += tracks;
        if (!error.isEmpty() && !m_pausing)
            end(error);
        else
            nextStep();
    });
    connect(m_seeing, &VlmFindRun::progress, this, [this](int done, int) { say(m_step == Step::Classes ? tr("Classes of the images") : tr("Looking for objects"), done); });
    connect(m_seeing, &VlmFindRun::finished, this, [this] {
        if (!m_running)
            return;
        const VlmFindRun::Summary &now = m_seeing->summary();
        m_summary.problems += now.problems.mid(0, 5);
        if (m_step == Step::Classes) {
            m_imageClasses.insert(m_seeing->imageClasses());
            m_summary.classified += now.found;
            if (!now.error.isEmpty())
                end(now.error);
            else
                nextStep();
            return;
        }
        takeObjects(now.error);
    });
    connect(m_writer, &DraftWriter::progress, this, [this](int done, int) { say(m_plan.captions || m_plan.questions > 0 ? tr("Writing texts") : tr("Reading words"), done); });
    connect(m_writer, &DraftWriter::finished, this, [this] {
        if (!m_running)
            return;
        const DraftWriter::Summary &now = m_writer->summary();
        m_summary.texts += now.texts + now.shapes;
        m_summary.problems += now.problems.mid(0, 5);
        if (!now.error.isEmpty())
            end(now.error);
        else
            nextStep();
    });
}

SuggestRun::~SuggestRun()
{
    m_running = false;
    for (QObject *one : {static_cast<QObject *>(m_annotator), static_cast<QObject *>(m_tracker), static_cast<QObject *>(m_seeing), static_cast<QObject *>(m_writer)})
        one->disconnect(this);
}

QHash<QString, QString> SuggestRun::knownAs(const QStringList &classes, const QStringList &known)
{
    // Other words for what the detectors know.
    static const QHash<QString, QString> same{{"pedestrian", "person"}, {"man", "person"}, {"woman", "person"}, {"child", "person"}, {"human", "person"}, {"worker", "person"}, {"bike", "bicycle"}, {"cycle", "bicycle"},
                                              {"motorbike", "motorcycle"}, {"scooter", "motorcycle"}, {"automobile", "car"}, {"sedan", "car"}, {"lorry", "truck"}, {"plane", "airplane"}, {"aeroplane", "airplane"}, {"aircraft", "airplane"},
                                              {"ship", "boat"}, {"traffic signal", "traffic light"}, {"hydrant", "fire hydrant"}, {"sofa", "couch"}, {"television", "tv"}, {"monitor", "tv"}, {"mobile phone", "cell phone"},
                                              {"phone", "cell phone"}, {"smartphone", "cell phone"}, {"table", "dining table"}, {"plant", "potted plant"}, {"ball", "sports ball"}, {"fridge", "refrigerator"}, {"mug", "cup"},
                                              {"bag", "handbag"}, {"rucksack", "backpack"}, {"racket", "tennis racket"}, {"notebook", "laptop"}, {"puppy", "dog"}, {"kitten", "cat"}};
    QHash<QString, QString> out;
    for (const QString &name : classes) {
        const QString plain = ClassProposer::singular(name);
        for (const QString &candidate : {name.simplified().toLower(), plain, same.value(plain)}) {
            const auto there = std::find_if(known.cbegin(), known.cend(), [&](const QString &one) { return !candidate.isEmpty() && one.compare(candidate, Qt::CaseInsensitive) == 0; });
            if (there != known.cend()) {
                // Two of the user's for one of the detector's: the first keeps it.
                if (!out.contains(*there))
                    out.insert(*there, name);
                break;
            }
        }
    }
    return out;
}

SuggestRun::Advice SuggestRun::adviceFor(const QStringList &classes)
{
    const ModelManager &manager = ModelManager::instance();
    const QString detector = manager.selectedModelId(ModelTask::Detection), byText = manager.selectedModelId(ModelTask::TextDetection);
    QStringList known;
    if (const ModelSpec *spec = manager.isUsable(detector) ? manager.registry().model(detector) : nullptr)
        known = manager.registry().classNamesFor(*spec);
    const QHash<QString, QString> named = knownAs(classes, known);
    if (!classes.isEmpty() && named.size() == classes.size())
        return {Finder::Detector, tr("The detector knows all of these and is the quickest. On thermal and other unusual images a large model that sees often finds more.")};
    if (manager.isUsable(byText))
        return {Finder::ByText, tr("The detector does not know all of these. This model finds what is written.")};
    if (!named.isEmpty() && named.size() * 2 >= classes.size())
        return {Finder::Seeing, tr("The detector knows only %1 of these %2; the model that sees looks for all of them.").arg(named.size()).arg(classes.size())};
    return {Finder::Seeing, tr("The detector does not know these. The model that sees looks for them. Large ones give good boxes, small ones often do not: try a few images.")};
}

bool SuggestRun::start(const QList<int> &frames, const Plan &plan, QString *error)
{
    if (m_running) {
        *error = tr("It is running already.");
        return false;
    }
    if (plan.isEmpty()) {
        *error = tr("Tick what is to be suggested.");
        return false;
    }
    if (plan.objects && plan.classes.isEmpty()) {
        *error = tr("Say which objects to look for, or have classes proposed.");
        return false;
    }
    if (plan.needsServer()) {
        if (plan.server.model.isEmpty()) {
            *error = tr("Choose the model that writes and sees.");
            return false;
        }
        if (!ChatServer::mayAsk(plan.server, error))
            return false;
    }
    if (plan.words && !DraftWriter::readerReady(error))
        return false;
    if (frames.isEmpty()) {
        *error = tr("There are no images to look at.");
        return false;
    }
    m_names.clear();
    if (plan.objects && plan.finder != Finder::Seeing) {
        const ModelManager &manager = ModelManager::instance();
        const QString id = manager.selectedModelId(plan.finder == Finder::ByText ? ModelTask::TextDetection : ModelTask::Detection);
        if (!manager.isUsable(id, error))
            return false;
        if (plan.finder == Finder::Detector) {
            const ModelSpec *spec = manager.registry().model(id);
            m_names = knownAs(plan.classes, spec ? manager.registry().classNamesFor(*spec) : QStringList());
            if (m_names.isEmpty()) {
                *error = tr("The detector knows none of these classes. Choose another way to find them.");
                return false;
            }
        }
    }
    m_plan = plan;
    m_plan.tracks = plan.objects && plan.tracks && plan.finder != Finder::Seeing;
    m_summary = Summary();
    if (m_plan.finder == Finder::Detector && m_plan.objects && m_names.size() < plan.classes.size()) {
        QStringList unknown;
        const QStringList found = m_names.values();
        for (const QString &one : plan.classes) {
            if (!found.contains(one))
                unknown << one;
        }
        m_summary.problems << tr("the detector does not know: %1").arg(unknown.join(QStringLiteral(", ")));
    }
    m_imageClasses.clear();
    m_left = frames;
    m_total = int(frames.size());
    m_failedBatches = 0;
    m_running = true;
    m_pausing = false;
    QTimer::singleShot(0, this, [this] {
        if (m_running)
            nextBatch();
    });
    return true;
}

void SuggestRun::pause()
{
    if (!m_running || m_pausing)
        return;
    m_pausing = true;
    m_annotator->cancel();
    m_tracker->cancel();
    if (m_seeing->isRunning())
        m_seeing->stop();
    else if (m_writer->isRunning())
        m_writer->stop();
}

void SuggestRun::abort()
{
    if (!m_running)
        return;
    m_running = false;
    m_left.clear();
    m_annotator->abort();
    m_tracker->abort();
    m_seeing->stop();
    m_writer->stop();
    m_found.clearAll();
    emit finished();
}

void SuggestRun::end(const QString &error)
{
    m_running = false;
    m_summary.error = error;
    m_summary.paused = m_pausing && error.isEmpty();
    m_found.clearAll();
    if (m_left.isEmpty()) {
        // Room for the next model; a run that goes on needs them again.
        m_annotator->release();
        m_writer->release();
    }
    emit finished();
}

void SuggestRun::say(const QString &what, int within)
{
    if (m_running)
        emit progress(what, std::min(m_total, m_total - int(m_left.size()) + within), m_total);
}

void SuggestRun::nextBatch()
{
    if (m_pausing || m_left.isEmpty()) {
        end(QString());
        return;
    }
    // Tracks need to see the whole of the video.
    m_batch = m_plan.tracks ? m_left : m_left.mid(0, kBatch);
    m_steps.clear();
    if (m_plan.objects)
        m_steps << Step::Objects;
    if (m_plan.words || m_plan.captions || m_plan.questions > 0)
        m_steps << Step::Texts;
    if (!m_plan.imageClasses.isEmpty())
        m_steps << Step::Classes;
    nextStep();
}

void SuggestRun::nextStep()
{
    if (m_steps.isEmpty()) {
        m_summary.images += int(m_batch.size());
        m_left = m_left.mid(m_batch.size());
        nextBatch();
        return;
    }
    if (m_pausing) {
        end(QString());    // this batch is done once more, from the beginning
        return;
    }
    m_step = m_steps.takeFirst();
    QString error;
    // Texts and classes about each frame of a film would all be the same.
    QList<int> frames = m_batch;
    if (m_step != Step::Objects && m_project->isVideoSource()) {
        const int apart = std::max(1, int(std::lround(5.0 * std::max(1.0, m_project->frameRate()))));
        frames.clear();
        for (int frame : std::as_const(m_batch)) {
            if (frame % apart == 0 || (m_batch.size() < apart && frame == m_batch.first()))
                frames << frame;
        }
        if (frames.isEmpty()) {
            nextStep();
            return;
        }
    }
    bool ok = false;
    switch (m_step) {
    case Step::Objects: {
        const ModelTask task = m_plan.finder == Finder::ByText ? ModelTask::TextDetection : ModelTask::Detection;
        if (m_plan.tracks) {
            AutoTrackRun::Settings settings;
            settings.task = task;
            settings.phrases = m_plan.classes;
            settings.onlyClasses = m_names.keys();
            settings.names = m_names;
            settings.from = frames.first();
            settings.to = frames.last();
            settings.score = m_plan.score;
            const double rate = m_project->clipRate() > 0.0 ? m_project->clipRate() : 25.0;
            settings.every = std::clamp(int(std::lround(rate / 6.0)), 1, 10);
            settings.suggestTo = m_store;
            ok = m_tracker->start(settings, &error);
            break;
        }
        m_found.clearAll();
        if (m_plan.finder == Finder::Seeing) {
            VlmFindRun::Setup setup;
            setup.server = m_plan.server;
            setup.boxes = true;
            setup.classes = m_plan.classes;
            setup.about = m_plan.about;
            ok = m_seeing->start(frames, setup, &error);
            break;
        }
        m_annotator->setTask(task);
        m_annotator->setMakesOutlines(m_plan.outlines);
        DetectorOptions &options = m_annotator->detectorOptions();
        options = DetectorOptions();
        options.confidenceThreshold = m_plan.score;
        options.phrases = m_plan.classes;
        ok = m_annotator->runOnFrames(frames, &error);
        break;
    }
    case Step::Texts: {
        DraftWriter::Options options;
        options.captions = m_plan.captions;
        options.questions = m_plan.questions;
        options.words = m_plan.words ? DraftWriter::Words::Reader : DraftWriter::Words::None;
        options.languages = m_plan.languages;
        options.about = m_plan.about;
        ok = m_writer->start(frames, options, m_plan.server, &error);
        break;
    }
    case Step::Classes: {
        VlmFindRun::Setup setup;
        setup.server = m_plan.server;
        setup.boxes = false;
        setup.classes = m_plan.imageClasses;
        setup.onlyOne = m_plan.onlyOneClass;
        setup.about = m_plan.about;
        ok = m_seeing->start(frames, setup, &error);
        break;
    }
    }
    if (!ok)
        end(error);
}

void SuggestRun::takeObjects(const QString &error)
{
    if (!m_running || m_step != Step::Objects)
        return;
    if (!error.isEmpty() && !m_pausing) {
        end(error);
        return;
    }
    // Of what the detector knows only what was asked for, by the user's names. With what is
    // suggested already from tracks nothing is done.
    for (int frame : m_found.frames()) {
        QVector<Prediction> kept;
        for (Prediction one : m_found.allPredictions(frame)) {
            if (m_plan.finder == Finder::Detector) {
                const auto name = m_names.constFind(one.modelClassName);
                if (name == m_names.constEnd())
                    continue;
                one.modelClassName = name.value();
            }
            one.id.clear();
            kept.append(one);
        }
        m_summary.objects += int(kept.size());
        m_store->setFramePredictions(frame, kept);
    }
    m_found.clearAll();
    nextStep();
}
