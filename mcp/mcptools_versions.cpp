// Versions of the project, the history of each image, and merging datasets.
#include "mcptools_p.h"

#include "mcpaccess.h"

#include "../ai/labelcomparison.h"
#include "../core/edithistory.h"
#include "../io/datasetmerge.h"
#include "../io/projectversions.h"
#include "../picannotate.h"
#include "../ui/progressrunner.h"

#include <QDir>
#include <QFileInfo>

#include <cmath>

using namespace McpSchema;

void McpTools::addVersionTools()
{
    add("versions", "Versions of the project",
        "Keeps labels, classes and settings under a name beside the project file, lists what was kept, compares a version with how things are "
        "now, and goes back to one (the present state is kept as a version first, and it is one undo step). Images are not copied.",
        object({{"action", str("What to do (default list).", {"list", "save", "compare", "go_back", "delete"})}, {"name", str("With save: its name.")},
                {"note", str("With save: what is worth knowing about it.")}, {"version", str("For the others: the id from the list.")},
                {"most", whole("With compare: how many differences to list (default 50).", 0, 1000)}}),
        NeedBoth, false, true, Simple([this](const QJsonObject &args) {
            const QString action = args.value("action").toString("list"), id = args.value("version").toString();
            const QString file = w->currentProjectPath;
            if (file.isEmpty())
                return McpResult::fail("Save the project first: its versions lie beside its file.");
            QString error;
            if (!McpAccess::isAllowed(file, &error))
                return McpResult::fail("The versions lie beside the project file. " + error);
            const auto listed = [&file] {
                QJsonArray out;
                for (const ProjectVersion &one : ProjectVersions::list(file))
                    out.append(QJsonObject{{"version", one.id}, {"name", one.name}, {"note", one.note}, {"when", one.when.toString(Qt::ISODate)}, {"images", one.images},
                                           {"labelled", one.labelled}, {"objects", one.objects}});
                return out;
            };
            if (action == QLatin1String("list"))
                return McpResult::ok({{"versions", listed()}});
            if (action == QLatin1String("save")) {
                const QString name = args.value("name").toString().simplified();
                if (name.isEmpty())
                    return McpResult::fail("Give the version a name.");
                if (!w->saveVersion(name, args.value("note").toString(), &error))
                    return McpResult::fail(error.isEmpty() ? QStringLiteral("Stopped.") : error);
                return McpResult::ok({{"versions", listed()}});
            }
            ProjectVersion chosen;
            for (const ProjectVersion &one : ProjectVersions::list(file)) {
                if (one.id == id)
                    chosen = one;
            }
            if (chosen.id.isEmpty())
                return McpResult::fail("There is no such version. See action list.");
            if (action == QLatin1String("delete")) {
                ProjectVersions::remove(file, id);
                return McpResult::ok({{"versions", listed()}});
            }
            if (action == QLatin1String("go_back")) {
                if (!w->saveVersion(tr("Before going back to \"%1\"").arg(chosen.name), QString(), &error) || !w->goBackToVersion(id, &error))
                    return McpResult::fail(error);
                return McpResult::ok({{"went_back_to", chosen.name}, {"versions", listed()}});
            }
            Project then;
            if (!ProjectVersions::open(file, id, w->project, &then, &error))
                return McpResult::fail(error);
            LabelComparison::Options options;
            options.fitsBadly = 0.98;
            options.everyImage = true;
            const LabelComparison::Result result = LabelComparison::compare(w->project, then, options);
            static const QStringList kinds{"only_then", "other_class", "other_box", "only_now"};
            QJsonArray differences;
            for (const LabelMistake &one : result.differences) {
                if (differences.size() >= args.value("most").toInt(50))
                    break;
                QJsonObject entry{{"kind", kinds.at(int(one.kind))}, {"frame", one.frame + 1}};
                if (!one.shape.isEmpty())
                    entry.insert("id", one.shape);
                if (one.kind != LabelMistake::Kind::NothingThere)
                    entry.insert("class_then", one.found.modelClassName);
                differences.append(entry);
            }
            return McpResult::ok({{"version", chosen.name}, {"images_compared", result.images}, {"images_the_same", result.same},
                                  {"differences_found", int(result.differences.size())}, {"differences", differences}});
        }));

    add("image_history", "History of an image",
        "Every change of an image's labels, newest first: when, by whom (by hand, a model, an agent) and what. restore brings back how the image "
        "was labelled after one of them, or before the first with number 0; that is one undo step.",
        object({frame(), {"restore", whole("Number of the change whose result is wanted back; 0 for before all of them.", 0)}}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            QString error;
            const int f = frameFrom(args, &error);
            if (f < 0)
                return McpResult::fail(error);
            const QVector<EditHistory::Entry> entries = w->editHistory->of(f);
            if (args.contains("restore")) {
                // Numbered from the oldest, so that a new change does not move the others.
                const int number = args.value("restore").toInt();
                if (number > entries.size() || entries.isEmpty())
                    return McpResult::fail("There is no such change of this image.");
                const FrameAnnotations state = number == 0 ? entries.last().before : entries.at(entries.size() - number).after;
                return McpResult::ok({{"changed", w->restoreFrame(f, state)}, {"image", frameJson(f, true)}});
            }
            static const char *const who[] = {"by_hand", "model", "agent"};
            QJsonArray out;
            for (qsizetype i = 0; i < entries.size(); ++i) {
                const EditHistory::Entry &one = entries.at(i);
                out.append(QJsonObject{{"number", entries.size() - i}, {"when", one.when.toString(Qt::ISODate)}, {"who", who[int(one.who)]}, {"what", one.what},
                                       {"difference", EditHistory::difference(one.before, one.after).summary()}});
            }
            return McpResult::ok({{"frame", f + 1}, {"changes", out}});
        }));

    add("merge_datasets", "Merge datasets",
        "Makes one dataset of several projects or dataset folders: all images in a new folder, one list of classes, and a project with all labels, "
        "which is opened. The sources stay as they are. Without output_folder it only says what is in them and which classes it would join.",
        object({{"sources", list("Full paths of project files, label files or folders of datasets.", str("Path"), 2, 50)},
                {"output_folder", str("Full path of a new, empty folder.")},
                {"rename", QJsonObject{{"type", "object"}, {"description", "Class name in a source -> its name afterwards; an empty name leaves its objects out."}, {"additionalProperties", QJsonObject{{"type", "string"}}}}},
                {"doubled_images", str("The same picture in two sources (default join_labels).", {"join_labels", "keep_first", "keep_both"})},
                {"only_labelled", yes("Leave out images without labels.")}, {"discard_changes", yes("Go on although the open project has unsaved changes.")}}, {"sources"}),
        NeedIdle, false, true, Simple([this](const QJsonObject &args) {
            QString error;
            QVector<DatasetMerge::Source> sources;
            for (const QJsonValue &v : args.value("sources").toArray()) {
                if (!McpAccess::isAllowed(v.toString(), &error))
                    return McpResult::fail(error);
                // Its images are copied into the new folder, so they have to be in an allowed one too.
                const QString path = McpAccess::resolved(v.toString());
                DatasetMerge::Source one;
                one.levelsAbove = McpAccess::levelsAbove(QFileInfo(path).isDir() ? path : QFileInfo(path).absolutePath());
                if (!McpAccess::mayOpenProject(path, QString(), &error))
                    return McpResult::fail(QString("The images of \"%1\": %2").arg(v.toString(), error));
                if (!DatasetMerge::look(path, &one, &error))
                    return McpResult::fail(error);
                if (!McpAccess::mayUse(one.imagesAt, one.imageNames, &error))
                    return McpResult::fail(QString("The images of \"%1\": %2").arg(v.toString(), error));
                sources.append(one);
            }
            DatasetMerge::suggestNames(&sources);
            const QJsonObject names = args.value("rename").toObject();
            for (DatasetMerge::Source &one : sources) {
                for (auto it = names.constBegin(); it != names.constEnd(); ++it) {
                    if (one.classes.contains(it.key()))
                        one.rename.insert(it.key(), it.value().toString());
                }
            }
            if (!args.contains("output_folder")) {
                QJsonArray out;
                for (const DatasetMerge::Source &one : std::as_const(sources)) {
                    QJsonObject classes;
                    for (const QString &name : one.classes)
                        classes.insert(name, one.rename.value(name, name));
                    out.append(QJsonObject{{"path", one.path}, {"images", one.images}, {"objects", one.objects}, {"classes", classes}});
                }
                return McpResult::ok({{"sources", out}, {"note", "Nothing was written. Pass output_folder to merge them."}});
            }
            if (!McpAccess::isAllowed(args.value("output_folder").toString(), &error))
                return McpResult::fail(error);
            takeWhatIsTyped();
            if (w->hasUnsavedChanges() && !args.value("discard_changes").toBool())
                return McpResult::fail("The open project has unsaved changes. Save it first, or pass discard_changes: true.");
            DatasetMerge::Options options;
            const QString doubles = args.value("doubled_images").toString();
            options.doubles = doubles == QLatin1String("keep_both") ? DatasetMerge::Doubles::Keep
                              : doubles == QLatin1String("keep_first") ? DatasetMerge::Doubles::KeepFirst : DatasetMerge::Doubles::JoinLabels;
            options.onlyLabelled = args.value("only_labelled").toBool();
            DatasetMerge::Result result;
            const QString folder = McpAccess::resolved(args.value("output_folder").toString());
            if (!w->mergeInto(sources, folder, options, &result))
                return McpResult::fail(result.error.isEmpty() ? QStringLiteral("Stopped.") : result.error);
            return McpResult::ok({{"images", result.images}, {"objects", result.objects}, {"doubled_images", result.doubled}, {"project", folder + QStringLiteral("/project.json")},
                                  {"notes", QJsonArray::fromStringList(result.notes)}});
        }));
}
