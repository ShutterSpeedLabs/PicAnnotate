// Models, settings and the window itself.
#include "mcptools_p.h"

#include "mcpaccess.h"

#include "../ai/autoannotator.h"
#include "../ai/autotrackrun.h"
#include "../ai/bundledmodels.h"
#include "../ai/clipcontroller.h"
#include "../ai/cudasetup.h"
#include "../ai/gputrials.h"
#include "../ai/graphicscards.h"
#include "../ai/modeldownload.h"
#include "../ai/modelmanager.h"
#include "../ai/onnxsession.h"
#include "../ai/outlinerun.h"
#include "../ai/predictioncontroller.h"
#include "../ai/predictionstore.h"
#include "../ai/textdetector.h"
#include "../core/annotationcontroller.h"
#include "../core/appsettings.h"
#include "../picannotate.h"
#include "../trackers/cvimageconvert.h"
#include "../ui/actionregistry.h"
#include "../ui/annotationgraphicsview.h"
#include "../ui/framenavigator.h"
#include "../ui/imageadjustpanel.h"
#include "ui_picannotate.h"
#include "../remote/remotecomputer.h"
#include "../remote/workplace.h"

#include <QActionGroup>
#include <QDockWidget>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QThreadPool>

using namespace McpSchema;

namespace {

QJsonObject graphicsCardsJson()
{
    // The cards of this computer say nothing about where the models run then.
    if (WorkPlace::isAway())
        return {{"cards", QJsonArray{RemoteComputers::byId(WorkPlace::computerId()).card}}, {"note", "These are of the computer that runs the models now; see computers."}};
    QJsonArray cards, tried;
    for (const GraphicsCard &card : GraphicsCards::list())
        cards.append(card.describe());
    for (ExecutionProvider provider : OnnxSession::availableProviders()) {
        if (provider != ExecutionProvider::Cpu)
            tried.append(GpuTrials::describe(provider, GpuTrials::result(provider)));
    }
    QJsonObject out{{"cards", cards}, {"tried", tried}, {"being_tried", GpuTrials::instance().isRunning()}};
    if (CudaSetup::obstacle().isEmpty())
        out.insert("cuda", "This NVIDIA card would be faster with CUDA, which the user can fetch in Preferences (Get CUDA).");
    if (!GraphicsCards::risk().isEmpty())
        out.insert("warning", GraphicsCards::risk());
    return out;
}

} // namespace

