// Texts written by a vision-language model on the user's own server, as drafts.
#include "mcptools_p.h"

#include "../ai/chatserver.h"
#include "../ai/draftwriter.h"
#include "../core/annotationcontroller.h"
#include "../picannotate.h"
#include "../ui/textpanel.h"

using namespace McpSchema;

void McpTools::addDraftTools()
{
    const Prop serverProp{"server", str("The server's address, such as http://localhost:11434/v1 for Ollama. Default: the one "
                                        "set in the app. Only this computer and private networks are allowed.")};
    const Prop serviceProp{"service", str("Instead of server: the id of a service from list_ai_models. Services on the internet work only when the user has "
                                          "switched them on and allowed agents to use them.")};
    const auto settingsFrom = [](const QJsonObject &args) {
        ChatServer::Settings settings = ChatServer::Settings::saved();
        if (args.contains("server")) {
            settings.url = args.value("server").toString().trimmed();
            settings.service.clear();
        }
        if (const AiService service = AiServices::byId(args.value("service").toString()); service.isValid())
            settings.setService(service);
        if (args.contains("model"))
            settings.model = args.value("model").toString().trimmed();
        if (args.contains("images_at_once"))
            settings.atOnce = args.value("images_at_once").toInt();
        return settings;
    };

    add("list_ai_models", "AI models for drafts",
        "The models of the local AI server (Ollama, LM Studio, llama.cpp, vLLM) that write_drafts can use.",
        object({serverProp, serviceProp}), NeedNothing, true, false,
        Handler([this, settingsFrom](const QJsonObject &args, const McpDone &done) {
            auto *server = new ChatServer(this);
            const ChatServer::Settings settings = settingsFrom(args);
            server->listModels(settings, [server, settings, done](const QStringList &models, const QString &error) {
                server->deleteLater();
                if (!error.isEmpty()) {
                    done(McpResult::fail(error));
                    return;
                }
                QJsonArray services;
                for (const AiService &one : AiServices::all())
                    services.append(QJsonObject{{"service", one.id}, {"name", one.name}, {"on_the_internet", !one.isLocal()}, {"agents_may_use_it", one.isLocal() || (one.enabled && one.forAgents)}});
                done(McpResult::ok({{"server", settings.url}, {"models", QJsonArray::fromStringList(models)},
                                    {"chosen", settings.model}, {"services", services}}));
            });
        }));

    add("write_drafts", "Write texts with a local AI model",
        "Has a vision-language model on the user's own server write captions, questions with answers or phrases for shapes, "
        "and reads the text in images with the built-in reader or that model. Everything is a draft, left out of training "
        "sets until a person accepts or corrects it in the Text panel. Write texts of your own with set_image_texts "
        "instead when you can see the image yourself.",
        object({frames("The frames (default: the current one)."), {"all_frames", yes("Every frame.")},
                {"captions", yes("A caption for each image.")},
                {"questions", whole("How many questions with answers for each image.", 0, 10)},
                {"phrases", yes("A phrase that picks out each shape that has no text yet.")},
                {"read_text", str("Also read the text in the images: with the built-in reader for Hindi and English, or with "
                                  "the model.", {"reader", "model"})},
                {"text_class", str("With the reader: also draw a shape of this class around each line, with its words.")},
                {"languages", list("Of captions, questions and phrases (default en).", str("Code", {"en", "hi"}), 1)},
                {"about", str("What the model should know about the images, such as \"thermal images from a car\".")},
                {"only_missing", yes("Leave out what an image has already (default true).")},
                {"use_labels", yes("Tell the model what is labelled (default true).")},
                {"model", str("One of list_ai_models. Default: the one chosen in the app.")}, serverProp, serviceProp,
                {"images_at_once", whole("How many images are sent at the same time.", 1, 32)}, wait()}),
        NeedBoth, false, false,
        Handler([this, settingsFrom](const QJsonObject &args, const McpDone &done) {
            QList<int> list;
            if (args.value("all_frames").toBool()) {
                for (int f = 0; f < w->project.frameCount(); ++f)
                    list << f;
            } else {
                for (const QJsonValue &v : args.value("frames").toArray({w->project.currentIndex() + 1})) {
                    if (v.toInt() > w->project.frameCount()) {
                        done(McpResult::fail(QString("There is no frame %1.").arg(v.toInt())));
                        return;
                    }
                    list << v.toInt() - 1;
                }
            }
            DraftWriter::Options options;
            options.captions = args.value("captions").toBool();
            options.questions = args.value("questions").toInt();
            options.phrases = args.value("phrases").toBool();
            const QString words = args.value("read_text").toString();
            options.words = words == "reader" ? DraftWriter::Words::Reader
                            : words == "model" ? DraftWriter::Words::Model : DraftWriter::Words::None;
            if (options.isEmpty()) {
                done(McpResult::fail("Say what to write: captions, questions, phrases or read_text."));
                return;
            }
            if (args.contains("text_class")) {
                const LabelClass *label = std::as_const(w->project).labelSchema().findClassByName(args.value("text_class").toString());
                if (!label || options.words != DraftWriter::Words::Reader) {
                    done(McpResult::fail(label ? "text_class goes with read_text: \"reader\"."
                                               : "There is no class with the name given as text_class. Add it with add_class first."));
                    return;
                }
                options.wordShapes = true;
                options.wordClass = label->id;
            }
            if (args.contains("languages")) {
                options.languages.clear();
                for (const QJsonValue &v : args.value("languages").toArray())
                    options.languages << v.toString();
                options.languages.removeDuplicates();
            }
            options.about = args.value("about").toString();
            options.onlyMissing = args.value("only_missing").toBool(true);
            options.useLabels = args.value("use_labels").toBool(true);

            w->textPanel->commitPending();
            QString error;
            if (!w->draftWriter->start(list, options, settingsFrom(args), &error)) {
                done(McpResult::fail(error));
                return;
            }
            const auto job = startJob("drafts", int(list.size()));
            auto links = std::make_shared<QList<QMetaObject::Connection>>();
            *links << connect(w->draftWriter, &DraftWriter::progress, this, [this, job](int n, int total) {
                job->done = n;
                job->total = total;
                job->message = QString("%1 draft(s) so far").arg(w->draftWriter->summary().texts + w->draftWriter->summary().phrases);
            });
            *links << connect(w->draftWriter, &DraftWriter::finished, this, [this, job, list] {
                const DraftWriter::Summary &so = w->draftWriter->summary();
                QJsonObject out{{"images_done", so.frames}, {"texts_written", so.texts}, {"phrases_written", so.phrases},
                                {"shapes_added", so.shapes}};
                if (!so.problems.isEmpty())
                    out.insert("left_out", QJsonArray::fromStringList(so.problems));
                if (list.size() == 1) {
                    QJsonArray texts;
                    for (const ImageText &text : std::as_const(w->project).annotationsAt(list.first()).texts())
                        texts.append(text.toJson());
                    out.insert("texts", texts);
                }
                out.insert("note", "These are drafts: the user accepts or corrects them in the Text panel (key N goes to the next).");
                finishJob(job, out, job->cancelled ? QString() : so.error);
            });
            job->cleanup = [links] {
                for (const auto &link : std::as_const(*links))
                    disconnect(link);
            };
            job->cancel = [this] { w->draftWriter->stop(); };
            answerWhenDone(job, waitSeconds(args), done);
        }));

    add("discard_drafts", "Remove drafts",
        "Removes the texts by a model that nobody has accepted yet, from one frame or from all. One undo step.",
        object({frame(" Ignored with all."), {"all", yes("From every frame.")}}), NeedBoth, false, true,
        Simple([this](const QJsonObject &args) {
            int f = -1;
            if (!args.value("all").toBool()) {
                QString error;
                f = frameFrom(args, &error);
                if (f < 0)
                    return McpResult::fail(error);
            }
            w->textPanel->commitPending();
            return McpResult::ok({{"removed", DraftWriter::discardDrafts(&w->project, w->annotations, f)}});
        }));
}
