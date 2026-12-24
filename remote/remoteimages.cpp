#include "remoteimages.h"

#include "../core/fileio.h"
#include "../trackers/cvimageconvert.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QQueue>

#include <opencv2/imgcodecs.hpp>

#include <algorithm>
#include <array>
#include <vector>

namespace {

constexpr int kRemembered = 20000;     // images whose file is known

QMutex s_mutex;
QHash<QByteArray, QString> s_files;    // some pixels of an image -> where it came from
QQueue<QByteArray> s_order;

// A few pixels spread over the image: enough to find the file, which the other side then
// compares in full.
template <typename PixelAt>
QByteArray sampled(int width, int height, const PixelAt &pixelAt)
{
    QByteArray key;
    key.reserve(16 + 3 * 144);
    key += QByteArray::number(width) + 'x' + QByteArray::number(height) + ':';
    for (int row = 0; row < 12; ++row) {
        for (int column = 0; column < 12; ++column) {
            const std::array<uchar, 3> bgr = pixelAt(int((qint64(width) * (2 * column + 1)) / 24), int((qint64(height) * (2 * row + 1)) / 24));
            key.append(reinterpret_cast<const char *>(bgr.data()), 3);
        }
    }
    return key;
}

} // namespace

QString RemoteImages::fingerprint(const cv::Mat &image)
{
    QCryptographicHash hash(QCryptographicHash::Blake2b_256);
    hash.addData(QByteArray::number(image.cols) + 'x' + QByteArray::number(image.rows) + 'x' + QByteArray::number(image.type()));
    const qsizetype row = qsizetype(image.cols) * qsizetype(image.elemSize());
    if (image.isContinuous()) {
        hash.addData(QByteArrayView(reinterpret_cast<const char *>(image.data), row * image.rows));
    } else {
        for (int y = 0; y < image.rows; ++y)
            hash.addData(QByteArrayView(reinterpret_cast<const char *>(image.ptr(y)), row));
    }
    return QString::fromLatin1(hash.result().toHex());
}

void RemoteImages::note(const QImage &image, const QString &path)
{
    if (image.isNull())
        return;
    const QByteArray key = sampled(image.width(), image.height(), [&image](int x, int y) {
        const QRgb pixel = image.pixel(x, y);
        return std::array<uchar, 3>{uchar(qBlue(pixel)), uchar(qGreen(pixel)), uchar(qRed(pixel))};
    });
    QMutexLocker lock(&s_mutex);
    if (!s_files.contains(key))
        s_order.enqueue(key);
    s_files.insert(key, path);
    while (s_order.size() > kRemembered)
        s_files.remove(s_order.dequeue());
}

QByteArray RemoteImages::packed(const cv::Mat &image, bool exact, QString *kind)
{
    if (image.empty() || image.type() != CV_8UC3)
        return QByteArray();
    if (!exact) {
        const QByteArray key = sampled(image.cols, image.rows, [&image](int x, int y) {
            const cv::Vec3b &pixel = image.at<cv::Vec3b>(y, x);
            return std::array<uchar, 3>{pixel[0], pixel[1], pixel[2]};
        });
        QString path;
        {
            QMutexLocker lock(&s_mutex);
            path = s_files.value(key);
        }
        // A file that is larger than its pixels would be as PNG gains nothing.
        QFile file(path);
        const QString suffix = QFileInfo(path).suffix().toLower();
        static const QStringList known{QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("png"), QStringLiteral("webp")};
        if (!path.isEmpty() && known.contains(suffix) && file.size() < qint64(image.total()) * 3 && file.open(QIODevice::ReadOnly)) {
            *kind = suffix;
            return file.readAll();
        }
    }
    std::vector<uchar> bytes;
    // The lightest packing: a stronger one takes longer than the line does in a home network.
    if (!cv::imencode(".png", image, bytes, {cv::IMWRITE_PNG_COMPRESSION, 1}))
        return QByteArray();
    *kind = QStringLiteral("png");
    return QByteArray(reinterpret_cast<const char *>(bytes.data()), qsizetype(bytes.size()));
}

cv::Mat RemoteImages::unpacked(const QString &file)
{
    const QImage image = FileIO::readImage(file);
    return image.isNull() ? cv::Mat() : qImageToBgrMat(image);
}
