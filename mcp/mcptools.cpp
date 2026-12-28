#include "mcptools_p.h"

#include "mcpaccess.h"

#include "../ai/predictioncontroller.h"
#include "../ai/predictionstore.h"
#include "../ai/aiservices.h"
#include "../core/annotationcontroller.h"
#include "../core/edithistory.h"
#include "../core/appsettings.h"
#include "../io/datasetformat.h"
#include "../picannotate.h"
#include "../remote/remotecomputer.h"
#include "../remote/remotedisk.h"
#include "../remote/remotelink.h"
#include "../remote/workplace.h"
#include "../trackers/cvimageconvert.h"
#include "../ui/annotationgraphicsview.h"
#include "../ui/framelistpanel.h"
#include "../ui/framenavigator.h"
#include "../ui/labelpanel.h"
#include "../ui/screenwindow.h"
#include "../ui/textpanel.h"
#include "ui_picannotate.h"

#include <QApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QMessageBox>
#include <QPainter>
#include <QThreadPool>
#include <QTimer>
#include <QUndoStack>
#include <QUuid>

#include <cmath>

// The tools themselves are grouped by area in mcptools_project.cpp,
// mcptools_shapes.cpp and mcptools_models.cpp.

QString McpTools::instructions()
{
    return QStringLiteral(
        "PicAnnotate labels images and videos for computer vision. These tools work on the "
        "project open in its window; edits show there at once and `undo` takes them back.\n"
        "- Start with get_state. If nothing is open, use open_source.\n"
        "- Frames count from 1. Geometry is in pixels of the full image: a box is [x, y, width, "
        "height], points are [x, y].\n"
        "- Look before labelling: get_image returns a frame, by default with its shapes drawn "
        "and numbered. It may be scaled down; multiply what you measure by its `scale_to_image` "
        "and add `region`'s corner. For small objects, ask for a region.\n"
        "- For good outlines, prefer segment_object (a box or a click) over guessing polygon "
        "points. run_detection finds common objects; its results are predictions until accepted.\n"
        "- Check your work with get_image, then save_project. Long work returns a job_id: call "
        "job_status with it.\n"
        "- Files can only be used inside the folders the user allowed (see get_state).");
}

McpTools::McpTools(PicAnnotate *window, McpServer *server, bool headless, QObject *parent)
    : QObject(parent)
    , w(window)
    , m_server(server)
    , m_headless(headless)
    , m_pool(std::make_unique<QThreadPool>())
    , m_sam(std::make_shared<SamState>())
{
    m_pool->setMaxThreadCount(1);
    m_pool->setExpiryTimeout(-1);
    qApp->installEventFilter(this);

    addProjectTools();
    addFrameTools();
    addClassTools();
    addShapeTools();
    addTrackTools();
    addModelTools();
    addCurateTools();
    addExploreTools();
    addScoreTools();
    addVersionTools();
    addScreenTools();
    addSoundTools();
    addTextTools();
    addDraftTools();
    addMediaTools();
    addWindowTools();
}

McpTools::~McpTools()
{
    m_pool->clear();
    m_pool->waitForDone();
}

bool McpTools::eventFilter(QObject *watched, QEvent *event)
{
    // A message box the app raises while an agent works would wait for a click
    // that never comes. One that only informs is closed and its text passed on.
    // One that asks a question is the user's own doing and is left alone, unless
    // no one is watching.
    if (event->type() == QEvent::Show && (m_headless || m_toolDepth > 0 || m_active)) {
        if (auto *box = qobject_cast<QMessageBox *>(watched)) {
            if (m_headless || box->buttons().size() == 1) {
                m_notices << box->text().simplified();
                QTimer::singleShot(0, box, [box] { box->done(QMessageBox::Cancel); });
            }
        }
    }
    return QObject::eventFilter(watched, event);
}

void McpTools::add(const QString &name, const QString &title, const QString &description,
                   const QJsonObject &schema, int needs, bool readOnly, bool destructive,
                   const Simple &handler)
{
    add(name, title, description, schema, needs, readOnly, destructive,
        Handler([handler](const QJsonObject &args, const McpDone &done) { done(handler(args)); }));
}

