// How good a model is, how far two sets of labels agree, and more of what is shown.
#include "mcptools_p.h"

#include "mcpaccess.h"

#include "../ai/autoannotator.h"
#include "../ai/imageclassifier.h"
#include "../ai/labelcomparison.h"
#include "../ai/modelmanager.h"
#include "../ai/predictioncontroller.h"
#include "../ai/predictionstore.h"
#include "../ai/scorerun.h"
#include "../core/annotationcontroller.h"
#include "../io/detectionscores.h"
#include "../io/leastsure.h"
#include "../io/modelruns.h"
#include "../picannotate.h"
#include "../ui/progressrunner.h"

#include <QFileInfo>
#include <QTimer>

#include <algorithm>
#include <cmath>

using namespace McpSchema;

namespace {

QJsonValue rounded(double value)
{
    return value < 0.0 ? QJsonValue() : QJsonValue(std::round(value * 1000.0) / 1000.0);
}

QJsonArray boxJson(const QRectF &box)
{
    return {std::round(box.x()), std::round(box.y()), std::round(box.width()), std::round(box.height())};
}

QString className(const Project &project, int labelId)
{
    const LabelClass *label = project.labelSchema().findClass(labelId);
    return label ? label->name : QString();
}

QJsonObject scoresJson(const Project &project, const DetectionScores::Result &r, int most)
{
    static const QStringList kinds{"missed", "other_class", "fits_badly", "found_twice", "nothing_there"};
    QJsonArray classes, mistakes, table;
    for (const DetectionScores::ClassScore &one : r.classes) {
        classes.append(QJsonObject{{"class", one.name}, {"labels", one.labelled}, {"ap", rounded(one.ap)}, {"ap50", rounded(one.ap50)},
                                   {"ap75", rounded(one.ap75)}, {"precision", rounded(one.precisionThere())}, {"recall", rounded(one.recallThere())},
                                   {"right", one.right}, {"wrong", one.wrong}, {"missed", one.missed}, {"best_score", rounded(one.bestThreshold)}});
    }
    for (int row = 0; row < r.table.size(); ++row) {
        for (int column = 0; column < r.table.at(row).size(); ++column) {
            if (row == column || r.table.at(row).at(column) == 0)
                continue;
            const auto name = [&r](int i) { return i < r.classes.size() ? r.classes.at(i).name : QStringLiteral("nothing"); };
            table.append(QJsonObject{{"labelled", name(row)}, {"found", name(column)}, {"times", r.table.at(row).at(column)}});
        }
    }
    QJsonObject counts;
    for (int kind = 0; kind < kinds.size(); ++kind)
        counts.insert(kinds.at(kind), r.count(DetectionScores::Mistake::Kind(kind)));
    for (const DetectionScores::Mistake &one : r.mistakes) {
        if (mistakes.size() >= most)
            break;
        QJsonObject entry{{"kind", kinds.at(int(one.kind))}, {"frame", one.frame + 1}};
        if (!one.shape.isEmpty())
            entry.insert("id", one.shape);
        if (one.labelId >= 0)
            entry.insert("class", className(project, one.labelId));
        if (one.kind != DetectionScores::Mistake::Kind::Missed) {
            entry.insert("found_class", className(project, one.found.labelId));
            entry.insert("found_box", boxJson(one.found.box));
            entry.insert("score", rounded(one.found.score));
        }
        mistakes.append(entry);
    }
    QJsonObject out{{"images", r.images}, {"labels", r.labelled}, {"ap", rounded(r.ap)}, {"ap50", rounded(r.ap50)}, {"ap75", rounded(r.ap75)},
                    {"ap_small", rounded(r.small)}, {"ap_medium", rounded(r.medium)}, {"ap_large", rounded(r.large)},
                    {"score_from", rounded(r.threshold)}, {"classes", classes}, {"confused", table}, {"mistake_counts", counts}, {"mistakes", mistakes}};
    if (!r.notKnown.isEmpty())
        out.insert("classes_the_model_does_not_know", QJsonArray::fromStringList(r.notKnown));
    return out;
}

} // namespace

