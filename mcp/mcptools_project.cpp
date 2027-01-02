// Opening, saving, importing, exporting; frames; classes.
#include "mcptools_p.h"

#include "mcpaccess.h"

#include "../ai/draftwriter.h"
#include "../ai/paligemmamaskencoder.h"
#include "../ai/predictionstore.h"
#include "../core/annotationcontroller.h"
#include "../io/datasetlayout.h"
#include "../io/datasetbuilder.h"
#include "../io/datasetimporter.h"
#include "../io/datasetrecipe.h"
#include "../io/formatregistry.h"
#include "../io/vlmformat.h"
#include "../picannotate.h"
#include "../ui/annotationgraphicsview.h"
#include "../ui/framelistpanel.h"
#include "../ui/framenavigator.h"
#include "../ui/labelpanel.h"
#include "../ui/progressrunner.h"
#include "../ui/textpanel.h"
#include "../ai/clipcontroller.h"
#include "ui_picannotate.h"
#include "../remote/remotedisk.h"

#include <QEventLoop>
#include <QDir>
#include <QFileInfo>
#include <QThread>
#include <QTimer>
#include <QUndoStack>

#include <memory>

using namespace McpSchema;

namespace {

const QStringList kShapeTypes{"box", "polygon", "polyline", "keypoint", "skeleton", "ellipse"};

ShapeTypeFlags flagsFrom(const QJsonArray &names)
{
    ShapeTypeFlags flags;
    for (const QJsonValue &v : names) {
        const QString name = v.toString();
        flags |= shapeTypeToFlag(name == "box" ? ShapeType::Rect : shapeTypeFromString(name));
    }
    return flags;
}

QStringList formatIds(bool exporting)
{
    QStringList ids;
    for (const IDatasetFormat *format : exporting ? FormatRegistry::exportFormats()
                                                  : FormatRegistry::importFormats())
        ids << format->id();
    return ids;
}

QJsonObject reportJson(const IoReport &report)
{
    QJsonObject out{{"frames", report.frames}, {"shapes", report.shapes}};
    if (report.tracks)
        out.insert("tracks", report.tracks);
    if (report.skipped)
        out.insert("skipped", report.skipped);
    if (!report.summary.isEmpty())
        out.insert("summary", report.summary);
    if (!report.warnings.isEmpty() || !report.notes.isEmpty())
        out.insert("notes", QJsonArray::fromStringList(report.notes + report.warnings));
    return out;
}

const QString kDiscardHint =
    "The open project has unsaved changes. Save them first with save_project, or pass "
    "discard_unsaved: true to lose them.";

} // namespace

QJsonArray McpTools::sourcesJson(const DatasetDetector::Result &found)
{
    QJsonArray list;
    for (int i = 0; i < found.sources.size(); ++i) {
        const DatasetSource &source = found.sources.at(i);
        const IDatasetFormat *format = FormatRegistry::formatById(source.formatId);
        QJsonObject one{{"number", i + 1}, {"format", source.formatId}, {"type", format->displayName()},
                        {"label_files", source.labelFileCount}};
        if (!source.name.isEmpty())
            one.insert("name", source.name);
        if (source.custom)
            one.insert("custom_format", source.custom->toJson());
        QJsonArray choices;
        for (const ImportChoice &choice : source.choices) {
            QJsonArray chosen = QJsonArray::fromStringList(choice.chosen);
            choices.append(QJsonObject{{"id", choice.id}, {"values", QJsonArray::fromStringList(choice.values)}, {"several", choice.several},
                                       {"default", choice.several ? QJsonValue(chosen) : chosen.at(0)}, {"about", choice.tip}});
        }
        if (!choices.isEmpty())
            one.insert("choices", choices);
        list.append(one);
    }
    return list;
}

void McpTools::openDataset(const DatasetDetector::Result &found, const QJsonObject &choice,
                           const McpDone &done)
{
    const int number = choice.value("dataset").toInt(1) - 1;
    if (number >= found.sources.size()) {
        done(McpResult::fail(QString("That folder holds %1 dataset(s); see inspect_folder.").arg(found.sources.size())));
        return;
    }
    std::optional<DatasetSource> own;
    if (choice.contains("custom_format")) {
        const std::optional<CustomFormat> format = CustomFormat::fromJson(choice.value("custom_format").toObject());
        const QString missing = format ? format->missing() : QString("It is not written like the one that inspect_folder gives.");
        if (missing.isEmpty())
            own = CustomFormats::sourceFor(*found.scan, *format, QString());
        if (!own) {
            done(McpResult::fail("custom_format: " + (missing.isEmpty() ? QString("It does not fit the label files in this folder.") : missing)));
            return;
        }
    }
    const auto job = startJob("open", 0);
    answerWhenDone(job, waitSeconds(choice), done);
    job->cancel = [job] { job->cancelled = true; };
    QTimer::singleShot(0, this, [this, job, found, choice, number, own] {
        ImportedDataset dataset;
        IoReport report;
        DatasetLayout layout;
        const QVector<DatasetLayout> saved = DatasetLayouts::all();
        QString used;
        ImportOptions options = DatasetDetector::optionsFor(found, own.value_or(found.sources.value(number)),
                                                            choice.value("image_version").toString());
        QString wrongChoice;
        const QJsonObject choices = choice.value("choices").toObject();
        for (auto it = choices.constBegin(); it != choices.constEnd(); ++it) {
            const auto one = std::find_if(options.source.choices.begin(), options.source.choices.end(), [&](const ImportChoice &c) { return c.id == it.key(); });
            QStringList wanted;
            for (const QJsonValue &value : it.value().isArray() ? it.value().toArray() : QJsonArray{it.value()})
                wanted << value.toString();
            const bool known = one != options.source.choices.end() && (one->several || wanted.size() == 1)
                               && std::all_of(wanted.cbegin(), wanted.cend(), [&](const QString &value) { return one->values.contains(value); });
            if (known)
                one->chosen = wanted;
            else
                wrongChoice = it.key();
        }
        if (!wrongChoice.isEmpty()) {
            finishJob(job, {}, QString("This dataset has no such choice as the one given for \"%1\"; see inspect_folder.").arg(wrongChoice));
            return;
        }
        ProgressRunner::run(w, tr("Open Folder"), tr("Reading %1 of %2..."),
                            [&](const ProgressRunner::Progress &progress) {
            options.progress = [&](int n, int total) {
                job->done = n;
                job->total = total;
                return progress(n, total) && !job->cancelled;
            };
            const IDatasetFormat *format = FormatRegistry::formatById(options.source.formatId);
            report = format->importDataset(options, &dataset);
            if (!report.ok || job->cancelled)
                return;
            // A saved configuration, and then what was asked for here.
            layout = DatasetLayouts::describe(found, options.source, dataset);
            const QString wanted = choice.value("configuration").toString();
            int at = wanted.isEmpty() ? DatasetLayouts::best(saved, layout, dataset.schema) : -1;
            for (int i = 0; i < saved.size() && !wanted.isEmpty(); ++i)
                at = saved.at(i).name.compare(wanted, Qt::CaseInsensitive) == 0 ? i : at;
            if (at < 0 && !wanted.isEmpty() && wanted != QLatin1String("none")) {
                report.fail(QString("There is no configuration \"%1\"; see dataset_configurations.").arg(wanted));
                return;
            }
            if (at >= 0) {
                const DatasetLayout &one = saved.at(at);
                used = one.name;
                layout.name = one.name;
                layout.classNames = one.classNames;
                layout.emptyIsNothing = one.emptyIsNothing;
                layout.series = one.series;
                if (!choice.contains("image_version") && !one.version.isEmpty() && one.version != dataset.version && dataset.versions.contains(one.version)) {
                    options.imageVersion = one.version;
                    dataset = ImportedDataset();
                    report = format->importDataset(options, &dataset);
                }
            }
            const QJsonObject names = choice.value("class_names").toObject();
            for (auto it = names.constBegin(); it != names.constEnd(); ++it) {
                const QString numbered = QStringLiteral("class_") + it.key();
                layout.classNames.insert(dataset.schema.findClassByName(it.key()) ? it.key() : numbered, it.value().toString());
            }
            if (choice.contains("empty_label_files"))
                layout.emptyIsNothing = choice.value("empty_label_files").toString() == QLatin1String("nothing_there");
            if (choice.contains("recordings"))
                layout.series = SeriesRule::fromJson(choice.value("recordings").toObject());
            if (dataset.versions.size() > 1)
                layout.version = dataset.version;
        });
        const int empty = int(dataset.emptyLabels.size());
        QStringList unnamed;
        if (report.ok) {
            DatasetLayouts::apply(layout, &dataset);
            for (const LabelClass &label : dataset.schema.classes()) {
                if (DatasetLayouts::isNumbered(label.name))
                    unnamed << label.name;
            }
            if (const QString name = choice.value("remember_as").toString().simplified(); !name.isEmpty() && !job->cancelled) {
                layout.name = name;
                if (QString error; DatasetLayouts::save(layout, &error))
                    used = name;
                else
                    report.warn("The configuration was not kept: " + error);
            }
        }
        if (QString outside; report.ok && !McpAccess::mayUse(dataset.imageDirectory, dataset.imageFileNames, &outside))
            report.fail("The dataset's images: " + outside);
        const IoReport opened = report.ok && !job->cancelled ? w->openDataset(dataset) : report;
        if (!opened.ok || job->cancelled) {
            finishJob(job, {}, job->cancelled ? QString("Cancelled.") : opened.error);
            return;
        }
        QJsonObject about{{"format", options.source.formatId}, {"number", number + 1},
                          {"images", int(dataset.imageFileNames.size())}, {"shapes", report.shapes},
                          {"notes", QJsonArray::fromStringList(report.warnings + opened.warnings)}};
        if (options.source.custom)
            about.insert("custom_format", options.source.custom->toJson());
        if (!report.problems.isEmpty())
            about.insert("broken_label_files", QJsonArray::fromStringList(report.problems.mid(0, 200)));
        if (!used.isEmpty())
            about.insert("configuration", used);
        if (!unnamed.isEmpty())
            about.insert("classes_without_a_name", QJsonArray::fromStringList(unnamed));
        if (empty > 0) {
            about.insert("empty_label_files", empty);
            about.insert("empty_label_files_mean", layout.emptyIsNothing ? "nothing_there" : "not_labelled_yet");
        }
        if (!dataset.versions.isEmpty()) {
            about.insert("image_versions", QJsonArray::fromStringList(dataset.versions));
            about.insert("image_version", dataset.version);
        }
        QJsonObject out{{"dataset", about}, {"state", stateJson()}};
        if (found.sources.size() > 1)
            out.insert("also_in_this_folder", sourcesJson(found));
        finishJob(job, out);
    });
}

