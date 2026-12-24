// Chats about clips and several images, and timed events.
#include "mcptools_p.h"

#include "../ai/trainrun.h"
#include "../core/annotationcontroller.h"
#include "../io/modelanswers.h"
#include "../picannotate.h"
#include "../ui/textpanel.h"
#include "mcpaccess.h"

#include <QDir>

#include <cmath>

using namespace McpSchema;

void McpTools::addMediaTools()
{
    const auto chatJson = [](const Conversation &c) {
        QJsonArray turns;
        for (const Conversation::Turn &turn : c.turns)
            turns.append(QJsonObject{{"question", turn.question}, {"answer", turn.answer}});
        QJsonObject out{{"id", c.id}, {"turns", turns}, {"language", c.language}, {"reviewed", c.origin.reviewed}};
        if (c.kind == Conversation::Kind::Clip) {
            out.insert("from_frame", c.from + 1);
            out.insert("to_frame", c.to + 1);
        } else {
            QJsonArray frames;
            for (int f : c.frames)
                frames.append(f + 1);
            out.insert("frames", frames);
        }
        return out;
    };
    const auto eventJson = [](const TimedEvent &e) {
        return QJsonObject{{"id", e.id}, {"from_frame", e.from + 1}, {"to_frame", e.to + 1}, {"text", e.text},
                           {"language", e.language}, {"reviewed", e.origin.reviewed}};
    };

    add("list_chats_and_events", "Read chats and timed events",
        "Chats about a stretch of video, about several images or with several questions, and events with their first and last "
        "frame. They train the models that take more than one image: qwen, gemma4 and internvl.",
        object({}), NeedSource, true, false, Simple([this, chatJson, eventJson](const QJsonObject &) {
            const MediaTexts &media = std::as_const(w->project).mediaTexts();
            QJsonArray chats, events;
            for (const Conversation &c : media.conversations)
                chats.append(chatJson(c));
            for (const TimedEvent &e : media.events)
                events.append(eventJson(e));
            return McpResult::ok({{"chats", chats}, {"events", events}, {"events_complete", media.eventsComplete},
                                  {"frames_per_second", w->project.clipRate()}});
        }));

    add("set_chat", "Write a chat about a clip or images",
        "Adds a chat, or changes the one with the id given. Give from_frame and to_frame for a stretch of video, or frames for "
        "one or more images. What an agent writes is a draft for the user to accept, unless reviewed_by_person says otherwise.",
        object({{"id", str("Of the chat to change; leave out for a new one.")},
                {"from_frame", whole("First frame of the clip, from 1.", 1)}, {"to_frame", whole("Last frame of the clip.", 1)},
                {"frames", list("The images, in the order the model gets them.", whole("Frame number, from 1", 1), 1, 32)},
                {"turns", list("Questions with their answers, in order.",
                               object({{"question", str("The question.")}, {"answer", str("The answer.")}}, {"question", "answer"}), 1, 30)},
                {"language", str("Code: en, hi ... (default en).")},
                {"reviewed_by_person", yes("A person wrote or checked this text.")}}, {"turns"}),
        NeedBoth, false, false, Simple([this, chatJson](const QJsonObject &args) {
            w->textPanel->commitPending();
            MediaTexts media = std::as_const(w->project).mediaTexts();
            const int count = w->project.frameCount();
            const int at = media.indexOfConversation(args.value("id").toString());
            if (args.contains("id") && at < 0)
                return McpResult::fail("There is no chat with this id.");
            Conversation c = at >= 0 ? media.conversations.at(at) : Conversation::aboutImages({});
            if (args.contains("frames")) {
                c.kind = Conversation::Kind::Images;
                c.frames.clear();
                for (const QJsonValue &v : args.value("frames").toArray())
                    c.frames.append(v.toInt() - 1);
            } else if (args.contains("from_frame") || args.contains("to_frame")) {
                if (w->project.clipRate() <= 0.0)
                    return McpResult::fail("A clip needs a video. For a folder with the frames of one, set its images per second with set_events first.");
                c.kind = Conversation::Kind::Clip;
                c.from = args.value("from_frame").toInt(c.from + 1) - 1;
                c.to = args.value("to_frame").toInt(c.to + 1) - 1;
                if (c.from > c.to || c.to >= count || c.from < 0)
                    return McpResult::fail(QString("from_frame must come before to_frame, and there are %1 frames.").arg(count));
            } else if (at < 0) {
                return McpResult::fail("Say what it is about: frames, or from_frame and to_frame.");
            }
            for (int f : std::as_const(c.frames)) {
                if (f < 0 || f >= count)
                    return McpResult::fail(QString("There is no frame %1.").arg(f + 1));
            }
            c.turns.clear();
            for (const QJsonValue &v : args.value("turns").toArray())
                c.turns.append({v["question"].toString().trimmed(), v["answer"].toString().trimmed()});
            c.language = args.value("language").toString(c.language);
            c.origin = args.value("reviewed_by_person").toBool() ? TextOrigin() : originFrom({}, QString(), std::nullopt);
            if (at >= 0)
                media.conversations[at] = c;
            else
                media.conversations.append(c);
            w->annotations->setMediaTexts(media, tr("Agent: chat"));
            return McpResult::ok(chatJson(c));
        }));

    add("set_events", "Mark timed events in a video",
        "Adds events, each with its first and last frame and what happens. Questions about when and what are made from them in "
        "the export. all_marked says that every event of these kinds is marked, so that the model may also be asked for a list "
        "and for things that do not happen.",
        object({{"add", list("The events.", object({{"from_frame", whole("First frame, from 1.", 1)}, {"to_frame", whole("Last frame.", 1)},
                                                     {"text", str("What happens, such as \"a man crosses the street\".")},
                                                     {"language", str("Code (default en).")}}, {"from_frame", "to_frame", "text"}), 1, 500)},
                {"all_marked", yes("Every event of these kinds in the video is marked.")},
                {"images_per_second", num("For a folder with the frames of a video: how many make a second.", 0, 240)},
                {"reviewed_by_person", yes("A person marked or checked these.")}}),
        NeedBoth, false, false, Simple([this, eventJson](const QJsonObject &args) {
            w->textPanel->commitPending();
            MediaTexts media = std::as_const(w->project).mediaTexts();
            if (args.contains("images_per_second"))
                media.imagesPerSecond = args.value("images_per_second").toDouble();
            if (args.contains("all_marked"))
                media.eventsComplete = args.value("all_marked").toBool();
            const double rate = w->project.isVideoSource() ? w->project.frameRate() : media.imagesPerSecond;
            QJsonArray added;
            for (const QJsonValue &v : args.value("add").toArray()) {
                if (rate <= 0.0)
                    return McpResult::fail("Events need a video, or images_per_second for a folder with the frames of one.");
                const int from = v["from_frame"].toInt() - 1, to = v["to_frame"].toInt() - 1;
                if (from < 0 || to < from || to >= w->project.frameCount())
                    return McpResult::fail(QString("Frames %1 to %2 are not a stretch of this video, which has %3.")
                                               .arg(from + 1).arg(to + 1).arg(w->project.frameCount()));
                TimedEvent e = TimedEvent::between(from, to, v["text"].toString().trimmed());
                if (e.isEmpty())
                    return McpResult::fail("An event needs a text.");
                e.language = v["language"].toString("en");
                e.origin = args.value("reviewed_by_person").toBool() ? TextOrigin() : originFrom({}, QString(), std::nullopt);
                media.events.append(e);
                added.append(eventJson(e));
            }
            w->annotations->setMediaTexts(media, tr("Agent: events"));
            return McpResult::ok({{"added", added}, {"events", int(media.events.size())}, {"events_complete", media.eventsComplete}});
        }));

    add("remove_chats_and_events", "Remove chats or events", "Removes chats and timed events by their id. One undo step.",
        object({{"ids", list("From list_chats_and_events.", str("Id"), 1)}}, {"ids"}), NeedBoth, false, true,
        Simple([this](const QJsonObject &args) {
            w->textPanel->commitPending();
            MediaTexts media = std::as_const(w->project).mediaTexts();
            int removed = 0;
            for (const QJsonValue &v : args.value("ids").toArray()) {
                if (const int c = media.indexOfConversation(v.toString()); c >= 0) {
                    media.conversations.removeAt(c);
                    ++removed;
                } else if (const int e = media.indexOfEvent(v.toString()); e >= 0) {
                    media.events.removeAt(e);
                    ++removed;
                }
            }
            if (removed == 0)
                return McpResult::fail("None of these ids exists.");
            w->annotations->setMediaTexts(media, tr("Agent: remove chats and events"));
            return McpResult::ok({{"removed", removed}});
        }));

    // Reading only. Starting one runs a program from a folder that agents may write to,
    // which is for the person at the computer.
    add("training_status", "How a training goes",
        "The training of a vision-language model in an exported dataset's folder, or of a detector in its own: the step it is at, the loss, "
        "the time left, and the scores when it is done. The user starts and stops trainings in AI > Train a Vision-Language Model and "
        "AI > Train a Detector.",
        object({{"folder", str("Full path of the exported dataset.")}}, {"folder"}), NeedNothing, true, false,
        Simple([](const QJsonObject &args) {
            QString error;
            const QString path = args.value("folder").toString();
            if (!McpAccess::isAllowed(path, &error))
                return McpResult::fail(error);
            const QDir folder(McpAccess::resolved(path));
            TrainRun run;
            bool found = false;
            for (const QString &name : folder.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
                found = found || run.attach(folder.filePath(name));
            if (!found)
                return McpResult::fail("Nothing was trained in this folder yet.");
            static const char *const states[] = {"none", "starting", "training", "scoring", "stopping", "done", "stopped", "failed"};
            const TrainRun::Progress &p = run.progress();
            QJsonObject out{{"state", states[int(run.state())]}, {"model", p.model}, {"step", p.step}, {"steps", p.steps},
                            {"output_folder", run.output()}, {"runs_on", p.gpu.isEmpty() ? "processor" : p.gpu}};
            if (!p.loss.isEmpty())
                out.insert("loss", p.loss.last().y());
            if (run.secondsLeft() > 0)
                out.insert("minutes_left", std::round(run.secondsLeft() / 6.0) / 10.0);
            if (!run.error().isEmpty())
                out.insert("error", run.error());
            QJsonArray scores;
            for (const TrainRun::Score &score : p.scores)
                scores.append(QJsonObject{{"kind", score.task}, {"samples", score.samples}, {"score", score.text}});
            if (!scores.isEmpty())
                out.insert("scores", scores);
            if (!p.measured.isEmpty()) {
                QJsonArray after;
                for (const QPointF &one : p.measured)
                    after.append(std::round(one.y() * 1000.0) / 1000.0);
                out.insert("measure", p.measure);
                out.insert("after_each_epoch", after);
            }
            if (!p.detectorScores.isEmpty())
                out.insert("detector_scores", p.detectorScores);
            if (!p.modelPath.isEmpty())
                out.insert("trained_model", p.modelPath);
            if (!p.answersPath.isEmpty())
                out.insert("answers_file", p.answersPath);
            return McpResult::ok(out);
        }));

    add("compare_model_answers", "Compare a trained model with the labels",
        "Reads answers_val.jsonl, which a training script leaves in the folder of the trained model, and compares it with the "
        "labels as they are now: per class how many were found and how many are right, and the images that differ most. What "
        "the model found and nobody labelled is often a missing label.",
        object({{"path", str("Full path of the answers file.")}, {"most_images", whole("How many images to list (default 20).", 1, 200)}},
               {"path"}),
        NeedBoth, true, false, Simple([this](const QJsonObject &args) {
            QString error;
            const QString path = args.value("path").toString();
            if (!McpAccess::isAllowed(path, &error))
                return McpResult::fail(error);
            const ModelAnswers::Result result = ModelAnswers::compare(w->project, McpAccess::resolved(path));
            if (!result.ok)
                return McpResult::fail(result.error);
            QJsonArray classes, images, texts;
            for (const ModelAnswers::ClassResult &c : result.classes) {
                classes.append(QJsonObject{{"class", c.name}, {"labelled", c.labelled}, {"found", c.found}, {"right", c.right},
                                           {"precision", std::round(c.precision() * 1000) / 1000}, {"recall", std::round(c.recall() * 1000) / 1000}});
            }
            const QVector<AnnoShape> none;
            const int most = args.value("most_images").toInt(20);
            for (int i = 0; i < result.images.size() && i < most; ++i) {
                const ModelAnswers::Image &image = result.images.at(i);
                if (image.differences() == 0)
                    break;
                const QVector<AnnoShape> shapes = w->project.resolvedShapes(image.frame);
                QJsonArray missed, extra;
                for (int s : image.missed)
                    missed.append(shapeRef(shapes.at(s)));
                for (int f : image.extra) {
                    const ModelAnswers::Found &found = image.found.at(f);
                    extra.append(QJsonObject{{"class", found.label},
                                             {"box", QJsonArray{std::round(found.box.x()), std::round(found.box.y()),
                                                                std::round(found.box.width()), std::round(found.box.height())}}});
                }
                images.append(QJsonObject{{"frame", image.frame + 1}, {"labelled_but_not_found", missed}, {"found_but_not_labelled", extra},
                                          {"named_differently", int(image.otherClass.size())}, {"right", int(image.right.size())}});
            }
            for (int i = 0; i < result.texts.size() && i < most && !result.texts.at(i).right; ++i) {
                const ModelAnswers::Text &text = result.texts.at(i);
                texts.append(QJsonObject{{"frame", text.frame + 1}, {"asked", text.prompt.left(300)}, {"label", text.want.left(300)},
                                         {"model", text.got.left(300)}});
            }
            return McpResult::ok({{"classes", classes}, {"images", images}, {"texts_right", result.textsRight},
                                  {"texts", int(result.texts.size())}, {"different_texts", texts},
                                  {"answers_about_other_images", result.otherImages}});
        }));
}
