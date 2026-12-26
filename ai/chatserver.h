#ifndef CHATSERVER_H
#define CHATSERVER_H

#include "aiservices.h"

#include <QImage>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

// One question that is under way, with its second tries.
class ChatCall : public QObject
{
    Q_OBJECT
public:
    // The answer is then not told any more.
    void cancel();

private:
    friend class ChatServer;
    using QObject::QObject;
    QNetworkReply *m_reply = nullptr;
    int m_tries = 0;
    bool m_cancelled = false;
};

// Asks vision-language models: programs on this computer or this network (Ollama, LM
// Studio, llama.cpp's server, vLLM), and services on the internet that the user has switched
// on (see AiServices). All of them understand the same "chat completions" requests, with
// the images inside.
//
// Nothing is sent to an address on the internet unless AiServices::refusal() lets it.
class ChatServer : public QObject
{
    Q_OBJECT
public:
    struct Settings
    {
        QString service;           // see AiServices; empty: only the address, on the own network
        QString url = QStringLiteral("http://localhost:11434/v1");   // Ollama's
        QString model;
        int atOnce = 2;            // requests under way at the same time
        int timeoutSeconds = 300;  // the first one also loads the model
        int longestSide = 1280;    // images are made smaller than this before sending

        static Settings saved();
        void save() const;
        // Where it asks, with what the user has decided about it.
        AiService target() const;
        void setService(const AiService &chosen);
    };

    struct Request
    {
        QList<QImage> images;
        QString system;
        QString prompt;
        QJsonObject schema;        // the JSON the answer must be; empty for plain text
        int mostTokens = 1024;
    };

    struct Answer
    {
        QString text;
        QString error;             // for the user; empty when there is an answer
        bool cutOff = false;       // it ended because mostTokens was reached
        int tokensRead = 0;        // as the server counted them, where it does
        int tokensWritten = 0;
        double cost = -1.0;        // in dollars, where the service tells it
        bool ok() const { return error.isEmpty(); }
    };

    explicit ChatServer(QObject *parent = nullptr);

    // Whether `url` is this computer or a private network; `why` says what is wrong.
    static bool isLocal(const QUrl &url, QString *why = nullptr);
    // Whether images may be sent there.
    static bool mayAsk(const Settings &settings, QString *why = nullptr);

    struct Model
    {
        QString id;
        QString note;              // "may learn from what you send"
        double pricePerToken = -1.0;         // read, in dollars; -1 when it is not told
        double pricePerTokenWritten = -1.0;
    };
    using AnswerHandler = std::function<void(const Answer &)>;
    using ModelsHandler = std::function<void(const QStringList &models, const QString &error)>;
    using ModelInfoHandler = std::function<void(const QVector<Model> &models, const QString &error)>;

    // The models the server has. `done` is called later, unless this object is gone.
    void listModels(const Settings &settings, const ModelsHandler &done);
    // With prices. Of services that say so, only the models that can see.
    void describeModels(const Settings &settings, const ModelInfoHandler &done);
    static QVector<Model> readModels(const QByteArray &reply);

    // Asks; again when the service is busy, or does not know a part of the request. The call
    // ends by itself. `done` is always called later, never from in here, also when asking is
    // not allowed.
    ChatCall *ask(const Settings &settings, const Request &request, const AnswerHandler &done);

    // About what asking `images` times costs, or -1 when the service does not tell.
    static double priceOf(const Model &model, int images, int longestSide);

    // Asks Ollama to take the model off the graphics card, so that training has room
    // for its own. Other servers have no such request and ignore it.
    void unloadModel(const Settings &settings, const std::function<void()> &done);

    // The body of a request, and what is in a reply. Apart from the network, to test.
    static QByteArray body(const Settings &settings, const Request &request);
    // As services want it that hold to a schema strictly: every field is there, and no other.
    static QJsonObject strictSchema(const QJsonObject &schema);
    static Answer read(const QByteArray &reply);

    static int s_waitMs;       // for tests: between two tries, instead of seconds
    // For tests: this address, "127.0.0.1:5000", counts as one on the internet.
    static QString s_pretendInternet;

private:
    static QString explain(QNetworkReply *reply, const QByteArray &content, const Settings &settings);
    void send(ChatCall *call, const Settings &settings, const Request &request, const AnswerHandler &done);

    QNetworkAccessManager *m_network;     // for the own network: no proxy
    QNetworkAccessManager *m_internet;
};

#endif // CHATSERVER_H
