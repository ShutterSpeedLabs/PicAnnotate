// Labels on recordings.
#include "mcptools_p.h"

#include "mcpaccess.h"
#include "mcpserver.h"

#include "../io/soundexport.h"
#include "../picannotate.h"
#include "../ui/soundwindow.h"

#include <QFileInfo>
#include <QUuid>

using namespace McpSchema;

namespace {

QStringList namesOf(const SoundProject &project)
{
    QStringList names;
    for (int i = 0; i < project.count(); ++i)
        names << project.file(i).name;
    return names;
}

} // namespace

void McpTools::addSoundTools()
{
    QStringList formats;
    for (const SoundExport::FormatInfo &one : SoundExport::formats())
        formats << one.id;
    const Prop recording{"recording", str("Its name, as list gives it.")};
    const Prop mark{"marks", list("With add_marks and change_marks.", object({{"id", str("With change_marks: which.")}, {"from", num("Seconds.", 0, 1e6)}, {"to", num("Seconds.", 0, 1e6)}, {"class", str("Class; made when it is new.")},
                                                                              {"speaker", str("Who speaks.")}, {"text", str("What is said.")}, {"language", str("Language code.")}, {"lane", whole("From 1.", 1, 20)},
                                                                              {"text_written_by", str("Default model: the text stays a draft until the user checks it.", {"model", "person"})}}), 1, 2000)};
    add("recordings", "Label recordings",
        "Labels on sound: marks in time with a class, a speaker and what is said. open: a folder with recordings, one recording or video, or a project that was saved. list: the recordings. "
        "get: one with its marks. add_marks, change_marks, delete_marks. classes: sets the classes of a whole recording, and done. save. export. Listening is not possible with this; "
        "speech models are started by the user in the window.",
        object({{"action", str("What to do (default list).", {"open", "list", "get", "add_marks", "change_marks", "delete_marks", "classes", "save", "export"})},
                {"path", str("With open: full path. With save: where to, when it was not saved yet.")}, recording, mark, {"ids", list("With delete_marks.", str("Id"), 1, 2000)},
                {"classes", list("With classes: of the whole recording.", str("Name"))}, {"done", yes("With classes: the recording is done.")}, {"format", str("With export.", formats)},
                {"output_folder", str("With export: full path.")}, {"drafts", yes("With export: also texts that nobody has checked.")}, {"discard_changes", yes("With open: go on although there are unsaved changes.")},
                overwrite("With save and export: replace a different file that is there already, or write into a folder that is not empty.")}),
        NeedIdle, false, true, Simple([this](const QJsonObject &args) {
            const QString action = args.value("action").toString("list");
            QString error;
            if (action == QLatin1String("open")) {
                if (!McpAccess::isAllowed(args.value("path").toString(), &error))
                    return McpResult::fail(error);
                if (w->soundWindow && w->soundWindow->hasUnsaved() && !args.value("discard_changes").toBool())
                    return McpResult::fail("The recordings that are open have unsaved changes. Save them first, or pass discard_changes: true.");
                const QString path = McpAccess::resolved(args.value("path").toString());
                SoundProject project;
                const bool saved = SoundProject::isSoundProject(path);
                if (saved && !McpAccess::mayOpenProject(path, QString(), &error))
                    return McpResult::fail("The recordings of this project: " + error);
                if (!(saved ? project.load(path, &error) : QFileInfo(path).isDir() ? project.openFolder(path, &error) : project.openFile(path, &error)))
                    return McpResult::fail(error);
                if (!McpAccess::mayUse(project.folder(), namesOf(project), &error))
                    return McpResult::fail("The recordings of this project: " + error);
                w->openSound();
                w->soundWindow->take(project, saved ? path : QString());
                return McpResult::ok({{"recordings", project.count()}, {"folder", project.folder()}});
            }
            if (!w->soundWindow || std::as_const(*w->soundWindow).project().count() == 0)
                return McpResult::fail("No recordings are open. See action open.");
            SoundProject &project = w->soundWindow->project();
            // What the user opened may be anywhere; agents still only reach what they were given.
            if (!McpAccess::mayUse(std::as_const(project).folder(), namesOf(project), &error))
                return McpResult::fail("The user has recordings open that agents may not use. " + error);
            if (action == QLatin1String("list")) {
                QJsonArray out;
                for (int i = 0; i < project.count(); ++i) {
                    const SoundFile &file = project.file(i);
                    out.append(QJsonObject{{"recording", file.name}, {"seconds", file.seconds}, {"marks", int(file.marks.size())}, {"classes", QJsonArray::fromStringList(file.classes)}, {"done", file.done}});
                }
                QJsonArray classes;
                for (const LabelClass &label : std::as_const(project).classes().classes())
                    classes.append(label.name);
                return McpResult::ok({{"recordings", out}, {"classes", classes}, {"classes_of_recordings", QJsonArray::fromStringList(project.fileClasses())}, {"lanes", QJsonArray::fromStringList(project.lanes())}});
            }
            if (action == QLatin1String("save")) {
                QString path = w->soundWindow->projectFile();
                if (args.contains("path"))
                    path = McpAccess::resolved(args.value("path").toString());
                if (path.isEmpty())
                    return McpResult::fail("Give the path of the project file.");
                if (!McpAccess::isAllowed(path, &error))
                    return McpResult::fail(error);
                const bool own = !w->soundWindow->projectFile().isEmpty() && McpAccess::resolved(w->soundWindow->projectFile()) == McpAccess::resolved(path);
                if (const QString problem = own ? QString() : problemOfWriting(path, args); !problem.isEmpty())
                    return McpResult::fail(problem);
                if (!w->soundWindow->save(path))
                    return McpResult::fail("It could not be saved.");
                return McpResult::ok({{"file", path}});
            }
            if (action == QLatin1String("export")) {
                if (!McpAccess::isAllowed(args.value("output_folder").toString(), &error))
                    return McpResult::fail(error);
                SoundExport::Options options;
                options.folder = McpAccess::resolved(args.value("output_folder").toString());
                if (const QString problem = problemOfWriting(options.folder, args); !problem.isEmpty())
                    return McpResult::fail(problem);
                options.drafts = args.value("drafts").toBool();
                for (const SoundExport::FormatInfo &one : SoundExport::formats()) {
                    if (one.id != args.value("format").toString("jsonl"))
                        continue;
                    const IoReport report = SoundExport::save(project, one.format, options);
                    return report.ok ? McpResult::ok({{"folder", options.folder}, {"marks", report.shapes}, {"recordings", report.frames}, {"notes", QJsonArray::fromStringList(report.notes + report.warnings)}})
                                     : McpResult::fail(report.error);
                }
                return McpResult::fail("There is no such format.");
            }
            const int index = args.contains("recording") ? project.indexOf(args.value("recording").toString()) : w->soundWindow->current();
            if (index < 0)
                return McpResult::fail("There is no such recording.");
            SoundFile file = project.file(index);
            const auto shown = [&project, index] {
                QJsonArray marks;
                for (const SoundMark &one : project.file(index).marks) {
                    QJsonObject json = one.toJson(std::as_const(project).classes());
                    json["lane"] = one.lane + 1;
                    marks.append(json);
                }
                return QJsonObject{{"recording", project.file(index).name}, {"seconds", project.file(index).seconds}, {"done", project.file(index).done},
                                   {"classes", QJsonArray::fromStringList(project.file(index).classes)}, {"marks", marks}};
            };
            if (action == QLatin1String("get"))
                return McpResult::ok(shown());
            if (action == QLatin1String("classes")) {
                if (args.contains("classes")) {
                    file.classes = args.value("classes").toVariant().toStringList();
                    QStringList known = project.fileClasses();
                    for (const QString &name : std::as_const(file.classes)) {
                        if (!known.contains(name))
                            known << name;
                    }
                    project.setFileClasses(known);
                }
                if (args.contains("done"))
                    file.done = args.value("done").toBool();
            } else if (action == QLatin1String("delete_marks")) {
                for (const QJsonValue &id : args.value("ids").toArray()) {
                    const int at = file.indexOf(id.toString());
                    if (at < 0)
                        return McpResult::fail(QString("There is no mark %1. Nothing was deleted.").arg(id.toString()));
                    file.marks.removeAt(at);
                }
            } else {
                const bool isNew = action == QLatin1String("add_marks");
                for (const QJsonValue &v : args.value("marks").toArray()) {
                    const QJsonObject given = v.toObject();
                    const int at = isNew ? -1 : file.indexOf(given.value("id").toString());
                    if (!isNew && at < 0)
                        return McpResult::fail(QString("There is no mark %1. Nothing was changed.").arg(given.value("id").toString()));
                    SoundMark one = isNew ? SoundMark() : file.marks.at(at);
                    if (isNew)
                        one.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
                    one.from = given.value("from").toDouble(one.from);
                    one.to = given.value("to").toDouble(one.to);
                    one.lane = given.value("lane").toInt(one.lane + 1) - 1;
                    if (one.to <= one.from || one.lane >= project.lanes().size() || (file.seconds > 0.0 && one.from >= file.seconds))
                        return McpResult::fail("A mark ends after it begins, inside of the recording, on a lane that is there. Nothing was changed.");
                    if (given.contains("class"))
                        one.labelId = given.value("class").toString().simplified().isEmpty() ? -1 : project.classes().ensureClass(given.value("class").toString().simplified());
                    if (given.contains("speaker"))
                        one.speaker = given.value("speaker").toString().simplified();
                    if (given.contains("language"))
                        one.language = given.value("language").toString();
                    if (given.contains("text")) {
                        one.text = given.value("text").toString().trimmed();
                        one.origin = given.value("text_written_by").toString() == QLatin1String("person") ? TextOrigin() : TextOrigin::fromModel(m_server->callingClient());
                    }
                    if (isNew)
                        file.marks.append(one);
                    else
                        file.marks[at] = one;
                }
                file.sort();
            }
            w->soundWindow->setRecording(index, file, tr("Agent: labels of a recording"));
            return McpResult::ok(shown());
        }));
}