namespace {

// What an export for a vision-language model writes, for export_dataset and check_dataset.
const QStringList kSampleNames{"detect_all", "detect_per_class", "segment", "keypoints", "captions", "questions",
                               "ocr", "region_text", "region_captions", "ask_present", "ask_count", "ask_list",
                               "ask_side", "ask_place", "ask_phrases", "chats", "events"};

void readTalks(const QJsonObject &args, Vlm::TalkOptions *t)
{
    if (args.contains("samples")) {
        t->chats = args.value("samples").toArray().contains("chats");
        t->events = args.value("samples").toArray().contains("events");
    }
    t->perSecond = args.value("clip_frames_per_second").toDouble(t->perSecond);
    t->mostFrames = args.value("clip_most_frames").toInt(t->mostFrames);
}

void readSamples(const QJsonObject &args, Vlm::Options *r)
{
    if (args.contains("samples")) {
        const QJsonArray wanted = args.value("samples").toArray();
        r->detectAll = wanted.contains("detect_all");
        r->detectPerClass = wanted.contains("detect_per_class");
        r->segment = wanted.contains("segment");
        r->keypoints = wanted.contains("keypoints");
        r->captions = wanted.contains("captions");
        r->questions = wanted.contains("questions");
        r->ocr = wanted.contains("ocr");
        r->regionText = wanted.contains("region_text");
        r->regionCaptions = wanted.contains("region_captions");
        r->fromBoxes.present = wanted.contains("ask_present");
        r->fromBoxes.count = wanted.contains("ask_count");
        r->fromBoxes.list = wanted.contains("ask_list");
        r->fromBoxes.side = wanted.contains("ask_side");
        r->fromBoxes.place = wanted.contains("ask_place");
        r->fromBoxes.refer = wanted.contains("ask_phrases");
    }
    r->fromBoxes.perImage = args.value("questions_per_image").toInt(r->fromBoxes.perImage);
    if (args.contains("question_languages")) {
        r->fromBoxes.languages.clear();
        for (const QJsonValue &v : args.value("question_languages").toArray())
            r->fromBoxes.languages.append(v.toString());
    }
    r->unreviewedText = args.value("include_unreviewed_text").toBool();
    r->absentClassesPerImage = args.value("absent_classes_per_image").toInt(1);
}

QJsonArray frameNumbers(const QList<int> &frames, int most)
{
    QJsonArray list;
    for (int i = 0; i < frames.size() && i < most; ++i)
        list.append(frames.at(i) + 1);
    return list;
}

} // namespace

