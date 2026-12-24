#ifndef SPEECHSERVER_H
#define SPEECHSERVER_H

#include "aiservices.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

// Asks a speech model on one's own computer or network: audio.cpp's server, or any other
// that takes recordings the way OpenAI's Whisper service does (whisper.cpp, Speaches).
// Recordings never go to an address on the internet.
class SpeechServer : public QObject
{
    Q_OBJECT
public:
    struct Settings
    {
        QString url = QStringLiteral("http://localhost:8080/v1");
        QString model;
        QString language;           // empty: the model finds out
        QString speakersModel;      // that tells voices apart; empty: only what the first says

        static Settings saved();
        void save() const;
        bool isReady() const;
    };
    struct Piece
    {
        double from = 0.0;
        double to = 0.0;
        QString text;
        QString speaker;
    };
    struct Answer
    {
        QString text;
        QString language;
        QVector<Piece> pieces;      // sentences or turns, where the model gives them
        QVector<Piece> words;
        QString error;
        bool ok() const { return error.isEmpty(); }
    };

    explicit SpeechServer(QObject *parent = nullptr);

    using Handler = std::function<void(const Answer &)>;
    void listModels(const Settings &settings, const std::function<void(const QStringList &, const QString &)> &done);
    // `wav`: one channel, 16 kHz. Abort the reply to stop; `done` is then not called.
    void listen(const Settings &settings, const QString &model, const QByteArray &wav, const Handler &done);
    void stop();

    static Answer read(const QByteArray &reply);

private:
    void send(const Settings &settings, const QString &model, const QByteArray &wav, bool details, const Handler &done);

    QNetworkAccessManager *m_network;
    QNetworkReply *m_reply = nullptr;
};

#endif // SPEECHSERVER_H
