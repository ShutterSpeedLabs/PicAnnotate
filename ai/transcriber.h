#ifndef TRANSCRIBER_H
#define TRANSCRIBER_H

#include "../core/soundproject.h"
#include "../io/soundsamples.h"
#include "speechserver.h"

#include <QObject>

#include <functional>

// Has a speech server write down what is said on recordings: marks with times, texts and,
// where a model tells them apart, voices. All of it are drafts.
class Transcriber : public QObject
{
    Q_OBJECT
public:
    explicit Transcriber(QObject *parent = nullptr);

    // One recording that is loaded already.
    void write(const SoundSamples &samples, const SpeechServer::Settings &settings);
    // One stretch of it: its text alone.
    void writePart(const SoundSamples &samples, double from, double to, const SpeechServer::Settings &settings);
    void stop();
    bool isRunning() const { return m_running; }

    // Words into sentences: at a full stop, or where nobody speaks for a while.
    static QVector<SpeechServer::Piece> sentences(const QVector<SpeechServer::Piece> &words, double pause = 0.7);
    // Voices to pieces of text, by who speaks the longest during each.
    static void giveSpeakers(QVector<SpeechServer::Piece> *pieces, const QVector<SpeechServer::Piece> &turns);

signals:
    void progress(int done, int total);
    void written(const QVector<SoundMark> &marks, const QString &error);
    void partWritten(const QString &text, const QString &language, const QString &error);

private:
    void askSpeakers();
    void nextPart();
    void finish(const QString &error);

    SpeechServer *m_server;
    SpeechServer::Settings m_settings;
    SoundSamples m_samples;
    QVector<SpeechServer::Piece> m_pieces;
    QVector<QPair<double, double>> m_parts;
    int m_at = 0;
    QString m_language;
    bool m_running = false;
};

#endif // TRANSCRIBER_H