void McpTools::addProjectTools()
{
    const Prop samplesProp{"samples", list("For vision-language models: which samples to write (default all). The ask_ ones are "
                                           "questions and phrases worked out from the boxes, with balanced answers.",
                                           str("", kSampleNames), 1)};
    const Prop perImageProp{"questions_per_image", whole("For vision-language models: at most this many questions made from "
                                                         "boxes per image (default 5).", 0, 50)};
    const Prop languagesProp{"question_languages", list("For vision-language models: languages of the questions made from boxes "
                                                        "(default en). hi needs hindi_name on the classes.",
                                                        str("", {"en", "hi"}), 1, 2)};
    const Prop unreviewedProp{"include_unreviewed_text", yes("For vision-language models: also write text a model wrote that the "
                                                             "user has not accepted yet.")};
    const Prop partsProp{"parts", whole("For vision-language models: where objects are too small to see in the whole image, also cut "
                                        "out parts of it as training images, at most so many across and down (2 to 4; default 0, "
                                        "none).", 0, 4)};
    const Prop absentProp{"absent_classes_per_image", whole("For vision-language models: questions per image about a class "
                                                            "that is not on it (default 1).", 0, 20)};

    const Prop discard{"discard_unsaved", yes("Go ahead even if the open project has unsaved "
                                              "changes, losing them.")};

    add("get_state", "Look at the project",
        "What is open: the source, frame count, current frame, classes, unsaved changes, and the "
        "folders agents may use. Start here.",
        object({}), NeedNothing, true, false,
        Simple([this](const QJsonObject &) { return McpResult::ok(stateJson()); }));

    add("open_source", "Open images, a video or a project",
        "Opens a folder of images, one image, a video, or a PicAnnotate project (.json), replacing "
        "what is open. A folder that holds a dataset of a known type opens with its labels.",
        object({{"path", str("Full path to the folder, image, video or project file.")},
                {"labels", str("For a folder: load the labels of the dataset in it (auto, the default), or none.",
                               {"auto", "none"})},
                {"dataset", whole("For a folder with several sets of labels: the number of the one to load, "
                                  "from inspect_folder (default: the likeliest).", 1, 1000)},
                {"image_version", str("When the images are there in several versions, such as infrared and "
                                      "visible: which one, from inspect_folder. \".\" is the one beside the label files.")},
                {"choices", QJsonObject{{"type", "object"}, {"description", "What a dataset leaves to choose before it is read, by the ids from inspect_folder: "
                                                                            "a value, or a list where several are allowed."}}},
                {"configuration", str("For a folder: a saved configuration by name, see dataset_configurations, or none. "
                                      "Default: the one that fits, if any.")},
                {"custom_format", QJsonObject{{"type", "object"}, {"description", "For label files of a kind of their own: what each field means, written as inspect_folder "
                                                                                 "suggests it. Pass it with corrections when the suggestion is wrong; look at some frames afterwards."}}},
                {"class_names", QJsonObject{{"type", "object"}, {"description", "For labels that only number their classes: number to name, "
                                                                                "such as {\"0\": \"pedestrian\"}."},
                                            {"additionalProperties", QJsonObject{{"type", "string"}}}}},
                {"empty_label_files", str("What a label file with nothing in it means. Say nothing_there only when that is known.",
                                          {"nothing_there", "not_labelled_yet"})},
                {"recordings", object({{"by", str("folder: each folder of images; name: the names but for one number; nothing: single photos.",
                                                  {"folder", "name", "nothing"})},
                                       {"above", whole("For folder: so many levels above the images' own folder (default 0).", 0, 50)},
                                       {"number", whole("For name: which number in the name counts the images, from 0.", 0, 50)}},
                                      {"by"}, "Which images are one recording, when their names do not tell. A split keeps it whole.")},
                {"remember_as", str("Keep all of this as a configuration under this name, for folders that are laid out alike.")},
                wait(),
                {"source_path", str("For a project whose images or video have moved: where they are now.")},
                discard}, {"path"}),
        NeedIdle, false, true, Handler([this](const QJsonObject &args, const McpDone &done) {
            const auto answer = [&]() -> std::optional<McpResult> {
            QString error;
            const QString given = args.value("path").toString();
            if (!McpAccess::isAllowed(given, &error))
                return McpResult::fail(error);
            const QString path = McpAccess::resolved(given);
            const QFileInfo info(path);
            if (!info.exists())
                return McpResult::fail(QString("\"%1\" does not exist.").arg(given));
            const QString moved = args.value("source_path").toString();
            if (!moved.isEmpty() && !McpAccess::isAllowed(moved, &error))
                return McpResult::fail(error);
            takeWhatIsTyped();
            if (w->hasUnsavedChanges() && !args.value("discard_unsaved").toBool())
                return McpResult::fail(kDiscardHint);

            static const QStringList kVideo{"mp4", "avi", "mov", "mkv", "webm", "m4v", "wmv"};
            const QString suffix = info.suffix().toLower();
            QString projectPath;
            ProjectPredictions predictions;
            QStringList notes;
            bool ok = false;
            if (info.isDir() && args.value("labels").toString() != QLatin1String("none")) {
                const DatasetDetector::Result found = DatasetDetector::detect(path, {}, McpAccess::levelsAbove(path));
                // A plain folder of images opens as it is, without its subfolders.
                const bool plain = !args.contains("dataset") && !found.hasLabels()
                                   && !found.scan->images().value(QString()).isEmpty();
                if (!plain && !found.sources.isEmpty()) {
                    openDataset(found, args, done);
                    return std::nullopt;
                }
            }
            if (info.isDir()) {
                ok = w->project.openFolder(path, &error);
                const QString saved = QDir(path).filePath("annotations.json");
                if (ok && QFileInfo::exists(saved) && Project::isProjectFile(saved))
                    notes << QString("This folder has saved annotations; open \"%1\" to load them.").arg(saved);
            } else if (suffix == "json") {
                if (!McpAccess::mayOpenProject(path, moved.isEmpty() ? QString() : McpAccess::resolved(moved), &error))
                    return McpResult::fail("The images of this project: " + error + " If they have moved, pass source_path with where they are now.");
                const ProjectLoadResult result = w->project.loadProject(
                    path, moved.isEmpty() ? QString() : McpAccess::resolved(moved));
                ok = result.ok;
                error = result.error;
                notes = result.warnings;
                predictions = result.predictions;
                if (!ok && result.sourceMissing)
                    error += QString(" It was recorded at \"%1\". Pass source_path with where it is "
                                     "now.").arg(result.recordedPath);
                projectPath = path;
            } else if (kVideo.contains(suffix)) {
                // From another computer it is fetched first, while the window stays alive. Nothing
                // is asked in a window: nobody may be there to answer.
                bool here = true;
                if (RemoteDisk::isRemote(path)) {
                    QEventLoop loop;
                    const std::unique_ptr<QThread> thread(QThread::create([&] { here = !RemoteDisk::fetch(path, &error).isEmpty(); }));
                    QObject::connect(thread.get(), &QThread::finished, &loop, &QEventLoop::quit, Qt::QueuedConnection);
                    thread->start();
                    loop.exec(QEventLoop::ExcludeUserInputEvents);
                    thread->wait();
                }
                ok = here && w->project.openVideo(path, &error);
            } else {
                ok = w->project.openImage(path, &error);
            }
            if (!ok)
                return McpResult::fail(error.isEmpty() ? QString("\"%1\" could not be opened.").arg(given) : error);
            afterSourceOpened(projectPath, predictions);
            QJsonObject out = stateJson();
            if (!notes.isEmpty())
                out.insert("notes", QJsonArray::fromStringList(notes));
            return McpResult::ok(out);
            }();
            if (answer)
                done(*answer);
        }));

    add("inspect_folder", "See what dataset a folder holds",
        "Says which types of dataset a folder holds, the likeliest first, without opening it. Reads file "
        "names and the beginnings of files only.",
        object({{"path", str("Full path to the folder.")}}, {"path"}), NeedNothing, true, false,
        Simple([](const QJsonObject &args) {
            QString error;
            if (!McpAccess::isAllowed(args.value("path").toString(), &error))
                return McpResult::fail(error);
            const QString path = McpAccess::resolved(args.value("path").toString());
            if (!QFileInfo(path).isDir())
                return McpResult::fail(QString("\"%1\" is not a folder.").arg(args.value("path").toString()));
            const DatasetDetector::Result found = DatasetDetector::detect(path, {}, McpAccess::levelsAbove(path));
            return McpResult::ok({{"images", found.scan->imageCount()},
                                  {"labels_found_in", found.scan->root()},
                                  {"datasets", sourcesJson(found)}});
        }));

    add("dataset_configurations", "Configurations for datasets",
        "How folders are read that do not say it themselves: names for numbered classes, which images, what an empty label "
        "file means. Saved with open_source (remember_as), and used for folders that are laid out alike.",
        object({{"action", str("What to do (default list).", {"list", "rename", "delete"})}, {"name", str("Which one.")},
                {"new_name", str("With rename.")}}),
        NeedNothing, false, true, Simple([](const QJsonObject &args) {
            const QString action = args.value("action").toString("list");
            QString error;
            if (action == QLatin1String("rename") && !DatasetLayouts::rename(args.value("name").toString(), args.value("new_name").toString(), &error))
                return McpResult::fail(error);
            if (action == QLatin1String("delete") && !DatasetLayouts::remove(args.value("name").toString(), &error))
                return McpResult::fail(error);
            QJsonArray list;
            for (const DatasetLayout &layout : DatasetLayouts::all()) {
                QJsonObject one = layout.toJson();
                one.remove("picannotate_dataset");
                list.append(one);
            }
            return McpResult::ok({{"configurations", list}});
        }));

    add("save_project", "Save the project",
        "Saves to the project's own file, or to `path` (a .json file).",
        object({{"path", str("Full path of the project file. Needed the first time a project is saved.")},
                overwrite("Replace a different file that already exists at path.")}),
        NeedBoth, false, true, Simple([this](const QJsonObject &args) {
            QString path = args.value("path").toString();
            if (path.isEmpty())
                path = w->currentProjectPath;
            if (path.isEmpty())
                return McpResult::fail("This project has never been saved: pass path, for example "
                                       "\"" + QDir(w->project.sourceDirectory()).filePath("project.json") + "\".");
            if (!path.endsWith(".json", Qt::CaseInsensitive))
                path += ".json";
            QString error;
            if (!McpAccess::isAllowed(path, &error))
                return McpResult::fail(error);
            path = McpAccess::resolved(path);
            const bool own = !w->currentProjectPath.isEmpty()
                             && McpAccess::resolved(w->currentProjectPath) == path;
            if (const QString problem = own ? QString() : problemOfWriting(path, args); !problem.isEmpty())
                return McpResult::fail(problem);
            if (!QFileInfo(QFileInfo(path).absolutePath()).isDir())
                return McpResult::fail(QString("The folder of \"%1\" does not exist.").arg(path));
            if (!w->saveProjectTo(path))
                return McpResult::fail("The project could not be saved.");
            return McpResult::ok({{"saved", path}});
        }));

    add("import_dataset", "Import labels from a dataset",
        "Reads labels into the project. They are matched to frames by file name; if the dataset has its "
        "own images elsewhere, those are opened instead. One undo step.",
        object({{"format", str("Dataset format (default auto: found out from the files).",
                               QStringList{"auto"} + formatIds(false))},
                {"path", str("The dataset's folder, or its label file for coco, bdd100k, cvat and labelstudio.")},
                {"replace_existing", yes("Replace the current annotations (default) or add to them.")},
                {"group_tracks", yes("Join annotations that share a track id into tracks (default true).")},
                discard}, {"path"}),
        NeedIdle, false, true, Simple([this](const QJsonObject &args) {
            QString error;
            if (!McpAccess::isAllowed(args.value("path").toString(), &error))
                return McpResult::fail(error);
            const IDatasetFormat *format = FormatRegistry::formatById(args.value("format").toString("auto"));
            ImportOptions options;
            options.path = McpAccess::resolved(args.value("path").toString());
            const QFileInfo info(options.path);
            if (!info.exists())
                return McpResult::fail(QString("\"%1\" does not exist.").arg(options.path));
            if (!format) {
                const QString folder = info.isDir() ? options.path : info.absolutePath();
                if (!McpAccess::isAllowed(folder, &error))
                    return McpResult::fail(error);
                const DatasetDetector::Result found = DatasetDetector::detect(folder, {}, McpAccess::levelsAbove(folder));
                const QString file = QDir(found.scan->root()).relativeFilePath(info.absoluteFilePath());
                const DatasetSource *chosen = nullptr;
                for (const DatasetSource &source : found.sources) {
                    if (source.formatId != "images" && (info.isDir() || source.files.contains(file)) && !chosen)
                        chosen = &source;
                }
                if (!chosen || !found.hasLabels())
                    return McpResult::fail("No labels of a known type were found there.");
                options = DatasetDetector::optionsFor(found, *chosen);
                format = FormatRegistry::formatById(chosen->formatId);
            }
            options.replaceExisting = args.value("replace_existing").toBool(true);
            options.groupTracks = args.value("group_tracks").toBool(true);
            ImportedDataset dataset;
            const IoReport read = format->importDataset(options, &dataset);
            if (!read.ok)
                return McpResult::fail(read.error);
            if (DatasetImporter::opensNewSource(w->project, dataset)) {
                if (!McpAccess::mayUse(dataset.imageDirectory, dataset.imageFileNames, &error))
                    return McpResult::fail("The dataset's images: " + error);
                takeWhatIsTyped();
                if (w->hasUnsavedChanges() && !args.value("discard_unsaved").toBool())
                    return McpResult::fail(kDiscardHint);
            } else {
                const QString problem = sourceProblem();
                if (!problem.isEmpty())
                    return McpResult::fail(problem);
            }
            const IoReport report = w->applyImportedDataset(dataset, options, format->displayName(), read);
            if (!report.ok)
                return McpResult::fail(report.error);
            QJsonObject out = reportJson(report);
            out.insert("state", stateJson());
            return McpResult::ok(out);
        }));

    add("export_dataset", "Export a dataset",
        "Writes a training dataset: coco, yolo, voc or labelme; masks (a PNG per image with class numbers); "
        "classification (a folder per image class); or fine-tuning samples for vision-language "
        "models: paligemma, gemma4, qwen (Qwen3-VL and newer), internvl or florence2. "
        "Those samples list objects only from frames whose boxes are marked complete, and leave out text "
        "nobody has reviewed; the answer says how much that was.",
        object({{"format", str("Dataset format.", formatIds(true))},
                {"output_folder", str("Full path of the folder to write into. Made if missing.")},
                {"task", str("What to write, for coco and yolo (default detection). The other formats write one thing.",
                             {"detection", "oriented_detection", "segmentation", "keypoints"})},
                {"copy_images", yes("Write the images too (default true).")},
                {"validation_split", num("Share of frames held out for validation, 0 to 0.9. Default: as in the "
                                         "project's last export, else 0.1 for vision-language models and 0 for "
                                         "coco and yolo.", 0, 0.9)},
                {"test_split", num("Share of frames held out for testing (default: as in the last export, else 0).", 0, 0.9)},
                {"new_split", yes("Divide the frames afresh. Otherwise every frame stays in the part an earlier "
                                  "export gave it, so scores stay comparable.")},
                {"split_seed", whole("For a new split: same seed, same split (default 0).")},
                {"empty_frames", str("For coco and yolo, frames without shapes: leave them out (default), include "
                                     "the ones whose boxes are complete, or include all.",
                                     {"skip", "done_only", "all"})},
                unreviewedProp,
                {"replace_previous", yes("Delete an earlier export's files in the folder first.")},
                samplesProp, perImageProp, languagesProp, absentProp,
                {"training_script", yes("For vision-language models: include a starter training script (default true).")},
                {"other_trainers", yes("qwen and internvl: also write the samples as LLaMA-Factory and ms-swift read them "
                                       "(default true).")},
                {"every_nth", whole("Use one in so many frames (default 1, all). For videos, whose neighbouring frames are "
                                    "nearly the same.", 1, 1000)},
                {"only_checked", yes("Only frames that were checked in a review.")},
                {"include_needs_fix", yes("Also frames that need fixing; they are left out otherwise.")},
                {"image_size", whole("For vision-language models: the size you will train with, as for check_dataset. Only "
                                     "matters with parts.", 1, 4096)}, partsProp,
                {"clip_frames_per_second", num("How many frames of a video clip the model gets (default 2).", 0.1, 30)},
                {"clip_most_frames", whole("And at most so many of one clip (default 32).", 2, 256)},
                {"changes", object({{"rename", QJsonObject{{"type", "object"}, {"description", "Classes to write under another name; two with the same name are joined."},
                                                           {"additionalProperties", QJsonObject{{"type", "string"}}}}},
                                    {"leave_out", list("Classes that are not written.", str("Class name"))},
                                    {"fit", str("How images get their size (default keep).", {"keep", "stretch", "pad", "inside", "crop"})},
                                    {"width", whole("In pixels.", 16, 16384)}, {"height", whole("In pixels.", 16, 16384)},
                                    {"columns", whole("Cut each image into so many parts across.", 1, 20)}, {"rows", whole("And down.", 1, 20)},
                                    {"overlap", num("Share of a part that its neighbour has too (default 0.1).", 0, 0.8)},
                                    {"empty_parts", yes("Also parts without objects.")}, {"grey", yes("Images in grey.")},
                                    {"even_contrast", yes("Bring out what is in dark and flat images.")},
                                    {"copies", whole("Changed copies of each training image.", 0, 50)}, {"mirror", yes("Copies may be mirrored (default true).")},
                                    {"upside_down", yes("Copies may be upside down.")}, {"quarter_turns", yes("Copies may be turned by 90, 180 or 270 degrees.")},
                                    {"turn", num("Copies are turned up to so many degrees.", 0, 180)}, {"shear", num("In degrees.", 0, 45)},
                                    {"crop", num("Up to this share of the sides is cut off.", 0, 0.9)}, {"brightness", num("0 to 1", 0, 1)}, {"contrast", num("0 to 1", 0, 1)},
                                    {"colour", num("0 to 1; not for infrared", 0, 1)}, {"blur", num("In pixels", 0, 20)}, {"noise", num("0 to 1", 0, 1)},
                                    {"holes", whole("Grey patches", 0, 50)}, {"mosaic", num("Share of copies put together from four images", 0, 1)},
                                    {"least_visible", num("Objects of which less is left on an image are not labelled there (default 0.3).", 0, 1)}, {"seed", whole("Another number, other copies.", 0)}},
                                   {}, "Changes on the way out: classes, size, parts, and further training images. The project stays as it is.")},
                wait()}, {"format", "output_folder"}),
        NeedBoth, false, true, Handler([this](const QJsonObject &args, const McpDone &done) {
            QString error;
            const QString folder = args.value("output_folder").toString();
            if (!McpAccess::isAllowed(folder, &error)) {
                done(McpResult::fail(error));
                return;
            }
            w->textPanel->commitPending();
            if (!w->project.hasLabels()) {
                done(McpResult::fail("There are no annotations to export."));
                return;
            }
            const IDatasetFormat *format = FormatRegistry::formatById(args.value("format").toString());
            auto options = std::make_shared<ExportOptions>();
            options->outputDir = McpAccess::resolved(folder);
            const QSet<DatasetTask> tasks = format->supportedTasks();
            const QString task = args.value("task").toString(
                tasks.isEmpty() || tasks.contains(DatasetTask::Detection)      ? "detection"
                : tasks.contains(DatasetTask::OrientedDetection)               ? "oriented_detection"
                : tasks.contains(DatasetTask::Segmentation)                    ? "segmentation"
                                                                               : "classification");
            options->task = task == "oriented_detection" ? DatasetTask::OrientedDetection
                            : task == "segmentation"     ? DatasetTask::Segmentation
                            : task == "keypoints"        ? DatasetTask::Keypoints
                            : task == "classification"   ? DatasetTask::Classification
                                                         : DatasetTask::Detection;
            if (!format->supportedTasks().isEmpty() && !format->supportedTasks().contains(options->task)) {
                done(McpResult::fail(QString("%1 does not support %2.").arg(format->displayName(), task)));
                return;
            }
            options->copyImages = args.value("copy_images").toBool(true) || w->project.isVideoSource();
            const DatasetSplit &earlier = std::as_const(w->project).datasetSplit();
            const bool vlm = dynamic_cast<const VlmFormat *>(format) != nullptr;
            options->valSplit = args.value("validation_split")
                                    .toDouble(!earlier.isEmpty() ? earlier.val : vlm ? 0.1 : 0.0);
            options->testSplit = args.value("test_split").toDouble(earlier.test);
            options->newSplit = args.value("new_split").toBool();
            if (options->valSplit + options->testSplit > 0.95) {
                done(McpResult::fail("The validation and test splits leave too little to train on."));
                return;
            }
            options->splitSeed = quint32(args.value("split_seed").toInt());
            const QString empty = args.value("empty_frames").toString("skip");
            options->emptyFrames = empty == "all" ? ExportOptions::EmptyFrames::All
                                   : empty == "done_only" ? ExportOptions::EmptyFrames::ReviewedOnly
                                                          : ExportOptions::EmptyFrames::Skip;
            readSamples(args, &options->vlm.records);
            readTalks(args, &options->vlm.talks);
            options->vlm.writeTrainingScript = args.value("training_script").toBool(true);
            options->vlm.otherTrainers = args.value("other_trainers").toBool(true);
            options->everyNth = args.value("every_nth").toInt(1);
            options->onlyChecked = args.value("only_checked").toBool();
            options->leaveOutNeedsFix = !args.value("include_needs_fix").toBool();
            if (const auto *writer = dynamic_cast<const VlmFormat *>(format)) {
                options->vlm.parts = args.value("parts").toInt();
                options->vlm.imageSize = args.value("image_size").toInt(VlmModels::defaultImageSize(writer->model()));
                if (!VlmModels::imageSizes(writer->model()).contains(options->vlm.imageSize)) {
                    done(McpResult::fail("image_size is not one of this model's sizes; check_dataset lists them."));
                    return;
                }
            }
            if (const auto encoder = w->loadMaskEncoder()) {
                options->vlm.maskTokenizer = [encoder](const QImage &mask) { return encoder->encode(mask); };
            }
            const QStringList leftovers = format->filesReplacedByExport(w->project, *options);
            if (!leftovers.isEmpty() && !args.value("replace_previous").toBool()) {
                done(McpResult::fail(QString("The folder holds %1 file(s) from an earlier export. Choose an "
                                             "empty folder, or pass replace_previous: true to delete them.")
                                         .arg(leftovers.size())));
                return;
            }
            options->replacePreviousExport = !leftovers.isEmpty();
            const DatasetRecipe recipe = args.contains("changes") ? DatasetRecipe::fromJson(args.value("changes").toObject()) : DatasetRecipe();

            // The export reads the project on a thread; the window shows its
            // progress and takes no edits meanwhile, as for the user's own.
            if (w->frameNavigator->isPlaying())
                w->frameNavigator->togglePlayback();
            w->clipController->cancel();
            const auto job = startJob("export", w->project.frameCount());
            answerWhenDone(job, waitSeconds(args), done);
            job->cancel = [job] { job->cancelled = true; };
            QTimer::singleShot(0, this, [this, job, format, options, recipe] {
                IoReport report;
                const DraftWriter::Hold hold(w->draftWriter);
                ProgressRunner::run(w, tr("Export %1").arg(format->displayName()),
                                    tr("Exporting frame %1 of %2..."),
                                    [&](const ProgressRunner::Progress &progress) {
                                        options->progress = [job, progress](int n, int total) {
                                            job->done = n;
                                            job->total = total;
                                            return progress(n, total) && !job->cancelled;
                                        };
                                        report = recipe.isEmpty() ? format->exportDataset(w->project, *options)
                                                                  : DatasetTransform::exportWith(*format, w->project, *options, recipe);
                                    });
                w->keepDatasetSplit(report);
                FormatRegistry::sayWhatIsNotHeld(*format, w->project, *options, &report);
                QJsonObject out = reportJson(report);
                out.insert("folder", options->outputDir);
                finishJob(job, out, report.ok ? QString() : report.error);
            });
        }));

    add("check_dataset", "Check a dataset before training",
        "Looks at what an export of the project for a vision-language model would hold, and says what to put right first: images "
        "whose boxes are not complete, objects too small for the model, boxes drawn twice, validation images that are "
        "nearly the same as training ones, answers that are nearly always the same, rare classes and more. Also counts "
        "the samples of each kind, with examples. Writes nothing.",
        object({{"model", str("Default paligemma.", {"paligemma", "gemma4", "qwen", "internvl", "florence2"})},
                {"image_size", whole("How large the model gets the image. paligemma: 224, 448 (default) or 896 pixels; "
                                     "gemma4: 70, 140, 280, 560 (default) or 1120 tokens; qwen: 256, 512, 1024 (default), "
                                     "2048 or 4096 tokens; internvl: up to 1, 4, 6 or 12 (default) tiles; florence2: 768 "
                                     "pixels.", 1, 4096)},
                {"compare_images", yes("Look for images that are nearly the same, which reads every image (default true).")},
                {"validation_split", num("As for export_dataset.", 0, 0.9)}, {"test_split", num("As for export_dataset.", 0, 0.9)},
                samplesProp, perImageProp, languagesProp, unreviewedProp, absentProp, partsProp,
                {"every_nth", whole("As for export_dataset.", 1, 1000)},
                {"train_on_similar", yes("Move validation and test images that are nearly the same as a training image into "
                                         "the training part, for all later exports. Changes only the project.")},
                wait()}),
        NeedBoth, false, false, Handler([this](const QJsonObject &args, const McpDone &done) {
            auto options = std::make_shared<DatasetCheck::Options>();
            options->model = VlmModels::fromId(args.value("model").toString()).value_or(VlmModel::PaliGemma);
            options->imageSize = args.value("image_size").toInt(VlmModels::defaultImageSize(options->model));
            const QVector<int> sizes = VlmModels::imageSizes(options->model);
            if (!sizes.contains(options->imageSize)) {
                QStringList names;
                for (int size : sizes)
                    names << QString::number(size);
                done(McpResult::fail(QString("image_size for %1 is one of %2.")
                                         .arg(VlmModels::name(options->model), names.join(", "))));
                return;
            }
            const bool move = args.value("train_on_similar").toBool();
            options->compareImages = args.value("compare_images").toBool(true) || move;
            const DatasetSplit &earlier = std::as_const(w->project).datasetSplit();
            options->exporting.valSplit = args.value("validation_split").toDouble(earlier.isEmpty() ? 0.1 : earlier.val);
            options->exporting.testSplit = args.value("test_split").toDouble(earlier.test);
            readSamples(args, &options->exporting.vlm.records);
            readTalks(args, &options->exporting.vlm.talks);
            options->exporting.vlm.parts = args.value("parts").toInt();
            options->exporting.everyNth = args.value("every_nth").toInt(1);
            if (const auto encoder = w->loadMaskEncoder())
                options->exporting.vlm.maskTokenizer = [encoder](const QImage &mask) { return encoder->encode(mask); };

            w->textPanel->commitPending();
            if (w->frameNavigator->isPlaying())
                w->frameNavigator->togglePlayback();
            w->clipController->cancel();
            const auto job = startJob("check", w->project.frameCount());
            answerWhenDone(job, waitSeconds(args), done);
            job->cancel = [job] { job->cancelled = true; };
            QTimer::singleShot(0, this, [this, job, options, move] {
                DatasetCheck::Result result;
                const DraftWriter::Hold hold(w->draftWriter);
                ProgressRunner::run(w, tr("Check Dataset"), tr("Looking at image %1 of %2..."),
                                    [&](const ProgressRunner::Progress &progress) {
                                        options->exporting.progress = [job, progress](int n, int total) {
                                            job->done = n;
                                            job->total = total;
                                            return progress(n, total) && !job->cancelled;
                                        };
                                        result = DatasetCheck::run(w->project, *options);
                                    });
                if (!result.ok) {
                    finishJob(job, {}, result.error);
                    return;
                }
                constexpr int kMostFrames = 100;
                QJsonArray findings;
                for (const DatasetCheck::Finding &finding : std::as_const(result.findings)) {
                    QJsonObject one{{"id", finding.id}, {"title", finding.title}, {"detail", finding.detail},
                                    {"level", finding.level == DatasetCheck::Level::Problem ? "problem"
                                              : finding.level == DatasetCheck::Level::Advice ? "advice" : "note"}};
                    if (!finding.frames.isEmpty()) {
                        one.insert("frame_count", finding.frames.size());
                        one.insert("frames", frameNumbers(finding.frames, kMostFrames));
                    }
                    if (!finding.pairs.isEmpty()) {
                        QJsonArray pairs;
                        for (int i = 0; i < finding.pairs.size() && i < kMostFrames; ++i)
                            pairs.append(QJsonArray{finding.pairs.at(i).first + 1, finding.pairs.at(i).second + 1});
                        one.insert("pairs", pairs);
                    }
                    findings.append(one);
                }
                QJsonArray samples;
                for (const DatasetCheck::Samples &kind : std::as_const(result.samples)) {
                    QJsonArray examples;
                    for (const DatasetCheck::Example &example : kind.examples) {
                        examples.append(QJsonObject{{"frame", example.frame + 1}, {"prompt", example.prompt.left(500)},
                                                    {"answer", example.answer.left(500)}});
                    }
                    samples.append(QJsonObject{{"kind", kind.task}, {"train", kind.train}, {"validation", kind.val},
                                               {"test", kind.test}, {"examples", examples}});
                }
                QJsonObject out{{"images", result.images}, {"parts_of_images", result.parts}, {"findings", findings}, {"samples", samples}};
                const DatasetCheck::Finding *shared = result.find("shared_images");
                if (move) {
                    if (shared)
                        w->trainOnPairs(result, shared->pairs);
                    out.insert("moved_to_training", shared ? int(shared->pairs.size()) : 0);
                }
                finishJob(job, out);
            });
        }));

    add("create_dataset", "Make an image set from videos and folders",
        "Samples frames from videos and image folders into one new folder of images, and by default "
        "opens it. Useful to turn hours of video into a set worth labelling.",
        object({{"sources", list("Full paths of videos and image folders.", str("Path"), 1, 500)},
                {"output_folder", str("Full path of the folder to make; images go into its images/ folder.")},
                {"take", str("Which frames: every one, every Nth (default), or a number per second.",
                             {"all", "every_nth", "per_second"})},
                {"every_nth", whole("For every_nth (default 10).", 1, 100000)},
                {"per_second", num("For per_second (default 2).", 0.01, 240)},
                {"max_per_source", whole("At most this many from each source; 0 for no limit (default).")},
                {"skip_blurred", yes("Leave out blurred frames.")},
                {"skip_similar", yes("Leave out frames almost the same as the one before.")},
                {"max_size", list("Shrink images to fit [width, height].", whole("Pixels", 16, 20000), 2, 2)},
                {"image_format", str("Default jpg.", {"jpg", "png"})},
                {"jpeg_quality", whole("Default 92.", 10, 100)},
                {"open_result", yes("Open the new images as the project (default true).")},
                discard, wait()}, {"sources", "output_folder"}),
        NeedIdle, false, true, Handler([this](const QJsonObject &args, const McpDone &done) {
            BuildOptions options;
            QString error;
            for (const QJsonValue &v : args.value("sources").toArray()) {
                if (!McpAccess::isAllowed(v.toString(), &error)) {
                    done(McpResult::fail(error));
                    return;
                }
                IngestSource source;
                source.path = McpAccess::resolved(v.toString());
                const QFileInfo info(source.path);
                if (!info.exists()) {
                    done(McpResult::fail(QString("\"%1\" does not exist.").arg(v.toString())));
                    return;
                }
                source.kind = info.isDir() ? IngestSource::Kind::ImageFolder : IngestSource::Kind::Video;
                options.sources.append(source);
            }
            const QString folder = args.value("output_folder").toString();
            if (!McpAccess::isAllowed(folder, &error)) {
                done(McpResult::fail(error));
                return;
            }
            options.outputDirectory = McpAccess::resolved(folder);
            const QDir images(QDir(options.outputDirectory).filePath("images"));
            if (images.exists() && !images.isEmpty()) {
                done(McpResult::fail(QString("\"%1\" already holds files. Choose a new folder.").arg(images.path())));
                return;
            }
            const bool open = args.value("open_result").toBool(true);
            const bool mayLose = args.value("discard_unsaved").toBool();
            takeWhatIsTyped();
            if (open && w->hasUnsavedChanges() && !args.value("discard_unsaved").toBool()) {
                done(McpResult::fail(kDiscardHint));
                return;
            }
            SamplingOptions &s = options.sampling;
            const QString take = args.value("take").toString("every_nth");
            s.mode = take == "all" ? SamplingOptions::Mode::All
                     : take == "per_second" ? SamplingOptions::Mode::TargetFps : SamplingOptions::Mode::EveryNth;
            s.everyNth = args.value("every_nth").toInt(10);
            s.targetFps = args.value("per_second").toDouble(2.0);
            s.maxFramesPerSource = args.value("max_per_source").toInt(0);
            s.skipBlurred = args.value("skip_blurred").toBool();
            s.skipSimilar = args.value("skip_similar").toBool();
            const QJsonArray size = args.value("max_size").toArray();
            if (!size.isEmpty())
                s.resizeTo = QSize(size.at(0).toInt(), size.at(1).toInt());
            s.imageFormat = args.value("image_format").toString("jpg");
            s.jpegQuality = args.value("jpeg_quality").toInt(92);

            // The user may go on working meanwhile, and that is not what the agent agreed to lose.
            const int before = w->annotations->undoStack()->index();
            const auto job = startJob("create_dataset", 0);
            auto *thread = new QThread(this);
            auto *builder = new DatasetBuilder;
            builder->moveToThread(thread);
            connect(thread, &QThread::finished, builder, &QObject::deleteLater);
            connect(thread, &QThread::finished, thread, &QObject::deleteLater);
            connect(builder, &DatasetBuilder::progress, this,
                    [job](int index, int count, const QString &name, int written, int examined) {
                        job->message = QString("Source %1 of %2 (%3): %4 image(s) written, %5 frame(s) looked at")
                                           .arg(index + 1).arg(count).arg(name).arg(written).arg(examined);
                    });
            connect(builder, &DatasetBuilder::finished, this, [this, job, thread, open, mayLose, before](const BuildReport &report) {
                thread->quit();
                QJsonObject out{{"images_written", report.framesWritten}, {"frames_looked_at", report.framesExamined},
                                {"skipped_by_sampling", report.skippedBySampling},
                                {"skipped_as_blurred", report.skippedAsBlurred},
                                {"skipped_as_similar", report.skippedAsSimilar}, {"folder", report.imageDirectory}};
                if (!report.warnings.isEmpty())
                    out.insert("notes", QJsonArray::fromStringList(report.warnings));
                job->cancelled = report.cancelled;
                QString error = report.ok ? QString() : report.error;
                if (report.ok && open && report.framesWritten > 0) {
                    takeWhatIsTyped();
                    QString busy = windowProblem();
                    if (busy.isEmpty() && w->hasUnsavedChanges() && !(mayLose && before == w->annotations->undoStack()->index()))
                        busy = QStringLiteral("The user has worked on the open project meanwhile, and that is not saved yet.");
                    if (!busy.isEmpty())
                        out.insert("not_opened", QString("%1 The images are ready in \"%2\"; they were not opened. Open them with open_source when the user agrees.").arg(busy, report.imageDirectory));
                    else if (w->project.openFolder(report.imageDirectory, &error))
                        afterSourceOpened(QString());
                }
                finishJob(job, out, error);
            });
            job->cancel = [builder] { builder->cancel(); };   // only sets an atomic flag
            answerWhenDone(job, waitSeconds(args), done);
            thread->start();
            QMetaObject::invokeMethod(builder, [builder, options] { builder->run(options); });
        }));

    add("undo", "Undo", "Takes back the last edits, the user's as well as yours.",
        object({{"steps", whole("How many (default 1).", 1, 1000)}}), NeedBoth, false, false,
        Simple([this](const QJsonObject &args) {
            QUndoStack *stack = w->annotations->undoStack();
            QJsonArray undone;
            for (int i = 0; i < args.value("steps").toInt(1) && stack->canUndo(); ++i) {
                undone.append(stack->undoText());
                stack->undo();
            }
            return undone.isEmpty() ? McpResult::fail("There is nothing to undo.")
                                    : McpResult::ok({{"undone", undone}});
        }));
    add("redo", "Redo", "Puts back edits that undo took away.",
        object({{"steps", whole("How many (default 1).", 1, 1000)}}), NeedBoth, false, false,
        Simple([this](const QJsonObject &args) {
            QUndoStack *stack = w->annotations->undoStack();
            QJsonArray redone;
            for (int i = 0; i < args.value("steps").toInt(1) && stack->canRedo(); ++i) {
                redone.append(stack->redoText());
                stack->redo();
            }
            return redone.isEmpty() ? McpResult::fail("There is nothing to redo.")
                                    : McpResult::ok({{"redone", redone}});
        }));

    add("job_status", "Check on a job",
        "Waits for a running job (detection, tracking, export...) and returns its result or progress.",
        object({{"job_id", whole("The job.", 1)}, wait()}, {"job_id"}), NeedNothing, true, false,
        Handler([this](const QJsonObject &args, const McpDone &done) {
            const auto job = m_jobs.value(args.value("job_id").toInt());
            if (!job) {
                done(McpResult::fail("There is no such job, or it ended long ago."));
                return;
            }
            answerWhenDone(job, waitSeconds(args), done);
        }));
    add("cancel_job", "Stop a job", "Stops a running job. What it has already done stays.",
        object({{"job_id", whole("The job.", 1)}}, {"job_id"}), NeedNothing, false, false,
        Handler([this](const QJsonObject &args, const McpDone &done) {
            const auto job = m_jobs.value(args.value("job_id").toInt());
            if (!job || !job->running || !job->cancel) {
                done(McpResult::fail("That job is not running."));
                return;
            }
            job->cancelled = true;
            const auto cancel = job->cancel;   // ending the job drops the job's own copy
            cancel();
            answerWhenDone(job, 10, done);
        }));
}