void McpTools::addModelTools()
{
    const auto predictionsJson = [this](int f) {
        QJsonArray out;
        for (const Prediction &p : w->predictionStore->visiblePredictions(f)) {
            QJsonObject one{{"id", p.id}, {"model_class", p.modelClassName}, {"score", std::round(p.score * 1000.0) / 1000.0},
                            {"box", QJsonArray{std::round(p.box.x()), std::round(p.box.y()), std::round(p.box.width()),
                                               std::round(p.box.height())}}};
            if (p.type != ShapeType::Rect)
                one.insert("outline_points", int(p.points.size()));
            out.append(one);
        }
        return QJsonObject{{"frame", f + 1}, {"predictions", out}};
    };

    add("run_detection", "Find objects with a model",
        "Runs the selected detector on frames, or with find looks for anything you name. Results are predictions, drawn "
        "dashed, until resolve_predictions; accept: true takes them at once. Without find it knows the 80 everyday COCO "
        "classes unless a custom model is selected.",
        object({frames("The frames (default: the current one)."), {"all_frames", yes("Every frame.")},
                {"task", str("Boxes (default) or outlines.", {"boxes", "outlines"})},
                {"find", list("What to look for, in plain English words, such as forklift or yellow helmet. Needs a model of "
                              "the task text-detection, see list_models. A few seconds a frame without a graphics card.",
                              str("Words"), 1, 100)},
                {"min_score", num("Leave out results below this confidence (default: the app's setting).", 0.01, 1)},
                {"only_new", yes("Skip frames that the same model has looked at already, for the same things: to go on "
                                 "with a run that was stopped.")},
                {"accept", yes("Turn the results into shapes straight away.")}, wait()}),
        NeedBoth, false, false, Handler([this, predictionsJson](const QJsonObject &args, const McpDone &done) {
            QList<int> list;
            if (args.value("all_frames").toBool()) {
                for (int f = 0; f < w->project.frameCount(); ++f)
                    list << f;
            } else {
                for (const QJsonValue &v : args.value("frames").toArray({w->project.currentIndex() + 1})) {
                    if (v.toInt() > w->project.frameCount()) {
                        done(McpResult::fail(QString("There is no frame %1.").arg(v.toInt())));
                        return;
                    }
                    list << v.toInt() - 1;
                }
            }
            const ModelTask before = w->autoAnnotator->task();
            const float threshold = w->autoAnnotator->detectorOptions().confidenceThreshold;
            const bool outlines = args.value("task").toString() == "outlines", byText = args.contains("find");
            const bool outlinesBefore = w->autoAnnotator->makesOutlines();
            w->autoAnnotator->setTask(byText ? ModelTask::TextDetection : outlines ? ModelTask::Segmentation : ModelTask::Detection);
            // A model that finds boxes gets its outlines from SAM.
            w->autoAnnotator->setMakesOutlines(outlines && (byText || !ModelManager::instance().isUsable(
                                                                          ModelManager::instance().selectedModelId(ModelTask::Segmentation))));
            if (w->autoAnnotator->makesOutlines() && !byText)
                w->autoAnnotator->setTask(ModelTask::Detection);
            if (byText) {
                QStringList phrases;
                for (const QJsonValue &v : args.value("find").toArray())
                    phrases += TextDetector::phrasesFrom(v.toString());
                w->autoAnnotator->detectorOptions().phrases = phrases;
            }
            if (args.contains("min_score")) {
                w->autoAnnotator->detectorOptions().confidenceThreshold = float(args.value("min_score").toDouble());
                w->predictionStore->setScoreThreshold(args.value("min_score").toDouble());
            }
            if (args.value("only_new").toBool()) {
                const QSet<int> looked = w->predictionStore->lookedAt(w->autoAnnotator->runKey());
                list.removeIf([&looked](int f) { return looked.contains(f); });
                if (list.isEmpty()) {
                    w->autoAnnotator->setTask(before);
                    w->autoAnnotator->setMakesOutlines(outlinesBefore);
                    w->autoAnnotator->detectorOptions().confidenceThreshold = threshold;
                    done(McpResult::ok({{"frames_processed", 0}, {"note", "The model has looked at all of these frames already."}}));
                    return;
                }
            }
            const auto job = startJob("detection", int(list.size()));
            auto links = std::make_shared<QList<QMetaObject::Connection>>();
            *links << connect(w->autoAnnotator, &AutoAnnotator::progress, this, [job](int n, int total, int found) {
                job->done = n;
                job->total = total;
                job->message = QString("%1 object(s) so far").arg(found);
            });
            const bool accept = args.value("accept").toBool();
            *links << connect(w->autoAnnotator, &AutoAnnotator::finished, this,
                              [this, job, list, accept, predictionsJson](int frames, int found, const QString &error) {
                QJsonObject out{{"frames_processed", frames}, {"objects_found", found}};
                if (!w->autoAnnotator->warning().isEmpty())
                    out.insert("warning", w->autoAnnotator->warning());
                if (error.isEmpty() || job->cancelled) {
                    if (accept) {
                        int taken = 0;
                        w->annotations->beginCompound(tr("Agent: accept predictions"));
                        for (int f : list)
                            taken += w->predictionController->acceptFrame(f);
                        w->annotations->endCompound();
                        out.insert("shapes_added", taken);
                    } else {
                        QJsonArray shown;
                        for (int i = 0; i < list.size() && i < 10; ++i)
                            shown.append(predictionsJson(list.at(i)));
                        out.insert("results", shown);
                        if (list.size() > 10)
                            out.insert("note", "First 10 frames shown; get_predictions has the rest.");
                    }
                }
                finishJob(job, out, job->cancelled ? QString() : error);
            }, Qt::QueuedConnection);   // after the window has taken the run in
            job->cleanup = [this, links, before, threshold, outlinesBefore] {
                for (const auto &link : std::as_const(*links))
                    disconnect(link);
                w->autoAnnotator->setTask(before);
                w->autoAnnotator->setMakesOutlines(outlinesBefore);
                w->autoAnnotator->detectorOptions().confidenceThreshold = threshold;
            };
            job->cancel = [this] { w->autoAnnotator->cancel(); };
            QString error;
            if (!w->autoAnnotator->runOnFrames(list, &error))
                finishJob(job, {}, error.isEmpty() ? "The model could not be started." : error);
            answerWhenDone(job, waitSeconds(args), done);
        }));

    add("get_predictions", "Read predictions", "Model results that have not been accepted or rejected yet.",
        object({frames("The frames (default: every frame that has some, at most 50).")}), NeedSource, true, false,
        Simple([this, predictionsJson](const QJsonObject &args) {
            QJsonArray out;
            if (args.contains("frames")) {
                for (const QJsonValue &v : args.value("frames").toArray()) {
                    if (v.toInt() > w->project.frameCount())
                        return McpResult::fail(QString("There is no frame %1.").arg(v.toInt()));
                    out.append(predictionsJson(v.toInt() - 1));
                }
            } else {
                for (int f : w->predictionStore->frames()) {
                    if (out.size() < 50 && w->predictionStore->visibleCount(f) > 0)
                        out.append(predictionsJson(f));
                }
            }
            return McpResult::ok({{"frames", out}, {"total", w->predictionStore->totalVisibleCount()}});
        }));

    add("resolve_predictions", "Accept or reject predictions",
        "Turns predictions into shapes, or drops them: some by id, a whole frame, or all. Accepting is one undo step.",
        object({{"action", str("What to do.", {"accept", "reject"})}, frame(" Ignored with all."),
                {"ids", list("Only these, by id.", str("Id"), 1)}, {"all", yes("On every frame.")}}, {"action"}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            QString error;
            const int f = frameFrom(args, &error);
            if (f < 0)
                return McpResult::fail(error);
            const bool accept = args.value("action").toString() == "accept";
            const int before = w->predictionStore->totalVisibleCount();
            int count = 0;
            if (args.value("all").toBool()) {
                count = accept ? w->predictionController->acceptAll() : before;
                if (!accept)
                    w->predictionController->rejectAll();
            } else if (args.contains("ids")) {
                w->annotations->beginCompound(tr("Agent: accept predictions"));
                for (const QJsonValue &v : args.value("ids").toArray()) {
                    if (!w->predictionStore->prediction(f, v.toString()))
                        continue;
                    if (accept)
                        count += w->predictionController->acceptOne(f, v.toString()) ? 1 : 0;
                    else {
                        w->predictionController->rejectOne(f, v.toString());
                        ++count;
                    }
                }
                w->annotations->endCompound();
            } else {
                count = accept ? w->predictionController->acceptFrame(f) : w->predictionStore->visibleCount(f);
                if (!accept)
                    w->predictionController->rejectFrame(f);
            }
            const QString why = accept ? w->predictionController->whyLeft() : QString();
            if (count == 0)
                return McpResult::fail(why.isEmpty() ? "There was nothing to " + args.value("action").toString() + "." : why);
            return McpResult::ok({{accept ? "shapes_added" : "rejected", count},
                                  {"predictions_left", w->predictionStore->totalVisibleCount()}});
        }));

    add("segment_object", "Outline an object",
        "Traces one object's outline with SAM from a box around it, clicks on it, or both, and adds it as a polygon "
        "(or box). The first call on an image takes a second or two longer.",
        object({frame(), {"box", box("A box around the object: [x, y, width, height].")},
                {"points", points("Points on the object.")}, {"exclude_points", points("Points on what to leave out.")},
                {"class", str("Class for the new shape. Leave out to only return the outline.")},
                {"as", str("Shape to add (default polygon).", {"polygon", "box"})},
                {"create_classes", yes("Add the class if it does not exist yet.")}, wait()}),
        NeedBoth, false, false, Handler([this](const QJsonObject &args, const McpDone &done) {
            QString error;
            const int f = frameFrom(args, &error);
            if (f < 0) {
                done(McpResult::fail(error));
                return;
            }
            SamSegmenter::Prompt prompt;
            const QJsonArray given = args.value("box").toArray();
            if (!given.isEmpty())
                prompt.box = QRectF(given.at(0).toDouble(), given.at(1).toDouble(), given.at(2).toDouble(), given.at(3).toDouble());
            for (const QJsonValue &v : args.value("points").toArray())
                prompt.positivePoints.append(QPointF(v[0].toDouble(), v[1].toDouble()));
            for (const QJsonValue &v : args.value("exclude_points").toArray())
                prompt.negativePoints.append(QPointF(v[0].toDouble(), v[1].toDouble()));
            if (!prompt.box.isValid() && prompt.positivePoints.isEmpty()) {
                done(McpResult::fail("Pass a box around the object or a point on it."));
                return;
            }
            SamSegmenter::Config config;
            if (!SamSegmenter::resolveConfig(&config, &error)) {
                done(McpResult::fail(error));
                return;
            }
            const QImage image = w->project.frameAt(f);
            if (image.isNull()) {
                done(McpResult::fail("That frame could not be read."));
                return;
            }
            showFrame(f);
            const auto job = startJob("segment", 0);
            job->cancel = [] {};   // over in seconds; its answer is dropped
            answerWhenDone(job, waitSeconds(args), done);
            const QString imageKey = keyOfImage(w->project, f);
            QPointer<McpTools> self(this);
            m_pool->start([self, state = m_sam, config, imageKey, image, prompt, job, args, f] {
                QString problem;
                std::optional<SamSegmenter::Result> result;
                const QString key = config.key();
                bool ready = state->configKey == key && state->segmenter.isReady();
                if (!ready) {
                    state->imageKey.clear();
                    ready = state->segmenter.load(config, &problem);
                    state->configKey = ready ? key : QString();
                }
                if (ready && state->imageKey != imageKey) {
                    ready = state->segmenter.setImage(qImageToBgrMat(image), &problem);
                    state->imageKey = ready ? imageKey : QString();
                }
                if (ready)
                    result = state->segmenter.segment(prompt, SamSegmenter::kFineTolerance, &problem);
                QMetaObject::invokeMethod(qApp, [self, job, result, problem, args, f] {
                    if (!self)
                        return;
                    McpTools *t = self;
                    if (job->cancelled || !result || !result->isValid()) {
                        t->finishJob(job, {}, job->cancelled ? QString()
                                              : problem.isEmpty() ? "SAM found no object there. Try a tighter box or another point."
                                                                  : problem);
                        return;
                    }
                    const bool asBox = args.value("as").toString() == "box";
                    QJsonObject shape;
                    if (asBox) {
                        shape.insert("box", QJsonArray{result->box.x(), result->box.y(), result->box.width(), result->box.height()});
                    } else {
                        QJsonArray ring;
                        for (const QPointF &p : result->polygon)
                            ring.append(QJsonArray{p.x(), p.y()});
                        shape.insert("points", ring);
                    }
                    QJsonObject out{{"frame", f + 1}, {"quality", std::round(result->score * 1000.0) / 1000.0},
                                    {"box", QJsonArray{std::round(result->box.x()), std::round(result->box.y()),
                                                       std::round(result->box.width()), std::round(result->box.height())}}};
                    if (!args.contains("class")) {
                        out.insert("outline", shape.value("points"));
                        t->finishJob(job, out);
                        return;
                    }
                    shape.insert("class", args.value("class"));
                    AnnoShape made;
                    QString why;
                    if (!t->readShape(shape, &made, true, args.value("create_classes").toBool(), &why)) {
                        t->finishJob(job, {}, why);
                        return;
                    }
                    made.setSource(ShapeSource::Predicted);
                    t->w->annotations->addShape(f, made);
                    out.insert("id", made.id());
                    out.insert("type", asBox ? "box" : "polygon");
                    if (!asBox)
                        out.insert("outline_points", int(result->polygon.size()));
                    t->finishJob(job, out);
                });
            });
        }));

    add("boxes_to_outlines", "Turn boxes into outlines",
        "SAM traces what is in boxes that are there already, and the boxes become polygons with the same class, id and "
        "attributes. Boxes that no outline fits stay, and so do locked ones and those of tracks. One undo step.",
        object({frames("The frames (default: the current one)."), {"all_frames", yes("Every frame.")},
                {"class", str("Only boxes of this class.")}, {"ids", list("Only these boxes.", str("Id"), 1)}, wait()}),
        NeedBoth, false, false, Handler([this](const QJsonObject &args, const McpDone &done) {
            OutlineRun::Selection selection;
            if (args.value("all_frames").toBool()) {
                selection.frames = std::as_const(w->project).storedFrames().keys();
            } else {
                for (const QJsonValue &v : args.value("frames").toArray({w->project.currentIndex() + 1})) {
                    if (v.toInt() > w->project.frameCount()) {
                        done(McpResult::fail(QString("There is no frame %1.").arg(v.toInt())));
                        return;
                    }
                    selection.frames << v.toInt() - 1;
                }
            }
            if (args.contains("class")) {
                const LabelClass *label = std::as_const(w->project).labelSchema().findClassByName(args.value("class").toString());
                if (!label) {
                    done(McpResult::fail("There is no such class."));
                    return;
                }
                selection.classes = {label->id};
            }
            for (const QJsonValue &v : args.value("ids").toArray())
                selection.ids << v.toString();
            const auto job = startJob("outlines", int(selection.frames.size()));
            auto links = std::make_shared<QList<QMetaObject::Connection>>();
            *links << connect(w->outlineRun, &OutlineRun::progress, this, [job](int n, int total, int outlined) {
                job->done = n;
                job->total = total;
                job->message = QString("%1 outline(s) so far").arg(outlined);
            });
            *links << connect(w->outlineRun, &OutlineRun::finished, this, [this, job](int outlined, int left, const QString &problem) {
                finishJob(job, {{"boxes_outlined", outlined}, {"boxes_left", left}}, job->cancelled ? QString() : problem);
            }, Qt::QueuedConnection);
            w->runsForAgent = true;
            job->cleanup = [this, links] {
                w->runsForAgent = false;
                for (const auto &link : std::as_const(*links))
                    disconnect(link);
            };
            job->cancel = [this] { w->outlineRun->cancel(); };
            QString error;
            if (!w->outlineRun->start(selection, &error))
                finishJob(job, {}, error);
            answerWhenDone(job, waitSeconds(args), done);
        }));

    add("find_tracks", "Find the tracks of a video",
        "A model looks at every frame, and what it finds is linked into tracks with few keyframes. Objects that have a "
        "track already are left out. One undo step. Use track_object to follow one box instead.",
        object({{"find", list("What to look for, in plain words; without it the detector's classes.", str("Words"), 1, 100)},
                {"classes", list("Only these classes of the detector.", str("Name"), 1)},
                {"first_frame", whole("From this frame (default: the first).", 1)},
                {"last_frame", whole("To this frame (default: the last).", 1)},
                {"min_score", num("Score of a box that counts as sure (default 0.5, with find 0.35).", 0.05, 0.95)},
                {"min_seconds", num("Leave out what is seen for less (default 0.3).", 0, 60)}, wait()}),
        NeedBoth, false, false, Handler([this](const QJsonObject &args, const McpDone &done) {
            AutoTrackRun::Settings settings;
            for (const QJsonValue &v : args.value("find").toArray())
                settings.phrases += TextDetector::phrasesFrom(v.toString());
            if (!settings.phrases.isEmpty())
                settings.task = ModelTask::TextDetection;
            for (const QJsonValue &v : args.value("classes").toArray())
                settings.onlyClasses << v.toString();
            settings.from = args.value("first_frame").toInt(1) - 1;
            settings.to = std::min(args.value("last_frame").toInt(w->project.frameCount()), w->project.frameCount()) - 1;
            settings.score = float(args.value("min_score").toDouble(settings.phrases.isEmpty() ? 0.5 : 0.35));
            settings.leastSeconds = args.value("min_seconds").toDouble(settings.leastSeconds);
            const auto job = startJob("tracks", settings.to - settings.from + 1);
            auto links = std::make_shared<QList<QMetaObject::Connection>>();
            *links << connect(w->autoTrackRun, &AutoTrackRun::progress, this, [job](int n, int total, int boxes) {
                job->done = n;
                job->total = total;
                job->message = QString("%1 box(es) so far").arg(boxes);
            });
            *links << connect(w->autoTrackRun, &AutoTrackRun::finished, this, [this, job](int tracks, int known, const QString &problem) {
                finishJob(job, {{"tracks_added", tracks}, {"had_a_track_already", known},
                                {"tracks", std::as_const(w->project).tracks().trackCount()}},
                          job->cancelled ? QString() : problem);
            }, Qt::QueuedConnection);
            w->runsForAgent = true;
            job->cleanup = [this, links] {
                w->runsForAgent = false;
                for (const auto &link : std::as_const(*links))
                    disconnect(link);
            };
            job->cancel = [this] { w->autoTrackRun->cancel(); };
            QString error;
            if (!w->autoTrackRun->start(settings, &error)) {
                w->setModelRunUiActive(false);
                finishJob(job, {}, error);
            }
            answerWhenDone(job, waitSeconds(args), done);
        }));

    add("classify_shapes", "Name shapes with CLIP",
        "Gives shapes the project class that matches their picture best. Only confident answers change a shape. Works best "
        "on clear, large objects and distinct class names.",
        object({frame(), {"ids", list("Which shapes (default: all on the frame).", str("Id"), 1)}, wait()}),
        NeedBoth, false, false, Handler([this](const QJsonObject &args, const McpDone &done) {
            QString error;
            const int f = frameFrom(args, &error);
            if (f < 0) {
                done(McpResult::fail(error));
                return;
            }
            const QVector<AnnoShape> shapes = w->project.resolvedShapes(f);
            QList<int> indices;
            if (args.contains("ids")) {
                for (const QJsonValue &v : args.value("ids").toArray()) {
                    const int index = findShape(f, v.toString());
                    if (index < 0) {
                        done(McpResult::fail(QString("No shape \"%1\" on frame %2.").arg(v.toString()).arg(f + 1)));
                        return;
                    }
                    indices << index;
                }
            } else {
                for (int i = 0; i < shapes.size(); ++i)
                    indices << i;
            }
            if (indices.isEmpty()) {
                done(McpResult::fail("That frame has no shapes."));
                return;
            }
            showFrame(f);
            const auto job = startJob("classify", int(indices.size()));
            auto links = std::make_shared<QList<QMetaObject::Connection>>();
            *links << connect(w->clipController, &ClipController::statusChanged, this, [job](const QString &t) { job->message = t; });
            *links << connect(w->clipController, &ClipController::finished, this, [this, job, f](int changed, int left, const QString &problem) {
                m_notices.clear();   // the same counts, in words
                QJsonObject out = frameJson(f, true);
                out.insert("classes_changed", changed);
                out.insert("left_unchanged", left);
                finishJob(job, out, problem);
            }, Qt::QueuedConnection);
            // A model that will not load, or nothing big enough to look at,
            // ends without finished().
            *links << connect(w->clipController, &ClipController::failed, this,
                              [this, job](const QString &problem) { finishJob(job, {}, problem); }, Qt::QueuedConnection);
            job->cleanup = [links] { for (const auto &link : std::as_const(*links)) disconnect(link); };
            job->cancel = [this, job] { w->clipController->cancel(); finishJob(job, {}); };
            if (!w->clipController->classifyShapes(f, indices, &error))
                finishJob(job, {}, error);
            answerWhenDone(job, waitSeconds(args), done);
        }));

    add("list_models", "List models", "The models the app knows, whether each is ready, and which are in use.",
        object({}), NeedNothing, true, false, Simple([](const QJsonObject &) {
            ModelManager &manager = ModelManager::instance();
            QJsonArray out;
            for (const ModelSpec &spec : manager.registry().allModels()) {
                QString reason;
                const bool ready = manager.isUsable(spec.id, &reason);
                QJsonObject one{{"model_id", spec.id}, {"name", spec.displayName}, {"task", modelTaskToString(spec.task)},
                                {"ready", ready}, {"in_use", manager.selectedModelId(spec.task) == spec.id},
                                {"built_in", BundledModels::isEmbedded(manager.localPath(spec.id))},
                                {"can_download", spec.isDownloadable()}, {"licence", spec.license}};
                if (!ready)
                    one.insert("why_not", reason);
                out.append(one);
            }
            QJsonObject all{{"models", out}, {"runs_on", executionProviderToString(manager.preferredProvider())},
                            {"graphics_cards", graphicsCardsJson()}, {"computer", WorkPlace::instance().name()}};
            if (!manager.registry().userCatalogProblem().isEmpty())
                all.insert("problem", manager.registry().userCatalogProblem());
            return McpResult::ok(all);
        }));

    add("computers", "Where heavy work is done",
        "The user's computers that can run the AI models and trainings for this window, and which one does. use chooses one of them, or this_computer. "
        "Only the user can add or change a computer (AI > Computers).",
        object({{"use", str("The computer_id of the one to use from now on, or this_computer. Leave it out to only look.")}}),
        NeedIdle, false, false, Simple([](const QJsonObject &args) {
            if (const QString use = args.value("use").toString(); !use.isEmpty()) {
                const QString id = use == "this_computer" ? QString() : use;
                if (!id.isEmpty() && !RemoteComputers::byId(id).isSetUp())
                    return McpResult::fail("There is no such computer that is set up. Only the user can set one up, in AI > Computers.");
                WorkPlace::instance().setComputer(id);
            }
            const QString now = WorkPlace::computerId();
            QJsonArray list{QJsonObject{{"computer_id", "this_computer"}, {"name", "This computer"}, {"in_use", now.isEmpty()}}};
            for (const RemoteComputer &one : RemoteComputers::all()) {
                QJsonObject row{{"computer_id", one.id}, {"name", one.name}, {"set_up", one.isSetUp()}, {"system", one.system}, {"card", one.card}, {"in_use", one.id == now}};
                if (one.id == now) {
                    const RemoteLink *link = WorkPlace::link();
                    const RemoteLink::State state = link ? link->state() : RemoteLink::State::Off;
                    row.insert("connection", state == RemoteLink::State::Ready ? "ready" : state == RemoteLink::State::Failed ? "failed" : "connecting");
                    if (state == RemoteLink::State::Failed)
                        row.insert("problem", link->problem());
                }
                list.append(row);
            }
            return McpResult::ok({{"computers", list}});
        }));

    add("browse_folder", "Look into a folder",
        "What is in a folder that the user lets agents use, on this computer or on one of the user's others. A path on another computer begins with its name, "
        "such as workstation:/home/anna/images; every tool that takes a path takes such a one too. Without a path it lists the folders that may be used.",
        object({{"path", str("The folder.")}, {"limit", whole("At most so many entries (default 500).", 1, 10000)}}),
        NeedNothing, true, false, Simple([](const QJsonObject &args) {
            const QString wanted = args.value("path").toString();
            if (wanted.isEmpty())
                return McpResult::ok({{"allowed_folders", QJsonArray::fromStringList(McpAccess::allowedFolders())}});
            QString error;
            if (!McpAccess::isAllowed(wanted, &error))
                return McpResult::fail(error);
            const QString path = McpAccess::resolved(wanted);
            const QDir folder(path);
            if (!folder.exists())
                return McpResult::fail("There is no such folder.");
            const int limit = args.value("limit").toInt(500);
            QJsonArray out;
            const QFileInfoList all = folder.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::DirsFirst | QDir::Name);
            for (const QFileInfo &one : all) {
                if (out.size() >= limit)
                    break;
                QJsonObject row{{"name", one.fileName()}, {"folder", one.isDir()}};
                if (!one.isDir())
                    row.insert("bytes", one.size());
                out.append(row);
            }
            return McpResult::ok({{"path", path}, {"entries", out}, {"total", int(all.size())}});
        }));

    add("manage_model", "Choose, add or download a model",
        "select uses a model for its task, with its other half where it has one; download fetches a catalogue model; locate points a model at a file; "
        "add registers your own ONNX model; remove takes an added one out of the list (its file stays).",
        object({{"action", str("What to do.", {"select", "download", "locate", "add", "remove"})},
                {"model_id", str("The model, from list_models. For add: a new id such as my-detector.")},
                {"path", str("For locate and add: full path of the model file, or of the model.json of a detector that was trained here. locate without it goes back to the model's own file.")}, {"name", str("For add: name to show.")},
                {"task", str("For add: what it does.", {"detection", "segmentation"})},
                {"input_size", whole("For add: input width and height in pixels (default 640).", 32, 4096)}, wait()},
               {"action", "model_id"}),
        NeedIdle, false, false, Handler([this](const QJsonObject &args, const McpDone &done) {
            ModelManager &manager = ModelManager::instance();
            const QString action = args.value("action").toString();
            QString id = args.value("model_id").toString().trimmed();
            if (action == "add")
                id = id.toLower().simplified().replace(' ', '-');
            const ModelSpec *spec = manager.registry().model(id);
            QString error;
            if (action != "add" && !spec) {
                done(McpResult::fail("There is no such model. See list_models."));
                return;
            }
            if (action == "locate" && args.value("path").toString().isEmpty()) {
                manager.setUserPath(id, QString());   // back to its own file
                done(McpResult::ok({{"model_id", id}, {"done", action}, {"ready", manager.isUsable(id)}}));
                return;
            }
            if (action == "locate" || action == "add") {
                if (!McpAccess::isAllowed(args.value("path").toString(), &error)
                    || !QFileInfo(McpAccess::resolved(args.value("path").toString())).isFile()) {
                    done(McpResult::fail(error.isEmpty() ? "That file does not exist." : error));
                    return;
                }
            }
            const QString path = McpAccess::resolved(args.value("path").toString());
            if (action == "select") {
                if (!manager.isUsable(id, &error)) {
                    done(McpResult::fail(error));
                    return;
                }
                manager.use(id);
            } else if (action == "locate") {
                manager.setUserPath(id, path);
            } else if (action == "remove") {
                if (!manager.registry().isUserModel(id) || !manager.registry().removeUserModel(id, &error)) {
                    done(McpResult::fail(error.isEmpty() ? "Only models that were added can be removed." : error));
                    return;
                }
            } else if (action == "add" && QFileInfo(path).fileName() == "model.json") {
                // One that PicAnnotate's training made: it says itself what it is.
                id = manager.addTrained(path, args.value("name").toString(), &error);
                if (id.isEmpty()) {
                    done(McpResult::fail(error));
                    return;
                }
            } else if (action == "add") {
                if (spec || id.isEmpty()) {
                    done(McpResult::fail(QString("There is already a model \"%1\". Choose another id, or point that one at "
                                                 "a file with action locate.").arg(id)));
                    return;
                }
                ModelSpec made;
                made.id = id;
                made.displayName = args.value("name").toString(args.value("model_id").toString().trimmed());
                made.task = modelTaskFromString(args.value("task").toString("detection"));
                made.runtime = ModelRuntime::OpenCvDnn;
                made.fileName = QFileInfo(path).fileName();
                const int side = args.value("input_size").toInt(640);
                made.inputSize = QSize(side, side);
                if (!manager.registry().addUserModel(made, &error)) {
                    done(McpResult::fail(error));
                    return;
                }
                manager.setUserPath(made.id, path);
            } else {
                ModelDownload *download = manager.startDownload(id, &error);
                if (!download) {
                    done(McpResult::fail(error));
                    return;
                }
                const auto job = startJob("download", 100);
                connect(download, &ModelDownload::progress, this, [job](qint64 got, qint64 total) {
                    job->done = total > 0 ? int(got * 100 / total) : 0;
                });
                connect(download, &ModelDownload::finished, this, [this, job, id](bool ok, const QString &problem) {
                    QJsonObject out{{"model_id", id}};
                    // The other half of an image encoder, without which it is of no use.
                    const QStringList more = ModelManager::instance().toDownload(id);
                    if (ok && !more.isEmpty())
                        out.insert("also_download", more.first());
                    finishJob(job, out, ok || job->cancelled ? QString() : problem);
                });
                job->cancel = [download = QPointer<ModelDownload>(download)] {
                    if (download)
                        download->cancel();
                };
                answerWhenDone(job, waitSeconds(args), done);
                return;
            }
            done(McpResult::ok({{"model_id", id}, {"done", action}}));
        }));
}