void McpTools::add(const QString &name, const QString &title, const QString &description,
                   const QJsonObject &schema, int needs, bool readOnly, bool destructive,
                   const Handler &handler)
{
    McpTool tool;
    tool.name = name;
    tool.title = title;
    tool.description = description;
    tool.inputSchema = schema;
    tool.readOnly = readOnly;
    tool.destructive = destructive;
    tool.run = [this, needs, handler](const QJsonObject &args, const McpDone &done) {
        // With a window, its doors are closed when this is off. A process an
        // agent started has no door, so it asks here: one switch for both.
        if (m_headless && !McpAccess::enabled()) {
            done(McpResult::fail(QStringLiteral(
                "PicAnnotate is not letting agents in. Ask the user to open PicAnnotate, choose "
                "AI > Agents (MCP), and turn on \"Let agents use PicAnnotate\".")));
            return;
        }
        if (needs & NeedIdle) {
            if (m_active) {
                done(McpResult::fail(QStringLiteral(
                    "Busy with job %1 (%2). Wait with job_status, or stop it with cancel_job.")
                    .arg(m_active->id).arg(m_active->kind)));
                return;
            }
            if (const QString problem = windowProblem(); !problem.isEmpty()) {
                done(McpResult::fail(problem));
                return;
            }
        }
        if (needs & NeedSource) {
            const QString problem = sourceProblem();
            if (!problem.isEmpty()) {
                done(McpResult::fail(problem));
                return;
            }
        }
        ++m_toolDepth;
        w->editHistory->setAgentAtWork(true);
        AiServices::setAgentAtWork(true);
        handler(args, [this, done](const McpResult &result) {
            McpResult out = result;
            if (!m_active && !m_notices.isEmpty()) {
                if (out.error.isEmpty())
                    out.data.insert(QStringLiteral("messages"), QJsonArray::fromStringList(m_notices));
                else
                    out.error += QStringLiteral("\n") + m_notices.join(QLatin1Char('\n'));
                m_notices.clear();
            }
            done(out);
        });
        --m_toolDepth;
        w->editHistory->setAgentAtWork(m_toolDepth > 0);
        AiServices::setAgentAtWork(m_toolDepth > 0);
    };
    m_server->addTool(tool);
}

// ---- jobs --------------------------------------------------------------------

std::shared_ptr<McpTools::Job> McpTools::startJob(const QString &kind, int total)
{
    auto job = std::make_shared<Job>();
    job->id = m_nextJob++;
    job->kind = kind;
    job->total = total;
    m_jobs.insert(job->id, job);
    while (m_jobs.size() > 20) {   // enough to look back on
        int oldest = m_jobs.constBegin().key();
        for (auto it = m_jobs.constBegin(); it != m_jobs.constEnd(); ++it)
            oldest = std::min(oldest, it.key());
        m_jobs.remove(oldest);
    }
    m_active = job;
    return job;
}

void McpTools::finishJob(const std::shared_ptr<Job> &job, const QJsonObject &result,
                         const QString &error)
{
    if (!job->running)
        return;
    job->running = false;
    job->result = result;
    job->error = error;
    if (!m_notices.isEmpty()) {
        job->result.insert(QStringLiteral("messages"), QJsonArray::fromStringList(m_notices));
        m_notices.clear();
    }
    if (m_active == job)
        m_active.reset();
    if (job->cleanup)
        std::exchange(job->cleanup, nullptr)();
    job->cancel = nullptr;
    const auto waiters = std::exchange(job->waiters, {});
    for (const auto &waiter : waiters)
        waiter.second();
}

QJsonObject McpTools::jobJson(const Job &job) const
{
    QJsonObject out{{QStringLiteral("job_id"), job.id},
                    {QStringLiteral("kind"), job.kind},
                    {QStringLiteral("state"), job.running ? QStringLiteral("running")
                                              : job.cancelled ? QStringLiteral("cancelled")
                                              : job.error.isEmpty() ? QStringLiteral("done")
                                                                    : QStringLiteral("failed")}};
    if (job.running) {
        if (job.total > 0) {
            out.insert(QStringLiteral("done"), job.done);
            out.insert(QStringLiteral("total"), job.total);
        }
        if (!job.message.isEmpty())
            out.insert(QStringLiteral("progress"), job.message);
        out.insert(QStringLiteral("next"),
                   QStringLiteral("Still running. Call job_status with this job_id."));
    }
    if (!job.error.isEmpty())
        out.insert(QStringLiteral("error"), job.error);
    for (auto it = job.result.begin(); it != job.result.end(); ++it)
        out.insert(it.key(), it.value());
    return out;
}

void McpTools::answerWhenDone(const std::shared_ptr<Job> &job, double seconds, const McpDone &done)
{
    const auto answer = [this, job, done] {
        if (!job->running && !job->error.isEmpty() && !job->cancelled)
            done(McpResult::fail(job->error));
        else
            done(McpResult::ok(jobJson(*job)));
    };
    if (!job->running || seconds <= 0) {
        answer();
        return;
    }
    static int nextWaiter = 1;
    const int id = nextWaiter++;
    job->waiters.append({id, answer});
    QTimer::singleShot(int(seconds * 1000), this, [job, id, answer] {
        for (qsizetype i = 0; i < job->waiters.size(); ++i) {
            if (job->waiters.at(i).first == id) {
                job->waiters.removeAt(i);
                answer();
                return;
            }
        }
    });
}

// ---- helpers -----------------------------------------------------------------

QString McpTools::windowProblem() const
{
    if (w->runInProgress)
        return QStringLiteral("The user is running a model or the tracker in the window. Try again when it has finished.");
    if (const QWidget *modal = QApplication::activeModalWidget())
        return QStringLiteral("The user has a dialog open in PicAnnotate (\"%1\"). Try again when it is closed.").arg(modal->windowTitle());
    return QString();
}

QString McpTools::keyOfImage(const Project &project, int frame)
{
    const QFileInfo file(project.isVideoSource() ? project.sourcePath() : project.framePath(frame));
    return QStringList{project.sourcePath(), QString::number(frame), project.frameLabel(frame), QString::number(file.size()), QString::number(file.lastModified().toMSecsSinceEpoch())}.join(QLatin1Char('|'));
}