void McpTools::addFrameTools()
{
    add("get_image", "See a frame",
        "The image of a frame, by default with its shapes drawn and numbered (numbers match "
        "get_annotations) and predictions dashed in yellow. Ask for a region to see small things: it "
        "is enlarged.",
        object({frame(), {"shapes", yes("Draw the shapes and predictions (default true).")},
                {"region", box("Only this part: [x, y, width, height] in image pixels.")},
                {"max_side", whole("Longest side of the returned image in pixels (default 1024).", 64, 2048)}}),
        NeedSource, true, false, Simple([this](const QJsonObject &args) {
            QString error;
            const int f = frameFrom(args, &error);
            if (f < 0)
                return McpResult::fail(error);
            QJsonObject info;
            const QImage image = renderFrame(f, args, &info);
            if (image.isNull())
                return McpResult::fail("That frame could not be read, or the region is outside it.");
            McpResult result = McpResult::ok(info);
            result.images.append(image);
            return result;
        }));

    add("list_frames", "List frames",
        "Frames with their name, status and shape count, 100 at a time. Filters combine.",
        object({{"name_contains", str("Only names containing this.")},
                {"status", str("Only frames with this status.", frameStatusNames())},
                {"class", str("Only frames with a shape of this class.")},
                {"has_shapes", yes("Only frames with shapes, or only without.")},
                {"boxes_complete", yes("Only frames whose boxes are marked complete, or only the others.")},
                {"start", whole("Skip this many matches (default 0).")},
                {"limit", whole("At most this many (default 100).", 1, 500)}}),
        NeedSource, true, false, Simple([this](const QJsonObject &args) {
            const QString name = args.value("name_contains").toString();
            const int status = int(frameStatusNames().indexOf(args.value("status").toString()));
            int classId = -1;
            if (args.contains("class")) {
                const LabelClass *label = std::as_const(w->project).labelSchema().findClassByName(args.value("class").toString());
                if (!label)
                    return McpResult::fail("There is no such class.");
                classId = label->id;
            }
            const int start = args.value("start").toInt(0);
            const int limit = args.value("limit").toInt(100);
            QJsonArray list;
            int matches = 0;
            for (int f = 0; f < w->project.frameCount(); ++f) {
                if (!name.isEmpty() && !w->project.frameLabel(f).contains(name, Qt::CaseInsensitive))
                    continue;
                if (status >= 0 && int(std::as_const(w->project).annotationsAt(f).status()) != status)
                    continue;
                if (args.contains("boxes_complete")
                    && args.value("boxes_complete").toBool()
                           != std::as_const(w->project).annotationsAt(f).boxesComplete())
                    continue;
                if (classId >= 0 || args.contains("has_shapes")) {
                    const QVector<AnnoShape> shapes = w->project.resolvedShapes(f);
                    if (args.contains("has_shapes") && args.value("has_shapes").toBool() == shapes.isEmpty())
                        continue;
                    if (classId >= 0 && std::none_of(shapes.begin(), shapes.end(), [classId](const AnnoShape &s) {
                            return s.labelId() == classId; }))
                        continue;
                }
                if (matches >= start && list.size() < limit)
                    list.append(frameJson(f, false));
                ++matches;
            }
            return McpResult::ok({{"matches", matches}, {"frames", list}});
        }));

    add("go_to_frame", "Show a frame",
        "Shows a frame in the window. Tools that edit a frame show it themselves.",
        object({frame(), {"move", str("Instead of a number.",
                                      {"next", "previous", "first", "last", "next_unlabeled", "previous_unlabeled",
                                       "next_keyframe", "previous_keyframe"})}}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            QString error;
            const QString move = args.value("move").toString();
            const int before = w->project.currentIndex();
            if (move == "next_unlabeled") w->jumpToUnannotated(1);
            else if (move == "previous_unlabeled") w->jumpToUnannotated(-1);
            else if (move == "next_keyframe") w->jumpToKeyframe(1);
            else if (move == "previous_keyframe") w->jumpToKeyframe(-1);
            else {
                int f = move == "first" ? 0 : move == "last" ? w->project.frameCount() - 1
                        : move == "next" ? std::min(before + 1, w->project.frameCount() - 1)
                        : move == "previous" ? std::max(0, before - 1) : frameFrom(args, &error);
                if (f < 0)
                    return McpResult::fail(error);
                showFrame(f);
            }
            QJsonObject out = frameJson(w->project.currentIndex(), false);
            out.insert("moved", w->project.currentIndex() != before);
            return McpResult::ok(out);
        }));

    add("set_frame_status", "Mark frames done",
        "Marks frames as done, in progress, skipped or unlabeled, or what a review of done frames found: checked "
        "(right) or needs_fix. Done and checked also mark the boxes complete, unless the frame holds only text; the other "
        "states clear that mark. One undo step.",
        object({frames("The frames (default: the current one)."),
                {"status", str("New status.", frameStatusNames())},
                {"note", str("With needs_fix: what is wrong, for whoever fixes it.")}}, {"status"}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            const auto status = ReviewStatus(frameStatusNames().indexOf(args.value("status").toString()));
            QList<int> list;
            for (const QJsonValue &v : args.value("frames").toArray({w->project.currentIndex() + 1})) {
                if (v.toInt() > w->project.frameCount())
                    return McpResult::fail(QString("There is no frame %1.").arg(v.toInt()));
                list << v.toInt() - 1;
            }
            w->annotations->beginCompound(tr("Mark %1 frame(s) %2").arg(list.size()).arg(args.value("status").toString()));
            for (int f : std::as_const(list)) {
                FrameAnnotations updated = std::as_const(w->project).annotationsAt(f);
                updated.setReviewNote(status == ReviewStatus::NeedsFix ? args.value("note").toString().trimmed() : QString());
                if (status == ReviewStatus::Completed || status == ReviewStatus::Checked) {
                    updated.markDone(true, !std::as_const(w->project).tracks().tracksOnFrame(f).isEmpty());
                    updated.setStatus(status);
                } else {
                    updated.setStatus(status);
                    updated.setBoxesComplete(false);
                }
                w->annotations->setFrameAnnotations(f, updated, tr("Mark frame"));
            }
            w->annotations->endCompound();
            return McpResult::ok({{"frames_marked", int(list.size())}});
        }));

    add("set_image_classes", "Give images classes",
        "Sets which classes images have as a whole, such as night or rain, replacing the ones they had. New "
        "names become new classes. One undo step.",
        object({frames("The frames (default: the current one)."),
                {"classes", list("Class names; an empty list takes all classes off.", str("Name"))}}, {"classes"}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            ImageClassSet classes = std::as_const(w->project).imageClasses();
            QVector<int> ids;
            for (const QJsonValue &v : args.value("classes").toArray()) {
                const QString name = v.toString().simplified();
                if (name.isEmpty())
                    return McpResult::fail("A class name is empty.");
                ids.append(classes.schema.ensureClass(name));
            }
            if (classes.onlyOne && ids.size() > 1)
                return McpResult::fail("This project allows one class per image; edit_image_classes can change that.");
            const ProjectAnnotationState before = w->project.annotationState();
            ProjectAnnotationState after = before;
            after.imageClasses = classes;
            int marked = 0;
            for (const QJsonValue &v : args.value("frames").toArray({w->project.currentIndex() + 1})) {
                if (v.toInt() > w->project.frameCount())
                    return McpResult::fail(QString("There is no frame %1.").arg(v.toInt()));
                FrameAnnotations &frame = after.frames[v.toInt() - 1];
                frame.setImageClasses(ids);
                if (frame.status() == ReviewStatus::Unlabeled && frame.hasContent())
                    frame.setStatus(ReviewStatus::InProgress);
                ++marked;
            }
            w->project.restoreAnnotationState(after);
            w->annotations->recordProjectStateChange(before, after, tr("Set image classes"));
            w->onLabelSchemaChanged();
            return McpResult::ok({{"frames_changed", marked}});
        }));

    add("edit_image_classes", "Change the list of image classes",
        "Adds, renames or removes classes of whole images, or says whether an image may have several. "
        "Removing a class takes it off every image. One undo step.",
        object({{"add", list("Names to add.", str("Name"))},
                {"rename", str("The class to rename.")}, {"to", str("Its new name.")},
                {"remove", str("The class to remove.")},
                {"only_one", yes("True: one class per image, as classifiers need. False: any number, as for tags.")}}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            ImageClassSet classes = std::as_const(w->project).imageClasses();
            int removed = -1;
            for (const QJsonValue &v : args.value("add").toArray()) {
                if (v.toString().simplified().isEmpty())
                    return McpResult::fail("A class name is empty.");
                classes.schema.ensureClass(v.toString().simplified());
            }
            if (args.contains("rename")) {
                const LabelClass *one = classes.schema.findClassByName(args.value("rename").toString());
                const QString to = args.value("to").toString().simplified();
                if (!one)
                    return McpResult::fail("There is no such image class.");
                const LabelClass *other = classes.schema.findClassByName(to);
                if (to.isEmpty() || (other && other->id != one->id))
                    return McpResult::fail("Give a new name in \"to\" that no other image class has.");
                classes.schema.renameClass(one->id, to);
            }
            if (args.contains("remove")) {
                const LabelClass *one = classes.schema.findClassByName(args.value("remove").toString());
                if (!one)
                    return McpResult::fail("There is no such image class.");
                removed = one->id;
                classes.schema.removeClass(removed);
            }
            if (args.contains("only_one"))
                classes.onlyOne = args.value("only_one").toBool();
            w->onImageClassesEdited(classes, removed, tr("Edit image classes"));
            const QJsonObject state = stateJson();
            return McpResult::ok({{"image_classes", state.value("image_classes")},
                                  {"one_image_class_only", classes.onlyOne}});
        }));

    add("set_boxes_complete", "Mark boxes complete",
        "Records that every object of every class on a frame has its shape, so that a class with none is really "
        "not there. Exports for vision-language models list objects, or say there are none, only for such frames. "
        "Mark a frame only when that is true. One undo step.",
        object({frames("The frames (default: the current one)."),
                {"all_with_shapes", yes("Every frame that has shapes, instead of a list.")},
                {"complete", yes("False takes the mark off the listed frames (default true).")}}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            const bool complete = args.value("complete").toBool(true);
            if (args.value("all_with_shapes").toBool()) {
                if (!complete || args.contains("frames"))
                    return McpResult::fail("all_with_shapes marks frames complete; to unmark, or for some frames "
                                           "only, list them in frames.");
                const int marked = w->annotations->markAllBoxesComplete();
                w->updateFrameDoneAction();
                return McpResult::ok({{"frames_marked", marked}});
            }
            QList<int> list;
            for (const QJsonValue &v : args.value("frames").toArray({w->project.currentIndex() + 1})) {
                if (v.toInt() > w->project.frameCount())
                    return McpResult::fail(QString("There is no frame %1.").arg(v.toInt()));
                list << v.toInt() - 1;
            }
            w->annotations->beginCompound(complete ? tr("Mark boxes complete") : tr("Mark boxes not complete"));
            for (int f : std::as_const(list)) {
                FrameAnnotations updated = std::as_const(w->project).annotationsAt(f);
                updated.setBoxesComplete(complete);
                w->annotations->setFrameAnnotations(f, updated, tr("Mark boxes complete"));
            }
            w->annotations->endCompound();
            return McpResult::ok({{"frames_marked", int(list.size())}});
        }));

    add("set_image_texts", "Write captions, questions and image text",
        "Text about whole images, used by the exports for vision-language models: captions, questions with "
        "answers, and text visible in the image (ocr). Replaces the frame's texts unless append is true. "
        "What you write is a draft: it is marked as yours and left out of exports until the user accepts it.",
        object({frame(), {"append", yes("Keep the frame's existing texts.")},
                {"texts", list("The texts; an empty list removes them all.",
                    object({{"kind", str("Kind of text.", {"caption", "question", "ocr"})},
                            {"text", str("The caption, question or visible text.")},
                            {"answer", str("For a question: its answer.")},
                            {"language", str("Language code such as en or hi (default en).")},
                            {"written_by", str("A model (default), or a person, for words the user gave you.",
                                               {"model", "person"})},
                            {"model", str("Name of the model that wrote it (default: your client's name).")},
                            {"reviewed", yes("The user has checked it.")}}, {"kind", "text"}))}},
               {"texts"}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            QString error;
            const int f = frameFrom(args, &error);
            if (f < 0)
                return McpResult::fail(error);
            w->textPanel->commitPending();
            const QVector<ImageText> before = std::as_const(w->project).annotationsAt(f).texts();
            QVector<ImageText> texts;
            if (args.value("append").toBool())
                texts = before;
            for (const QJsonValue &v : args.value("texts").toArray()) {
                ImageText text;
                text.kind = v["kind"].toString() == "question" ? ImageText::Kind::Question
                            : v["kind"].toString() == "ocr" ? ImageText::Kind::Ocr : ImageText::Kind::Caption;
                text.text = v["text"].toString().trimmed();
                text.answer = v["answer"].toString().trimmed();
                text.language = v["language"].toString("en");
                if (text.text.isEmpty())
                    return McpResult::fail("A text is empty.");
                if (text.kind == ImageText::Kind::Question && text.answer.isEmpty())
                    return McpResult::fail("A question needs an answer.");
                std::optional<TextOrigin> known;
                for (const ImageText &old : before) {
                    if (old.kind == text.kind && old.text == text.text && old.answer == text.answer)
                        known = old.origin;
                }
                text.origin = originFrom(v.toObject(), QString(), known);
                texts.append(text);
            }
            showFrame(f);
            w->onImageTextsEdited(f, texts);
            return McpResult::ok(frameJson(f, true));
        }));
}

