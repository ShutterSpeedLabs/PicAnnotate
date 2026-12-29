#include "chatserver.h"

#include "spending.h"
#include "keystore.h"

#include "../remote/remotelink.h"
#include "../remote/remotetunnel.h"

#include <QBuffer>
#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QTimer>

#include <algorithm>

namespace {

const QString kGroup = QStringLiteral("ai/chatServer");

// Models that think aloud do so before the answer, unless the server keeps it apart.
QString withoutThoughts(QString text)
{
    static const QRegularExpression thoughts(QStringLiteral("^\\s*<think>.*?</think>"),
                                             QRegularExpression::DotMatchesEverythingOption);
    return text.remove(thoughts).trimmed();
}

QUrl endpoint(const ChatServer::Settings &settings, const QString &path)
{
    QString base = settings.url.trimmed();
    while (base.endsWith(QLatin1Char('/')))
        base.chop(1);
    // One on another computer of the user's gets a port of this one, which leads there.
    return RemoteTunnel::reach(QUrl(base + path));
}

QString messageIn(const QByteArray &reply)
{
    const QJsonValue error = QJsonDocument::fromJson(reply).object().value(QStringLiteral("error"));
    return error.isObject() ? error[QStringLiteral("message")].toString() : error.toString();
}

// What a service said it does not take, by service and model: not sent to it again.
QHash<QString, QSet<QString>> &refusedParts()
{
    static QHash<QString, QSet<QString>> parts;
    return parts;
}

QString modelKey(const ChatServer::Settings &settings)
{
    return settings.target().id + QLatin1Char('/') + settings.model;
}

} // namespace

int ChatServer::s_waitMs = 0;
QString ChatServer::s_pretendInternet;

ChatServer::Settings ChatServer::Settings::saved()
{
    QSettings settings;
    settings.beginGroup(kGroup);
    Settings s;
    s.url = settings.value(QStringLiteral("url"), s.url).toString();
    s.model = settings.value(QStringLiteral("model")).toString();
    s.service = settings.value(QStringLiteral("service")).toString();
    s.atOnce = std::clamp(settings.value(QStringLiteral("atOnce"), s.atOnce).toInt(), 1, 32);
    s.timeoutSeconds = std::clamp(settings.value(QStringLiteral("timeout"), s.timeoutSeconds).toInt(), 10, 3600);
    s.longestSide = std::clamp(settings.value(QStringLiteral("longestSide"), s.longestSide).toInt(), 256, 4096);
    return s;
}

void ChatServer::Settings::save() const
{
    QSettings settings;
    settings.beginGroup(kGroup);
    settings.setValue(QStringLiteral("service"), service);
    settings.setValue(QStringLiteral("url"), url);
    settings.setValue(QStringLiteral("model"), model);
    settings.setValue(QStringLiteral("atOnce"), atOnce);
    settings.setValue(QStringLiteral("timeout"), timeoutSeconds);
    settings.setValue(QStringLiteral("longestSide"), longestSide);
}

AiService ChatServer::Settings::target() const
{
    AiService found = service.isEmpty() ? AiServices::byUrl(url) : AiServices::byId(service);
    if (!found.isValid()) {
        // An address of one's own network that has no name.
        found.id = QStringLiteral("local");
        found.name = QUrl(url).host();
        found.url = url;
        found.kind = AiService::Kind::Local;
    }
    return found;
}

void ChatServer::Settings::setService(const AiService &chosen)
{
    service = chosen.id;
    url = chosen.url;
    model = chosen.model;
}

void ChatCall::cancel()
{
    m_cancelled = true;
    if (m_reply)
        m_reply->abort();
    deleteLater();
}

ChatServer::ChatServer(QObject *parent)
    : QObject(parent)
    , m_network(new QNetworkAccessManager(this))
    , m_internet(new QNetworkAccessManager(this))
{
    // A redirect or a proxy could lead off the local network.
    m_network->setProxy(QNetworkProxy::NoProxy);
    m_network->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
    // And from a service, with the user's key, to somebody else.
    m_internet->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
}

bool ChatServer::mayAsk(const Settings &settings, QString *why)
{
    const QString refusal = AiServices::refusal(settings.target());
    if (why)
        *why = refusal;
    return refusal.isEmpty();
}

