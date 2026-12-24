#include "speechserver.h"

#include "../remote/remotetunnel.h"

#include "chatserver.h"

#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSettings>
#include <QUrl>

namespace {

const QString kGroup = QStringLiteral("ai/speechServer");

QUrl endpoint(const QString &base, const QString &path)
{
    QString url = base.trimmed();
    while (url.endsWith(QLatin1Char('/')))
        url.chop(1);
    return RemoteTunnel::reach(QUrl(url + path));
}

} // namespace

SpeechServer::Settings SpeechServer::Settings::saved()
{
    QSettings settings;
    settings.beginGroup(kGroup);
    Settings s;
    s.url = settings.value(QStringLiteral("url"), s.url).toString();
    s.model = settings.value(QStringLiteral("model")).toString();
    s.language = settings.value(QStringLiteral("language")).toString();
    s.speakersModel = settings.value(QStringLiteral("speakersModel")).toString();
    return s;
}

void SpeechServer::Settings::save() const
{
    QSettings settings;
    settings.beginGroup(kGroup);
    settings.setValue(QStringLiteral("url"), url);
    settings.setValue(QStringLiteral("model"), model);
    settings.setValue(QStringLiteral("language"), language);
    settings.setValue(QStringLiteral("speakersModel"), speakersModel);
}

bool SpeechServer::Settings::isReady() const
{
    return !model.isEmpty() && ChatServer::isLocal(QUrl(url));
}

SpeechServer::SpeechServer(QObject *parent)
    : QObject(parent)
    , m_network(new QNetworkAccessManager(this))
{
    m_network->setProxy(QNetworkProxy::NoProxy);
    m_network->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
}

void SpeechServer::listModels(const Settings &settings, const std::function<void(const QStringList &, const QString &)> &done)
{
    const QUrl url = endpoint(settings.url, QStringLiteral("/models"));
    QString why;
    if (!ChatServer::isLocal(url, &why)) {
        done({}, why);
        return;
    }
    QNetworkRequest request(url);
    request.setTransferTimeout(8000);
    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [reply, settings, done] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            done({}, reply->error() == QNetworkReply::ConnectionRefusedError ? tr("No speech server answers at %1. Start audio.cpp's server with a model first.").arg(settings.url) : reply->errorString());
            return;
        }
        QStringList names;
        for (const QJsonValue &one : QJsonDocument::fromJson(reply->readAll()).object()[QStringLiteral("data")].toArray())
            names << one[QStringLiteral("id")].toString();
        names.removeAll(QString());
        done(names, names.isEmpty() ? tr("The speech server has no models.") : QString());
    });
}

void SpeechServer::listen(const Settings &settings, const QString &model, const QByteArray &wav, const Handler &done)
{
    QString why;
    if (!ChatServer::isLocal(QUrl(settings.url), &why)) {
        Answer refused;
        refused.error = why;
        done(refused);
        return;
    }
    // audio.cpp tells times and voices at an address of its own; others do not have it.
    send(settings, model, wav, true, done);
}

void SpeechServer::stop()
{
    if (m_reply) {
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
}

void SpeechServer::send(const Settings &settings, const QString &model, const QByteArray &wav, bool details, const Handler &done)
{
    auto *form = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    const auto field = [form](const char *name, const QByteArray &value) {
        QHttpPart part;
        part.setHeader(QNetworkRequest::ContentDispositionHeader, QStringLiteral("form-data; name=\"%1\"").arg(QLatin1String(name)));
        part.setBody(value);
        form->append(part);
    };
    field("model", model.toUtf8());
    if (!settings.language.isEmpty())
        field("language", settings.language.toUtf8());
    if (!details)
        field("response_format", "verbose_json");
    QHttpPart sound;
    sound.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("audio/wav"));
    sound.setHeader(QNetworkRequest::ContentDispositionHeader, QStringLiteral("form-data; name=\"file\"; filename=\"sound.wav\""));
    sound.setBody(wav);
    form->append(sound);
    QNetworkRequest request(endpoint(settings.url, details ? QStringLiteral("/audio/transcriptions/details") : QStringLiteral("/audio/transcriptions")));
    request.setTransferTimeout(20 * 60 * 1000);
    QNetworkReply *reply = m_network->post(request, form);
    form->setParent(reply);
    m_reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, settings, model, wav, details, done] {
        reply->deleteLater();
        if (m_reply == reply)
            m_reply = nullptr;
        const QByteArray content = reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (details && (status == 404 || status == 405)) {
            send(settings, model, wav, false, done);
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            Answer failed;
            const QJsonValue said = QJsonDocument::fromJson(content).object().value(QStringLiteral("error"));
            const QString text = said.isObject() ? said[QStringLiteral("message")].toString() : said.toString();
            failed.error = reply->error() == QNetworkReply::ConnectionRefusedError ? tr("No speech server answers at %1. Start audio.cpp's server with a model first.").arg(settings.url)
                           : text.isEmpty() ? reply->errorString() : tr("The speech server says: %1").arg(text);
            done(failed);
            return;
        }
        done(read(content));
    });
}

SpeechServer::Answer SpeechServer::read(const QByteArray &reply)
{
    Answer answer;
    const QJsonObject root = QJsonDocument::fromJson(reply).object();
    if (root.isEmpty()) {
        answer.error = tr("The speech server's answer could not be read.");
        return answer;
    }
    answer.text = root[QStringLiteral("text")].toString().trimmed();
    answer.language = root[QStringLiteral("language")].toString();
    const double rate = root[QStringLiteral("sample_rate")].toDouble(0.0);
    const auto pieces = [rate](const QJsonArray &list, const char *textKey) {
        QVector<Piece> out;
        for (const QJsonValue &one : list) {
            Piece piece;
            const bool samples = rate > 0.0 && one.toObject().contains(QStringLiteral("start_sample"));
            piece.from = samples ? one[QStringLiteral("start_sample")].toDouble() / rate : one[QStringLiteral("start")].toDouble();
            piece.to = samples ? one[QStringLiteral("end_sample")].toDouble() / rate : one[QStringLiteral("end")].toDouble();
            piece.text = one[QLatin1String(textKey)].toString().trimmed();
            piece.speaker = one[QStringLiteral("speaker_id")].toString(one[QStringLiteral("speaker")].toString());
            if (piece.to > piece.from)
                out.append(piece);
        }
        return out;
    };
    answer.words = pieces(root[QStringLiteral("words")].toArray(), "word");
    const QVector<Piece> turns = pieces(root[QStringLiteral("speaker_turns")].toArray(), "text");
    answer.pieces = pieces(root[QStringLiteral("segments")].toArray(), "text");
    if (answer.pieces.isEmpty())
        answer.pieces = turns;
    // Who speaks in a sentence is who speaks the longest during it.
    for (Piece &piece : answer.pieces) {
        double most = 0.0;
        for (const Piece &turn : turns) {
            const double shared = std::min(piece.to, turn.to) - std::max(piece.from, turn.from);
            if (piece.speaker.isEmpty() && shared > most) {
                most = shared;
                piece.speaker = turn.speaker;
            }
        }
    }
    return answer;
}
