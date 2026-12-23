#ifndef CHATSERVER_H
#define CHATSERVER_H

#include <QImage>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

// Talks to a program on this computer or this network that runs a vision-language
// model: Ollama, LM Studio, llama.cpp's server, vLLM. All of them understand the same
// "chat completions" requests, with the images inside.
//
// Images never leave the local network: an address elsewhere is refused.
class ChatServer : public QObject
{
    Q_OBJECT
public:
    struct Settings
    {
        QString url = QStringLiteral("http://localhost:11434/v1");   // Ollama's
        QString model;
        int atOnce = 2;            // requests under way at the same time
        int timeoutSeconds = 300;  // the first one also loads the model
        int longestSide = 1280;    // images are made smaller than this before sending

        static Settings saved();
        void save() const;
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
        bool ok() const { return error.isEmpty(); }
    };

    explicit ChatServer(QObject *parent = nullptr);

    // Whether `url` is this computer or a private network; `why` says what is wrong.
    static bool isLocal(const QUrl &url, QString *why = nullptr);

    using AnswerHandler = std::function<void(const Answer &)>;
    using ModelsHandler = std::function<void(const QStringList &models, const QString &error)>;

    // The models the server has. `done` is called later, unless this object is gone.
    void listModels(const Settings &settings, const ModelsHandler &done);

    // Asks once. Abort the reply to cancel: `done` is then not called.
    QNetworkReply *ask(const Settings &settings, const Request &request, const AnswerHandler &done);

    // Asks Ollama to take the model off the graphics card, so that training has room
    // for its own. Other servers have no such request and ignore it.
    void unloadModel(const Settings &settings, const std::function<void()> &done);

    // The body of a request, and what is in a reply. Apart from the network, to test.
    static QByteArray body(const Settings &settings, const Request &request);
    static Answer read(const QByteArray &reply);

private:
    static QString explain(QNetworkReply *reply, const Settings &settings);

    QNetworkAccessManager *m_network;
};

#endif // CHATSERVER_H
