// Opening, saving, importing, exporting; frames; classes.
#include "mcptools_p.h"

#include "mcpaccess.h"

#include "../ai/paligemmamaskencoder.h"
#include "../ai/predictionstore.h"
#include "../core/annotationcontroller.h"
#include "../io/datasetbuilder.h"
#include "../io/datasetimporter.h"
#include "../io/formatregistry.h"
#include "../picannotate.h"
#include "../ui/annotationgraphicsview.h"
#include "../ui/framelistpanel.h"
#include "../ui/framenavigator.h"
#include "../ui/labelpanel.h"
#include "../ui/progressrunner.h"
#include "../ui/textpanel.h"
#include "../ai/clipcontroller.h"
#include "ui_picannotate.h"

#include <QDir>
#include <QFileInfo>
#include <QThread>
#include <QTimer>
#include <QUndoStack>

using namespace McpSchema;

namespace {

const QStringList kShapeTypes{"box", "polygon", "polyline", "keypoint", "skeleton"};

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
    if (!report.warnings.isEmpty())
        out.insert("notes", QJsonArray::fromStringList(report.warnings));
    return out;
}

const QString kDiscardHint =
    "The open project has unsaved changes. Save them first with save_project, or pass "
    "discard_unsaved: true to lose them.";

} // namespace

