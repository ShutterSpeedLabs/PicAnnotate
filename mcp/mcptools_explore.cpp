// Searching the dataset, counting it, checking its quality and sorting its images.
#include "mcptools_p.h"

#include "../ai/imageindex.h"
#include "../ai/predictionstore.h"
#include "../ai/vlmcheck.h"
#include "../core/annotationcontroller.h"
#include "../core/datasetchange.h"
#include "../core/framequery.h"
#include "../io/datasetstatistics.h"
#include "../io/qualitycheck.h"
#include "../picannotate.h"
#include "../ui/progressrunner.h"

#include <QTimer>

#include <algorithm>
#include <cmath>

using namespace McpSchema;

namespace {

QJsonArray numbers(const QList<int> &frames, int most)
{
    QJsonArray out;
    for (int frame : frames.mid(0, most))
        out.append(frame + 1);
    return out;
}

QJsonArray findingsJson(const Project &project, const QVector<QualityCheck::Finding> &findings, int most)
{
    QJsonArray out;
    for (const QualityCheck::Finding &finding : findings) {
        QJsonObject one{{"id", finding.id}, {"title", finding.title}, {"detail", finding.detail},
                        {"level", finding.level == QualityCheck::Level::Problem ? "problem"
                                  : finding.level == QualityCheck::Level::Advice ? "advice" : "note"}};
        QJsonArray items;
        for (const QualityCheck::Item &item : finding.items.mid(0, most)) {
            QJsonObject entry{{"frame", item.frame + 1}};
            if (!item.shape.isEmpty())
                entry.insert("id", item.shape);
            if (item.other >= 0)
                entry.insert("other_frame", item.other + 1);
            if (!item.otherShape.isEmpty())
                entry.insert("other_id", item.otherShape);
            if (!item.note.isEmpty())
                entry.insert("note", item.note);
            if (const LabelClass *label = project.labelSchema().findClass(item.label))
                entry.insert("suggested_class", label->name);
            items.append(entry);
        }
        if (!items.isEmpty()) {
            one.insert("count", int(finding.items.size()));
            one.insert("items", items);
        }
        out.append(one);
    }
    return out;
}

} // namespace