void McpTools::takeWhatIsTyped()
{
    w->textPanel->commitPending();
    if (w->screenWindow)
        w->screenWindow->keepNow();
}

QString McpTools::sourceProblem() const
{
    if (!w->project.hasSource())
        return QStringLiteral("Nothing is open in PicAnnotate. Use open_source with a folder of "
                              "images, an image, a video or a project file.");
    // What the user opened may be anywhere; agents still only reach what they
    // were given.
    QString error;
    if (!McpAccess::mayUse(w->project.sourcePath(), w->project.isVideoSource() ? QStringList() : w->project.fileNames(), &error)) {
        // Nobody can be asked there whether it is in an allowed folder: that is no refusal.
        if (const QString computer = RemoteDisk::computerOf(w->project.sourcePath()); !computer.isEmpty()) {
            RemoteLink *link = WorkPlace::linkTo(computer);
            if (link && link->state() != RemoteLink::State::Ready) {
                // Asking has begun a new connection already.
                return QStringLiteral("What is open lies on %1, and the connection to it is broken at the moment. PicAnnotate is connecting again: "
                                      "try the same in some seconds. Nothing is lost.").arg(RemoteComputers::byId(computer).name);
            }
        }
        return QStringLiteral("The user has something open that agents may not use. ") + error;
    }
    return {};
}

int McpTools::frameFrom(const QJsonObject &args, QString *error, const QString &key) const
{
    const int count = w->project.frameCount();
    if (!args.contains(key))
        return w->project.currentIndex();
    const int frame = args.value(key).toInt();
    if (frame < 1 || frame > count) {
        *error = QStringLiteral("There is no frame %1; frames go from 1 to %2.").arg(frame).arg(count);
        return -1;
    }
    return frame - 1;
}

void McpTools::showFrame(int frame)
{
    if (frame != w->project.currentIndex() && w->project.goToFrame(frame))
        w->displayCurrentFrame();
}

void McpTools::afterSourceOpened(const QString &projectPath, const ProjectPredictions &predictions)
{
    w->currentProjectPath = projectPath;
    w->onSourceOpened(predictions);
}

QString McpTools::shapeRef(const AnnoShape &shape) const
{
    // An object followed through a video is one track whatever the frame.
    return shape.trackId() >= 0 ? QStringLiteral("track:%1").arg(shape.trackId()) : shape.id();
}

int McpTools::findShape(int frame, const QString &ref) const
{
    const QVector<AnnoShape> shapes = w->project.resolvedShapes(frame);
    for (int i = 0; i < shapes.size(); ++i) {
        if (shapeRef(shapes.at(i)) == ref)
            return i;
    }
    return -1;
}

namespace {

QJsonArray pointJson(const QPointF &p)
{
    const auto round2 = [](double v) { return std::round(v * 100.0) / 100.0; };
    return {round2(p.x()), round2(p.y())};
}

QString sourceName(ShapeSource source)
{
    switch (source) {
    case ShapeSource::Manual: return QStringLiteral("manual");
    case ShapeSource::Tracked: return QStringLiteral("tracked");
    case ShapeSource::Interpolated: return QStringLiteral("interpolated");
    default: return QStringLiteral("model");
    }
}

QString typeName(ShapeType type)
{
    return type == ShapeType::Rect ? QStringLiteral("box") : shapeTypeToString(type).toLower();
}

} // namespace

// Says who wrote a text when it was not simply the user.
static void insertOrigin(QJsonObject *out, const QString &prefix, const TextOrigin &origin)
{
    if (origin.writer == TextOrigin::Writer::Model) {
        out->insert(prefix + QStringLiteral("written_by"), QStringLiteral("model"));
        if (!origin.model.isEmpty())
            out->insert(prefix + QStringLiteral("model"), origin.model);
    }
    if (origin.isDraft() || origin.writer == TextOrigin::Writer::Model)
        out->insert(prefix + QStringLiteral("reviewed"), origin.reviewed);
}

