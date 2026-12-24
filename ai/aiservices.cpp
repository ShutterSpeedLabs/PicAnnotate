#include "aiservices.h"

#include "chatserver.h"
#include "keystore.h"

#include "../remote/remotecomputer.h"
#include "../remote/remotetunnel.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>

#include <algorithm>
#include <atomic>

namespace {

const QString kGroup = QStringLiteral("ai/services");
std::atomic_bool s_locked{false};
std::atomic_bool s_agent{false};

QString tr(const char *text)
{
    return QCoreApplication::translate("AiServices", text);
}

QVector<AiService> known()
{
    using Kind = AiService::Kind;
    const auto make = [](const char *id, const QString &name, const char *url, Kind kind, const char *keyPage = "", const char *terms = "") {
        AiService one;
        one.id = QLatin1String(id);
        one.name = name;
        one.url = QLatin1String(url);
        one.kind = kind;
        one.keyPage = QLatin1String(keyPage);
        one.terms = QLatin1String(terms);
        one.needsKey = kind != Kind::Local;
        return one;
    };
    QVector<AiService> list{
        make("ollama", tr("Ollama, on this computer"), "http://localhost:11434/v1", Kind::Local),
        make("llamacpp", tr("llama.cpp, on this computer"), "http://localhost:8080/v1", Kind::Local),
        make("lmstudio", tr("LM Studio, on this computer"), "http://localhost:1234/v1", Kind::Local),
        make("gemini", tr("Google Gemini"), "https://generativelanguage.googleapis.com/v1beta/openai", Kind::Gemini, "https://aistudio.google.com/apikey", "https://ai.google.dev/gemini-api/terms"),
        make("openai", tr("OpenAI GPT"), "https://api.openai.com/v1", Kind::OpenAi, "https://platform.openai.com/api-keys", "https://openai.com/policies/"),
        make("anthropic", tr("Anthropic Claude"), "https://api.anthropic.com/v1", Kind::Anthropic, "https://platform.claude.com/settings/keys", "https://www.anthropic.com/legal/commercial-terms"),
        make("openrouter", tr("OpenRouter"), "https://openrouter.ai/api/v1", Kind::OpenRouter, "https://openrouter.ai/keys", "https://openrouter.ai/privacy"),
        make("opencode", tr("OpenCode Zen"), "https://opencode.ai/inference/openai/v1", Kind::Compatible, "https://opencode.ai/auth", "https://opencode.ai/docs/zen/"),
        make("kilo", tr("Kilo"), "https://ai-gateway.kilo.ai/api/v1", Kind::OpenRouter, "https://app.kilo.ai", "https://kilo.ai/terms"),
    };
    for (AiService &one : list) {
        if (one.id == QLatin1String("opencode"))
            one.modelsUrl = QStringLiteral("https://opencode.ai/inference/v1/models");
    }
    // The same programs on the user's other computers. They need not be open to the network
    // there: what is asked goes through the connection that heavy work uses too.
    qsizetype at = 3;
    for (const RemoteComputer &computer : RemoteComputers::all()) {
        if (!computer.isSetUp())
            continue;
        const auto there = [&](const char *program, const char *name, int port) {
            AiService one;
            one.id = computer.id + QLatin1Char('-') + QLatin1String(program);
            one.name = tr("%1, on %2").arg(QLatin1String(name), computer.name);
            one.url = RemoteTunnel::urlFor(computer.id, port, QStringLiteral("/v1")).toString();
            one.kind = Kind::Local;
            list.insert(at++, one);
        };
        there("ollama", "Ollama", 11434);
        there("llamacpp", "llama.cpp", 8080);
        there("lmstudio", "LM Studio", 1234);
    }
    return list;
}

} // namespace

bool AiService::isLocal() const
{
    return ChatServer::isLocal(QUrl(url));
}

