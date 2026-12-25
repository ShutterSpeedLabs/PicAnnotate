#include "soundsamples.h"
#include "../core/fileio.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QTimer>
#include <QUrl>
#include <QtEndian>

#ifdef PICANNOTATE_WITH_MULTIMEDIA
#include <QAudioBuffer>
#include <QAudioDecoder>
#include <QAudioFormat>
#endif

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("SoundSamples", text);
}

} // namespace

QByteArray SoundSamples::wav(double from, double to) const
{
    const qsizetype first = std::clamp<qsizetype>(qsizetype(from * kRate), 0, values.size());
    const qsizetype last = to < 0.0 ? values.size() : std::clamp<qsizetype>(qsizetype(std::llround(to * kRate)), first, values.size());
    const quint32 bytes = quint32((last - first) * 2);
    QByteArray file(44, '\0');
    const auto put32 = [&file](int at, quint32 value) { qToLittleEndian<quint32>(value, file.data() + at); };
    const auto put16 = [&file](int at, quint16 value) { qToLittleEndian<quint16>(value, file.data() + at); };
    file.replace(0, 4, "RIFF");
    put32(4, 36 + bytes);
    file.replace(8, 8, "WAVEfmt ");
    put32(16, 16);
    put16(20, 1);
    put16(22, 1);
    put32(24, kRate);
    put32(28, kRate * 2);
    put16(32, 2);
    put16(34, 16);
    file.replace(36, 4, "data");
    put32(40, bytes);
    QByteArray samples(qsizetype(bytes), Qt::Uninitialized);
    for (qsizetype i = first; i < last; ++i)
        qToLittleEndian<qint16>(values.at(i), samples.data() + 2 * (i - first));
    return file + samples;
}

void SoundSamples::append(QVector<qint16> *to, const qint16 *from, qsizetype frames, int channels, int rate, double *position)
{
    // The mean of what falls into each of our samples: enough against whistling when it is
    // made slower, and the nearest one when it is made faster.
    const double step = double(rate) / kRate;
    const auto mono = [&](qsizetype frame) {
        int sum = 0;
        for (int c = 0; c < channels; ++c)
            sum += from[frame * channels + c];
        return double(sum) / channels;
    };
    while (true) {
        const double start = *position, end = start + step;
        if (end > double(frames)) {
            *position -= double(frames);
            return;
        }
        double sum = 0.0;
        int count = 0;
        for (qsizetype i = std::max<qsizetype>(0, qsizetype(start)); i < qsizetype(end) || count == 0; ++i) {
            sum += mono(std::min(i, frames - 1));
            ++count;
        }
        to->append(qint16(std::clamp(std::lround(sum / count), -32768l, 32767l)));
        *position = end;
    }
}

SoundSamples SoundSamples::fromWav(const QByteArray &file, QString *error)
{
    SoundSamples out;
    const auto fail = [error](const QString &why) {
        *error = why;
        return SoundSamples();
    };
    if (!file.startsWith("RIFF") || file.mid(8, 4) != "WAVE")
        return fail(tr("This is no WAV file."));
    const auto u16 = [&file](qsizetype at) { return at + 2 <= file.size() ? qFromLittleEndian<quint16>(file.constData() + at) : quint16(0); };
    const auto u32 = [&file](qsizetype at) { return at + 4 <= file.size() ? qFromLittleEndian<quint32>(file.constData() + at) : quint32(0); };
    int kind = 0, channels = 0, rate = 0, bits = 0;
    for (qsizetype at = 12; at + 8 <= file.size();) {
        const QByteArray name = file.mid(at, 4);
        const quint32 length = u32(at + 4);
        const qsizetype content = at + 8;
        if (name == "fmt ") {
            kind = u16(content);
            channels = u16(content + 2);
            rate = int(u32(content + 4));
            bits = u16(content + 14);
            if (kind == 0xFFFE)
                kind = u16(content + 24);      // the longer form says it there
        } else if (name == "data") {
            if (channels < 1 || channels > 64 || rate < 1000 || (kind != 1 && kind != 3) || (bits != 8 && bits != 16 && bits != 24 && bits != 32 && bits != 64))
                return fail(tr("This kind of WAV file is not read directly."));
            const qsizetype have = std::min<qsizetype>(length, file.size() - content), wide = bits / 8, frames = have / (wide * channels);
            QVector<qint16> all(frames * channels);
            const char *from = file.constData() + content;
            for (qsizetype i = 0; i < all.size(); ++i, from += wide) {
                double value = 0.0;
                if (kind == 3)
                    value = bits == 32 ? qFromLittleEndian<float>(from) : bits == 64 ? qFromLittleEndian<double>(from) : 0.0;
                else if (bits == 8)
                    value = (int(uchar(*from)) - 128) / 128.0;
                else if (bits == 16)
                    value = qFromLittleEndian<qint16>(from) / 32768.0;
                else if (bits == 24)
                    value = ((int(uchar(from[0])) << 8 | int(uchar(from[1])) << 16 | int(uchar(from[2])) << 24) >> 8) / 8388608.0;
                else
                    value = qFromLittleEndian<qint32>(from) / 2147483648.0;
                all[i] = qint16(std::clamp(std::lround(value * 32768.0), -32768l, 32767l));
            }
            double position = 0.0;
            append(&out.values, all.constData(), frames, channels, rate, &position);
            return out;
        }
        at = content + length + (length & 1);
    }
    return fail(tr("There is no sound in this WAV file."));
}