QJsonObject McpTools::shapeJson(const AnnoShape &shape, int number) const
{
    const LabelClass *label = std::as_const(w->project).labelSchema().findClass(shape.labelId());
    QJsonObject out{{QStringLiteral("number"), number},
                    {QStringLiteral("id"), shapeRef(shape)},
                    {QStringLiteral("class"), label ? QJsonValue(label->name) : QJsonValue()},
                    {QStringLiteral("type"), typeName(shape.type())},
                    {QStringLiteral("source"), sourceName(shape.source())}};
    if (shape.isBoxLike()) {
        const QRectF r = shape.rect();
        const QJsonArray a = pointJson(r.topLeft());
        const QJsonArray b = pointJson(QPointF(r.width(), r.height()));
        out.insert(QStringLiteral("box"), QJsonArray{a.at(0), a.at(1), b.at(0), b.at(1)});
        if (shape.isRotated())
            out.insert(QStringLiteral("rotation"), shape.rotation());
    } else {
        QJsonArray points;
        for (const QPointF &p : shape.points())
            points.append(pointJson(p));
        out.insert(QStringLiteral("points"), points);
        if (shape.isCurved()) {
            QJsonArray curve;
            for (const QPointF &p : shape.curve())
                curve.append(pointJson(p));
            out.insert(QStringLiteral("curve"), curve);
        }
        if (shape.type() == ShapeType::Skeleton) {
            QJsonArray flags;
            for (int flag : shape.visibilityFlags())
                flags.append(flag);
            out.insert(QStringLiteral("visibility"), flags);
        }
    }
    if (shape.trackId() >= 0)
        out.insert(QStringLiteral("track_id"), shape.trackId());
    if (shape.isLocked())
        out.insert(QStringLiteral("locked"), true);
    if (!shape.text().isEmpty()) {
        out.insert(QStringLiteral("text"), shape.text().text);
        out.insert(QStringLiteral("text_kind"),
                   shape.text().kind == ShapeText::Kind::Words ? QStringLiteral("words")
                                                               : QStringLiteral("description"));
        out.insert(QStringLiteral("text_language"), shape.text().language);
        insertOrigin(&out, QStringLiteral("text_"), shape.text().origin);
    }
    if (!shape.attributes().isEmpty())
        out.insert(QStringLiteral("attributes"), QJsonObject::fromVariantMap(shape.attributes()));
    return out;
}

QJsonObject McpTools::frameJson(int frame, bool withShapes) const
{
    const FrameAnnotations &stored = std::as_const(w->project).annotationsAt(frame);
    const QVector<AnnoShape> shapes = w->project.resolvedShapes(frame);
    QJsonObject out{{QStringLiteral("frame"), frame + 1},
                    {QStringLiteral("name"), w->project.frameLabel(frame)},
                    {QStringLiteral("status"), frameStatusNames().value(int(stored.status()))},
                    {QStringLiteral("boxes_complete"), stored.boxesComplete()},
                    {QStringLiteral("shape_count"), int(shapes.size())}};
    if (!stored.reviewNote().isEmpty())
        out.insert(QStringLiteral("review_note"), stored.reviewNote());
    if (!stored.tags().isEmpty())
        out.insert(QStringLiteral("tags"), QJsonArray::fromStringList(stored.tags()));
    if (!stored.fields().isEmpty())
        out.insert(QStringLiteral("fields"), QJsonObject::fromVariantMap(stored.fields()));
    if (stored.isLeftOut())
        out.insert(QStringLiteral("left_out"), stored.leftOutWhy().isEmpty() ? QJsonValue(true) : QJsonValue(stored.leftOutWhy()));
    if (!withShapes) {
        if (!stored.texts().isEmpty())
            out.insert(QStringLiteral("text_count"), int(stored.texts().size()));
        return out;
    }
    const QSize size = w->project.frameSize(frame);
    if (size.isValid())
        out.insert(QStringLiteral("image_size"), QJsonArray{size.width(), size.height()});
    QJsonArray list;
    for (int i = 0; i < shapes.size(); ++i)
        list.append(shapeJson(shapes.at(i), i + 1));
    out.insert(QStringLiteral("shapes"), list);
    QJsonArray imageClasses;
    for (int id : stored.imageClasses()) {
        if (const LabelClass *one = std::as_const(w->project).imageClasses().schema.findClass(id))
            imageClasses.append(one->name);
    }
    if (!imageClasses.isEmpty())
        out.insert(QStringLiteral("image_classes"), imageClasses);
    QJsonArray links;
    for (const ShapeLink &link : stored.links())
        links.append(QJsonObject{{"from", link.from}, {"to", link.to}, {"name", link.name}});
    if (!links.isEmpty())
        out.insert(QStringLiteral("links"), links);
    QJsonArray texts;
    for (const ImageText &text : stored.texts()) {
        QJsonObject t{{QStringLiteral("kind"), text.kind == ImageText::Kind::Caption
                                                   ? QStringLiteral("caption")
                                                   : text.kind == ImageText::Kind::Question
                                                         ? QStringLiteral("question")
                                                         : QStringLiteral("ocr")},
                      {QStringLiteral("text"), text.text},
                      {QStringLiteral("language"), text.language}};
        if (text.kind == ImageText::Kind::Question)
            t.insert(QStringLiteral("answer"), text.answer);
        insertOrigin(&t, QString(), text.origin);
        texts.append(t);
    }
    if (!texts.isEmpty())
        out.insert(QStringLiteral("texts"), texts);
    return out;
}

