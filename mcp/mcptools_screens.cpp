// Labelling screens of one's own, their answers, and choosing the better of two answers.
#include "mcptools_p.h"

#include "mcpaccess.h"

#include "../io/screenexport.h"
#include "../picannotate.h"
#include "../ui/screenwindow.h"

#include <QUuid>

using namespace McpSchema;

void McpTools::addScreenTools()
{
    const auto changed = [this] {
        w->unsavedOutsideUndo = true;
        w->updateWindowModifiedState();
    };
    add("labelling_screens", "Labelling screens",
        "Screens with questions of the user's own beside an image, a pair of images, or a piece of video. list: the screens, or one of them with its design and answers. "
        "save: a new design, or another one for the given id. answer: sets answers for a frame, by the names of the parts. export: all answers to a file (.jsonl or .csv).",
        object({{"action", str("What to do (default list).", {"list", "save", "answer", "export", "delete"})}, {"screen", str("Its id.")},
                {"design", QJsonObject{{"type", "object"}, {"description", "With save: {name, goes_through: images | stretches | comparisons, seconds, parts: [{kind: " + ScreenPart::kindIds().join(" | ") +
                                                                               ", name, title, cells: [x, y, width, height] on a grid 12 wide, options, several, image_class, required, tools, least, most, lines, only_when: \"usable = no\"}]}"}}},
                frame(), {"answers", QJsonObject{{"type", "object"}, {"description", "With answer: name of the part -> answer. null takes one away."}}}, {"file", str("With export: full path.")},
                overwrite("With export: replace a file that is there already.")}),
        NeedBoth, false, true, Simple([this, changed](const QJsonObject &args) {
            const QString action = args.value("action").toString("list"), id = args.value("screen").toString();
            const ScreenBook &book = std::as_const(w->project).screens();
            const Screen *screen = book.screen(id);
            if (action != QLatin1String("list") && action != QLatin1String("save") && !screen)
                return McpResult::fail("There is no such screen. See action list.");
            if (action == QLatin1String("list")) {
                if (!id.isEmpty() && !screen)
                    return McpResult::fail("There is no such screen.");
                if (screen) {
                    QJsonObject answers;
                    const QMap<QString, QVariantMap> given = book.answers.value(id);
                    for (auto it = given.constBegin(); it != given.constEnd() && answers.size() < 500; ++it)
                        answers.insert(it.key(), QJsonObject::fromVariantMap(it.value()));
                    return McpResult::ok({{"screen", id}, {"design", screen->toJson()}, {"answered", int(given.size())}, {"answers", answers}});
                }
                QJsonArray list;
                for (const Screen &one : book.screens)
                    list.append(QJsonObject{{"screen", one.id}, {"name", one.name}, {"parts", int(one.parts.size())}, {"answered", int(book.answers.value(one.id).size())}});
                return McpResult::ok({{"screens", list}});
            }
            if (action == QLatin1String("save")) {
                Screen design = Screen::fromJson(args.value("design").toObject());
                if (!id.isEmpty() && !screen)
                    return McpResult::fail("There is no such screen; leave its id out to make a new one.");
                design.id = id.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : id;
                QStringList problems = design.problems();
                if (design.name.isEmpty())
                    problems.prepend("The screen needs a name.");
                if (!problems.isEmpty())
                    return McpResult::fail(problems.join(' '));
                w->project.screens().setScreen(design);
                changed();
                return McpResult::ok({{"screen", design.id}});
            }
            if (action == QLatin1String("delete")) {
                w->project.screens().removeScreen(id);
                changed();
                return McpResult::ok({{"deleted", id}});
            }
            QString error;
            if (action == QLatin1String("export")) {
                const QString file = args.value("file").toString();
                if (!McpAccess::isAllowed(file, &error))
                    return McpResult::fail(error);
                if (const QString problem = problemOfWriting(McpAccess::resolved(file), args); !problem.isEmpty())
                    return McpResult::fail(problem);
                const IoReport report = ScreenExport::saveAnswers(w->project, *screen, McpAccess::resolved(file));
                return report.ok ? McpResult::ok({{"file", McpAccess::resolved(file)}, {"answers", report.frames}}) : McpResult::fail(report.error);
            }
            if (screen->unit != Screen::Unit::Images)
                return McpResult::fail("Answers can be set for screens that go through images; better_answers decides comparisons.");
            const int f = frameFrom(args, &error);
            if (f < 0)
                return McpResult::fail(error);
            const QString key = ScreenWindow::keyFor(w->project, f);
            QVariantMap given = book.answers.value(id).value(key);
            const QJsonObject wanted = args.value("answers").toObject();
            for (auto it = wanted.constBegin(); it != wanted.constEnd(); ++it) {
                const ScreenPart *part = screen->part(it.key());
                if (!part || !part->asks())
                    return McpResult::fail(QString("The screen has no question called %1.").arg(it.key()));
                if (it.value().isNull()) {
                    given.remove(part->name);
                    continue;
                }
                const QStringList texts = it.value().isArray() ? it.value().toVariant().toStringList() : QStringList{it.value().toVariant().toString()};
                if (part->kind == ScreenPart::Kind::Choice || part->kind == ScreenPart::Kind::Ranking) {
                    for (const QString &text : texts) {
                        if (!part->options.contains(text))
                            return McpResult::fail(QString("%1 can be: %2.").arg(part->name, part->options.join(", ")));
                    }
                    if (part->kind == ScreenPart::Kind::Choice && !part->several && texts.size() != 1)
                        return McpResult::fail(QString("%1 takes one answer.").arg(part->name));
                    given.insert(part->name, part->several || part->kind == ScreenPart::Kind::Ranking ? QVariant(texts) : QVariant(texts.first()));
                } else if (part->kind == ScreenPart::Kind::Number || part->kind == ScreenPart::Kind::Rating) {
                    const double number = it.value().toDouble(-1e300);
                    if (number < (part->kind == ScreenPart::Kind::Rating ? 1.0 : part->least) || number > part->most)
                        return McpResult::fail(QString("%1 is out of its range.").arg(part->name));
                    given.insert(part->name, number);
                } else {
                    given.insert(part->name, texts.first());
                }
            }
            w->project.screens().answers[id].insert(key, given);
            for (const ScreenPart &part : screen->parts) {
                if (part.imageClass && wanted.contains(part.name))
                    w->takeScreenClasses(f, given.value(part.name).toStringList(), part.options);
            }
            changed();
            return McpResult::ok({{"frame", f + 1}, {"answers", QJsonObject::fromVariantMap(given)}, {"still_open", screen->missing(given)}});
        }));

    add("better_answers", "Choose the better answer",
        "Questions with two or more answers, for training a model by preference. list: those there are. add: one more, about a frame. read_file: JSON, JSON lines or CSV. "
        "decide: which answer is better. save_for_training: chosen and rejected answers, as TRL's DPO trainer reads them.",
        object({{"action", str("What to do (default list).", {"list", "add", "read_file", "decide", "save_for_training"})}, frame(), {"prompt", str("With add: the question.")},
                {"answers", list("With add: the answers.", object({{"text", str("The answer.")}, {"from", str("Which model gave it.")}}, {"text"}), 2, 10)}, {"id", str("With decide: the question's id.")},
                {"better", str("With decide: the number of the better answer from 1, equal, or all_bad.")}, {"why", str("With decide: the reason.")},
                {"file", str("With read_file: full path.")}, {"output_folder", str("With save_for_training: full path of a new folder.")}, {"open_only", yes("With list: only those that are not decided.")},
                overwrite("With save_for_training: renew an earlier one in that folder.")}),
        NeedBoth, false, true, Simple([this, changed](const QJsonObject &args) {
            const QString action = args.value("action").toString("list");
            ScreenBook &book = w->project.screens();
            QString error;
            if (action == QLatin1String("list")) {
                QJsonArray out;
                int decided = 0;
                for (const Comparison &one : std::as_const(book.comparisons)) {
                    decided += one.isDecided() ? 1 : 0;
                    if (out.size() < 200 && !(args.value("open_only").toBool() && one.isDecided()))
                        out.append(one.toJson());
                }
                return McpResult::ok({{"questions", out}, {"total", int(book.comparisons.size())}, {"decided", decided}});
            }
            if (action == QLatin1String("add")) {
                const int f = frameFrom(args, &error);
                if (f < 0)
                    return McpResult::fail(error);
                Comparison one;
                one.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
                one.image = w->project.frameLabel(f);
                one.prompt = args.value("prompt").toString().trimmed();
                for (const QJsonValue &v : args.value("answers").toArray())
                    one.answers.append({v["text"].toString().trimmed(), v["from"].toString()});
                if (one.prompt.isEmpty() || one.answers.size() < 2 || std::any_of(one.answers.cbegin(), one.answers.cend(), [](const Comparison::Candidate &c) { return c.text.isEmpty(); }))
                    return McpResult::fail("A question needs a prompt and at least two answers.");
                book.comparisons.append(one);
                changed();
                return McpResult::ok({{"id", one.id}});
            }
            if (action == QLatin1String("read_file")) {
                if (!McpAccess::isAllowed(args.value("file").toString(), &error))
                    return McpResult::fail(error);
                int missing = 0;
                const QVector<Comparison> found = ScreenExport::readComparisons(w->project, McpAccess::resolved(args.value("file").toString()), &missing, &error);
                if (found.isEmpty())
                    return McpResult::fail(error);
                book.comparisons += found;
                changed();
                return McpResult::ok({{"added", int(found.size())}, {"left_out_without_their_image", missing}});
            }
            if (action == QLatin1String("decide")) {
                const int index = book.indexOfComparison(args.value("id").toString());
                if (index < 0)
                    return McpResult::fail("There is no such question.");
                Comparison &one = book.comparisons[index];
                const QString better = args.value("better").toVariant().toString();
                const int number = better.toInt();
                if (better != QLatin1String("equal") && better != QLatin1String("all_bad") && (number < 1 || number > one.answers.size()))
                    return McpResult::fail("better is the number of an answer, equal, or all_bad.");
                one.equal = better == QLatin1String("equal");
                one.allBad = better == QLatin1String("all_bad");
                one.best = one.equal || one.allBad ? -1 : number - 1;
                if (args.contains("why"))
                    one.why = args.value("why").toString();
                changed();
                return McpResult::ok({{"question", one.toJson()}});
            }
            ScreenExport::TrlOptions options;
            if (!McpAccess::isAllowed(args.value("output_folder").toString(), &error))
                return McpResult::fail(error);
            options.folder = McpAccess::resolved(args.value("output_folder").toString());
            if (const QString problem = problemOfWriting(options.folder, args); !problem.isEmpty())
                return McpResult::fail(problem);
            const IoReport report = ScreenExport::saveForTrl(w->project, options);
            return report.ok ? McpResult::ok({{"folder", options.folder}, {"pairs", report.shapes}, {"images", report.frames}, {"notes", QJsonArray::fromStringList(report.notes)}}) : McpResult::fail(report.error);
        }));
}