void McpTools::addWindowTools()
{
    // One place for every preference: name, schema, read, write.
    struct Setting
    {
        QString name;
        QJsonObject schema;
        std::function<QJsonValue()> read;
        std::function<void(const QJsonValue &)> write;
    };
    const auto settings = std::make_shared<QList<Setting>>(QList<Setting>{
        {"autosave", yes("Save a recovery copy while working."), [] { return AppSettings::autoSaveEnabled(); },
         [](const QJsonValue &v) { AppSettings::setAutoSaveEnabled(v.toBool()); }},
        {"autosave_minutes", whole("Minutes between recovery copies.", 1, 60), [] { return AppSettings::autoSaveIntervalMinutes(); },
         [](const QJsonValue &v) { AppSettings::setAutoSaveIntervalMinutes(v.toInt()); }},
        {"keep_predictions", yes("Save what models found and nobody has accepted in the project file."), [] { return AppSettings::keepPredictions(); },
         [](const QJsonValue &v) { AppSettings::setKeepPredictions(v.toBool()); }},
        {"show_shapes", yes("Draw shapes on the canvas."), [] { return AppSettings::showShapes(); },
         [](const QJsonValue &v) { AppSettings::setShowShapes(v.toBool()); }},
        {"show_class_names", yes("Draw class names on shapes."), [] { return AppSettings::showShapeLabels(); },
         [](const QJsonValue &v) { AppSettings::setShowShapeLabels(v.toBool()); }},
        {"show_keypoint_names", yes("Draw keypoint names on skeletons."), [] { return AppSettings::showKeypointNames(); },
         [](const QJsonValue &v) { AppSettings::setShowKeypointNames(v.toBool()); }},
        {"ask_class_after_drawing", yes("Ask the user for the class after each shape."), [] { return AppSettings::askClassAfterDrawing(); },
         [](const QJsonValue &v) { AppSettings::setAskClassAfterDrawing(v.toBool()); }},
        {"keep_shapes_inside_image", yes("Clip shapes at the image edge."), [] { return AppSettings::clampShapesToImage(); },
         [](const QJsonValue &v) { AppSettings::setClampShapesToImage(v.toBool()); }},
        {"mouse_wheel", str("What the wheel does.", {"zoom", "scroll", "step_frames"}),
         [] { return QJsonValue(QStringList{"zoom", "scroll", "step_frames"}.value(int(AppSettings::wheelAction()))); },
         [](const QJsonValue &v) { AppSettings::setWheelAction(AppSettings::WheelAction(QStringList{"zoom", "scroll", "step_frames"}.indexOf(v.toString()))); }},
        {"fill_opacity", whole("How solid shapes are filled, in percent.", 0, 100), [] { return AppSettings::fillOpacityPercent(); },
         [this](const QJsonValue &v) { w->imageAdjustPanel->setFillOpacity(v.toInt()); AppSettings::setFillOpacityPercent(v.toInt());
                                       w->ui->graphicsView->setFillOpacity(v.toInt()); }},
        {"color_by_instance", yes("A colour per object instead of per class."), [] { return AppSettings::colorByInstance(); },
         [this](const QJsonValue &v) { w->imageAdjustPanel->setColorByInstance(v.toBool()); AppSettings::setColorByInstance(v.toBool());
                                       w->ui->graphicsView->setColorByInstance(v.toBool()); }},
        {"crosshair", yes("Lines through the pointer."), [] { return AppSettings::crosshairVisible(); },
         [this](const QJsonValue &v) { if (auto *a = w->findChild<QAction *>("actionCrosshair")) a->setChecked(v.toBool());
                                       AppSettings::setCrosshairVisible(v.toBool()); w->ui->graphicsView->setCrosshairVisible(v.toBool()); }},
        {"frame_cache_mb", whole("Memory for decoded frames, in MB.", AppSettings::kMinFrameCacheMb, AppSettings::kMaxFrameCacheMb),
         [] { return AppSettings::frameCacheMegabytes(); }, [](const QJsonValue &v) { AppSettings::setFrameCacheMegabytes(v.toInt()); }},
        {"restore_layout", yes("Open with the last window layout."), [] { return AppSettings::restoreLayoutOnStart(); },
         [](const QJsonValue &v) { AppSettings::setRestoreLayoutOnStart(v.toBool()); }},
        {"detection_min_score", num("Default confidence for detection.", 0.01, 1), [] { return AppSettings::detectorConfidence(); },
         [](const QJsonValue &v) { AppSettings::setDetectorConfidence(v.toDouble()); }},
        {"detection_overlap", num("Overlap above which two detections count as one.", 0.01, 1), [] { return AppSettings::detectorNmsThreshold(); },
         [](const QJsonValue &v) { AppSettings::setDetectorNmsThreshold(v.toDouble()); }},
        {"run_models_on", str("Where the built-in models run: auto (the fastest that works), cpu, webgpu (any graphics card) or cuda "
                              "(NVIDIA). A card is tried first; with an old driver that can freeze the screen, so ask for one only "
                              "if the user wants it.", {"auto", "cpu", "webgpu", "cuda"}),
         [] { return ModelManager::instance().providerChoice(); },
         [](const QJsonValue &v) { ModelManager::instance().setProviderChoice(v.toString()); }}});

    const auto settingsJson = [settings] {
        QJsonObject out;
        for (const Setting &s : std::as_const(*settings))
            out.insert(s.name, s.read());
        return out;
    };
    add("get_settings", "Read the settings", "Every preference and its current value.", object({}), NeedNothing, true, false,
        Simple([settingsJson](const QJsonObject &) { return McpResult::ok({{"settings", settingsJson()}}); }));
    QList<Prop> props;
    for (const Setting &s : std::as_const(*settings))
        props.append({s.name, s.schema});
    add("change_settings", "Change settings", "Sets one or more preferences. They stay after the app closes.", object(props),
        NeedIdle, false, false, Simple([this, settings, settingsJson](const QJsonObject &args) {
            if (args.isEmpty())
                return McpResult::fail("Pass at least one setting.");
            for (const Setting &s : std::as_const(*settings)) {
                if (args.contains(s.name))
                    s.write(args.value(s.name));
            }
            w->applyAutoSaveSettings();
            w->applyDisplaySettings();
            w->autoAnnotator->detectorOptions().confidenceThreshold = float(AppSettings::detectorConfidence());
            w->autoAnnotator->detectorOptions().nmsThreshold = float(AppSettings::detectorNmsThreshold());
            return McpResult::ok({{"settings", settingsJson()}});
        }));

    const QStringList tools{"select", "box", "square", "polygon", "polyline", "keypoint", "skeleton", "segment"};
    const QStringList panels{"labels", "annotations", "text", "frames", "tracking", "predictions"};
    add("control_window", "Control the window",
        "Zoom, selection, drawing tool, panels, playback and image look. For the user to see; other tools do not need it.",
        object({{"zoom", str("Zoom to fit the window or to real size.", {"fit", "actual"})},
                {"zoom_percent", num("Or an exact zoom.", 1, 6400)}, {"select", list("Ids of shapes to select on this frame.", str("Id"))},
                {"tool", str("Drawing tool for the user.", tools)},
                {"show_panels", list("Panels to show.", str("", panels), 1)}, {"hide_panels", list("Panels to hide.", str("", panels), 1)},
                {"reset_layout", yes("Put every panel back in place.")}, {"playing", yes("Play or pause.")},
                {"speed", num("Playback speed; 1 is normal.", 0.1, 8)}, {"brightness", num("-1 to 1; 0 is unchanged.", -1, 1)},
                {"contrast", num("-1 to 1; 0 is unchanged.", -1, 1)}, {"gamma", num("0.2 to 3; 1 is unchanged.", 0.2, 3)}}),
        NeedBoth, false, false, Simple([this, tools](const QJsonObject &args) {
            AnnotationGraphicsView *view = w->ui->graphicsView;
            QVector<int> chosen;   // looked up first: a refusal changes nothing
            for (const QJsonValue &v : args.value("select").toArray()) {
                chosen.append(findShape(w->project.currentIndex(), v.toString()));
                if (chosen.last() < 0)
                    return McpResult::fail(QString("No shape \"%1\" on this frame.").arg(v.toString()));
            }
            QAction *const actions[] = {w->actionSelectTool, w->ui->actionRectBox, w->ui->actionSquare, w->ui->actionPolygone,
                                        w->ui->actionPolyline, w->ui->actionKeypoint, w->ui->actionSketlton, w->ui->actionSAM_Segment};
            QAction *tool = args.contains("tool") ? actions[tools.indexOf(args.value("tool").toString())] : nullptr;
            if (tool && !tool->isEnabled())
                return McpResult::fail("The current class cannot be drawn with that tool.");
            if (args.value("reset_layout").toBool())
                w->on_actionReset_Layout_triggered();
            const QHash<QString, QDockWidget *> docks{{"labels", w->labelDock}, {"annotations", w->ui->dockAnnotations},
                {"text", w->textDock}, {"frames", w->ui->dockFiles}, {"tracking", w->trackDock}, {"predictions", w->predictionDock}};
            for (const QJsonValue &v : args.value("hide_panels").toArray())
                docks.value(v.toString())->hide();
            for (const QJsonValue &v : args.value("show_panels").toArray()) {
                docks.value(v.toString())->show();
                docks.value(v.toString())->raise();
            }
            if (tool && !tool->isChecked())
                tool->trigger();
            if (args.contains("select"))
                view->selectShapes(chosen);
            if (args.contains("brightness") || args.contains("contrast") || args.contains("gamma")) {
                ImageAdjustPanel *p = w->imageAdjustPanel;
                p->setImageAdjustment(args.value("brightness").toDouble(p->brightness()), args.value("contrast").toDouble(p->contrast()),
                                      args.value("gamma").toDouble(p->gamma()));
            }
            if (args.contains("zoom"))
                args.value("zoom").toString() == "fit" ? view->fitImageInView() : view->zoomToActualSize();
            if (args.contains("zoom_percent") && view->zoomFactor() > 0)
                view->zoomBy(args.value("zoom_percent").toDouble() / 100.0 / view->zoomFactor());
            if (args.contains("speed"))
                w->frameNavigator->setSpeed(args.value("speed").toDouble());
            if (args.contains("playing") && args.value("playing").toBool() != w->frameNavigator->isPlaying())
                w->frameNavigator->togglePlayback();
            return McpResult::ok({{"zoom_percent", std::round(view->zoomFactor() * 100)}, {"frame", w->project.currentIndex() + 1},
                                  {"playing", w->frameNavigator->isPlaying()}});
        }));

    add("see_window", "See the whole window", "A picture of the PicAnnotate window as the user sees it.", object({}), NeedNothing,
        true, false, Simple([this](const QJsonObject &) {
            if (w->project.hasSource()) {
                const QString problem = sourceProblem();   // the picture shows the image
                if (!problem.isEmpty())
                    return McpResult::fail(problem);
            }
            McpResult result = McpResult::ok({{"title", w->windowTitle().replace("[*]", w->isWindowModified() ? "*" : "")}});
            QImage image = w->grab().toImage();
            image.setDevicePixelRatio(1.0);
            if (image.width() > 1920)
                image = image.scaledToWidth(1920, Qt::SmoothTransformation);
            result.images.append(image);
            return result;
        }));

    // Menu commands that neither open a dialog nor touch files; everything
    // else has a tool of its own above.
    static const QSet<QString> kRunnable{
        "actionSelect_All", "actionDelete_Selected", "actionDuplicate_Shapes", "actionCopy_Shapes", "actionPaste_Shapes",
        "actionRepeat_Previous", "actionConvert_Box_Polygons", "actionPrevious_Frame", "actionNext_Frame", "actionZoom_In", "actionZoom_Out",
        "actionFit_Window", "actionActual_Size", "actionDisplay_RectBox", "actionDisplay_Label", "actionShow_Keypoint_Names",
        "actionReset_Layout", "actionCrosshair", "actionImage_Adjustments", "actionNext_Unannotated", "actionPrevious_Unannotated",
        "actionNext_Keyframe", "actionPrevious_Keyframe"};
    const auto runnable = [](const QAction *a) { return kRunnable.contains(a->objectName()) || a->objectName().startsWith("actionUse_Class_"); };
    add("list_commands", "List menu commands and shortcuts", "Every command in the app's menus with its keyboard shortcut.", object({}),
        NeedNothing, true, false, Simple([this, runnable](const QJsonObject &) {
            QJsonArray out;
            for (const ActionRegistry::Entry &e : w->actionRegistry->entries()) {
                out.append(QJsonObject{{"command", e.name}, {"menu", e.category}, {"available", e.action->isEnabled()},
                                       {"shortcut", QKeySequence::listToString(e.action->shortcuts(), QKeySequence::PortableText)},
                                       {"run_command_can_run_it", runnable(e.action)}});
            }
            return McpResult::ok({{"commands", out}});
        }));
    const auto byName = [this](const QString &name) -> QAction * {
        for (const ActionRegistry::Entry &e : w->actionRegistry->entries()) {
            if (e.name.compare(name, Qt::CaseInsensitive) == 0)
                return e.action;
        }
        return nullptr;
    };
    add("run_command", "Run a menu command", "Runs a menu command by name, for things without a tool of their own (see list_commands).",
        object({{"command", str("Name from list_commands.")}}, {"command"}), NeedBoth, false, false,
        Simple([byName, runnable](const QJsonObject &args) {
            QAction *action = byName(args.value("command").toString());
            if (!action)
                return McpResult::fail("There is no such command. See list_commands.");
            if (!runnable(action))
                return McpResult::fail("That command opens a dialog or has a tool of its own; use the tool.");
            if (!action->isEnabled())
                return McpResult::fail("That command is not available right now.");
            action->trigger();
            return McpResult::ok({{"ran", args.value("command")}});
        }));
    add("set_shortcut", "Change a keyboard shortcut", "Gives a command another keyboard shortcut.",
        object({{"command", str("Name from list_commands.")}, {"shortcut", str("Such as Ctrl+Shift+D. Empty removes it; \"default\" restores it.")}},
               {"command", "shortcut"}), NeedIdle, false, false, Simple([this, byName](const QJsonObject &args) {
            QAction *action = byName(args.value("command").toString());
            if (!action)
                return McpResult::fail("There is no such command. See list_commands.");
            const QString wanted = args.value("shortcut").toString().trimmed();
            const QKeySequence keys(wanted, QKeySequence::PortableText);
            if (wanted != "default" && !wanted.isEmpty() && (keys.isEmpty() || keys.toString().isEmpty()))
                return McpResult::fail("That is not a shortcut.");
            QList<QKeySequence> next;
            if (wanted == "default") {
                for (const ActionRegistry::Entry &e : w->actionRegistry->entries()) {
                    if (e.action == action)
                        next = e.defaults;
                }
            } else if (!wanted.isEmpty()) {
                next = {keys};
            }
            for (const ActionRegistry::Entry &e : w->actionRegistry->entries()) {
                for (const QKeySequence &key : std::as_const(next)) {
                    if (e.action != action && e.action->shortcuts().contains(key))
                        return McpResult::fail(QString("%1 already belongs to \"%2\".")
                                                   .arg(key.toString(QKeySequence::PortableText), e.name));
                }
            }
            w->actionRegistry->setShortcuts(action, next);
            return McpResult::ok({{"shortcut", QKeySequence::listToString(action->shortcuts())}});
        }));
}