void McpTools::addProjectTools()
{
    const Prop discard{"discard_unsaved", yes("Go ahead even if the open project has unsaved "
                                              "changes, losing them.")};

    add("get_state", "Look at the project",
        "What is open: the source, frame count, current frame, classes, unsaved changes, and the "
        "folders agents may use. Start here.",
        object({}), NeedNothing, true, false,
        Simple([this](const QJsonObject &) { return McpResult::ok(stateJson()); }));

    add("open_source", "Open images, a video or a project",
        "Opens a folder of images, one image, a video, or a PicAnnotate project (.json), replacing "
        "what is open.",
        object({{"path", str("Full path to the folder, image, video or project file.")},
                {"source_path", str("For a project whose images or video have moved: where they are now.")},
                discard}, {"path"}),
        NeedIdle, false, true, Simple([this](const QJsonObject &args) {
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
            w->textPanel->commitPending();
            if (w->hasUnsavedChanges() && !args.value("discard_unsaved").toBool())
                return McpResult::fail(kDiscardHint);

            static const QStringList kVideo{"mp4", "avi", "mov", "mkv", "webm", "m4v", "wmv"};
            const QString suffix = info.suffix().toLower();
            QString projectPath;
            QStringList notes;
            bool ok = false;
            if (info.isDir()) {
                ok = w->project.openFolder(path, &error);
                const QString saved = QDir(path).filePath("annotations.json");
                if (ok && QFileInfo::exists(saved) && Project::isProjectFile(saved))
                    notes << QString("This folder has saved annotations; open \"%1\" to load them.").arg(saved);
            } else if (suffix == "json") {
                const ProjectLoadResult result = w->project.loadProject(
                    path, moved.isEmpty() ? QString() : McpAccess::resolved(moved));
                ok = result.ok;
                error = result.error;
                notes = result.warnings;
                if (!ok && result.sourceMissing)
                    error += QString(" It was recorded at \"%1\". Pass source_path with where it is "
                                     "now.").arg(result.recordedPath);
                projectPath = path;
            } else if (kVideo.contains(suffix)) {
                ok = w->project.openVideo(path, &error);
            } else {
                ok = w->project.openImage(path, &error);
            }
            if (!ok)
                return McpResult::fail(error.isEmpty() ? QString("\"%1\" could not be opened.").arg(given) : error);
            afterSourceOpened(projectPath);
            QJsonObject out = stateJson();
            if (!notes.isEmpty())
                out.insert("notes", QJsonArray::fromStringList(notes));
            return McpResult::ok(out);
        }));

    add("save_project", "Save the project",
        "Saves to the project's own file, or to `path` (a .json file).",
        object({{"path", str("Full path of the project file. Needed the first time a project is saved.")},
                {"overwrite", yes("Replace a different file that already exists at path.")}}),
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
            if (!own && QFileInfo::exists(path) && !args.value("overwrite").toBool())
                return McpResult::fail(QString("\"%1\" already exists. Choose another name or pass "
                                               "overwrite: true.").arg(path));
            if (!QFileInfo(QFileInfo(path).absolutePath()).isDir())
                return McpResult::fail(QString("The folder of \"%1\" does not exist.").arg(path));
            if (!w->saveProjectTo(path))
                return McpResult::fail("The project could not be saved.");
            return McpResult::ok({{"saved", path}});
        }));

    add("import_dataset", "Import labels from a dataset",
        "Reads COCO or YOLO labels into the project. Labels are matched to frames by file name; if "
        "the dataset has its own images elsewhere, they are opened instead. One undo step.",
        object({{"format", str("Dataset format.", formatIds(false))},
                {"path", str("COCO: the .json file. YOLO: the dataset folder or its data.yaml.")},
                {"replace_existing", yes("Replace the current annotations (default) or add to them.")},
                {"group_tracks", yes("Join annotations that share a track id into tracks (default true).")},
                discard}, {"format", "path"}),
        NeedIdle, false, true, Simple([this](const QJsonObject &args) {
            QString error;
            if (!McpAccess::isAllowed(args.value("path").toString(), &error))
                return McpResult::fail(error);
            const IDatasetFormat *format = FormatRegistry::formatById(args.value("format").toString());
            ImportOptions options;
            options.path = McpAccess::resolved(args.value("path").toString());
            if (!QFileInfo::exists(options.path))
                return McpResult::fail(QString("\"%1\" does not exist.").arg(options.path));
            options.replaceExisting = args.value("replace_existing").toBool(true);
            options.groupTracks = args.value("group_tracks").toBool(true);
            ImportedDataset dataset;
            const IoReport read = format->importDataset(options, &dataset);
            if (!read.ok)
                return McpResult::fail(read.error);
            if (DatasetImporter::opensNewSource(w->project, dataset)) {
                if (!McpAccess::isAllowed(dataset.imageDirectory, &error))
                    return McpResult::fail("The dataset's images: " + error);
                w->textPanel->commitPending();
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
        "Writes a training dataset: coco, yolo, or fine-tuning samples for PaliGemma and Gemma 4.",
        object({{"format", str("Dataset format.", formatIds(true))},
                {"output_folder", str("Full path of the folder to write into. Made if missing.")},
                {"task", str("What to write, for coco and yolo (default detection).",
                             {"detection", "oriented_detection", "segmentation", "keypoints"})},
                {"copy_images", yes("Write the images too (default true).")},
                {"validation_split", num("Share of frames held out for validation, 0 to 0.9 (default 0).", 0, 0.9)},
                {"test_split", num("Share of frames held out for testing (default 0).", 0, 0.9)},
                {"split_seed", whole("Same seed, same split (default 0).")},
                {"empty_frames", str("Frames without shapes: leave them out (default), include the ones "
                                     "marked done, or include all.", {"skip", "done_only", "all"})},
                {"replace_previous", yes("Delete an earlier export's files in the folder first.")},
                {"samples", list("PaliGemma and Gemma 4: which samples to write (default all).",
                                 str("", {"detect_all", "detect_per_class", "segment", "keypoints",
                                          "captions", "questions", "ocr", "region_text"}), 1)},
                {"absent_classes_per_image", whole("PaliGemma and Gemma 4: questions per image about a class "
                                                   "that is not on it (default 1).", 0, 20)},
                {"training_script", yes("PaliGemma and Gemma 4: include a starter training script (default true).")},
                wait()}, {"format", "output_folder"}),
        NeedBoth, false, true, Handler([this](const QJsonObject &args, const McpDone &done) {
            QString error;
            const QString folder = args.value("output_folder").toString();
            if (!McpAccess::isAllowed(folder, &error)) {
                done(McpResult::fail(error));
                return;
            }
            w->textPanel->commitPending();
            if (w->project.totalShapeCount() == 0 && w->project.annotatedFrameIndices().isEmpty()) {
                done(McpResult::fail("There are no annotations to export."));
                return;
            }
            const IDatasetFormat *format = FormatRegistry::formatById(args.value("format").toString());
            auto options = std::make_shared<ExportOptions>();
            options->outputDir = McpAccess::resolved(folder);
            const QString task = args.value("task").toString("detection");
            options->task = task == "oriented_detection" ? DatasetTask::OrientedDetection
                            : task == "segmentation"     ? DatasetTask::Segmentation
                            : task == "keypoints"        ? DatasetTask::Keypoints
                                                         : DatasetTask::Detection;
            if (!format->supportedTasks().isEmpty() && !format->supportedTasks().contains(options->task)) {
                done(McpResult::fail(QString("%1 does not support %2.").arg(format->displayName(), task)));
                return;
            }
            options->copyImages = args.value("copy_images").toBool(true) || w->project.isVideoSource();
            options->valSplit = args.value("validation_split").toDouble(0);
            options->testSplit = args.value("test_split").toDouble(0);
            if (options->valSplit + options->testSplit > 0.95) {
                done(McpResult::fail("The validation and test splits leave too little to train on."));
                return;
            }
            options->splitSeed = quint32(args.value("split_seed").toInt());
            const QString empty = args.value("empty_frames").toString("skip");
            options->emptyFrames = empty == "all" ? ExportOptions::EmptyFrames::All
                                   : empty == "done_only" ? ExportOptions::EmptyFrames::ReviewedOnly
                                                          : ExportOptions::EmptyFrames::Skip;
            if (args.contains("samples")) {
                const QJsonArray wanted = args.value("samples").toArray();
                Vlm::Options &r = options->vlm.records;
                r.detectAll = wanted.contains("detect_all");
                r.detectPerClass = wanted.contains("detect_per_class");
                r.segment = wanted.contains("segment");
                r.keypoints = wanted.contains("keypoints");
                r.captions = wanted.contains("captions");
                r.questions = wanted.contains("questions");
                r.ocr = wanted.contains("ocr");
                r.regionText = wanted.contains("region_text");
            }
            options->vlm.records.absentClassesPerImage = args.value("absent_classes_per_image").toInt(1);
            options->vlm.writeTrainingScript = args.value("training_script").toBool(true);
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

            // The export reads the project on a thread; the window shows its
            // progress and takes no edits meanwhile, as for the user's own.
            if (w->frameNavigator->isPlaying())
                w->frameNavigator->togglePlayback();
            w->clipController->cancel();
            const auto job = startJob("export", w->project.frameCount());
            answerWhenDone(job, waitSeconds(args), done);
            job->cancel = [job] { job->cancelled = true; };
            QTimer::singleShot(0, this, [this, job, format, options] {
                IoReport report;
                ProgressRunner::run(w, tr("Export %1").arg(format->displayName()),
                                    tr("Exporting frame %1 of %2..."),
                                    [&](const ProgressRunner::Progress &progress) {
                                        options->progress = [job, progress](int n, int total) {
                                            job->done = n;
                                            job->total = total;
                                            return progress(n, total) && !job->cancelled;
                                        };
                                        report = format->exportDataset(w->project, *options);
                                    });
                QJsonObject out = reportJson(report);
                out.insert("folder", options->outputDir);
                finishJob(job, out, report.ok ? QString() : report.error);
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
            w->textPanel->commitPending();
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
            connect(builder, &DatasetBuilder::finished, this, [this, job, thread, open](const BuildReport &report) {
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
                    if (w->project.openFolder(report.imageDirectory, &error))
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
            job->cancel();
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
        "Marks frames as done, in progress, skipped or unlabeled. A frame marked done with no shapes "
        "counts as a checked empty image in exports. One undo step.",
        object({frames("The frames (default: the current one)."),
                {"status", str("New status.", frameStatusNames())}}, {"status"}),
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
                updated.setStatus(status);
                w->annotations->setFrameAnnotations(f, updated, tr("Mark frame"));
            }
            w->annotations->endCompound();
            return McpResult::ok({{"frames_marked", int(list.size())}});
        }));

    add("set_image_texts", "Write captions, questions and image text",
        "Text about whole images, used by the PaliGemma and Gemma 4 exports: captions, questions with "
        "answers, and text visible in the image (ocr). Replaces the frame's texts unless append is true.",
        object({frame(), {"append", yes("Keep the frame's existing texts.")},
                {"texts", list("The texts; an empty list removes them all.",
                    object({{"kind", str("Kind of text.", {"caption", "question", "ocr"})},
                            {"text", str("The caption, question or visible text.")},
                            {"answer", str("For a question: its answer.")},
                            {"language", str("Language code such as en or hi (default en).")}}, {"kind", "text"}))}},
               {"texts"}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            QString error;
            const int f = frameFrom(args, &error);
            if (f < 0)
                return McpResult::fail(error);
            w->textPanel->commitPending();
            QVector<ImageText> texts;
            if (args.value("append").toBool())
                texts = std::as_const(w->project).annotationsAt(f).texts();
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

    const auto apply = [this](int id, const QJsonObject &args, QString *error) {
        LabelSchema &schema = w->project.labelSchema();
        if (args.contains("color")) {
            const QColor chosen(args.value("color").toString());
            if (!chosen.isValid()) {
                *error = "The colour must look like #35f5c5.";
                return false;
            }
            schema.setClassColor(id, chosen);
        }
        if (args.contains("can_be"))
            schema.setClassAllowedTypes(id, flagsFrom(args.value("can_be").toArray()));
        if (args.contains("skeleton")) {
            QString found;
            for (const KeypointTemplate &t : schema.keypointTemplates()) {
                if (t.name.compare(args.value("skeleton").toString(), Qt::CaseInsensitive) == 0 || t.id == args.value("skeleton").toString())
                    found = t.id;
            }
            if (found.isEmpty()) {
                *error = "There is no such skeleton. See list_skeletons.";
                return false;
            }
            schema.setClassKeypointTemplate(id, found);
        }
        return true;
    };

    add("add_class", "Add a class", "Adds a label class.",
        object({{"name", str("Class name.")}, color, canBe, skeleton}, {"name"}), NeedBoth, false, false,
        Simple([this, apply](const QJsonObject &args) {
            const QString name = args.value("name").toString().trimmed();
            LabelSchema &schema = w->project.labelSchema();
            if (name.isEmpty())
                return McpResult::fail("The class needs a name.");
            if (schema.findClassByName(name))
                return McpResult::fail(QString("There is already a class \"%1\".").arg(name));
            const int id = schema.addClass(name, LabelSchema::suggestedColorForIndex(int(schema.classes().size())));
            QString error;
            if (!apply(id, args, &error)) {
                schema.removeClass(id);
                return McpResult::fail(error);
            }
            classesChanged();
            return McpResult::ok(classesJson());
        }));

    add("edit_class", "Change a class", "Renames or recolours a class, or changes how it may be drawn.",
        object({{"name", str("The class.")}, {"new_name", str("New name.")}, color, canBe, skeleton}, {"name"}),
        NeedBoth, false, false, Simple([this, apply](const QJsonObject &args) {
            LabelSchema &schema = w->project.labelSchema();
            const LabelClass *label = schema.findClassByName(args.value("name").toString());
            if (!label)
                return McpResult::fail("There is no such class.");
            const int id = label->id;
            QString error;
            if (!apply(id, args, &error))
                return McpResult::fail(error);
            if (args.contains("new_name") && !schema.renameClass(id, args.value("new_name").toString().trimmed()))
                return McpResult::fail("That name is empty or already used.");
            classesChanged();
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

    add("list_skeletons", "List skeletons", "The named keypoint layouts poses can use.",
        object({}), NeedNothing, true, false, Simple([this](const QJsonObject &) {
            QJsonArray list;
            for (const KeypointTemplate &t : std::as_const(w->project).labelSchema().keypointTemplates()) {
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
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            const QString name = args.value("name").toString().trimmed();
            LabelSchema &schema = w->project.labelSchema();
            const QString id = "custom-" + name.toLower().simplified().replace(' ', '-');
            if (name.isEmpty() || schema.findKeypointTemplate(id))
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