QVector<QPair<float, float>> SoundSamples::outline(double from, double to, int columns) const
{
    QVector<QPair<float, float>> out(std::max(0, columns), {0.0f, 0.0f});
    const double step = (to - from) * kRate / std::max(1, columns);
    for (int column = 0; column < columns; ++column) {
        const qsizetype first = qsizetype(from * kRate + column * step), last = std::max<qsizetype>(first + 1, qsizetype(from * kRate + (column + 1) * step));
        if (first < 0 || first >= values.size())
            continue;
        qint16 low = 0, high = 0;
        // Of very long stretches some are enough to see.
        const qsizetype jump = std::max<qsizetype>(1, (last - first) / 400);
        for (qsizetype i = first; i < std::min(last, values.size()); i += jump) {
            low = std::min(low, values.at(i));
            high = std::max(high, values.at(i));
        }
        out[column] = {low / 32768.0f, high / 32768.0f};
    }
    return out;
}

QImage SoundSamples::spectrogram(double from, double to, const QSize &size) const
{
    if (size.isEmpty() || to <= from || values.isEmpty())
        return QImage();
    constexpr int kWindow = 512;
    cv::Mat window(1, kWindow, CV_32F);
    for (int i = 0; i < kWindow; ++i)
        window.at<float>(i) = 0.5f - 0.5f * float(std::cos(2.0 * CV_PI * i / (kWindow - 1)));
    cv::Mat loud(size.height(), size.width(), CV_32F, cv::Scalar(-100));
    for (int x = 0; x < size.width(); ++x) {
        const double middle = (from + (to - from) * (x + 0.5) / size.width()) * kRate;
        cv::Mat piece(1, kWindow, CV_32F, cv::Scalar(0));
        for (int i = 0; i < kWindow; ++i) {
            const qsizetype at = qsizetype(middle) - kWindow / 2 + i;
            if (at >= 0 && at < values.size())
                piece.at<float>(i) = values.at(at) / 32768.0f * window.at<float>(i);
        }
        cv::Mat spectrum;
        cv::dft(piece, spectrum, cv::DFT_COMPLEX_OUTPUT);
        for (int y = 0; y < size.height(); ++y) {
            // The loudest of all pitches in this row: with one of them only, a clear tone
            // that lies between two rows of a low picture would not be seen.
            const int row = size.height() - 1 - y;
            const int first = std::min(kWindow / 2 - 1, row * (kWindow / 2) / size.height());
            const int end = std::clamp((row + 1) * (kWindow / 2) / size.height(), first + 1, kWindow / 2);
            float most = 0.0f;
            for (int bin = first; bin < end; ++bin) {
                const cv::Vec2f value = spectrum.at<cv::Vec2f>(bin);
                most = std::max(most, std::hypot(value[0], value[1]));
            }
            loud.at<float>(y, x) = 20.0f * std::log10(most + 1e-6f);
        }
    }
    // Forty-five decibels below the loudest is black.
    double most = 0.0;
    cv::minMaxLoc(loud, nullptr, &most);
    most = std::max(most, -20.0);
    cv::Mat grey;
    loud.convertTo(grey, CV_8U, 255.0 / 50.0, -(most - 50.0) * 255.0 / 50.0);
    cv::Mat colour;
    cv::applyColorMap(grey, colour, cv::COLORMAP_MAGMA);
    cv::cvtColor(colour, colour, cv::COLOR_BGR2RGB);
    return QImage(colour.data, colour.cols, colour.rows, int(colour.step), QImage::Format_RGB888).copy();
}

QVector<QPair<double, double>> SoundSamples::loudParts(double leastSeconds, double gapSeconds) const
{
    // Loudness of every fiftieth of a second, against the quietest tenth of the recording.
    constexpr int kStep = kRate / 50;
    QVector<float> loud;
    for (qsizetype at = 0; at + kStep <= values.size(); at += kStep) {
        double sum = 0.0;
        for (qsizetype i = at; i < at + kStep; ++i)
            sum += double(values.at(i)) * values.at(i);
        loud.append(float(std::sqrt(sum / kStep)));
    }
    if (loud.isEmpty())
        return {};
    QVector<float> sorted = loud;
    std::sort(sorted.begin(), sorted.end());
    const float quiet = sorted.at(sorted.size() / 10), top = sorted.at(sorted.size() * 95 / 100);
    const float bar = std::max({quiet * 3.0f, top * 0.08f, 60.0f});
    QVector<QPair<double, double>> parts;
    double begun = -1.0;
    for (int i = 0; i <= loud.size(); ++i) {
        const bool on = i < loud.size() && loud.at(i) > bar;
        const double time = i / 50.0;
        if (on && begun < 0.0) {
            begun = time;
        } else if (!on && begun >= 0.0) {
            if (!parts.isEmpty() && begun - parts.last().second < gapSeconds)
                parts.last().second = time;
            else
                parts.append({begun, time});
            begun = -1.0;
        }
    }
    parts.removeIf([leastSeconds](const QPair<double, double> &one) { return one.second - one.first < leastSeconds; });
    // A little of the quiet around it: words begin softly.
    for (auto &one : parts)
        one = {std::max(0.0, one.first - 0.06), std::min(seconds(), one.second + 0.1)};
    return parts;
}

