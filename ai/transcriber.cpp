#include "transcriber.h"

#include <QUuid>

#include <algorithm>

Transcriber::Transcriber(QObject *parent)
    : QObject(parent)
    , m_server(new SpeechServer(this))
{
}

void Transcriber::stop()
{
    m_server->stop();
    if (m_running)
        finish(QString());
}

void Transcriber::finish(const QString &error)
{
    m_running = false;
    QVector<SoundMark> marks;
    for (const SpeechServer::Piece &one : std::as_const(m_pieces)) {
        SoundMark mark;
        mark.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        mark.from = std::max(0.0, one.from);
        mark.to = std::min(m_samples.seconds(), one.to);
        mark.text = one.text;
        mark.speaker = one.speaker;
        mark.language = m_language;
        mark.origin = TextOrigin::fromModel(m_settings.model);
        if (mark.to > mark.from)
            marks.append(mark);
    }
    m_samples = SoundSamples();
    emit written(marks, error);
}

void Transcriber::write(const SoundSamples &samples, const SpeechServer::Settings &settings)
{
    stop();
    m_samples = samples;
    m_settings = settings;
    m_pieces.clear();
    m_parts.clear();
    m_language = settings.language;
    m_running = true;
    emit progress(0, 1);
    m_server->listen(settings, settings.model, samples.wav(), [this](const SpeechServer::Answer &answer) {
        if (!m_running)
            return;
        if (!answer.ok()) {
            finish(answer.error);
            return;
        }
        if (!answer.language.isEmpty())
            m_language = answer.language;
        m_pieces = answer.pieces;
        const bool texts = std::any_of(m_pieces.cbegin(), m_pieces.cend(), [](const SpeechServer::Piece &one) { return !one.text.isEmpty(); });
        if (!texts && !answer.words.isEmpty()) {
            const QVector<SpeechServer::Piece> turns = m_pieces;
            m_pieces = sentences(answer.words);
            giveSpeakers(&m_pieces, turns);
        } else if (!texts && !answer.text.isEmpty()) {
            // Only the text, without times: every stretch in which somebody speaks by itself.
            m_parts = m_samples.loudParts(0.3, 0.6);
            if (m_parts.size() <= 1) {
                m_pieces = {{m_parts.isEmpty() ? 0.0 : m_parts.first().first, m_parts.isEmpty() ? m_samples.seconds() : m_parts.first().second, answer.text, QString()}};
            } else {
                m_pieces.clear();
                m_at = 0;
                nextPart();
                return;
            }
        }
        askSpeakers();
    });
}

void Transcriber::nextPart()
{
    if (m_at >= m_parts.size()) {
        askSpeakers();
        return;
    }
    emit progress(m_at, int(m_parts.size()));
    const auto [from, to] = m_parts.at(m_at++);
    m_server->listen(m_settings, m_settings.model, m_samples.wav(from, to), [this, from = from, to = to](const SpeechServer::Answer &answer) {
        if (!m_running)
            return;
        if (!answer.ok()) {
            finish(answer.error);
            return;
        }
        if (!answer.text.isEmpty())
            m_pieces.append({from, to, answer.text, QString()});
        nextPart();
    });
}

void Transcriber::askSpeakers()
{
    const bool known = std::any_of(m_pieces.cbegin(), m_pieces.cend(), [](const SpeechServer::Piece &one) { return !one.speaker.isEmpty(); });
    if (known || m_settings.speakersModel.isEmpty()) {
        finish(QString());
        return;
    }
    m_server->listen(m_settings, m_settings.speakersModel, m_samples.wav(), [this](const SpeechServer::Answer &answer) {
        if (!m_running)
            return;
        // The texts are worth something without the voices as well.
        if (answer.ok())
            giveSpeakers(&m_pieces, answer.pieces);
        finish(answer.ok() ? QString() : tr("The texts are there, but the voices were not told apart: %1").arg(answer.error));
    });
}

void Transcriber::writePart(const SoundSamples &samples, double from, double to, const SpeechServer::Settings &settings)
{
    stop();
    m_server->listen(settings, settings.model, samples.wav(from, to), [this](const SpeechServer::Answer &answer) { emit partWritten(answer.text, answer.language, answer.error); });
}

QVector<SpeechServer::Piece> Transcriber::sentences(const QVector<SpeechServer::Piece> &words, double pause)
{
    QVector<SpeechServer::Piece> out;
    for (const SpeechServer::Piece &word : words) {
        const bool goesOn = !out.isEmpty() && word.from - out.last().to < pause && out.last().to - out.last().from < 20.0
                            && !QStringLiteral(".?!\u0964").contains(out.last().text.right(1)) && (word.speaker.isEmpty() || word.speaker == out.last().speaker);
        if (goesOn) {
            out.last().to = word.to;
            out.last().text += QLatin1Char(' ') + word.text;
        } else {
            out.append(word);
        }
    }
    return out;
}

void Transcriber::giveSpeakers(QVector<SpeechServer::Piece> *pieces, const QVector<SpeechServer::Piece> &turns)
{
    for (SpeechServer::Piece &piece : *pieces) {
        double most = 0.0;
        for (const SpeechServer::Piece &turn : turns) {
            const double shared = std::min(piece.to, turn.to) - std::max(piece.from, turn.from);
            if (!turn.speaker.isEmpty() && shared > most) {
                most = shared;
                piece.speaker = turn.speaker;
            }
        }
    }
}
