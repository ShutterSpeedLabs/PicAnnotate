#ifndef SOUNDSAMPLES_H
#define SOUNDSAMPLES_H

#include <QByteArray>
#include <QImage>
#include <QObject>
#include <QString>
#include <QVector>

#include <functional>

class QAudioDecoder;

// A recording in memory: one channel, 16,000 numbers a second. That is what speech models
// take, and enough to see and mark by.
struct SoundSamples
{
    static constexpr int kRate = 16000;
    QVector<qint16> values;

    double seconds() const { return double(values.size()) / kRate; }
    bool isEmpty() const { return values.isEmpty(); }
    // From when to when, as a WAV file.
    QByteArray wav(double from = 0.0, double to = -1.0) const;

    // The lowest and the highest value in each of `columns`, 0 to 1 either way.
    QVector<QPair<float, float>> outline(double from, double to, int columns) const;
    // Pitch over time: low at the bottom, up to 8 kHz; bright where it is loud.
    QImage spectrogram(double from, double to, const QSize &size) const;
    // Stretches that are not silent, for a first cut.
    QVector<QPair<double, double>> loudParts(double leastSeconds = 0.25, double gapSeconds = 0.35) const;

    // Any plain WAV; nothing with a reason for other files.
    static SoundSamples fromWav(const QByteArray &file, QString *error);
    // Several channels of 16 bits into one at our rate.
    static void append(QVector<qint16> *to, const qint16 *values, qsizetype frames, int channels, int rate, double *position);
};

// Reads a recording: WAV by itself, everything else through Qt Multimedia where the program
// has it.
class SoundLoader : public QObject
{
    Q_OBJECT
public:
    explicit SoundLoader(QObject *parent = nullptr);
    void load(const QString &path);
    void stop();
    static bool canDecode();

signals:
    void progress(double share);
    void loaded(const SoundSamples &samples, const QString &error);

private:
    void finish(const QString &error);

    QAudioDecoder *m_decoder = nullptr;
    SoundSamples m_samples;
    double m_position = 0.0;
    quint64 m_job = 0;
};

#endif // SOUNDSAMPLES_H