void McpTools::addExploreTools()
{
    // Of another source they would name the wrong images.
    const auto findingsOf = [this](int frame) {
        return m_findingsOf == w->project.sourcePath() ? m_lastFindings.value(frame) : QSet<QString>();
    };
    QStringList words;
    for (const auto &[example, meaning] : FrameQuery::help())
        words << example + QStringLiteral(": ") + meaning;

    add("search_dataset", "Search images or objects",
        "Finds images, or objects on them, by rules. Rules beside each other all have to be true; \"or\", \"not\" and brackets work. "
        "Rules about objects can stand in brackets behind a class: car(width < 20, colour = red) >= 2. Examples: "
            + words.join(QStringLiteral("; ")) + QStringLiteral("."),
        object({{"search", str("The rules.")}, {"find", str("Images (default) or single objects.", {"images", "objects"})},
                {"most", whole("How many to return at most (default 200).", 1, 5000)}}, {"search"}),
        NeedSource, true, false, Handler([this, findingsOf](const QJsonObject &args, const McpDone &done) {
            QString error;
            const std::optional<FrameQuery> query = FrameQuery::read(args.value("search").toString(), w->project, &error);
            if (!query) {
                done(McpResult::fail(error));
                return;
            }
            const int most = args.value("most").toInt(200);
            const bool objects = args.value("find").toString() == QLatin1String("objects");
            auto context = std::make_shared<FrameQuery::Context>();
            context->predictions = [this](int frame) { return w->predictionStore->visibleCount(frame); };
            if (query->asksForFindings()) {
                if (m_findingsOf != w->project.sourcePath()) {
                    done(McpResult::fail("Run check_quality first: the search asks for its findings."));
                    return;
                }
                context->findings = findingsOf;
            }
            const auto answer = [this, query, context, objects, most, done] {
                if (objects) {
                    const QVector<QPair<int, int>> found = query->objects(w->project, *context);
                    QJsonArray list;
                    for (const auto &[frame, index] : found.mid(0, most)) {
                        QJsonObject one = shapeJson(w->project.resolvedShapes(frame).at(index), index + 1);
                        one.insert("frame", frame + 1);
                        list.append(one);
                    }
                    done(McpResult::ok({{"found", int(found.size())}, {"objects", list}}));
                    return;
                }
                const QList<int> found = query->frames(w->project, *context);
                done(McpResult::ok({{"found", int(found.size())}, {"of", w->project.frameCount()}, {"frames", numbers(found, most)}}));
            };
            // Phrases are looked for one after the other.
            auto phrases = std::make_shared<QStringList>(query->likePhrases());
            const auto next = std::make_shared<std::function<void()>>();
            *next = [this, phrases, context, answer, done, next] {
                if (phrases->isEmpty()) {
                    answer();
                    *next = nullptr;
                    return;
                }
                SimilarImages::Question question;
                question.kind = SimilarImages::Question::Kind::Words;
                question.words = phrases->takeFirst();
                question.count = 100;
                w->askSimilar([this, question](QString *why) { return w->similarImages->ask(question, why); },
                              [context, question, done, next](const QVector<ImageIndex::Match> &matches, const QString &why) {
                                  if (!why.isEmpty()) {
                                      done(McpResult::fail(why));
                                      *next = nullptr;
                                      return;
                                  }
                                  QSet<int> frames;
                                  for (const ImageIndex::Match &match : matches)
                                      frames.insert(match.frame);
                                  context->like.insert(question.words, frames);
                                  (*next)();
                              });
            };
            (*next)();
        }));

    add("dataset_statistics", "Count what the dataset holds",
        "Objects and images of each class, sizes, shapes, objects per image, image sizes, parts, tags, and classes that are together on "
        "images. Images that are left out are not counted.",
        object({{"search", str("Count only the images that this search finds (see search_dataset).")}}),
        NeedSource, true, false, Simple([this, findingsOf](const QJsonObject &args) {
            QVector<int> frames;
            if (!args.value("search").toString().trimmed().isEmpty()) {
                QString error;
                const std::optional<FrameQuery> query = FrameQuery::read(args.value("search").toString(), w->project, &error);
                if (!query)
                    return McpResult::fail(error);
                FrameQuery::Context context;
                context.findings = findingsOf;
                const QList<int> found = query->frames(w->project, context);
                if (found.isEmpty())
                    return McpResult::fail("The search finds no image.");
                frames = QVector<int>(found.begin(), found.end());
            }
            const DatasetStatistics::Result r = DatasetStatistics::compute(w->project, frames);
            QJsonArray classes;
            for (const DatasetStatistics::ClassStatistics &one : r.classes) {
                QJsonObject entry{{"class", one.name}, {"objects", one.objects}, {"images", int(one.frames.size())},
                                  {"typical_width", std::round(one.typicalWidth)}, {"typical_height", std::round(one.typicalHeight)}};
                if (one.tracks > 0)
                    entry.insert("tracks", one.tracks);
                if (r.hasParts)
                    entry.insert("parts", QJsonObject{{"train", one.parts[0]}, {"val", one.parts[1]}, {"test", one.parts[2]}});
                classes.append(entry);
            }
            QJsonObject charts;
            for (const DatasetStatistics::Chart &chart : r.charts) {
                QJsonObject bars;
                for (const DatasetStatistics::Bar &bar : chart.bars) {
                    if (bar.count > 0)
                        bars.insert(bar.name, bar.count);
                }
                charts.insert(chart.id, bars);
            }
            QJsonArray together;
            for (int a = 0; a < r.classes.size(); ++a) {
                for (int b = a + 1; b < r.classes.size(); ++b) {
                    if (r.together.at(a).at(b) > 0)
                        together.append(QJsonObject{{"classes", QJsonArray{r.classes.at(a).name, r.classes.at(b).name}}, {"images", r.together.at(a).at(b)}});
                }
            }
            return McpResult::ok({{"images", r.images}, {"labelled", r.labelled}, {"empty", r.empty}, {"left_out", r.leftOut}, {"objects", r.objects},
                                  {"tracks", r.tracks}, {"classes", classes}, {"counts", charts}, {"together", together}});
        }));

    add("sort_images", "Tag images, leave them out, or set their part",
        "Changes how images are sorted, without touching their labels: tags of the user's own, whether exports and training skip them, which "
        "part of the dataset they belong to, and the fields of whole images. One undo step, except for the part.",
        object({frames("The frames (default: the current one)."), {"search", str("Instead of frames: all that this search finds.")},
                {"add_tag", str("A tag to add.")}, {"remove_tag", str("A tag to take off.")},
                {"leave_out", yes("True: exports and training skip them. False: takes them back in.")}, {"why", str("With leave_out: the reason.")},
                {"part", str("Train on them, or hold them out.", {"train", "val", "test"})},
                {"mark_empty", yes("Say of images without labels that there is nothing on them.")},
                {"field", str("A field of whole images to set, by name.")}, {"value", QJsonObject{{"description", "With field: its value; leave it out to clear it."}}}}),
        NeedBoth, false, false, Simple([this, findingsOf](const QJsonObject &args) {
            DatasetChange change;
            if (args.contains("search")) {
                QString error;
                const std::optional<FrameQuery> query = FrameQuery::read(args.value("search").toString(), w->project, &error);
                if (!query)
                    return McpResult::fail(error);
                if (!query->likePhrases().isEmpty())
                    return McpResult::fail("A search with like = ... has to be done with search_dataset; pass the frames it returns.");
                FrameQuery::Context context;
                context.predictions = [this](int frame) { return w->predictionStore->visibleCount(frame); };
                context.findings = findingsOf;
                change.frames = query->frames(w->project, context);
            } else {
                for (const QJsonValue &v : args.value("frames").toArray({w->project.currentIndex() + 1})) {
                    if (v.toInt() > w->project.frameCount())
                        return McpResult::fail(QString("There is no frame %1.").arg(v.toInt()));
                    change.frames << v.toInt() - 1;
                }
            }
            int changed = 0;
            int asked = 0;
            const auto run = [&](DatasetChange::Kind kind) {
                change.kind = kind;
                changed = std::max(changed, w->changeDataset(change));
                ++asked;
            };
            w->annotations->beginCompound(tr("Sort images"));
            QString problem;
            if (args.contains("add_tag")) {
                change.text = args.value("add_tag").toString().simplified();
                if (change.text.isEmpty())
                    problem = "The tag is empty.";
                else
                    run(DatasetChange::Kind::AddTag);
            }
            if (args.contains("remove_tag")) {
                change.text = args.value("remove_tag").toString().simplified();
                run(DatasetChange::Kind::RemoveTag);
            }
            if (args.contains("leave_out")) {
                change.text = args.value("why").toString().simplified();
                run(args.value("leave_out").toBool() ? DatasetChange::Kind::LeaveOut : DatasetChange::Kind::TakeBack);
            }
            if (args.contains("part")) {
                const QString part = args.value("part").toString();
                change.part = part == QLatin1String("val") ? DatasetPart::Val : part == QLatin1String("test") ? DatasetPart::Test : DatasetPart::Train;
                run(DatasetChange::Kind::SetPart);
            }
            if (args.value("mark_empty").toBool())
                run(DatasetChange::Kind::MarkEmpty);
            if (args.contains("field")) {
                const ClassField *field = std::as_const(w->project).imageClasses().field(args.value("field").toString());
                const QVariant value = field ? field->accepted(args.value("value").toVariant()) : QVariant();
                if (!field) {
                    problem = QString("Images have no field \"%1\" here.").arg(args.value("field").toString());
                } else if (args.contains("value") && !value.isValid()) {
                    problem = QString("\"%1\" cannot have that value.").arg(field->name);
                } else {
                    change.text = field->name;
                    change.value = value;
                    run(DatasetChange::Kind::SetImageField);
                }
            }
            w->annotations->endCompound();
            if (!problem.isEmpty())
                return McpResult::fail(problem);
            if (asked == 0)
                return McpResult::fail("Say what to change: add_tag, remove_tag, leave_out, part, mark_empty or field.");
            return McpResult::ok({{"images", int(change.frames.size())}, {"changed", changed}});
        }));

    add("check_quality", "Check the quality of images and labels",
        "Measures every image and looks at every label for what spoils a dataset: blurred, dark, overexposed, empty, broken or doubled images, "
        "validation images that are nearly the same as training ones, labels that are doubled, tiny, beside the image or far larger than others "
        "of their class, empty fields, tracks that jump. What is blurred or dark is judged against the other images of the dataset. Changes "
        "nothing: look with get_image, then use sort_images to leave images out, or edit_shapes. The findings can be searched afterwards: "
        "finding = blurred.",
        object({{"images", yes("Read the images (default true).")}, {"labels", yes("Look at the labels (default true).")},
                {"strictness", num("1 is usual; 0.6 reports only the clearest cases, 1.5 also doubtful ones.", 0.2, 4)},
                {"most", whole("How many images or labels to list for each finding (default 50).", 1, 1000)}, wait()}),
        NeedBoth, false, false, Handler([this](const QJsonObject &args, const McpDone &done) {
            auto options = std::make_shared<QualityCheck::Options>();
            options->images = args.value("images").toBool(true);
            options->labels = args.value("labels").toBool(true);
            options->strictness = args.value("strictness").toDouble(1.0);
            const int most = args.value("most").toInt(50);
            const auto job = startJob("quality", std::max(1, w->project.frameCount()));
            answerWhenDone(job, waitSeconds(args), done);
            job->cancel = [job] { job->cancelled = true; };
            QTimer::singleShot(0, this, [this, job, options, most] {
                const std::shared_ptr<void> still = w->holdProjectStill();
                QualityCheck::Result result;
                ProgressRunner::run(w, tr("Quality Check"), tr("Measuring image %1 of %2"), [&](const ProgressRunner::Progress &progress) {
                    options->progress = [job, progress](int n, int total) {
                        job->done = n;
                        job->total = total;
                        return progress(n, total) && !job->cancelled;
                    };
                    const QHash<int, QualityCheck::Measures> known = options->images ? QualityCheck::Cache::load(w->project)
                                                                                     : QHash<int, QualityCheck::Measures>();
                    result = QualityCheck::run(w->project, *options, known);
                    if (options->images && result.measures.size() != known.size())
                        QualityCheck::Cache::save(w->project, result.measures);
                });
                if (!result.finished) {
                    finishJob(job, {}, QStringLiteral("Stopped."));
                    return;
                }
                m_lastFindings = result.byFrame();
                m_findingsOf = w->project.sourcePath();
                finishJob(job, {{"images_looked_at", result.images}, {"labels_looked_at", result.labels},
                                {"findings", findingsJson(w->project, result.findings, most)}});
            });
        }));

    add("check_quality_ai", "Have vision-language models check the dataset",
        "A vision-language model on the user's own server judges the labels: whether an object is really of its class, whether its box fits, "
        "objects without a label, unusable images, captions and answers that are not true, and questions of your own. A second, stronger "
        "model can judge only what the first objects to or is not sure of. The models may be wrong: look with get_image before changing "
        "anything. Nothing is changed.",
        object({frames("Only these frames (default: all, or a sample)."), {"sample", whole("Only so many images, spread over the dataset.", 1)},
                {"labels", yes("Classes and boxes of objects (default true).")}, {"missing", yes("Objects without a label, on images marked as complete.")},
                {"images", yes("Whether images are usable.")}, {"texts", yes("Whether captions and answers are true.")},
                {"question", str("A yes-or-no question of your own about each image, or about each object with question_class.")},
                {"question_class", str("Ask the question about each object of this class.")},
                {"finding_when", str("The answer that is a finding (default yes).", {"yes", "no"})},
                {"about", str("What the images show, such as \"thermal images from a car\".")},
                {"model", str("One of list_ai_models (default: the one chosen in the app).")}, {"server", str("Address of the server (default: the one set in the app).")},
                {"second_model", str("Judges the doubtful cases.")}, {"second_server", str("Its server (default: the same).")},
                {"most", whole("How many to list for each finding (default 50).", 1, 1000)}, wait()}),
        NeedBoth, false, false, Handler([this](const QJsonObject &args, const McpDone &done) {
            VlmCheckRun::Setup setup;
            setup.options.labels = args.value("labels").toBool(true);
            setup.options.missing = args.value("missing").toBool();
            setup.options.images = args.value("images").toBool();
            setup.options.texts = args.value("texts").toBool();
            setup.options.about = args.value("about").toString();
            if (args.contains("question")) {
                VlmCheck::OwnQuestion own;
                own.question = args.value("question").toString().simplified();
                own.yesIsFinding = args.value("finding_when").toString() != QLatin1String("no");
                if (args.contains("question_class")) {
                    const LabelClass *label = std::as_const(w->project).labelSchema().findClassByName(args.value("question_class").toString());
                    if (!label) {
                        done(McpResult::fail("There is no class with the name given as question_class."));
                        return;
                    }
                    own.ofObjects = true;
                    own.labelId = label->id;
                }
                setup.options.own.append(own);
            }
            setup.first = ChatServer::Settings::saved();
            if (args.contains("server")) {
                setup.first.url = args.value("server").toString();
                setup.first.service.clear();
            }
            if (args.contains("model"))
                setup.first.model = args.value("model").toString();
            if (args.contains("second_model")) {
                setup.second = setup.first;
                setup.second->model = args.value("second_model").toString();
                if (args.contains("second_server")) {
                    setup.second->url = args.value("second_server").toString();
                    setup.second->service.clear();
                }
            }
            QList<int> list;
            if (args.contains("frames")) {
                for (const QJsonValue &v : args.value("frames").toArray()) {
                    if (v.toInt() > w->project.frameCount()) {
                        done(McpResult::fail(QString("There is no frame %1.").arg(v.toInt())));
                        return;
                    }
                    list << v.toInt() - 1;
                }
            } else {
                list = QualityCheck::framesToRead(w->project);
                const int sample = args.value("sample").toInt();
                if (sample > 0 && sample < list.size()) {
                    QList<int> some;
                    for (int i = 0; i < sample; ++i)
                        some.append(list.at(int(qint64(i) * list.size() / sample)));
                    list = some;
                }
            }
            const int most = args.value("most").toInt(50);
            const auto job = startJob("ai_check", std::max(1, int(list.size())));
            auto links = std::make_shared<QList<QMetaObject::Connection>>();
            job->cleanup = [this, links] {
                for (const auto &link : std::as_const(*links))
                    disconnect(link);
            };
            *links << connect(w->vlmCheckRun, &VlmCheckRun::progress, this, [job](int n, int total, bool second) {
                job->done = n;
                job->total = total;
                job->message = second ? "the second model looks at doubtful cases" : "the first model looks at everything";
            });
            *links << connect(w->vlmCheckRun, &VlmCheckRun::finished, this, [this, job, most] {
                const VlmCheckRun::Summary &summary = w->vlmCheckRun->summary();
                QJsonObject result{{"images", summary.images}, {"looked_at", summary.targets}, {"doubtful", summary.doubted},
                                   {"without_answer", summary.failed}, {"seconds", std::round(summary.seconds)},
                                   {"findings", findingsJson(w->project, w->vlmCheckRun->findings(), most)}};
                if (!summary.problem.isEmpty())
                    result.insert("problem", summary.problem);
                finishJob(job, result, summary.error);
            }, Qt::QueuedConnection);
            job->cancel = [this] { w->vlmCheckRun->stop(); };
            QString error;
            if (!w->vlmCheckRun->start(list, setup, &error))
                finishJob(job, {}, error);
            answerWhenDone(job, waitSeconds(args), done);
        }));
}
