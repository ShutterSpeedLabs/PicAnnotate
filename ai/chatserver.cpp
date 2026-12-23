#include "chatserver.h"

#include <QBuffer>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QSettings>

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
    return QUrl(base + path);
}

QString messageIn(const QByteArray &reply)
{
    const QJsonValue error = QJsonDocument::fromJson(reply).object().value(QStringLiteral("error"));
    return error.isObject() ? error[QStringLiteral("message")].toString() : error.toString();
}

} // namespace

ChatServer::Settings ChatServer::Settings::saved()
{
    QSettings settings;
    settings.beginGroup(kGroup);
    Settings s;
    s.url = settings.value(QStringLiteral("url"), s.url).toString();
    s.model = settings.value(QStringLiteral("model")).toString();
    s.atOnce = std::clamp(settings.value(QStringLiteral("atOnce"), s.atOnce).toInt(), 1, 32);
    s.timeoutSeconds = std::clamp(settings.value(QStringLiteral("timeout"), s.timeoutSeconds).toInt(), 10, 3600);
    s.longestSide = std::clamp(settings.value(QStringLiteral("longestSide"), s.longestSide).toInt(), 256, 4096);
    return s;
}

void ChatServer::Settings::save() const
{
    QSettings settings;
    settings.beginGroup(kGroup);
    settings.setValue(QStringLiteral("url"), url);
    settings.setValue(QStringLiteral("model"), model);
    settings.setValue(QStringLiteral("atOnce"), atOnce);
    settings.setValue(QStringLiteral("timeout"), timeoutSeconds);
    settings.setValue(QStringLiteral("longestSide"), longestSide);
}

ChatServer::ChatServer(QObject *parent)
    : QObject(parent)
    , m_network(new QNetworkAccessManager(this))
{
    // A redirect or a proxy could lead off the local network.
    m_network->setProxy(QNetworkProxy::NoProxy);
    m_network->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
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
    const QHostAddress address(host);
    const bool local = address.isNull()
                           // A name: this computer, or one that only a home or office network knows.
                           ? host == QLatin1String("localhost") || !host.contains(QLatin1Char('.'))
                                 || host.endsWith(QLatin1String(".localhost")) || host.endsWith(QLatin1String(".local"))
                                 || host.endsWith(QLatin1String(".lan")) || host.endsWith(QLatin1String(".home.arpa"))
                           : address.isLoopback() || address.isLinkLocal() || address.isPrivateUse()
                                 || address.isUniqueLocalUnicast();
    if (!local) {
        return refuse(tr("\"%1\" is not on this computer or your own network. Your images are only sent to a server "
                         "of your own.").arg(host));
    }
    return true;
}

QByteArray ChatServer::body(const Settings &settings, const Request &request)
{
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
    content.append(QJsonObject{{"type", "text"}, {"text", request.prompt}});
    messages.append(QJsonObject{{"role", "user"}, {"content", content}});

    QJsonObject body{{"model", settings.model},
                     {"messages", messages},
                     {"stream", false},
                     {"temperature", 0},
                     {"max_tokens", request.mostTokens},
                     // No thinking aloud: it takes many times longer and helps little here.
                     // Ollama reads the first, llama.cpp and vLLM the second.
                     {"reasoning_effort", "none"},
                     {"chat_template_kwargs", QJsonObject{{"enable_thinking", false}}}};
    if (!request.schema.isEmpty()) {
        body["response_format"] = QJsonObject{
            {"type", "json_schema"},
            {"json_schema", QJsonObject{{"name", "answer"}, {"strict", true}, {"schema", request.schema}}}};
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

QString ChatServer::explain(QNetworkReply *reply, const Settings &settings)
{
    const QByteArray content = reply->readAll();
    const QString message = messageIn(content);
    switch (reply->error()) {
    case QNetworkReply::ConnectionRefusedError:
    case QNetworkReply::HostNotFoundError:
        return tr("No AI server answers at %1. Start Ollama, or give the right address.").arg(settings.url);
    case QNetworkReply::OperationCanceledError:
    case QNetworkReply::TimeoutError:
        return tr("The AI server did not answer within %1 seconds. A large model may be too much for this computer.")
            .arg(settings.timeoutSeconds);
    case QNetworkReply::ContentNotFoundError:
        if (!message.isEmpty())
            return tr("The AI server says: %1").arg(message);
        return tr("There is a server at %1, but not the kind expected. Ollama's address ends in /v1.").arg(settings.url);
    default:
        return message.isEmpty() ? reply->errorString() : tr("The AI server says: %1").arg(message);
    }
}

void ChatServer::listModels(const Settings &settings, const ModelsHandler &done)
{
    QString why;
    const QUrl url = endpoint(settings, QStringLiteral("/models"));
    if (!isLocal(url, &why)) {
        done({}, why);
        return;
    }
    QNetworkRequest request(url);
    request.setTransferTimeout(8000);
    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [reply, settings, done] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            Settings brief = settings;
            brief.timeoutSeconds = 8;
            done({}, explain(reply, brief));
            return;
        }
        QStringList models;
        for (const QJsonValue &one : QJsonDocument::fromJson(reply->readAll()).object()[QStringLiteral("data")].toArray())
            models << one[QStringLiteral("id")].toString();
        models.removeAll(QString());
        models.sort(Qt::CaseInsensitive);
        done(models, models.isEmpty() ? tr("The AI server has no models yet. For Ollama: ollama pull <name>.")
                                      : QString());
    });
}

QNetworkReply *ChatServer::ask(const Settings &settings, const Request &request, const AnswerHandler &done)
{
    QString why;
    const QUrl url = endpoint(settings, QStringLiteral("/chat/completions"));
    if (!isLocal(url, &why)) {
        Answer refused;
        refused.error = why;
        done(refused);
        return nullptr;
    }
    QNetworkRequest message(url);
    message.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    message.setTransferTimeout(settings.timeoutSeconds * 1000);
    QNetworkReply *reply = m_network->post(message, body(settings, request));
    connect(reply, &QNetworkReply::finished, this, [reply, settings, done] {
        reply->deleteLater();
        if (reply->property("cancelled").toBool())
            return;
        if (reply->error() != QNetworkReply::NoError) {
            Answer failed;
            failed.error = explain(reply, settings);
            done(failed);
            return;
        }
        done(read(reply->readAll()));
    });
    return reply;
}

void ChatServer::unloadModel(const Settings &settings, const std::function<void()> &done)
{
    QUrl url = endpoint(settings, QString());
    if (settings.model.isEmpty() || !isLocal(url)) {
        done();
        return;
    }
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