QVector<AiService> AiServices::all()
{
    QVector<AiService> list = known();
    QSettings settings;
    settings.beginGroup(kGroup);
    for (const QString &id : settings.childGroups()) {
        auto it = std::find_if(list.begin(), list.end(), [&id](const AiService &one) { return one.id == id; });
        if (it == list.end()) {
            if (!id.startsWith(QLatin1String("own-")))
                continue;
            AiService own;
            own.id = id;
            own.isOwn = true;
            list.append(own);
            it = list.end() - 1;
        }
        settings.beginGroup(id);
        if (it->isOwn) {
            it->name = settings.value(QStringLiteral("name"), id).toString();
            it->needsKey = settings.value(QStringLiteral("needsKey"), true).toBool();
        }
        // Of the known ones only a local address can be another: a cloud service with a
        // changed address would get images and the key somewhere else.
        if (it->isOwn || it->kind == AiService::Kind::Local)
            it->url = settings.value(QStringLiteral("url"), it->url).toString();
        it->enabled = settings.value(QStringLiteral("enabled")).toBool();
        it->forAgents = settings.value(QStringLiteral("forAgents")).toBool();
        it->model = settings.value(QStringLiteral("model")).toString();
        settings.endGroup();
    }
    return list;
}

AiService AiServices::byId(const QString &id)
{
    for (const AiService &one : all()) {
        if (one.id == id)
            return one;
    }
    return AiService();
}

AiService AiServices::byUrl(const QString &url)
{
    const auto plain = [](QString text) {
        text = text.trimmed().toLower();
        while (text.endsWith(QLatin1Char('/')))
            text.chop(1);
        return text;
    };
    for (const AiService &one : all()) {
        if (plain(one.url) == plain(url))
            return one;
    }
    return AiService();
}

void AiServices::save(const AiService &service)
{
    if (!service.isValid())
        return;
    QSettings settings;
    settings.beginGroup(kGroup);
    settings.beginGroup(service.id);
    if (service.isOwn) {
        settings.setValue(QStringLiteral("name"), service.name);
        settings.setValue(QStringLiteral("needsKey"), service.needsKey);
    }
    if (service.isOwn || service.kind == AiService::Kind::Local)
        settings.setValue(QStringLiteral("url"), service.url.trimmed());
    settings.setValue(QStringLiteral("enabled"), service.enabled);
    settings.setValue(QStringLiteral("forAgents"), service.forAgents);
    settings.setValue(QStringLiteral("model"), service.model);
}

AiService AiServices::add(const QString &name, const QString &url)
{
    AiService own;
    own.isOwn = true;
    own.name = name;
    own.url = url;
    own.needsKey = !ChatServer::isLocal(QUrl(url));
    int number = 1;
    while (byId(QStringLiteral("own-%1").arg(number)).isValid())
        ++number;
    own.id = QStringLiteral("own-%1").arg(number);
    save(own);
    return own;
}

void AiServices::remove(const QString &id)
{
    const AiService service = byId(id);
    if (!service.isOwn)
        return;
    KeyStore::write(id, QString());
    QSettings settings;
    settings.beginGroup(kGroup);
    settings.remove(id);
}

QString AiServices::refusal(const AiService &service)
{
    if (!service.isValid())
        return tr("Choose an AI service first: AI > AI Services.");
    const QUrl url(service.url);
    QString why;
    if (ChatServer::isLocal(url, &why))
        return QString();
    // An address alone, that is no service the user has set up.
    if (service.id == QLatin1String("local"))
        return why;
    if (!url.isValid() || url.host().isEmpty() || (url.scheme() != QLatin1String("https") && url.authority() != ChatServer::s_pretendInternet))
        return url.scheme() == QLatin1String("http") ? tr("%1 is on the internet, and its address does not begin with https. Images and your key could be read on the way.").arg(url.host()) : why;
    if (s_locked)
        return tr("This project is locked: its images never leave your own computers. %1 is on the internet. (Dataset > Images Stay Here)").arg(service.name);
    if (!service.enabled)
        return tr("%1 is switched off. You can turn it on in AI > AI Services.").arg(service.name);
    if (s_agent && !service.forAgents)
        return tr("%1 may not be used by agents. The user can allow it in AI > AI Services.").arg(service.name);
    if (service.needsKey && KeyStore::read(service.id).isEmpty())
        return tr("There is no key for %1 yet. Enter it in AI > AI Services.").arg(service.name);
    return QString();
}

void AiServices::setLocked(bool locked)
{
    s_locked = locked;
}

bool AiServices::isLocked()
{
    return s_locked;
}

void AiServices::setAgentAtWork(bool atWork)
{
    s_agent = atWork;
}