// ---- files -------------------------------------------------------------------------------------

SoundLoader::SoundLoader(QObject *parent)
    : QObject(parent)
{
}

bool SoundLoader::canDecode()
{
#ifdef PICANNOTATE_WITH_MULTIMEDIA
    return true;
#else
    return false;
#endif
}

void SoundLoader::finish(const QString &error)
{
    const SoundSamples samples = m_samples;
    m_samples.values.clear();
    m_samples.values.squeeze();
    emit loaded(samples, error);
}

void SoundLoader::load(const QString &path)
{
    stop();
    const quint64 job = ++m_job;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        const QString why = tr("Could not read %1: %2").arg(QFileInfo(path).fileName(), file.errorString());
        QTimer::singleShot(0, this, [this, why, job] {
            if (job == m_job)
                finish(why);
        });
        return;
    }
    if (file.peek(4) == "RIFF" && file.size() < 1500000000) {
        QString error;
        m_samples = SoundSamples::fromWav(file.readAll(), &error);
        if (error.isEmpty() || !canDecode()) {
            QTimer::singleShot(0, this, [this, error, job] {
                if (job == m_job)
                    finish(error);
            });
            return;
        }
    }
#ifdef PICANNOTATE_WITH_MULTIMEDIA
    m_position = 0.0;
    m_decoder = new QAudioDecoder(this);
    QAudioDecoder *decoder = m_decoder;
    QAudioFormat format;
    format.setSampleRate(SoundSamples::kRate);
    format.setChannelCount(1);
    format.setSampleFormat(QAudioFormat::Int16);
    decoder->setAudioFormat(format);
    decoder->setSource(QUrl::fromLocalFile(FileIO::localPath(path)));
    connect(decoder, &QAudioDecoder::bufferReady, this, [this, decoder] {
        while (decoder->bufferAvailable()) {
            const QAudioBuffer buffer = decoder->read();
            const QAudioFormat got = buffer.format();
            if (got.sampleFormat() == QAudioFormat::Int16 && got.sampleRate() == SoundSamples::kRate && got.channelCount() == 1) {
                const qint16 *data = buffer.constData<qint16>();
                m_samples.values.append(QVector<qint16>(data, data + buffer.sampleCount()));
                continue;
            }
            // Not every backend gives the form that was asked for.
            QVector<qint16> plain(buffer.sampleCount());
            const char *data = buffer.constData<char>();
            for (qsizetype i = 0; i < plain.size(); ++i)
                plain[i] = qint16(std::clamp(std::lround(got.normalizedSampleValue(data + i * got.bytesPerSample()) * 32767.0f), -32768l, 32767l));
            SoundSamples::append(&m_samples.values, plain.constData(), buffer.frameCount(), got.channelCount(), got.sampleRate(), &m_position);
        }
        if (decoder->duration() > 0)
            emit progress(std::clamp(double(decoder->position()) / double(decoder->duration()), 0.0, 1.0));
    });
    // These two may come while start() still runs, for a damaged file. Whoever called load()
    // hears of it afterwards, as in the cases above.
    connect(decoder, &QAudioDecoder::finished, this, [this, decoder] {
        if (m_decoder != decoder)
            return;
        m_decoder = nullptr;
        decoder->deleteLater();
        finish(m_samples.isEmpty() ? tr("There is no sound in this file.") : QString());
    }, Qt::QueuedConnection);
    connect(decoder, qOverload<QAudioDecoder::Error>(&QAudioDecoder::error), this, [this, decoder, path] {
        if (m_decoder != decoder)
            return;
        m_decoder = nullptr;
        decoder->deleteLater();
        m_samples.values.clear();
        finish(tr("%1 cannot be played: %2").arg(QFileInfo(path).fileName(), decoder->errorString()));
    }, Qt::QueuedConnection);
    decoder->start();
#else
    QTimer::singleShot(0, this, [this, job] {
        if (job == m_job)
            finish(tr("This build opens only WAV files: it was made without Qt Multimedia."));
    });
#endif
}

void SoundLoader::stop()
{
    ++m_job;
#ifdef PICANNOTATE_WITH_MULTIMEDIA
    if (m_decoder) {
        QAudioDecoder *decoder = m_decoder;
        m_decoder = nullptr;
        decoder->disconnect(this);
        decoder->stop();
        decoder->deleteLater();
    }
#endif
    m_samples.values.clear();
}