QJsonObject McpTools::classesJson() const
{
    QHash<int, int> uses;
    for (const FrameAnnotations &frame : w->project.storedFrames()) {
        for (const AnnoShape &shape : frame.shapes())
            ++uses[shape.labelId()];
    }
    const TrackTimeline &tracks = std::as_const(w->project).tracks();
    for (const AnnoTrack &track : tracks.tracks())
        ++uses[track.labelId()];
    const LabelSchema &schema = std::as_const(w->project).labelSchema();
    QJsonArray classes;
    for (const LabelClass &label : schema.classes()) {
        QJsonArray types;
        for (ShapeType type : {ShapeType::Rect, ShapeType::Polygon, ShapeType::Polyline,
                               ShapeType::Keypoint, ShapeType::Skeleton, ShapeType::Ellipse}) {
            if (label.allows(type))
                types.append(typeName(type));
        }
        QJsonObject one{{QStringLiteral("name"), label.name},
                        {QStringLiteral("color"), label.color.name()},
                        {QStringLiteral("can_be"), types},
                        {QStringLiteral("shapes_and_tracks"), uses.value(label.id)}};
        if (label.allows(ShapeType::Skeleton))
            one.insert(QStringLiteral("skeleton"), schema.templateForClass(label.id).name);
        if (!label.words.name.isEmpty())
            one.insert(QStringLiteral("training_name"), label.words.name);
        if (!label.words.plural.isEmpty())
            one.insert(QStringLiteral("training_plural"), label.words.plural);
        if (!label.words.synonyms.isEmpty())
            one.insert(QStringLiteral("other_words"), QJsonArray::fromStringList(label.words.synonyms));
        if (!label.trainingName(QStringLiteral("hi")).isEmpty())
            one.insert(QStringLiteral("hindi_name"), label.trainingName(QStringLiteral("hi")));
        if (label.words.translatedPlurals.contains(QStringLiteral("hi")))
            one.insert(QStringLiteral("hindi_plural"), label.words.translatedPlurals.value(QStringLiteral("hi")));
        if (!label.fields.isEmpty()) {
            QJsonArray fields;
            for (const ClassField &field : label.fields) {
                QJsonObject about{{QStringLiteral("name"), field.name}, {QStringLiteral("kind"), ClassField::kindToString(field.kind)}};
                if (field.kind == ClassField::Kind::Choice)
                    about.insert(QStringLiteral("choices"), QJsonArray::fromStringList(field.choices));
                if (field.mayChange)
                    about.insert(QStringLiteral("may_change"), true);
                fields.append(about);
            }
            one.insert(QStringLiteral("fields"), fields);
        }
        classes.append(one);
    }
    return {{QStringLiteral("classes"), classes}};
}

QJsonObject McpTools::stateJson() const
{
    QJsonObject out{{QStringLiteral("allowed_folders"),
                     QJsonArray::fromStringList(McpAccess::allowedFolders())},
                    {QStringLiteral("window"), !m_headless}};
    if (m_active)
        out.insert(QStringLiteral("running_job"), jobJson(*m_active));
    if (!w->project.hasSource()) {
        out.insert(QStringLiteral("open"), false);
        return out;
    }
    const QString problem = sourceProblem();
    if (!problem.isEmpty()) {
        out.insert(QStringLiteral("open"), true);
        out.insert(QStringLiteral("not_available"), problem);
        return out;
    }
    const Project &project = w->project;
    out.insert(QStringLiteral("open"), true);
    out.insert(QStringLiteral("source"), project.sourcePath());
    out.insert(QStringLiteral("source_kind"),
               project.isVideoSource() ? QStringLiteral("video")
               : project.sourceKind() == Project::SourceKind::Image ? QStringLiteral("image")
                                                                    : QStringLiteral("folder"));
    out.insert(QStringLiteral("project_file"), w->currentProjectPath.isEmpty()
                                                   ? QJsonValue()
                                                   : QJsonValue(w->currentProjectPath));
    out.insert(QStringLiteral("unsaved_changes"), w->hasUnsavedChanges());
    out.insert(QStringLiteral("frames"), project.frameCount());
    if (project.isVideoSource())
        out.insert(QStringLiteral("frames_per_second"), project.frameRate());
    out.insert(QStringLiteral("total_shapes"), project.totalShapeCount());
    out.insert(QStringLiteral("tracks"), project.tracks().trackCount());
    out.insert(QStringLiteral("frames_done"),
               int(project.framesWithStatus(ReviewStatus::Completed).size() + project.framesWithStatus(ReviewStatus::Checked).size()));
    out.insert(QStringLiteral("frames_with_boxes_complete"),
               int(project.framesWithBoxesComplete().size()));
    const DatasetSplit &split = project.datasetSplit();
    if (!split.isEmpty()) {
        out.insert(QStringLiteral("dataset_split"),
                   QJsonObject{{QStringLiteral("train"), split.count(DatasetPart::Train)},
                               {QStringLiteral("validation"), split.count(DatasetPart::Val)},
                               {QStringLiteral("test"), split.count(DatasetPart::Test)}});
    }
    out.insert(QStringLiteral("pending_predictions"), w->predictionStore->totalVisibleCount());
    out.insert(QStringLiteral("current_frame"), frameJson(project.currentIndex(), false));
    QJsonArray selected;
    const QVector<AnnoShape> shapes = project.resolvedShapes(project.currentIndex());
    for (int i : w->ui->graphicsView->selectedShapeIndices()) {
        if (i >= 0 && i < shapes.size())
            selected.append(shapeRef(shapes.at(i)));
    }
    if (!selected.isEmpty())
        out.insert(QStringLiteral("selected_shapes"), selected);
    out.insert(QStringLiteral("classes"), classesJson().value(QStringLiteral("classes")));
    const ImageClassSet &imageClasses = project.imageClasses();
    if (!imageClasses.schema.classes().isEmpty()) {
        QHash<int, int> uses;
        for (const FrameAnnotations &frame : project.storedFrames()) {
            for (int id : frame.imageClasses())
                ++uses[id];
        }
        QJsonArray list;
        for (const LabelClass &one : imageClasses.schema.classes())
            list.append(QJsonObject{{QStringLiteral("name"), one.name}, {QStringLiteral("images"), uses.value(one.id)}});
        out.insert(QStringLiteral("image_classes"), list);
        out.insert(QStringLiteral("one_image_class_only"), imageClasses.onlyOne);
    }
    QUndoStack *undo = w->annotations->undoStack();
    if (undo->canUndo())
        out.insert(QStringLiteral("undo_would_revert"), undo->undoText());
    return out;
}