bool ChatServer::isLocal(const QUrl &url, QString *why)
{
    const auto refuse = [why](const QString &text) {
        if (why)
            *why = text;
        return false;
    };
    const QString scheme = url.scheme().toLower();
    if (!url.isValid() || url.host().isEmpty()
        || (scheme != QLatin1String("http") && scheme != QLatin1String("https"))) {
        return refuse(tr("\"%1\" is not the address of a server. Ollama's is http://localhost:11434/v1.")
                          .arg(url.toString()));
    }
    const QString host = url.host().toLower();
    if (RemoteTunnel::isTunnelled(url)) {
        if (RemoteComputers::byId(RemoteTunnel::computerOf(url)).isSetUp() || RemoteLink::s_instead)
            return true;
        return refuse(tr("This server is on a computer that is not in the list any more. Look in AI > Computers."));
    }
    if (!s_pretendInternet.isEmpty() && url.authority() == s_pretendInternet)
        return refuse(host);
    const QHostAddress address(host);
    const bool local = address.isNull()
                           // A name: this computer, or one that only a home or office network knows.
                           ? host == QLatin1String("localhost") || !host.contains(QLatin1Char('.'))
                                 || host.endsWith(QLatin1String(".localhost")) || host.endsWith(QLatin1String(".local"))
                                 || host.endsWith(QLatin1String(".lan")) || host.endsWith(QLatin1String(".home.arpa"))
                           : address.isLoopback() || address.isLinkLocal() || address.isPrivateUse()
                                 || address.isUniqueLocalUnicast();
    if (!local) {
        return refuse(tr("\"%1\" is not on this computer or your own network. Services on the internet are set up in "
                         "AI > AI Services.").arg(host));
    }
    return true;
}

QJsonObject ChatServer::strictSchema(const QJsonObject &schema)
{
    QJsonObject out = schema;
    // Limits that not every service knows; the answer is checked anyway.
    for (const char *key : {"minItems", "maxItems", "minimum", "maximum", "minLength", "maxLength", "pattern"})
        out.remove(QLatin1String(key));
    if (out.contains(QStringLiteral("properties"))) {
        QJsonObject properties = out.value(QStringLiteral("properties")).toObject();
        for (auto it = properties.begin(); it != properties.end(); ++it)
            it.value() = strictSchema(it.value().toObject());
        out[QStringLiteral("properties")] = properties;
        out[QStringLiteral("required")] = QJsonArray::fromStringList(properties.keys());
        out[QStringLiteral("additionalProperties")] = false;
    }
    if (out.contains(QStringLiteral("items")))
        out[QStringLiteral("items")] = strictSchema(out.value(QStringLiteral("items")).toObject());
    if (out.contains(QStringLiteral("anyOf"))) {
        QJsonArray choices;
        for (const QJsonValue &one : out.value(QStringLiteral("anyOf")).toArray())
            choices.append(strictSchema(one.toObject()));
        out[QStringLiteral("anyOf")] = choices;
    }
    return out;
}

