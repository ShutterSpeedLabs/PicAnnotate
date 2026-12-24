// Following objects with SAM, wrong labels, similar images and work on outlines.
#include "mcptools_p.h"

#include "../ai/followrun.h"
#include "../ai/imageindex.h"
#include "../ai/labelmistakes.h"
#include "../ai/modelmanager.h"
#include "../core/annotationcontroller.h"
#include "../io/maskpaint.h"
#include "../picannotate.h"
#include "../ui/annotationgraphicsview.h"
#include "ui_picannotate.h"

#include <algorithm>
#include <cmath>

using namespace McpSchema;

void McpTools::addCurateTools()
{
    // What a run of the window has in common: it blocks the window and shows nothing over
    // it, and its job ends when it does.
    const auto quiet = [this](const std::shared_ptr<Job> &job, const std::shared_ptr<QList<QMetaObject::Connection>> &links) {
        w->runsForAgent = true;
        job->cleanup = [this, links] {
            w->runsForAgent = false;
            for (const auto &link : std::as_const(*links))
                disconnect(link);
        };
    };

    add("follow_objects", "Follow objects with SAM",
        "Follows boxes or outlines from one frame through the video, forward or back, and makes each a track. It notices when "
        "an object is hidden and finds it again; better than track_object, and slower: list_models tells which model of the task "
        "sam-video is in use. Where it goes wrong, correct that frame and follow again from there. One undo step.",
        object({frame(), {"ids", list("The shapes to follow, by id from get_annotations.", str("Id"), 1, 20)},
                {"to_frame", whole("The last frame to follow to; before frame to go back in time.", 1)},
                {"result", str("An outline on every frame (default), or a box with few keyframes.", {"outlines", "boxes"})}, wait()},
               {"ids", "to_frame"}),
        NeedBoth, false, false, Handler([this, quiet](const QJsonObject &args, const McpDone &done) {
            QString error;
            const int f = frameFrom(args, &error);
            if (f < 0) {
                done(McpResult::fail(error));
                return;
            }
            FollowRun::Settings settings;
            settings.from = f;
            settings.to = args.value("to_frame").toInt() - 1;
            settings.outlines = args.value("result").toString() != QLatin1String("boxes");
            for (const QJsonValue &v : args.value("ids").toArray()) {
                if (findShape(f, v.toString()) < 0) {
                    done(McpResult::fail(QString("No shape \"%1\" on frame %2.").arg(v.toString()).arg(f + 1)));
                    return;
                }
                settings.shapes << v.toString();
            }
            const auto job = startJob("follow", std::abs(settings.to - settings.from) + 1);
            auto links = std::make_shared<QList<QMetaObject::Connection>>();
            *links << connect(w->followRun, &FollowRun::progress, this, [job](int n, int total, int visible) {
                job->done = n;
                job->total = total;
                job->message = QString("%1 object(s) in sight").arg(visible);
            });
            *links << connect(w->followRun, &FollowRun::finished, this, [this, job](int objects, int frames, const QString &problem) {
                finishJob(job, {{"objects_followed", objects}, {"frames", frames},
                                {"tracks", std::as_const(w->project).tracks().trackCount()}},
                          job->cancelled ? QString() : problem);
            }, Qt::QueuedConnection);
            quiet(job, links);
            job->cancel = [this] { w->followRun->cancel(); };
            if (!w->followRun->start(settings, &error))
                finishJob(job, {}, error);
            answerWhenDone(job, waitSeconds(args), done);
        }));

    add("find_label_mistakes", "Find likely label mistakes",
        "A model looks at images that are labelled and says where it disagrees: missing (an object without a label), other_class, "
        "loose (a box that does not fit) and nothing_there. The likeliest mistakes come first, but the model may be the one that is "
        "wrong: look with view_frame before changing anything. Nothing is changed.",
        object({frames("Only these frames (default: all that have labels)."),
                {"by", str("The detector (default), or finding by text by the names of the classes.", {"detector", "class_names"})},
                {"min_score", num("How sure the model must be to object (default 0.6, by class names 0.4).", 0.05, 0.99)},
                {"most", whole("How many to return at most (default 50).", 1, 500)}, wait()}),
        NeedBoth, false, false, Handler([this, quiet](const QJsonObject &args, const McpDone &done) {
            LabelMistakeRun::Settings settings;
            const bool byNames = args.value("by").toString() == QLatin1String("class_names");
            if (byNames)
                settings.task = ModelTask::TextDetection;
            settings.options.sure = float(args.value("min_score").toDouble(byNames ? 0.4 : 0.6));
            for (const QJsonValue &v : args.value("frames").toArray()) {
                if (v.toInt() > w->project.frameCount()) {
                    done(McpResult::fail(QString("There is no frame %1.").arg(v.toInt())));
                    return;
                }
                settings.frames << v.toInt() - 1;
            }
            const int most = args.value("most").toInt(50);
            const auto job = startJob("mistakes", std::max(1, int(settings.frames.size())));
            auto links = std::make_shared<QList<QMetaObject::Connection>>();
            *links << connect(w->mistakeRun, &LabelMistakeRun::progress, this, [job](int n, int total) {
                job->done = n;
                job->total = total;
            });
            *links << connect(w->mistakeRun, &LabelMistakeRun::finished, this,
                              [this, job, most](const QVector<LabelMistake> &mistakes, const QString &problem) {
                static const QStringList kinds{"missing", "other_class", "loose", "nothing_there"};
                QJsonArray out;
                for (const LabelMistake &one : mistakes.mid(0, most)) {
                    const LabelClass *label = std::as_const(w->project).labelSchema().findClass(one.labelId);
                    QJsonObject entry{{"kind", kinds.at(int(one.kind))}, {"frame", one.frame + 1}, {"class", label ? label->name : QString()},
                                      {"likely", std::round(one.likely * 100.0) / 100.0}};
                    if (!one.shape.isEmpty())
                        entry.insert("id", one.shape);
                    if (one.found.box.isValid()) {
                        const QRectF b = one.found.box;
                        entry.insert("model_class", one.found.modelClassName);
                        entry.insert("model_score", std::round(one.found.score * 100.0) / 100.0);
                        entry.insert("model_box", QJsonArray{std::round(b.x()), std::round(b.y()), std::round(b.width()), std::round(b.height())});
                    }
                    out.append(entry);
                }
                finishJob(job, {{"found", int(mistakes.size())}, {"mistakes", out}}, job->cancelled ? QString() : problem);
            }, Qt::QueuedConnection);
            quiet(job, links);
            job->cancel = [this] { w->mistakeRun->cancel(); };
            QString error;
            if (!w->mistakeRun->start(settings, &error)) {
                w->setModelRunUiActive(false);
                finishJob(job, {}, error);
            }
            answerWhenDone(job, waitSeconds(args), done);
        }));

    add("find_similar_images", "Find similar images",
        "Images like one of them, images that show what words say, or, with neither, those worth labelling first: they differ the most "
        "from what is labelled and from each other. Every image is looked at once, about ten a second, and that is kept.",
        object({{"like_frame", whole("Images like this one.", 1)},
                {"words", str("Images that show this, in English, such as: a street at night in the rain.")},
                {"count", whole("How many (default 20).", 1, 500)}, wait()}),
        NeedSource, false, false, Handler([this, quiet](const QJsonObject &args, const McpDone &done) {
            SimilarImages::Question question;
            question.count = args.value("count").toInt(20);
            if (args.contains("words")) {
                question.kind = SimilarImages::Question::Kind::Words;
                question.words = args.value("words").toString();
            } else if (args.contains("like_frame")) {
                question.frame = args.value("like_frame").toInt() - 1;
                if (question.frame >= w->project.frameCount()) {
                    done(McpResult::fail(QString("There is no frame %1.").arg(question.frame + 1)));
                    return;
                }
            } else {
                question.kind = SimilarImages::Question::Kind::MostDifferent;
            }
            const auto job = startJob("similar", std::max(1, w->similarImages->stillToLookAt()));
            auto links = std::make_shared<QList<QMetaObject::Connection>>();
            *links << connect(w->similarImages, &SimilarImages::progress, this, [job](int n, int total) {
                job->done = n;
                job->total = total;
                job->message = "looking at the images";
            });
            const bool scored = question.kind != SimilarImages::Question::Kind::MostDifferent;
            *links << connect(w->similarImages, &SimilarImages::finished, this,
                              [this, job, scored](const QVector<ImageIndex::Match> &matches, const QString &problem) {
                QJsonArray out;
                for (const ImageIndex::Match &match : matches) {
                    QJsonObject one{{"frame", match.frame + 1}, {"name", w->project.frameLabel(match.frame)}};
                    if (scored)
                        one.insert("likeness", std::round(double(match.likeness) * 1000.0) / 1000.0);
                    out.append(one);
                }
                finishJob(job, {{"images", out}}, job->cancelled ? QString() : problem);
            }, Qt::QueuedConnection);
            quiet(job, links);
            job->cancel = [this] { w->similarImages->cancel(); };
            QString error;
            if (!w->similarImages->ask(question, &error))
                finishJob(job, {}, error);
            answerWhenDone(job, waitSeconds(args), done);
        }));

    add("edit_outlines", "Paint on, join and cut outlines",
        "Changes polygons as with a brush: paint adds a stroke to one, erase takes one away, join makes one object of several, cut_out "
        "takes the smaller ones out of the largest, fill_holes closes holes, simplify takes points away. An object that falls apart "
        "becomes several polygons with one group. Paint without ids and with a class makes a new outline. One undo step.",
        object({frame(), {"action", str("What to do.", {"paint", "erase", "join", "cut_out", "fill_holes", "simplify"})},
                {"ids", list("The polygons, by id.", str("Id"), 1, 100)},
                {"path", points("For paint and erase: where the middle of the brush goes, [[x, y], ...].", 1)},
                {"radius", num("Of the brush, in pixels of the image (default 10).", 0.5, 500)},
                {"class", str("Class of a new outline.")},
                {"tolerance", num("For simplify: how far the new outline may be from the old one, in pixels (default 1.5).", 0.1, 100)}},
               {"action"}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            QString error;
            const int f = frameFrom(args, &error);
            if (f < 0)
                return McpResult::fail(error);
            const QString what = args.value("action").toString();
            const bool brush = what == "paint" || what == "erase";
            QVector<QPointF> path;
            for (const QJsonValue &p : args.value("path").toArray())
                path.append(QPointF(p.toArray().at(0).toDouble(), p.toArray().at(1).toDouble()));
            if (brush && path.isEmpty())
                return McpResult::fail("Give the path of the brush.");
            QVector<int> indices;
            const QVector<AnnoShape> shapes = w->project.resolvedShapes(f);
            for (const QJsonValue &v : args.value("ids").toArray()) {
                const int index = findShape(f, v.toString());
                if (index < 0)
                    return McpResult::fail(QString("No shape \"%1\" on frame %2.").arg(v.toString()).arg(f + 1));
                if (shapes.at(index).type() != ShapeType::Polygon)
                    return McpResult::fail(QString("\"%1\" is not a polygon. boxes_to_outlines makes one of a box.").arg(v.toString()));
                if (w->isShapeLocked(shapes.at(index)))
                    return McpResult::fail(QString("\"%1\" is locked.").arg(v.toString()));
                if (shapes.at(index).trackId() >= 0 && what == "join")
                    return McpResult::fail("Outlines of tracks cannot be joined.");
                indices << index;
            }
            showFrame(f);
            const QSize image = w->project.frameSize(f);
            const double radius = args.value("radius").toDouble(10.0);
            if (indices.isEmpty()) {
                const LabelClass *label = std::as_const(w->project).labelSchema().findClassByName(args.value("class").toString());
                if (what != "paint" || !label)
                    return McpResult::fail(what == "paint" ? "Give the ids of an outline to add to, or the class of a new one."
                                                           : "Give the ids of the outlines.");
                if (!label->allows(ShapeType::Polygon))
                    return McpResult::fail("That class may not be drawn as a polygon.");
                const auto rings = MaskPaint::painted({}, path, radius, false, image);
                if (rings.isEmpty())
                    return McpResult::fail("The path is outside of the image.");
                w->setOutline({}, rings, label->id, tr("Agent: paint"));
                return McpResult::ok(frameJson(f, true));
            }
            w->ui->graphicsView->selectShapes(indices);
            const QList<QVector<int>> objects = w->selectedOutlines();
            if (what == "paint" && objects.size() > 1)
                return McpResult::fail("Paint on one outline at a time.");
            if ((what == "join" || what == "cut_out") && objects.size() < 2)
                return McpResult::fail("That needs two outlines or more.");
            if (brush)
                w->paint([&](const MaskPaint::Rings &rings) { return MaskPaint::painted(rings, path, radius, what == "erase", image); },
                         what == "erase", path, what == "erase" ? tr("Agent: erase") : tr("Agent: paint"));
            else if (what == "join")
                w->joinOutlines();
            else if (what == "cut_out") {
                w->runsForAgent = true;
                const bool cut = w->cutOutlines();
                w->runsForAgent = false;
                if (!cut)
                    return McpResult::fail("Nothing would be left of the larger one.");
            }
            else if (what == "fill_holes")
                w->fillOutlines();
            else
                w->simplifySelected(args.value("tolerance").toDouble(1.5));
            return McpResult::ok(frameJson(f, true));
        }));
}