void McpTools::classesChanged()
{
    w->annotations->notifyLabelSchemaChanged();
    w->onLabelSchemaChanged();
    w->unsavedOutsideUndo = true;
    w->updateWindowModifiedState();
}

bool McpTools::placeInImage(int frame, AnnoShape *shape, QString *error) const
{
    const QRectF image(QPointF(0, 0), QSizeF(w->project.frameSize(frame)));
    if (!image.isValid())
        return true;
    const auto outside = [&] {
        *error = QStringLiteral("it lies outside the image, which is %1 x %2 pixels.")
                     .arg(image.width()).arg(image.height());
        return false;
    };
    if (!shape->boundingRect().adjusted(0, 0, 0.01, 0.01).intersects(image))
        return outside();
    if (!AppSettings::clampShapesToImage() || image.contains(shape->boundingRect()))
        return true;
    if (shape->isBoxLike()) {
        if (shape->isRotated())
            return true;   // cutting a tilted box would change its shape
        const QRectF inside = shape->rect() & image;
        if (inside.width() < 1 || inside.height() < 1)
            return outside();
        shape->setRect(inside);
        return true;
    }
    QVector<QPointF> points = shape->points();
    for (QPointF &p : points)
        p = QPointF(std::clamp(p.x(), 0.0, image.width()), std::clamp(p.y(), 0.0, image.height()));
    shape->setPoints(points);
    return true;
}