QByteArray ChatServer::body(const Settings &settings, const Request &request)
{
    const AiService target = settings.target();
    const bool local = target.kind == AiService::Kind::Local || target.isLocal();
    const QSet<QString> refused = refusedParts().value(modelKey(settings));
    const bool withoutSchema = refused.contains(QStringLiteral("response_format"));
    // Not every service promises to hold to a schema, and some leave it unread without a word: those are told in the prompt too.
    const bool promised = local || target.kind == AiService::Kind::OpenAi || target.kind == AiService::Kind::Gemini;
    const bool tellSchema = !request.schema.isEmpty() && (withoutSchema || !promised);
    QJsonArray messages;
    if (!request.system.isEmpty())
        messages.append(QJsonObject{{"role", "system"}, {"content", request.system}});
    QJsonArray content;
    for (const QImage &image : request.images) {
        QImage sent = image.convertToFormat(QImage::Format_RGB888);
        if (std::max(sent.width(), sent.height()) > settings.longestSide) {
            sent = sent.scaled(settings.longestSide, settings.longestSide, Qt::KeepAspectRatio,
                               Qt::SmoothTransformation);
        }
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        buffer.open(QIODevice::WriteOnly);
        sent.save(&buffer, "JPG", 92);
        content.append(QJsonObject{
            {"type", "image_url"},
            {"image_url", QJsonObject{{"url", QString::fromLatin1("data:image/jpeg;base64," + jpeg.toBase64())}}}});
    }
    QString prompt = request.prompt;
    if (tellSchema) {
        prompt += QStringLiteral("\n\nAnswer with JSON only, without any other word, that fits this schema:\n")
                  + QString::fromUtf8(QJsonDocument(request.schema).toJson(QJsonDocument::Compact));
    }
    content.append(QJsonObject{{"type", "text"}, {"text", prompt}});
    messages.append(QJsonObject{{"role", "user"}, {"content", content}});

    QJsonObject body{{"model", settings.model}, {"messages", messages}, {"stream", false}};
    if (local) {
        body["temperature"] = 0;
        body["max_tokens"] = request.mostTokens;
        // No thinking aloud: it takes many times longer and helps little here.
        // Ollama reads the first, llama.cpp and vLLM the second.
        body["reasoning_effort"] = "none";
        body["chat_template_kwargs"] = QJsonObject{{"enable_thinking", false}};
    } else {
        // Models there think first, whether one likes it or not, and that counts as well.
        const int most = request.mostTokens + 4096;
        body[target.kind == AiService::Kind::OpenAi && !refused.contains(QStringLiteral("max_completion_tokens")) ? "max_completion_tokens" : "max_tokens"] = most;
        if (!refused.contains(QStringLiteral("reasoning_effort")) && target.kind != AiService::Kind::Anthropic)
            body["reasoning_effort"] = "low";
        if (target.kind == AiService::Kind::OpenRouter)
            body["usage"] = QJsonObject{{"include", true}};
    }
    if (!request.schema.isEmpty() && !withoutSchema) {
        body["response_format"] = QJsonObject{
            {"type", "json_schema"},
            {"json_schema", QJsonObject{{"name", "answer"}, {"strict", true}, {"schema", local ? request.schema : strictSchema(request.schema)}}}};
    }
    return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

ChatServer::Answer ChatServer::read(const QByteArray &reply)
{
    Answer answer;
    const QJsonObject root = QJsonDocument::fromJson(reply).object();
    const QJsonObject choice = root.value(QStringLiteral("choices")).toArray().at(0).toObject();
    if (choice.isEmpty()) {
        const QString message = messageIn(reply);
        answer.error = message.isEmpty() ? tr("The server's answer could not be read.") : message;
        return answer;
    }
    const QJsonObject usage = root.value(QStringLiteral("usage")).toObject();
    answer.tokensRead = usage[QStringLiteral("prompt_tokens")].toInt();
    answer.tokensWritten = usage[QStringLiteral("completion_tokens")].toInt();
    answer.cost = usage[QStringLiteral("cost")].toDouble(-1.0);
    const QJsonValue content = choice[QStringLiteral("message")][QStringLiteral("content")];
    QString text = content.toString();
    for (const QJsonValue &part : content.toArray())   // some servers answer in parts
        text += part[QStringLiteral("text")].toString();
    answer.text = withoutThoughts(text);
    answer.cutOff = choice[QStringLiteral("finish_reason")].toString() == QLatin1String("length");
    if (answer.text.isEmpty()) {
        answer.error = answer.cutOff
                           ? tr("The model used up its room before it answered. If it thinks aloud, choose one that "
                                "does not.")
                           : tr("The model gave an empty answer.");
    }
    return answer;
}

QString ChatServer::explain(QNetworkReply *reply, const QByteArray &content, const Settings &settings)
{
    const QString message = messageIn(content);
    const AiService target = settings.target();
    if (!target.isLocal()) {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QString said = message.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(message.left(300));
        if (status == 401 || status == 403)
            return tr("%1 did not accept the key. Look at it in AI > AI Services.").arg(target.name) + said;
        if (status == 402)
            return tr("There is no credit left at %1.").arg(target.name) + said;
        if (status == 429)
            return tr("%1 takes no more questions for now: a limit of your account was reached.").arg(target.name) + said;
        if (status == 404)
            return tr("%1 does not have the model \"%2\".").arg(target.name, settings.model) + said;
        if (reply->error() == QNetworkReply::TimeoutError || reply->error() == QNetworkReply::OperationCanceledError)
            return tr("%1 did not answer within %2 seconds.").arg(target.name).arg(settings.timeoutSeconds);
        return message.isEmpty() ? tr("%1 cannot be reached: %2").arg(target.name, reply->errorString()) : tr("%1 says: %2").arg(target.name, message.left(500));
    }
    switch (reply->error()) {
    case QNetworkReply::ConnectionRefusedError:
    case QNetworkReply::HostNotFoundError:
        return tr("No AI server answers at %1. Start Ollama, or give the right address.").arg(target.url);
    case QNetworkReply::OperationCanceledError:
    case QNetworkReply::TimeoutError:
        return tr("The AI server did not answer within %1 seconds. A large model may be too much for this computer.")
            .arg(settings.timeoutSeconds);
    case QNetworkReply::ContentNotFoundError:
        if (!message.isEmpty())
            return tr("The AI server says: %1").arg(message);
        return tr("There is a server at %1, but not the kind expected. Ollama's address ends in /v1.").arg(target.url);
    default:
        return message.isEmpty() ? reply->errorString() : tr("The AI server says: %1").arg(message);
    }
}

QVector<ChatServer::Model> ChatServer::readModels(const QByteArray &reply)
{
    QVector<Model> models;
    const QJsonDocument document = QJsonDocument::fromJson(reply);
    const QJsonArray list = document.isArray() ? document.array() : document.object()[QStringLiteral("data")].toArray();
    for (const QJsonValue &value : list) {
        const QJsonObject one = value.toObject();
        Model model;
        model.id = one[QStringLiteral("id")].toString();
        // Gemini's begin with "models/", which its chat does not want.
        if (model.id.startsWith(QLatin1String("models/")))
            model.id.remove(0, 7);
        if (model.id.isEmpty())
            continue;
        QJsonArray takes = one[QStringLiteral("architecture")][QStringLiteral("input_modalities")].toArray();
        if (takes.isEmpty())
            takes = one[QStringLiteral("modalities")][QStringLiteral("input")].toArray();
        if (!takes.isEmpty() && !takes.contains(QJsonValue(QStringLiteral("image"))))
            continue;
        const QJsonObject pricing = one[QStringLiteral("pricing")].toObject();
        if (!pricing.isEmpty()) {
            model.pricePerToken = pricing[QStringLiteral("prompt")].toString(QStringLiteral("-1")).toDouble();
            model.pricePerTokenWritten = pricing[QStringLiteral("completion")].toString(QStringLiteral("-1")).toDouble();
        }
        if (one[QStringLiteral("mayTrainOnYourPrompts")].toBool())
            model.note = tr("may learn from what you send");
        models.append(model);
    }
    std::sort(models.begin(), models.end(), [](const Model &a, const Model &b) { return a.id.compare(b.id, Qt::CaseInsensitive) < 0; });
    return models;
}

double ChatServer::priceOf(const Model &model, int images, int longestSide)
{
    if (model.pricePerToken < 0.0 || model.pricePerTokenWritten < 0.0)
        return -1.0;
    // Services count an image in squares of about 28 pixels, and there are the words
    // of the question and of the answer.
    const double squares = std::min(4000.0, longestSide / 28.0 * longestSide * 0.75 / 28.0);
    return images * ((squares + 500.0) * model.pricePerToken + 400.0 * model.pricePerTokenWritten);
}

void ChatServer::describeModels(const Settings &settings, const ModelInfoHandler &done)
{
    QString why;
    if (!mayAsk(settings, &why)) {
        done({}, why);
        return;
    }
    const AiService target = settings.target();
    Settings there = settings;
    there.url = target.url;
    QNetworkRequest request(target.modelsUrl.isEmpty() ? endpoint(there, QStringLiteral("/models")) : QUrl(target.modelsUrl));
    request.setTransferTimeout(target.isLocal() ? 8000 : 20000);
    if (const QString key = target.isLocal() && !target.needsKey ? QString() : KeyStore::read(target.id); !key.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + key.toUtf8());
    if (target.kind == AiService::Kind::Anthropic)
        request.setRawHeader("anthropic-version", "2023-06-01");
    QNetworkReply *reply = (target.isLocal() ? m_network : m_internet)->get(request);
    connect(reply, &QNetworkReply::finished, this, [reply, settings, target, done] {
        reply->deleteLater();
        const QByteArray content = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            Settings brief = settings;
            brief.timeoutSeconds = 8;
            done({}, explain(reply, content, brief));
            return;
        }
        const QVector<Model> models = readModels(content);
        done(models, !models.isEmpty() ? QString() : target.isLocal() ? tr("The AI server has no models yet. For Ollama: ollama pull <name>.")
                                                                      : tr("%1 has no model that can see.").arg(target.name));
    });
}

