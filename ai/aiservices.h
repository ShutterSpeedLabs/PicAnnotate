#ifndef AISERVICES_H
#define AISERVICES_H

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

// Where vision-language models can be asked: programs on this computer or network, and
// services on the internet. Those on the internet are switched off until the user turns one
// on, and are asked with the user's own key, which lies in the password store of the
// operating system (see KeyStore).
struct AiService
{
    // Every one of them understands "chat completions"; these are the differences.
    enum class Kind { Local, OpenAi, Gemini, Anthropic, OpenRouter, Compatible };

    QString id;                 // "ollama", "openai", "own-1"
    QString name;
    QString url;                // up to and with /v1
    QString modelsUrl;          // where its list of models is, when that is somewhere else
    Kind kind = Kind::Compatible;
    QString keyPage;            // where one gets a key
    QString terms;              // what the service does with what it is sent
    bool isOwn = false;         // added by the user, and can be removed
    bool needsKey = false;

    // What the user has decided. Local ones need no decision.
    bool enabled = false;
    bool forAgents = false;     // agents may start runs with it as well
    QString model;              // chosen last

    bool isValid() const { return !id.isEmpty(); }
    bool isLocal() const;
    // "generativelanguage.googleapis.com": where images go, for the question before a run.
    QString host() const { return QUrl(url).host(); }
    bool canBeAsked() const { return isLocal() || enabled; }
};

namespace AiServices {

QVector<AiService> all();
AiService byId(const QString &id);
// That of this address; for settings of earlier versions, which had only an address.
AiService byUrl(const QString &url);

// Remembers address, decisions and model. Never the key.
void save(const AiService &service);
// Adds one of the user's own and gives it an id.
AiService add(const QString &name, const QString &url);
void remove(const QString &id);

// Why nothing may be sent to `service`, or nothing. A project can be locked, so that its
// images stay on this computer and the user's own network.
QString refusal(const AiService &service);
// Whether the open project is locked: asked before every single request.
void setLocked(bool locked);
bool isLocked();
// While an agent is at work: only services that the user let agents use.
void setAgentAtWork(bool atWork);

} // namespace AiServices

#endif // AISERVICES_H