bool McpTools::readShape(const QJsonObject &from, AnnoShape *shape, bool isNew, bool createClasses,
                         QString *error)
{
    const auto fail = [error](const QString &text) { *error = text; return false; };
    static const QHash<QString, ShapeType> kTypes = {
        {QStringLiteral("box"), ShapeType::Rect}, {QStringLiteral("polygon"), ShapeType::Polygon},
        {QStringLiteral("polyline"), ShapeType::Polyline},
        {QStringLiteral("keypoint"), ShapeType::Keypoint},
        {QStringLiteral("skeleton"), ShapeType::Skeleton}, {QStringLiteral("ellipse"), ShapeType::Ellipse}};

    QVector<QPointF> points;
    for (const QJsonValue &v : from.value(QStringLiteral("points")).toArray())
        points.append(QPointF(v.toArray().at(0).toDouble(), v.toArray().at(1).toDouble()));
    const QJsonArray box = from.value(QStringLiteral("box")).toArray();
    if (!box.isEmpty() && !points.isEmpty())
        return fail(QStringLiteral("Give either box or points, not both."));

    ShapeType type = shape->type();
    if (isNew) {
        const QString wanted = from.value(QStringLiteral("type")).toString(
            box.isEmpty() ? QStringLiteral("polygon") : QStringLiteral("box"));
        type = kTypes.value(wanted);
        const bool boxLike = type == ShapeType::Rect || type == ShapeType::Ellipse;
        if (boxLike == box.isEmpty() || (!boxLike && points.isEmpty()))
            return fail(boxLike
                            ? QStringLiteral("A %1 needs box: [x, y, width, height].").arg(wanted)
                            : QStringLiteral("A %1 needs points: [[x, y], ...].").arg(wanted));
    } else if (box.isEmpty() ? !points.isEmpty() && shape->isBoxLike() : !shape->isBoxLike()) {
        return fail(QStringLiteral("This shape is a %1; give %2.")
                        .arg(typeName(type), shape->isBoxLike() ? QStringLiteral("box")
                                                                : QStringLiteral("points")));
    }

    LabelSchema &schema = w->project.labelSchema();
    int labelId = isNew ? -1 : shape->labelId();
    if (from.contains(QStringLiteral("class"))) {
        const QString name = from.value(QStringLiteral("class")).toString().trimmed();
        if (name.isEmpty())
            return fail(QStringLiteral("The class name is empty."));
        const LabelClass *label = schema.findClassByName(name);
        if (!label) {
            if (!createClasses) {
                QStringList known;
                for (const LabelClass &c : schema.classes())
                    known << c.name;
                return fail(QStringLiteral("There is no class \"%1\". Classes: %2. Add it with "
                                           "add_class, or pass create_classes: true.")
                                .arg(name, known.isEmpty() ? QStringLiteral("none")
                                                           : known.join(QStringLiteral(", "))));
            }
            labelId = schema.addClass(name, LabelSchema::suggestedColorForIndex(int(schema.classes().size())));
            classesChanged();
            label = schema.findClass(labelId);
        }
        labelId = label->id;
    } else if (isNew) {
        return fail(QStringLiteral("Every new shape needs a class."));
    }
    const LabelClass *label = schema.findClass(labelId);
    if (label && !label->allows(type))
        return fail(QStringLiteral("Class \"%1\" cannot be drawn as a %2. Change that with "
                                   "edit_class (can_be).").arg(label->name, typeName(type)));

    if (type == ShapeType::Rect || type == ShapeType::Ellipse) {
        if (!box.isEmpty()) {
            const QRectF r(box.at(0).toDouble(), box.at(1).toDouble(), box.at(2).toDouble(),
                           box.at(3).toDouble());
            if (r.width() < 1 || r.height() < 1)
                return fail(QStringLiteral("A box needs a width and height of at least 1 pixel."));
            if (isNew)
                *shape = type == ShapeType::Ellipse ? AnnoShape::makeEllipse(r, labelId) : AnnoShape::makeRect(r, labelId);
            else
                shape->setRect(r);
        }
        if (from.contains(QStringLiteral("rotation")))
            shape->setRotation(from.value(QStringLiteral("rotation")).toDouble());
    } else if (!points.isEmpty()) {
        const int least = type == ShapeType::Polygon ? 3 : type == ShapeType::Polyline ? 2 : 1;
        if (points.size() < least || (type == ShapeType::Keypoint && points.size() != 1))
            return fail(QStringLiteral("A %1 needs %2 point(s).").arg(typeName(type))
                            .arg(type == ShapeType::Keypoint ? QStringLiteral("exactly 1")
                                                             : QStringLiteral("at least %1").arg(least)));
        if (type == ShapeType::Skeleton) {
            const int expected = schema.templateForClass(labelId).pointCount();
            if (points.size() != expected)
                return fail(QStringLiteral("A skeleton of this class has %1 points; %2 were given.")
                                .arg(expected).arg(points.size()));
        }
        if (isNew) {
            *shape = type == ShapeType::Polygon    ? AnnoShape::makePolygon(points, labelId)
                     : type == ShapeType::Polyline ? AnnoShape::makePolyline(points, labelId)
                     : type == ShapeType::Keypoint ? AnnoShape::makeKeypoint(points.first(), labelId)
                                                   : AnnoShape::makeSkeleton(points, labelId);
        } else {
            shape->setPoints(points);
        }
    }
    if (type == ShapeType::Skeleton && from.contains(QStringLiteral("visibility"))) {
        QVector<int> flags;
        for (const QJsonValue &v : from.value(QStringLiteral("visibility")).toArray())
            flags.append(v.toInt());
        if (flags.size() != shape->points().size())
            return fail(QStringLiteral("visibility needs one value per point."));
        shape->setVisibilityFlags(flags);
    }
    shape->setLabelId(labelId);
    if (from.contains(QStringLiteral("locked")))
        shape->setLocked(from.value(QStringLiteral("locked")).toBool());
    if (from.contains(QStringLiteral("text")) || from.contains(QStringLiteral("text_kind"))
        || from.contains(QStringLiteral("text_language"))) {
        ShapeText text = shape->text();
        text.text = from.value(QStringLiteral("text")).toString(text.text).trimmed();
        if (from.contains(QStringLiteral("text_kind")))
            text.kind = from.value(QStringLiteral("text_kind")).toString() == QLatin1String("words")
                            ? ShapeText::Kind::Words : ShapeText::Kind::Description;
        text.language = from.value(QStringLiteral("text_language")).toString(text.language);
        const ShapeText old = shape->text();
        const bool same = !old.isEmpty() && text.text == old.text;
        text.origin = text.isEmpty() ? TextOrigin()
                                     : originFrom(from, QStringLiteral("text_"),
                                                  same ? std::optional(old.origin) : std::nullopt);
        shape->setText(text);
    } else if (!shape->text().isEmpty()) {
        ShapeText text = shape->text();
        text.origin = originFrom(from, QStringLiteral("text_"), text.origin);
        shape->setText(text);
    }
    const QJsonObject attributes = from.value(QStringLiteral("attributes")).toObject();
    const LabelClass *itsClass = std::as_const(w->project).labelSchema().findClass(shape->labelId());
    for (auto it = attributes.begin(); it != attributes.end(); ++it) {
        QVariantMap values = shape->attributes();
        const ClassField *field = itsClass ? itsClass->field(it.key()) : nullptr;
        if (it.value().isNull()) {
            values.remove(field ? field->name : it.key());
        } else if (field) {
            const QVariant value = field->accepted(it.value().toVariant());
            if (!value.isValid()) {
                return fail(field->kind == ClassField::Kind::Choice
                                ? QStringLiteral("%1 can be: %2.").arg(field->name, field->choices.join(QStringLiteral(", ")))
                                : QStringLiteral("%1 needs a value of the kind %2.").arg(field->name, ClassField::kindToString(field->kind)));
            }
            values.insert(field->name, value);
        } else {
            values.insert(it.key(), it.value().toVariant());
        }
        shape->setAttributes(values);
    }
    return true;
}