void ChatServer::listModels(const Settings &settings, const ModelsHandler &done)
{
    describeModels(settings, [done](const QVector<Model> &models, const QString &error) {
        QStringList names;
        for (const Model &one : models)
            names << one.id;
        done(names, error);
    });
}

ChatCall *ChatServer::ask(const Settings &settings, const Request &request, const AnswerHandler &done)
{
    auto *call = new ChatCall(this);
    send(call, settings, request, done);
    return call;
}

void ChatServer::send(ChatCall *call, const Settings &settings, const Request &request, const AnswerHandler &done)
{
    // Asked anew each time: the project may have been locked, or the service switched off,
    // since the run began.
    QString why;
    if (!mayAsk(settings, &why)) {
        // Told later, as an answer is: whoever asks is still in the middle of something.
        QTimer::singleShot(0, call, [call, why, done] {
            if (call->m_cancelled)
                return;
            call->deleteLater();
            Answer refused;
            refused.error = why;
            done(refused);
        });
        return;
    }
    const AiService target = settings.target();
    const bool local = target.isLocal();
    // The limit of the user is reached: it waits until they have said what now.
    if (!local && Spending::instance().mustWait()) {
        Spending::instance().wait(call, [this, call, settings, request, done] {
            if (!call->m_cancelled)
                send(call, settings, request, done);
        }, [call, done](const QString &why) {
            if (call->m_cancelled)
                return;
            call->deleteLater();
            Answer stopped;
            stopped.error = why;
            done(stopped);
        });
        return;
    }
    Settings there = settings;
    there.url = target.url;
    QNetworkRequest message(endpoint(there, QStringLiteral("/chat/completions")));
    message.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    message.setTransferTimeout(settings.timeoutSeconds * 1000);
    if (const QString key = local && !target.needsKey ? QString() : KeyStore::read(target.id); !key.isEmpty())
        message.setRawHeader("Authorization", "Bearer " + key.toUtf8());
    const QSet<QString> leftOut = refusedParts().value(modelKey(settings));
    QNetworkReply *reply = (local ? m_network : m_internet)->post(message, body(settings, request));
    call->m_reply = reply;
    ++call->m_tries;
    connect(reply, &QNetworkReply::finished, call, [this, call, reply, settings, request, target, local, leftOut, done] {
        reply->deleteLater();
        call->m_reply = nullptr;
        if (call->m_cancelled)
            return;
        const QByteArray content = reply->readAll();
        if (reply->error() == QNetworkReply::NoError) {
            call->deleteLater();
            const Answer answer = read(content);
            if (!local)
                Spending::instance().add(answer, settings.model);
            done(answer);
            return;
        }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (!local && call->m_tries < 6) {
            // A part of the request that this model does not know: once more without it. One that was
            // asked at the same time may have noted it by now, but this request still had it.
            if (status == 400 || status == 422) {
                const QString said = QString::fromUtf8(content);
                for (const char *part : {"max_completion_tokens", "reasoning_effort", "response_format"}) {
                    const QString name = QLatin1String(part);
                    const bool named = said.contains(name) || (name == QLatin1String("response_format") && (said.contains(QLatin1String("json_schema")) || said.contains(QLatin1String("schema"))))
                                       || (name == QLatin1String("reasoning_effort") && said.contains(QLatin1String("reasoning")));
                    if (named && !leftOut.contains(name)) {
                        refusedParts()[modelKey(settings)].insert(name);
                        send(call, settings, request, done);
                        return;
                    }
                }
            }
            // Too many at once, or overloaded: later.
            if (status == 429 || status == 500 || status == 502 || status == 503 || status == 529) {
                const int told = reply->rawHeader("Retry-After").toInt();
                const int seconds = std::clamp(told > 0 ? told : 1 << call->m_tries, 1, 60);
                if (told <= 60) {
                    QTimer::singleShot(s_waitMs > 0 ? s_waitMs : seconds * 1000, call, [this, call, settings, request, done] {
                        if (!call->m_cancelled)
                            send(call, settings, request, done);
                    });
                    return;
                }
            }
        }
        call->deleteLater();
        Answer failed;
        failed.error = explain(reply, content, settings);
        done(failed);
    });
}

void ChatServer::unloadModel(const Settings &settings, const std::function<void()> &done)
{
    if (settings.model.isEmpty() || !settings.target().isLocal() || !isLocal(QUrl(settings.url))) {
        done();
        return;
    }
    QUrl url = endpoint(settings, QString());
    url.setPath(QStringLiteral("/api/generate"));   // Ollama's own interface, beside /v1
    QNetworkRequest message(url);
    message.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    message.setTransferTimeout(15000);
    QNetworkReply *reply = m_network->post(
        message, QJsonDocument(QJsonObject{{"model", settings.model}, {"keep_alive", 0}}).toJson());
    connect(reply, &QNetworkReply::finished, this, [reply, done] {
        reply->deleteLater();
        done();
    });
}
