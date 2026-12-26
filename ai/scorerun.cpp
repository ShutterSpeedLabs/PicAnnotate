#include "scorerun.h"

#include "autoannotator.h"
#include "labelmistakes.h"
#include "modelmanager.h"

#include "../core/project.h"

#include <algorithm>

ScoreRun::ScoreRun(Project *project, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_detector(new AutoAnnotator(project, &m_found, this))
{
    connect(m_detector, &AutoAnnotator::progress, this, [this](int done, int total, int) { emit progress(done, total); });
    connect(m_detector, &AutoAnnotator::finished, this, [this](int, int, const QString &error) {
        ModelRun run;
        run.name = m_settings.name;
        run.when = QDateTime::currentDateTime();
        run.known = m_known;
        run.outlines = m_settings.task == ModelTask::Segmentation;
        run.frames = m_found.lookedAt(m_detector->runKey()).values();
        std::sort(run.frames.begin(), run.frames.end());
        for (int frame : std::as_const(run.frames))
            run.found += ModelRuns::foundIn(*m_project, frame, m_found.allPredictions(frame));
        m_found.clearAll();
        m_running = false;
        m_detector->release();
        // Of another source its frames mean nothing any more.
        emit finished(m_aborted ? ModelRun() : run, m_cancelled && !m_aborted ? QString() : error);
    });
}

QList<int> ScoreRun::framesToScore(const Project &project)
{
    QList<int> frames = LabelMistakeRun::labelledFrames(project);
    frames.removeIf([&project](int frame) { return project.annotationsAt(frame).isLeftOut(); });
    return frames;
}

bool ScoreRun::start(const Settings &settings, QString *error)
{
    if (m_running) {
        *error = tr("A model run is already in progress.");
        return false;
    }
    m_settings = settings;
    if (m_settings.frames.isEmpty())
        m_settings.frames = framesToScore(*m_project);
    if (m_settings.frames.isEmpty()) {
        *error = tr("There are no labels to compare with yet.");
        return false;
    }
    m_known = LabelMistakeRun::knownClasses(*m_project, settings.task);
    if (m_known.isEmpty()) {
        *error = tr("This model knows none of your classes, so there is nothing to compare.");
        return false;
    }
    if (m_settings.name.isEmpty()) {
        const ModelSpec *model = ModelManager::instance().selectedModel(settings.task);
        m_settings.name = model ? model->displayName.section(QStringLiteral(" — "), 0, 0) : modelTaskDisplayName(settings.task);
    }
    m_found.clearAll();
    m_cancelled = false;
    m_aborted = false;
    m_detector->setTask(settings.task);
    DetectorOptions &options = m_detector->detectorOptions();
    options = DetectorOptions();
    options.confidenceThreshold = settings.task == ModelTask::TextDetection ? 0.05f : 0.01f;
    options.nmsThreshold = 0.65f;   // as COCO's own evaluations of YOLO do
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

void ScoreRun::cancel()
{
    m_cancelled = true;
    m_detector->cancel();
}

void ScoreRun::abort()
{
    m_aborted = true;
    m_detector->abort();
}

QString ScoreRun::warning() const
{
    return m_detector->warning();
}