void McpTools::addClassTools()
{
    const Prop canBe{"can_be", list("How the class may be drawn (default: any way).", str("", kShapeTypes), 1)};
    const Prop color{"color", str("Colour as #rrggbb.")};
    const Prop skeleton{"skeleton", str("Name of the skeleton its poses use (see add_skeleton).")};
    // What fine-tuning sets for vision-language models call it.
    const Prop trainingName{"training_name", str("What datasets for vision-language models call it: everyday words. Two classes "
                                                 "with the same one become one class there. Empty for the class's own name.")};
    const Prop trainingPlural{"training_plural", str("Several of them, for \"How many ...?\". Empty to work it out; the same "
                                                     "as the name for what nobody counts, such as vegetation.")};
    const Prop otherWords{"other_words", list("Other words for it, used in some questions.", str("Word"), 0, 20)};
    const Prop hindiName{"hindi_name", str("Its name in Hindi, for questions in Hindi. Empty to remove it.")};
    const Prop hindiPlural{"hindi_plural", str("The Hindi form that goes before \"की संख्या\", such as कारों for कार. Empty to "
                                               "work it out.")};

    const Prop fieldsProp{"fields", list("What is said about every object of the class; replaces the fields it had. Shapes "
                                         "keep their values in attributes, under the field's name.",
                                         object({{"name", str("Such as colour or damaged.")},
                                                 {"kind", str("Default choice.", {"choice", "yes_no", "number", "text"})},
                                                 {"choices", list("For choice: at least two.", str("Value"))},
                                                 {"may_change", yes("On a track it may change from keyframe to keyframe.")}},
                                                {"name"}))};

    // The project's own layouts, and the person one every project starts with.
    const auto skeletons = [this] {
        QVector<KeypointTemplate> all = std::as_const(w->project).labelSchema().keypointTemplates();
        if (!std::as_const(w->project).labelSchema().findKeypointTemplate(KeypointTemplate::coco17Id()))
            all.prepend(KeypointTemplate::coco17());
        return all;
    };
    // Checks everything before changing anything, so a refusal changes nothing.
    const auto apply = [skeletons](LabelSchema &schema, int id, const QJsonObject &args, QString *error) {
        const QColor chosen(args.value("color").toString());
        if (args.contains("color") && !chosen.isValid()) {
            *error = "The colour must look like #35f5c5.";
            return false;
        }
        const QString name = args.value("new_name").toString().trimmed();
        if (args.contains("new_name")) {
            const LabelClass *taken = schema.findClassByName(name);
            if (name.isEmpty() || (taken && taken->id != id)) {
                *error = "That name is empty or already used.";
                return false;
            }
        }
        QString skeletonId;
        if (args.contains("skeleton")) {
            const QString wanted = args.value("skeleton").toString();
            bool found = false;
            for (const KeypointTemplate &t : skeletons()) {
                if (!found && (t.name.compare(wanted, Qt::CaseInsensitive) == 0 || t.id == wanted)) {
                    found = true;
                    // The person layout is what a class without one uses.
                    skeletonId = schema.findKeypointTemplate(t.id) ? t.id : QString();
                }
            }
            if (!found) {
                *error = "There is no such skeleton. See list_skeletons.";
                return false;
            }
        }
        QVector<ClassField> fields;
        for (const QJsonValue &v : args.value("fields").toArray()) {
            ClassField field;
            field.name = v["name"].toString().simplified();
            field.kind = ClassField::kindFromString(v["kind"].toString("choice"));
            for (const QJsonValue &choice : v["choices"].toArray())
                field.choices.append(choice.toString().simplified());
            field.choices.removeAll(QString());
            field.mayChange = v["may_change"].toBool();
            const bool twice = std::any_of(fields.cbegin(), fields.cend(), [&](const ClassField &other) {
                return other.name.compare(field.name, Qt::CaseInsensitive) == 0;
            });
            if (!ClassField::isGoodName(field.name) || twice) {
                *error = QString("A field cannot be called \"%1\": the name is empty, used twice or taken.").arg(field.name);
                return false;
            }
            if (field.kind == ClassField::Kind::Choice && field.choices.size() < 2) {
                *error = QString("The field \"%1\" needs at least two choices.").arg(field.name);
                return false;
            }
            fields.append(field);
        }
        if (args.contains("color"))
            schema.setClassColor(id, chosen);
        if (args.contains("can_be"))
            schema.setClassAllowedTypes(id, flagsFrom(args.value("can_be").toArray()));
        if (args.contains("skeleton"))
            schema.setClassKeypointTemplate(id, skeletonId);
        if (args.contains("new_name"))
            schema.renameClass(id, name);
        ClassWords words = schema.findClass(id)->words;
        if (args.contains("training_name"))
            words.name = args.value("training_name").toString().simplified();
        if (args.contains("training_plural"))
            words.plural = args.value("training_plural").toString().simplified();
        if (args.contains("other_words")) {
            words.synonyms.clear();
            for (const QJsonValue &v : args.value("other_words").toArray()) {
                if (!v.toString().simplified().isEmpty())
                    words.synonyms.append(v.toString().simplified());
            }
        }
        if (args.contains("hindi_name")) {
            words.translations.remove("hi");
            if (!args.value("hindi_name").toString().simplified().isEmpty())
                words.translations.insert("hi", args.value("hindi_name").toString().simplified());
        }
        if (args.contains("hindi_plural")) {
            words.translatedPlurals.remove("hi");
            if (!args.value("hindi_plural").toString().simplified().isEmpty())
                words.translatedPlurals.insert("hi", args.value("hindi_plural").toString().simplified());
        }
        schema.setClassWords(id, words);
        if (args.contains("fields"))
            schema.setClassFields(id, fields);
        return true;
    };

    add("add_class", "Add a class", "Adds a label class.",
        object({{"name", str("Class name.")}, color, canBe, skeleton, trainingName, trainingPlural, otherWords, hindiName,
                hindiPlural, fieldsProp},
               {"name"}), NeedBoth, false, false,
        Simple([this, apply](const QJsonObject &args) {
            const QString name = args.value("name").toString().trimmed();
            LabelSchema &schema = w->project.labelSchema();
            if (name.isEmpty())
                return McpResult::fail("The class needs a name.");
            if (schema.findClassByName(name))
                return McpResult::fail(QString("There is already a class \"%1\".").arg(name));
            const int id = schema.addClass(name, LabelSchema::suggestedColorForIndex(int(schema.classes().size())));
            QString error;
            if (!apply(schema, id, args, &error)) {
                schema.removeClass(id);
                return McpResult::fail(error);
            }
            classesChanged();
            return McpResult::ok(classesJson());
        }));

    add("edit_class", "Change a class", "Renames or recolours a class, changes how it may be drawn, sets what training "
        "data calls it, or which fields its objects have. Undo takes it back.",
        object({{"name", str("The class.")}, {"new_name", str("New name.")}, color, canBe, skeleton, trainingName,
                trainingPlural, otherWords, hindiName, hindiPlural, fieldsProp}, {"name"}),
        NeedBoth, false, false, Simple([this, apply](const QJsonObject &args) {
            LabelSchema schema = std::as_const(w->project).labelSchema();
            const LabelClass *label = schema.findClassByName(args.value("name").toString());
            if (!label)
                return McpResult::fail("There is no such class.");
            const int id = label->id;
            QString error;
            if (!apply(schema, id, args, &error))
                return McpResult::fail(error);
            w->annotations->changeLabelClass(*schema.findClass(id));
            return McpResult::ok(classesJson());
        }));

    add("remove_class", "Remove a class", "Removes a class together with every shape and track of it. Undo brings all of it back.",
        object({{"name", str("The class.")}, {"remove_shapes", yes("Confirm when the class is in use.")}}, {"name"}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            const LabelClass *label = std::as_const(w->project).labelSchema().findClassByName(args.value("name").toString());
            if (!label)
                return McpResult::fail("There is no such class.");
            const auto usage = w->annotations->labelUsage(label->id);
            if (usage.isUsed() && !args.value("remove_shapes").toBool())
                return McpResult::fail(QString("%1 shape(s) and %2 track(s) use this class. Pass remove_shapes: true to "
                                               "remove them too.").arg(usage.frameShapes).arg(usage.tracks));
            w->annotations->removeLabelClass(label->id);
            return McpResult::ok(classesJson());
        }));

    add("list_question_wordings", "List question wordings",
        "How the questions made from boxes are worded in datasets for vision-language models, per question and language.",
        object({}), NeedBoth, true, false, Simple([this](const QJsonObject &) {
            QJsonArray questions;
            for (BoxQuestion question : QuestionWordings::all()) {
                QJsonObject one{{"question", QuestionWordings::key(question)}};
                for (const QString &language : QuestionWordings::languages())
                    one.insert(language, QJsonArray::fromStringList(w->project.questionWordings().of(question, language)));
                questions.append(one);
            }
            return McpResult::ok({{"questions", questions}});
        }));

    add("set_question_wordings", "Set question wordings",
        "Replaces the wordings of one of the questions made from boxes. The answers are worked out from the boxes whatever "
        "the wording. In them {class} stands for the class, {a} for it with a or an, {classes} for several; {first}, "
        "{second} and {side} for questions about two objects.",
        object({{"question", str("Which one.", {"present", "count", "list", "side_yes_no", "side", "place"})},
                {"language", str("Default en.", {"en", "hi"})},
                {"wordings", list("The wordings; none to go back to the built-in ones.", str("Wording"), 0, 50)}},
               {"question", "wordings"}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            BoxQuestion question = BoxQuestion::Present;
            QuestionWordings::fromKey(args.value("question").toString(), &question);
            QStringList wordings;
            for (const QJsonValue &v : args.value("wordings").toArray()) {
                const QString wording = v.toString().simplified();
                const QString problem = QuestionWordings::problemWith(question, wording);
                if (wording.isEmpty() || !problem.isEmpty())
                    return McpResult::fail(wording.isEmpty() ? QString("A wording is empty.") : problem);
                wordings.append(wording);
            }
            QuestionWordings all = w->project.questionWordings();
            const QString language = args.value("language").toString("en");
            all.set(question, language, wordings);
            w->project.setQuestionWordings(all);
            w->unsavedOutsideUndo = true;
            w->updateWindowModifiedState();
            return McpResult::ok({{"wordings", QJsonArray::fromStringList(all.of(question, language))}});
        }));

    add("list_skeletons", "List skeletons", "The named keypoint layouts poses can use.",
        object({}), NeedNothing, true, false, Simple([skeletons](const QJsonObject &) {
            QJsonArray list;
            for (const KeypointTemplate &t : skeletons()) {
                QJsonArray edges;
                for (const auto &e : t.edges)
                    edges.append(QJsonArray{e.first + 1, e.second + 1});
                list.append(QJsonObject{{"name", t.name}, {"points", QJsonArray::fromStringList(t.pointNames)}, {"lines", edges}});
            }
            return McpResult::ok({{"skeletons", list}});
        }));

    add("add_skeleton", "Add a skeleton", "Defines a keypoint layout: named points, and the lines drawn between them.",
        object({{"name", str("Skeleton name.")}, {"points", list("Point names in order.", str("Name"), 1, 500)},
                {"lines", list("Pairs of point numbers, from 1.", list("", whole("Point number", 1), 2, 2))}}, {"name", "points"}),
        NeedBoth, false, false, Simple([this, skeletons](const QJsonObject &args) {
            const QString name = args.value("name").toString().trimmed();
            LabelSchema &schema = w->project.labelSchema();
            const QString id = "custom-" + name.toLower().simplified().replace(' ', '-');
            const QVector<KeypointTemplate> known = skeletons();
            if (name.isEmpty() || std::any_of(known.begin(), known.end(), [&](const KeypointTemplate &t) {
                    return t.id == id || t.name.compare(name, Qt::CaseInsensitive) == 0; }))
                return McpResult::fail("The name is empty or already used.");
            QStringList points;
            for (const QJsonValue &v : args.value("points").toArray())
                points << v.toString().trimmed();
            if (points.contains(QString()) || QSet<QString>(points.begin(), points.end()).size() != points.size())
                return McpResult::fail("Point names must be filled in and different.");
            QVector<QPair<int, int>> edges;
            for (const QJsonValue &v : args.value("lines").toArray()) {
                const int a = v[0].toInt() - 1, b = v[1].toInt() - 1;
                if (a >= points.size() || b >= points.size() || a == b)
                    return McpResult::fail("A line names a point that is not there.");
                edges.append({a, b});
            }
            schema.addKeypointTemplate(KeypointTemplate::fromNames(id, name, points, edges));
            classesChanged();
            return McpResult::ok({{"added", name}, {"points", int(points.size())}});
        }));
}