void McpTools::addScoreTools()
{
    const auto scored = [this](const ModelRun &run, const QJsonObject &args, QString *error) -> QJsonObject {
        QList<int> frames = ScoreRun::framesToScore(w->project);
        const QSet<int> looked(run.frames.begin(), run.frames.end());
        frames.removeIf([&looked](int frame) { return !looked.contains(frame); });
        if (args.contains("frames")) {
            QSet<int> wanted;
            for (const QJsonValue &v : args.value("frames").toArray())
                wanted.insert(v.toInt() - 1);
            frames.removeIf([&wanted](int frame) { return !wanted.contains(frame); });
        }
        QJsonObject out{{"run", run.id}, {"model", run.name}, {"images_looked_at", int(run.frames.size())}};
        if (frames.isEmpty()) {
            out.insert("note", "None of these images is labelled, so there are no scores; least_sure_images works all the same.");
            return out;
        }
        DetectionScores::Options options;
        options.overlap = args.value("overlap").toDouble(0.5);
        options.threshold = args.value("min_score").toDouble(-1.0);
        options.byOutline = args.value("by_outline").toBool() && run.outlines;
        options.classes = run.known;
        ModelRun other;
        if (args.contains("compare_with")) {
            other = ModelRuns::load(w->project, args.value("compare_with").toString());
            if (other.isEmpty()) {
                *error = "There is no such run; list_model_runs has them.";
                return {};
            }
            const QSet<int> both(other.frames.begin(), other.frames.end());
            frames.removeIf([&both](int frame) { return !both.contains(frame); });
            if (!other.known.isEmpty())
                options.classes = options.classes.isEmpty() ? other.known : options.classes & other.known;
        }
        const std::shared_ptr<void> still = w->holdProjectStill();
        DetectionScores::Result mine, theirs;
        ProgressRunner::run(w, tr("Scores"), tr("Comparing: %1 of %2"), [&](const ProgressRunner::Progress &progress) {
            options.progress = progress;
            mine = DetectionScores::compute(w->project, run.found, frames, options);
            if (!other.isEmpty())
                theirs = DetectionScores::compute(w->project, other.found, frames, options);
        });
        const int most = args.value("most").toInt(50);
        out.insert("scores", scoresJson(w->project, mine, most));
        if (!other.isEmpty()) {
            out.insert("other_model", other.name);
            out.insert("other_scores", scoresJson(w->project, theirs, 0));
            const QHash<int, int> a = mine.mistakesByFrame(), b = theirs.mistakesByFrame();
            QJsonArray onlyThis, onlyOther;
            for (int frame : std::as_const(frames)) {
                if (!a.contains(frame) && b.contains(frame) && onlyThis.size() < most)
                    onlyThis.append(frame + 1);
                else if (a.contains(frame) && !b.contains(frame) && onlyOther.size() < most)
                    onlyOther.append(frame + 1);
            }
            out.insert("frames_only_this_gets_right", onlyThis);
            out.insert("frames_only_the_other_gets_right", onlyOther);
        }
        return out;
    };

    add("score_model", "Score a model against the labels",
        "How good a detector is, judged by the labels: average precision by the rules of COCO, precision and recall of each class, which "
        "classes it takes for each other, and its mistakes with their frames. Has the model look at the labelled images, or takes a run that "
        "was kept (run), the predictions that wait, or a results file of another program. Two runs can be compared. Changes nothing.",
        object({{"by", str("Which model looks (default detector).", {"detector", "outlines", "class_names", "waiting_predictions"})},
                {"run", str("Instead: a run that was kept, see list_model_runs.")},
                {"file", str("Instead: full path of a COCO results file, or of a folder of YOLO .txt files with scores.")},
                {"compare_with", str("Another run to compare with.")},
                frames("Only these frames (default: all that are labelled). To find the images the model is least sure of, pass frames without labels."),
                {"overlap", num("How much a box must cover the label to count as right (default 0.5).", 0.1, 0.95)},
                {"min_score", num("From which score on something counts as found (default: the one with the best F1).", 0.0, 1.0)},
                {"by_outline", yes("Compare outlines pixel by pixel instead of boxes.")},
                {"most", whole("How many mistakes to list (default 50).", 0, 1000)}, wait()}),
        NeedBoth, false, false, Handler([this, scored](const QJsonObject &args, const McpDone &done) {
            QString error;
            const auto answer = [this, scored, args, done](ModelRun run, const QStringList &notes = {}) {
                QString problem;
                if (run.id.isEmpty())
                    ModelRuns::save(w->project, &run);
                QJsonObject out = scored(run, args, &problem);
                if (!notes.isEmpty())
                    out.insert("notes_on_the_file", QJsonArray::fromStringList(notes));
                done(problem.isEmpty() ? McpResult::ok(out) : McpResult::fail(problem));
            };
            if (args.contains("run")) {
                const ModelRun run = ModelRuns::load(w->project, args.value("run").toString());
                if (run.isEmpty())
                    done(McpResult::fail("There is no such run; list_model_runs has them."));
                else
                    answer(run);
                return;
            }
            if (args.contains("file")) {
                if (!McpAccess::isAllowed(args.value("file").toString(), &error)) {
                    done(McpResult::fail(error));
                    return;
                }
                const QString path = McpAccess::resolved(args.value("file").toString());
                ModelRun run;
                QStringList notes;
                run.found = DetectionScores::read(w->project, path, &run.frames, &error, &notes);
                if (!error.isEmpty()) {
                    done(McpResult::fail(error));
                    return;
                }
                run.name = QFileInfo(path).completeBaseName();
                run.outlines = std::any_of(run.found.cbegin(), run.found.cend(), [](const DetectionScores::Found &one) { return one.outline.size() >= 3; });
                answer(run, notes);
                return;
            }
            const QString by = args.value("by").toString();
            if (by == QLatin1String("waiting_predictions")) {
                const ModelRun run = ModelRuns::fromPredictions(w->project, w->predictionStore->everything(), tr("Waiting predictions"));
                if (run.isEmpty())
                    done(McpResult::fail("There are no predictions in the project."));
                else
                    answer(run);
                return;
            }
            QList<int> list;
            for (const QJsonValue &v : args.value("frames").toArray()) {
                if (v.toInt() > w->project.frameCount()) {
                    done(McpResult::fail(QString("There is no frame %1.").arg(v.toInt())));
                    return;
                }
                list << v.toInt() - 1;
            }
            const auto job = startJob("scores", std::max(1, int(list.size())));
            auto links = std::make_shared<QList<QMetaObject::Connection>>();
            *links << connect(w->scoreRun, &ScoreRun::progress, this, [job](int n, int total) {
                job->done = n;
                job->total = total;
            });
            w->runsForAgent = true;
            job->cleanup = [this, links] {
                for (const auto &link : std::as_const(*links))
                    disconnect(link);
                w->runsForAgent = false;
            };
            job->cancel = [this] { w->scoreRun->cancel(); };
            const ModelTask task = by == QLatin1String("outlines") ? ModelTask::Segmentation
                                   : by == QLatin1String("class_names") ? ModelTask::TextDetection : ModelTask::Detection;
            answerWhenDone(job, waitSeconds(args), done);
            if (!w->startScoring(task, list, [this, job, scored, args](ModelRun run, const QString &problem) {
                    if (run.isEmpty()) {
                        finishJob(job, {}, problem.isEmpty() ? QStringLiteral("Stopped.") : problem);
                        return;
                    }
                    ModelRuns::save(w->project, &run);
                    // Another window of progress is not opened from within the end of a run.
                    QTimer::singleShot(0, this, [this, job, scored, args, run, problem] {
                        QString why;
                        QJsonObject out = scored(run, args, &why);
                        if (!problem.isEmpty())
                            out.insert("warning", QString("Only %1 images were looked at: %2").arg(run.frames.size()).arg(problem));
                        finishJob(job, out, why);
                    });
                }, &error))
                finishJob(job, {}, error);
        }));

    add("list_model_runs", "List kept model runs", "The runs of models over this project's images that were kept for scores and comparisons, the newest first.",
        object({}), NeedSource, true, false, Simple([this](const QJsonObject &) {
            QJsonArray out;
            for (const ModelRun &run : ModelRuns::list(w->project))
                out.append(QJsonObject{{"run", run.id}, {"model", run.name}, {"when", run.when.toString(Qt::ISODate)}, {"images", int(run.frames.size())}});
            return McpResult::ok({{"runs", out}});
        }));

    add("least_sure_images", "Images a model is least sure of",
        "Which images are worth labelling next: those where a model does not know what it sees. Neighbours that look the same do not come "
        "one after the other. Uses a kept run (see score_model); run the model on the frames without labels first.",
        object({{"run", str("Which run (default: the newest).")}, {"only_unlabelled", yes("Leave out images with labels (default true).")},
                {"most", whole("How many (default 50).", 1, 1000)}}),
        NeedBoth, true, false, Simple([this](const QJsonObject &args) {
            QString id = args.value("run").toString();
            if (id.isEmpty())
                id = ModelRuns::list(w->project).value(0).id;
            const ModelRun run = ModelRuns::load(w->project, id);
            if (run.isEmpty())
                return McpResult::fail("There is no run yet. Use score_model with the frames to look at.");
            QList<int> frames = run.frames;
            if (args.value("only_unlabelled").toBool(true)) {
                frames.removeIf([this](int frame) {
                    const FrameAnnotations &stored = std::as_const(w->project).annotationsAt(frame);
                    return stored.isLeftOut() || stored.boxesComplete() || !std::as_const(w->project).resolvedShapes(frame).isEmpty();
                });
            }
            QJsonArray out;
            for (const LeastSure::Image &image : LeastSure::order(w->project, run.found, frames, 0.4)) {
                if (out.size() >= args.value("most").toInt(50) || image.unsure < 0.05)
                    break;
                out.append(QJsonObject{{"frame", image.frame + 1}, {"unsure", rounded(image.unsure)}, {"why", image.why}});
            }
            return McpResult::ok({{"model", run.name}, {"run", run.id}, {"images", out}});
        }));

    add("compare_labels", "Compare with another set of labels",
        "How far another person's labels for the same images agree with these: agreement of each class, Cohen's kappa of the classes, and every "
        "difference: missing (only the other has it), other_class, loose (another box) and nothing_there (only this project has it). "
        "Nothing is changed unless take says so.",
        object({{"path", str("Full path of a PicAnnotate project, a label file or a folder of label files.")},
                {"take", list("Take these kinds of differences over from the other set, as one undo step.",
                              str("Kind", {"missing", "other_class", "loose", "nothing_there"}))},
                {"most", whole("How many differences to list (default 100).", 0, 2000)}}, {"path"}),
        NeedBoth, false, true, Simple([this](const QJsonObject &args) {
            static const QStringList kinds{"missing", "other_class", "loose", "nothing_there"};
            QString error;
            if (!McpAccess::isAllowed(args.value("path").toString(), &error))
                return McpResult::fail(error);
            if (!McpAccess::mayOpenProject(McpAccess::resolved(args.value("path").toString()), w->project.sourcePath(), &error))
                return McpResult::fail(error);
            LabelComparison::Result result;
            if (!w->compareLabelsWith(McpAccess::resolved(args.value("path").toString()), &result, &error))
                return McpResult::fail(error.isEmpty() ? QStringLiteral("Stopped.") : error);
            QJsonArray classes, differences;
            for (const LabelComparison::ClassAgreement &one : result.classes)
                classes.append(QJsonObject{{"class", one.name}, {"both", one.both}, {"only_here", one.onlyMine}, {"only_there", one.onlyTheirs},
                                           {"other_class", one.otherClass}, {"agreement", rounded(one.agreement())}, {"boxes_fit", rounded(one.fits)}});
            for (const LabelMistake &one : std::as_const(result.differences)) {
                if (differences.size() >= args.value("most").toInt(100))
                    break;
                QJsonObject entry{{"kind", kinds.at(int(one.kind))}, {"frame", one.frame + 1}};
                if (one.labelId >= 0 && one.kind != LabelMistake::Kind::Missing)
                    entry.insert("class", className(w->project, one.labelId));
                if (!one.shape.isEmpty())
                    entry.insert("id", one.shape);
                if (one.kind != LabelMistake::Kind::NothingThere) {
                    entry.insert("their_class", one.found.modelClassName);
                    entry.insert("their_box", boxJson(one.found.box));
                }
                differences.append(entry);
            }
            QJsonObject out{{"images_in_both", result.images}, {"images_the_same", result.same}, {"images_in_one_only", result.onlyOne},
                            {"agreement", rounded(result.agreement)}, {"kappa", std::round(result.kappa * 1000.0) / 1000.0},
                            {"boxes_fit", rounded(result.fits)}, {"classes", classes}, {"differences_found", int(result.differences.size())},
                            {"differences", differences}};
            QVector<LabelMistake> wanted;
            for (const LabelMistake &one : std::as_const(result.differences)) {
                if (args.value("take").toArray().contains(kinds.at(int(one.kind))))
                    wanted.append(one);
            }
            if (!wanted.isEmpty())
                out.insert("taken_over", w->takeTheirs(wanted));
            return McpResult::ok(out);
        }));

    add("find_alike", "Find more objects like these",
        "Shows a model one or more labelled objects, and it finds others like them on any images, without words or training. What it finds "
        "waits as predictions (accept_predictions). One large, clear example works best. Slow on a processor: some seconds an image.",
        object({{"frame", whole("The frame with the examples (default: the current one).", 1)},
                {"ids", list("The ids of the objects to look for, on that frame.", str("Shape id"), 1)},
                {"not_like", list("Ids of objects there that must not be taken for one.", str("Shape id"))},
                frames("Where to look (default: the same frame)."), {"likeness", num("From 0, like the background, to 1, like the example (default 0.3).", 0.05, 0.95)},
                wait()}, {"ids"}),
        NeedBoth, false, false, Handler([this](const QJsonObject &args, const McpDone &done) {
            QString error;
            const int from = frameFrom(args, &error);
            if (from < 0) {
                done(McpResult::fail(error));
                return;
            }
            QVector<LookAlike> examples;
            const QVector<AnnoShape> shapes = std::as_const(w->project).resolvedShapes(from);
            for (const char *key : {"ids", "not_like"}) {
                for (const QJsonValue &v : args.value(QLatin1String(key)).toArray()) {
                    const int index = findShape(from, v.toString());
                    if (index < 0) {
                        done(McpResult::fail(QString("No shape \"%1\" on frame %2.").arg(v.toString()).arg(from + 1)));
                        return;
                    }
                    const AnnoShape &shape = shapes.at(index);
                    examples.append({from, shape.ref(), shape.boundingRect(), shape.labelId(), className(w->project, shape.labelId()),
                                     QLatin1String(key) == QLatin1String("not_like")});
                }
            }
            QList<int> list;
            for (const QJsonValue &v : args.value("frames").toArray({from + 1})) {
                if (v.toInt() > w->project.frameCount()) {
                    done(McpResult::fail(QString("There is no frame %1.").arg(v.toInt())));
                    return;
                }
                list << v.toInt() - 1;
            }
            const auto job = startJob("look-alikes", int(list.size()));
            auto links = std::make_shared<QList<QMetaObject::Connection>>();
            *links << connect(w->autoAnnotator, &AutoAnnotator::progress, this, [job](int n, int total, int found) {
                job->done = n;
                job->total = total;
                job->message = QString("%1 found so far").arg(found);
            });
            *links << connect(w->autoAnnotator, &AutoAnnotator::finished, this, [this, job, list](int frames, int found, const QString &problem) {
                QJsonArray out;
                for (int frame : list) {
                    for (const Prediction &one : w->predictionStore->visiblePredictions(frame)) {
                        if (out.size() < 100)
                            out.append(QJsonObject{{"frame", frame + 1}, {"class", one.modelClassName}, {"likeness", rounded(double(one.score))}, {"box", boxJson(one.box)}});
                    }
                }
                QJsonObject result{{"frames_looked_at", frames}, {"found", found}, {"objects", out}};
                if (!w->autoAnnotator->warning().isEmpty())
                    result.insert("warning", w->autoAnnotator->warning());
                finishJob(job, result, job->cancelled ? QString() : problem);
            }, Qt::QueuedConnection);
            job->cleanup = [links] {
                for (const auto &link : std::as_const(*links))
                    disconnect(link);
            };
            job->cancel = [this] { w->autoAnnotator->cancel(); };
            if (!w->startFindingAlike(examples, list, args.value("likeness").toDouble(0.3), &error))
                finishJob(job, {}, error);
            answerWhenDone(job, waitSeconds(args), done);
        }));

    add("classify_images", "Say what class each image is",
        "Runs the model for classes of whole images that the user trained or added (task classification in list_models). Returns the classes "
        "with how sure it is; give takes them over as one undo step.",
        object({frames("The frames (default: all without a class)."), {"min_sure", num("From how sure on (default 0.5).", 0.01, 1.0)},
                {"give", yes("Give the images these classes.")}, {"most", whole("How many images to list (default 100).", 1, 2000)}, wait()}),
        NeedBoth, false, false, Handler([this](const QJsonObject &args, const McpDone &done) {
            QList<int> list;
            for (const QJsonValue &v : args.value("frames").toArray()) {
                if (v.toInt() > w->project.frameCount()) {
                    done(McpResult::fail(QString("There is no frame %1.").arg(v.toInt())));
                    return;
                }
                list << v.toInt() - 1;
            }
            for (int frame = 0; !args.contains("frames") && frame < w->project.frameCount(); ++frame) {
                if (std::as_const(w->project).annotationsAt(frame).imageClasses().isEmpty())
                    list << frame;
            }
            const auto job = startJob("classes", std::max(1, int(list.size())));
            auto links = std::make_shared<QList<QMetaObject::Connection>>();
            *links << connect(w->imageClassRun, &ImageClassRun::progress, this, [job](int n, int total) {
                job->done = n;
                job->total = total;
            });
            const double sure = args.value("min_sure").toDouble(0.5);
            const bool give = args.value("give").toBool();
            const int most = args.value("most").toInt(100);
            *links << connect(w->imageClassRun, &ImageClassRun::finished, this, [this, job, sure, give, most](const QVector<ImageClassRun::Answer> &answers, const QString &problem) {
                QJsonArray out;
                QHash<int, QStringList> classes;
                const bool one = std::as_const(w->project).imageClasses().onlyOne;
                for (const ImageClassRun::Answer &answer : answers) {
                    QJsonArray said;
                    for (const auto &[name, share] : answer.classes) {
                        if (said.size() < 5)
                            said.append(QJsonObject{{"class", name}, {"sure", rounded(double(share))}});
                        if (double(share) >= sure && !(one && classes.contains(answer.frame)))
                            classes[answer.frame] << name;
                    }
                    if (out.size() < most)
                        out.append(QJsonObject{{"frame", answer.frame + 1}, {"classes", said}});
                }
                QJsonObject result{{"images", int(answers.size())}, {"sure_enough", int(classes.size())}, {"answers", out}};
                if (give && problem.isEmpty())
                    result.insert("images_changed", w->giveImageClasses(classes));
                finishJob(job, result, job->cancelled ? QString() : problem);
            }, Qt::QueuedConnection);
            w->runsForAgent = true;
            job->cleanup = [this, links] {
                for (const auto &link : std::as_const(*links))
                    disconnect(link);
                w->runsForAgent = false;
            };
            job->cancel = [this] { w->imageClassRun->cancel(); };
            QString error;
            if (!w->imageClassRun->start(list, &error))
                finishJob(job, {}, error);
            answerWhenDone(job, waitSeconds(args), done);
        }));
}