TextOrigin McpTools::originFrom(const QJsonObject &from, const QString &prefix,
                                const std::optional<TextOrigin> &before) const
{
    const QString by = from.value(prefix + QStringLiteral("written_by")).toString();
    const QString model = from.value(prefix + QStringLiteral("model")).toString();
    const QJsonValue reviewed = from.value(prefix + QStringLiteral("reviewed"));

    TextOrigin origin;
    if (before && by.isEmpty() && model.isEmpty())
        origin = *before;
    else if (by != QLatin1String("person"))
        origin = TextOrigin::fromModel(model.isEmpty() ? m_server->callingClient() : model);
    if (reviewed.isBool())
        origin.reviewed = reviewed.toBool();
    return origin;
}

QImage McpTools::renderFrame(int frame, const QJsonObject &args, QJsonObject *info) const
{
    const QImage full = w->project.frameAt(frame);
    if (full.isNull())
        return {};
    QRect region = full.rect();
    const QJsonArray wanted = args.value(QStringLiteral("region")).toArray();
    if (!wanted.isEmpty()) {
        region = QRectF(wanted.at(0).toDouble(), wanted.at(1).toDouble(), wanted.at(2).toDouble(),
                        wanted.at(3).toDouble()).toAlignedRect() & full.rect();
        if (region.isEmpty())
            return {};
    }
    const int maxSide = args.value(QStringLiteral("max_side")).toInt(1024);
    const double scale = std::min(1.0, double(maxSide) / std::max(region.width(), region.height()));
    // Small regions are enlarged, up to 4 times: that is why one was asked for.
    const double zoom = wanted.isEmpty() ? scale
        : std::min(4.0, double(maxSide) / std::max(region.width(), region.height()));
    QImage image = full.copy(region)
                       .scaled(std::max(1, qRound(region.width() * zoom)),
                               std::max(1, qRound(region.height() * zoom)), Qt::IgnoreAspectRatio,
                               Qt::SmoothTransformation)
                       .convertToFormat(QImage::Format_RGB32);

    if (args.value(QStringLiteral("shapes")).toBool(true)) {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        QFont font = QApplication::font();
        font.setPixelSize(13);
        font.setBold(true);
        painter.setFont(font);
        const auto map = [&](const QPointF &p) {
            return QPointF((p.x() - region.x()) * zoom, (p.y() - region.y()) * zoom);
        };
        const auto tag = [&](const QPointF &at, const QString &text, const QColor &color) {
            const QRectF box = QFontMetricsF(font).boundingRect(text).adjusted(-3, -1, 3, 1);
            QRectF place(at, box.size());
            place.moveBottom(at.y());
            if (place.top() < 0)
                place.moveTop(std::max(0.0, at.y()));
            painter.fillRect(place, color);
            painter.setPen(qGray(color.rgb()) > 140 ? Qt::black : Qt::white);
            painter.drawText(place, Qt::AlignCenter, text);
        };
        const auto draw = [&](ShapeType type, const QVector<QPointF> &points, const QColor &color,
                              Qt::PenStyle style) {
            painter.setPen(QPen(color, 2, style));
            painter.setBrush(Qt::NoBrush);
            QPolygonF mapped;
            for (const QPointF &p : points)
                mapped << map(p);
            if (type == ShapeType::Rect || type == ShapeType::Polygon)
                painter.drawPolygon(mapped);
            else if (type == ShapeType::Polyline)
                painter.drawPolyline(mapped);
            else {
                painter.setBrush(color);
                for (const QPointF &p : mapped)
                    painter.drawEllipse(p, 4, 4);
            }
        };
        const LabelSchema &schema = std::as_const(w->project).labelSchema();
        const QVector<AnnoShape> shapes = w->project.resolvedShapes(frame);
        for (int i = 0; i < shapes.size(); ++i) {
            const AnnoShape &shape = shapes.at(i);
            const LabelClass *label = schema.findClass(shape.labelId());
            const QColor color = label && label->color.isValid() ? label->color : QColor(Qt::yellow);
            draw(shape.type() == ShapeType::Ellipse ? ShapeType::Polygon : shape.type(), shape.outline(), color, Qt::SolidLine);
            tag(map(shape.boundingRect().topLeft()),
                QStringLiteral("%1 %2").arg(i + 1).arg(label ? label->name : QStringLiteral("?")), color);
        }
        for (const Prediction &p : w->predictionStore->visiblePredictions(frame)) {
            const QVector<QPointF> ring = p.type == ShapeType::Rect
                ? QVector<QPointF>{p.box.topLeft(), p.box.topRight(), p.box.bottomRight(), p.box.bottomLeft()}
                : p.points;
            draw(p.type, ring, QColor(255, 220, 0), Qt::DashLine);
            tag(map(p.box.topLeft()), QStringLiteral("%1? %2").arg(p.modelClassName)
                                          .arg(p.score, 0, 'f', 2), QColor(255, 220, 0));
        }
    }
    *info = QJsonObject{{QStringLiteral("frame"), frame + 1},
                        {QStringLiteral("name"), w->project.frameLabel(frame)},
                        {QStringLiteral("image_size"), QJsonArray{full.width(), full.height()}},
                        {QStringLiteral("region"), QJsonArray{region.x(), region.y(), region.width(), region.height()}},
                        {QStringLiteral("scale_to_image"), 1.0 / zoom}};
    return image;
}
