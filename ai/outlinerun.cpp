#include "outlinerun.h"

#include "patientframes.h"

#include "../core/annotationcontroller.h"
#include "../core/project.h"
#include "../trackers/cvimageconvert.h"

#include <QThread>

void OutlineWorker::configure(const SamSegmenter::Config &config)
{
    QString error;
    const bool ok = m_segmenter.load(config, &error);
    emit configured(ok, error);
}

void OutlineWorker::trace(quint64 requestId, const cv::Mat &image, const QVector<QRectF> &boxes)
{
    QVector<TracedOutline> outlines(boxes.size());
    QString error;
    if (m_segmenter.setImage(image, &error)) {
        for (int i = 0; i < boxes.size(); ++i) {
            QString why;
            if (const auto found = m_segmenter.outlineOf(boxes.at(i), &why))
                outlines[i] = {found->polygon, found->score};
        }
    }
    emit traced(requestId, outlines, error);
}

void OutlineWorker::release()
{
    m_segmenter.unload();
}

OutlineRun::OutlineRun(Project *project, AnnotationController *annotations, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_annotations(annotations)
    , m_frames(new PatientFrames(project, this))
{
    qRegisterMetaType<cv::Mat>("cv::Mat");
    qRegisterMetaType<SamSegmenter::Config>("SamSegmenter::Config");
    qRegisterMetaType<QVector<TracedOutline>>("QVector<TracedOutline>");
}

OutlineRun::~OutlineRun()
{
    if (m_thread) {
        m_thread->quit();
        if (!m_thread->wait(30000))
            m_thread->terminate();
    }
}

QMap<int, QStringList> OutlineRun::boxesFor(const Project &project, const Selection &selection)
{
    QMap<int, QStringList> boxes;
    const QSet<int> frames(selection.frames.cbegin(), selection.frames.cend());
    const QSet<QString> ids(selection.ids.cbegin(), selection.ids.cend());
    const QMap<int, FrameAnnotations> &stored = project.storedFrames();
    for (auto it = stored.begin(); it != stored.end(); ++it) {
        if (!frames.contains(it.key()))
            continue;
        for (const AnnoShape &shape : it->shapes()) {
            const LabelClass *label = project.labelSchema().findClass(shape.labelId());
            if (shape.type() != ShapeType::Rect || shape.isLocked() || (label && !label->allows(ShapeType::Polygon))
                || (!selection.classes.isEmpty() && !selection.classes.contains(shape.labelId()))
                || (!ids.isEmpty() && !ids.contains(shape.id()))) {
                continue;
            }
            boxes[it.key()].append(shape.id());
        }
    }
    return boxes;
}

bool OutlineRun::start(const Selection &selection, QString *error)
{
    if (m_running) {
        *error = tr("A model run is already in progress.");
        return false;
    }
    m_wanted = boxesFor(std::as_const(*m_project), selection);
    if (m_wanted.isEmpty()) {
        *error = tr("There is no box that can be turned into an outline. Locked boxes, boxes of tracks and boxes of "
                    "classes that may not be polygons stay as they are.");
        return false;
    }
    SamSegmenter::Config config;
    if (!SamSegmenter::resolveConfig(&config, error))
        return false;

    if (!m_worker) {
        m_thread = new QThread(this);
        m_worker = new OutlineWorker;
        m_worker->moveToThread(m_thread);
        connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
        connect(m_worker, &OutlineWorker::configured, this, &OutlineRun::onConfigured);
        connect(m_worker, &OutlineWorker::traced, this, &OutlineRun::onTraced);
        m_thread->start();
    }
    m_queue = m_wanted.keys();
    m_done = 0;
    m_outlined = 0;
    m_total = 0;
    for (const QStringList &ids : std::as_const(m_wanted))
        m_total += int(ids.size());
    m_results.clear();
    m_running = true;
    m_cancelled = false;
    m_frames->begin([this] { sendNext(); });
    emit started(int(m_queue.size()));

    if (m_loadedKey == config.key()) {
        sendNext();
    } else {
        m_loadedKey = config.key();
        QMetaObject::invokeMethod(m_worker, "configure", Qt::QueuedConnection, Q_ARG(SamSegmenter::Config, config));
    }
    return true;
}

void OutlineRun::onConfigured(bool ok, const QString &error)
{
    if (!ok)
        m_loadedKey.clear();
    if (!m_running)
        return;
    if (!ok)
        stop(error);
    else
        sendNext();
}

void OutlineRun::sendNext()
{
    while (!m_cancelled && m_done < m_queue.size()) {
        const int frame = m_queue.at(m_done);
        m_boxes.clear();
        QVector<QRectF> rects;
        const FrameAnnotations &annotations = std::as_const(*m_project).annotationsAt(frame);
        for (const QString &id : m_wanted.value(frame)) {
            const int index = annotations.indexOfShapeId(id);
            if (index < 0)
                continue;
            // A turned box asks for what is inside its upright bounds.
            m_boxes.append({id, annotations.shapes().at(index).rect()});
            rects.append(annotations.shapes().at(index).boundingRect());
        }
        const std::optional<QImage> image = rects.isEmpty() ? QImage() : m_frames->read(frame);
        if (!image) {
            // The computer that it is on does not answer; this comes again by itself.
            if (!m_frames->problem().isEmpty())
                stop(m_frames->problem());
            return;
        }
        if (image->isNull()) {
            ++m_done;
            emit progress(m_done, int(m_queue.size()), m_outlined);
            if (!m_running)
                return;
            continue;
        }
        m_requestId = m_nextRequestId++;
        QMetaObject::invokeMethod(m_worker, "trace", Qt::QueuedConnection, Q_ARG(quint64, m_requestId),
                                  Q_ARG(cv::Mat, qImageToBgrMat(*image)), Q_ARG(QVector<QRectF>, rects));
        if (m_done + 1 < m_queue.size())
            m_project->frameCache().prefetch({m_queue.at(m_done + 1)});
        return;
    }
    stop(QString());
}

void OutlineRun::onTraced(quint64 requestId, const QVector<TracedOutline> &outlines, const QString &error)
{
    if (!m_running || requestId != m_requestId)
        return;
    m_requestId = 0;
    if (!error.isEmpty()) {
        stop(error);
        return;
    }
    const int frame = m_queue.at(m_done);
    for (int i = 0; i < outlines.size() && i < m_boxes.size(); ++i) {
        if (outlines.at(i).polygon.size() < 3)
            continue;
        m_results[frame].append({m_boxes.at(i), outlines.at(i)});
        ++m_outlined;
    }
    ++m_done;
    emit progress(m_done, int(m_queue.size()), m_outlined);
    if (m_running)
        sendNext();
}

QString OutlineRun::warning() const
{
    return m_frames->said();
}

void OutlineRun::cancel()
{
    m_cancelled = true;   // after the image that is being looked at
}

void OutlineRun::abort()
{
    if (!m_running)
        return;
    m_results.clear();
    m_outlined = 0;
    stop(tr("Stopped: a different source was opened."));
}

int OutlineRun::apply()
{
    if (m_results.isEmpty())
        return 0;
    int changed = 0;
    m_annotations->beginCompound(tr("Boxes to outlines"));
    for (auto it = m_results.cbegin(); it != m_results.cend(); ++it) {
        FrameAnnotations annotations = std::as_const(*m_project).annotationsAt(it.key());
        const int before = changed;
        for (const auto &[box, outline] : it.value()) {
            const int index = annotations.indexOfShapeId(box.id);
            const AnnoShape *there = annotations.shapeAt(index);
            // Changed by hand in the meantime: that counts more.
            if (!there || there->type() != ShapeType::Rect || there->rect() != box.rect || there->isLocked())
                continue;
            AnnoShape shape = *there;
            shape.setType(ShapeType::Polygon);
            shape.setRotation(0.0);
            shape.setPoints(outline.polygon);
            shape.setSource(ShapeSource::Predicted);
            shape.setAttribute(QLatin1String(kConfidenceAttribute), double(outline.score));
            shape.setAttribute(QLatin1String(kModelAttribute), QStringLiteral("sam"));
            annotations.replaceShapeAt(index, shape);
            ++changed;
        }
        if (changed > before)
            m_annotations->setFrameAnnotations(it.key(), annotations, tr("Boxes to outlines"));
    }
    m_annotations->endCompound();
    return changed;
}

void OutlineRun::stop(const QString &error)
{
    if (!m_running)
        return;
    m_running = false;
    m_requestId = 0;
    m_frames->end();
    const int changed = apply();
    m_results.clear();
    // The memory is wanted by others: a training, or the SAM tool with a model of its own.
    m_loadedKey.clear();
    QMetaObject::invokeMethod(m_worker, "release", Qt::QueuedConnection);
    emit finished(changed, m_total - changed, error);
}
