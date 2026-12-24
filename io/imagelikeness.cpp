#include "imagelikeness.h"

#include "../remote/remotedisk.h"
#include "../remote/remotework.h"

#include <QImage>
#include <QImageReader>
#include <QtAlgorithms>

#include <algorithm>
#include <cmath>

ImageLikeness ImageLikeness::ofFile(const QString &path)
{
    if (RemoteDisk::isRemote(path))
        return RemoteWork::likeness(path);
    QImageReader reader(path);
    // JPEG decodes straight to a small size, many times faster than in full.
    const QSize full = reader.size();
    if (full.width() > 256 && full.height() > 256)
        reader.setScaledSize(QSize(128, 128));
    return ofImage(reader.read());
}

ImageLikeness ImageLikeness::ofImage(const QImage &image)
{
    ImageLikeness like;
    if (image.isNull())
        return like;
    const QImage grey = image.convertToFormat(QImage::Format_Grayscale8);

    const QImage wide = grey.scaled(9, 8, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                            .convertToFormat(QImage::Format_Grayscale8);
    for (int y = 0; y < 8; ++y) {
        const uchar *line = wide.constScanLine(y);
        for (int x = 0; x < 8; ++x)
            like.gradient = (like.gradient << 1) | (line[x + 1] > line[x] ? 1u : 0u);
    }

    const QImage small = grey.scaled(16, 16, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                             .convertToFormat(QImage::Format_Grayscale8);
    double sum = 0.0;
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x)
            sum += small.constScanLine(y)[x];
    }
    const double mean = sum / 256.0;
    double squares = 0.0;
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x)
            squares += std::pow(small.constScanLine(y)[x] - mean, 2);
    }
    const double deviation = std::sqrt(squares / 256.0);
    like.mean = quint8(std::lround(mean));
    like.flat = deviation < 2.0;
    for (int i = 0; i < 256; ++i) {
        const double v = (small.constScanLine(i / 16)[i % 16] - mean) / std::max(deviation, 1.0);
        like.tones[i] = qint8(std::clamp(std::lround(v * 32.0), -127l, 127l));
    }
    like.valid = true;
    return like;
}

bool ImageLikeness::nearlySame(const ImageLikeness &a, const ImageLikeness &b)
{
    if (!a.valid || !b.valid || a.flat != b.flat)
        return false;
    if (a.flat)
        return std::abs(int(a.mean) - int(b.mean)) <= 2;
    if (qPopulationCount(a.gradient ^ b.gradient) > 10)
        return false;
    // Correlation of the small pictures: 1 for the same one, brighter or darker.
    qint64 both = 0;
    qint64 aa = 0;
    qint64 bb = 0;
    for (int i = 0; i < 256; ++i) {
        both += int(a.tones[i]) * b.tones[i];
        aa += int(a.tones[i]) * a.tones[i];
        bb += int(b.tones[i]) * b.tones[i];
    }
    return aa > 0 && bb > 0 && double(both) / std::sqrt(double(aa) * double(bb)) > 0.985;
}

bool ImageLikeness::somethingMoved(const ImageLikeness &a, const ImageLikeness &b)
{
    if (!a.valid || !b.valid || a.flat || b.flat)
        return false;
    // Noise, wind and a camera that shakes a little change many spots by a little; an object
    // changes the few where it is and was by much. Measured on thermal images: the second
    // largest difference was at most 17 between copies, and 19 to 38 where people had moved.
    int most = 0;
    int second = 0;
    for (int i = 0; i < 256; ++i) {
        const int apart = std::abs(int(a.tones[i]) - int(b.tones[i]));
        if (apart > most) {
            second = most;
            most = apart;
        } else {
            second = std::max(second, apart);
        }
    }
    return second > 18;
}
