// Questions with answers about a folder of texts.
#include "mcptools_p.h"

#include "mcpaccess.h"
#include "mcpserver.h"

#include "../io/textexport.h"
#include "../picannotate.h"
#include "../ui/textwindow.h"

#include <QFileInfo>

using namespace McpSchema;

void McpTools::addTextTools()
{
    QStringList formats;
    for (const TextExport::FormatInfo &one : TextExport::formats())
        formats << one.id;
    const Prop pairs{"pairs", list("With add and change.", object({{"id", str("With change: which.")}, {"question", str("The question.")}, {"answer", str("The answer.")}, {"language", str("Language code (default en).")},
                                                                   {"written_by", str("Default model: it stays a suggestion until the user accepts it.", {"model", "person"})}, {"model", str("The model's name.")}}), 1, 2000)};
    add("texts", "Questions about texts",
        "Questions with answers about a folder of texts (.txt, .md, .rst), to fine-tune a language model with. open: a folder, or a project that was saved. list: the texts. get: one with its words and its "
        "questions. add, change, delete questions. done: a text is finished. save. export. What you write stays a suggestion, and out of exports, until the user accepts it.",
        object({{"action", str("What to do (default list).", {"open", "list", "get", "add", "change", "delete", "done", "save", "export"})},
                {"path", str("With open: full path. With save: where to, when it was not saved yet.")}, {"text", str("Its name, as list gives it.")}, pairs,
                {"ids", list("With delete.", str("Id"), 1, 2000)}, {"done", yes("With done: true or false.")}, {"from", whole("With get: from which character on (default 0).", 0, 100000000)},
                {"most", whole("With get: so many characters at most (default 20000).", 1, 200000)}, {"format", str("With export.", formats)}, {"output_folder", str("With export: full path.")},
                {"with_text", yes("With export: the text goes before each question.")}, {"drafts", yes("With export: also what the user has not accepted.")},
                {"validation", num("With export: share of the texts held out (default 0.1).", 0, 0.5)}, {"discard_changes", yes("With open: go on although there are unsaved changes.")},
                overwrite("With save and export: replace a different file that is there already, or write into a folder that is not empty.")}),
        NeedIdle, false, true, Simple([this](const QJsonObject &args) {
            const QString action = args.value("action").toString("list");
            QString error;
            const auto namesOf = [](const TextProject &project) {
                QStringList names;
                for (int i = 0; i < project.count(); ++i)
                    names << project.file(i).name;
                return names;
            };
            if (action == QLatin1String("open")) {
                if (!McpAccess::isAllowed(args.value("path").toString(), &error))
                    return McpResult::fail(error);
                if (w->textWindow && w->textWindow->hasUnsaved() && !args.value("discard_changes").toBool())
                    return McpResult::fail("The texts that are open have unsaved questions. Save them first, or pass discard_changes: true.");
                const QString path = McpAccess::resolved(args.value("path").toString());
                TextProject project;
                const bool saved = !QFileInfo(path).isDir() && TextProject::isTextProject(path);
                if (!(saved ? project.load(path, &error) : project.openFolder(path, &error)))
                    return McpResult::fail(error);
                if (!McpAccess::mayUse(project.folder(), namesOf(project), &error))
                    return McpResult::fail("The texts of this project: " + error);
                w->openTexts(QString());
                w->textWindow->take(project, saved ? path : QString());
                return McpResult::ok({{"texts", project.count()}, {"questions", project.pairCount()}, {"folder", project.folder()}});
            }
            if (!w->textWindow || w->textWindow->project().count() == 0)
                return McpResult::fail("No texts are open. See action open.");
            TextWindow *window = w->textWindow;
            const TextProject &project = window->project();
            // What the user opened may be anywhere; agents still only reach what they were given.
            if (!McpAccess::mayUse(project.folder(), namesOf(project), &error))
                return McpResult::fail("The user has texts open that agents may not use. " + error);
            if (action == QLatin1String("list")) {
                QJsonArray out;
                for (int i = 0; i < project.count(); ++i)
                    out.append(QJsonObject{{"text", project.file(i).name}, {"questions", int(project.file(i).pairs.size())}, {"not_accepted", project.file(i).drafts()}, {"done", project.file(i).done}});
                return McpResult::ok({{"texts", out}});
            }
            if (action == QLatin1String("save")) {
                QString path = args.contains("path") ? McpAccess::resolved(args.value("path").toString()) : window->projectFile();
                if (path.isEmpty())
                    path = TextProject::besideName(project.folder());
                if (!McpAccess::isAllowed(path, &error))
                    return McpResult::fail(error);
                const bool own = !window->projectFile().isEmpty() && McpAccess::resolved(window->projectFile()) == McpAccess::resolved(path);
                if (const QString problem = own ? QString() : problemOfWriting(path, args); !problem.isEmpty())
                    return McpResult::fail(problem);
                return window->save(path) ? McpResult::ok({{"file", path}}) : McpResult::fail("It could not be saved.");
            }
            if (action == QLatin1String("export")) {
                if (!McpAccess::isAllowed(args.value("output_folder").toString(), &error))
                    return McpResult::fail(error);
                TextExport::Options options;
                options.folder = McpAccess::resolved(args.value("output_folder").toString());
                if (const QString problem = problemOfWriting(options.folder, args); !problem.isEmpty())
                    return McpResult::fail(problem);
                options.drafts = args.value("drafts").toBool();
                options.withText = args.value("with_text").toBool();
                options.validation = args.value("validation").toDouble(0.1);
                for (const TextExport::FormatInfo &one : TextExport::formats()) {
                    if (one.id != args.value("format").toString("chat"))
                        continue;
                    const IoReport report = window->exportTo(one.format, options);
                    return report.ok ? McpResult::ok({{"folder", options.folder}, {"files", QJsonArray::fromStringList(report.outputs)}, {"summary", report.summary}, {"notes", QJsonArray::fromStringList(report.notes + report.warnings)}})
                                     : McpResult::fail(report.error);
                }
                return McpResult::fail("There is no such format.");
            }
            const int index = args.contains("text") ? project.indexOf(args.value("text").toString()) : window->current();
            if (index < 0)
                return McpResult::fail("There is no such text.");
            TextFile file = project.file(index);
            const auto pairsJson = [&project, index] {
                QJsonArray out;
                for (const TextPair &pair : project.file(index).pairs) {
                    QJsonObject json = pair.toJson();
                    json["accepted"] = !pair.origin.isDraft();
                    out.append(json);
                }
                return out;
            };
            if (action == QLatin1String("get")) {
                const QString text = project.textOf(index, &error);
                if (!error.isEmpty())
                    return McpResult::fail(error);
                const int from = args.value("from").toInt(), most = args.value("most").toInt(20000);
                return McpResult::ok({{"text", file.name}, {"content", text.mid(from, most)}, {"characters", int(text.size())}, {"done", file.done}, {"pairs", pairsJson()}});
            }
            const auto indexOf = [&file](const QString &id) {
                for (int i = 0; i < file.pairs.size(); ++i) {
                    if (file.pairs.at(i).id == id)
                        return i;
                }
                return -1;
            };
            if (action == QLatin1String("done")) {
                file.done = args.value("done").toBool(true);
            } else if (action == QLatin1String("delete")) {
                for (const QJsonValue &id : args.value("ids").toArray()) {
                    const int at = indexOf(id.toString());
                    if (at < 0)
                        return McpResult::fail(QString("There is no question %1. Nothing was deleted.").arg(id.toString()));
                    file.pairs.removeAt(at);
                }
            } else {
                for (const QJsonValue &one : args.value("pairs").toArray()) {
                    const bool person = one["written_by"].toString() == QLatin1String("person");
                    const TextOrigin origin = person ? TextOrigin() : TextOrigin::fromModel(one["model"].toString("an agent"));
                    if (action == QLatin1String("add")) {
                        const TextPair pair = TextPair::make(one["question"].toString().trimmed(), one["answer"].toString().trimmed(), one["language"].toString("en"), origin);
                        if (!pair.isComplete())
                            return McpResult::fail("Every one needs a question and an answer. Nothing was added.");
                        file.pairs.append(pair);
                        continue;
                    }
                    const int at = indexOf(one["id"].toString());
                    if (at < 0)
                        return McpResult::fail(QString("There is no question %1. Nothing was changed.").arg(one["id"].toString()));
                    TextPair &pair = file.pairs[at];
                    if (!one["question"].isUndefined())
                        pair.question = one["question"].toString().trimmed();
                    if (!one["answer"].isUndefined())
                        pair.answer = one["answer"].toString().trimmed();
                    if (!one["language"].isUndefined())
                        pair.language = one["language"].toString();
                    if (!pair.isComplete())
                        return McpResult::fail("Every one needs a question and an answer. Nothing was changed.");
                    pair.origin = origin;
                }
            }
            window->setFile(index, file, "An agent changed the questions");
            return McpResult::ok({{"text", file.name}, {"done", file.done}, {"pairs", pairsJson()}});
        }));
}
