#ifndef UNEVENVIDEO_H
#define UNEVENVIDEO_H

#include "core/fileio.h"

#include <QColor>
#include <QFile>
#include <QImage>
#include <QString>
#include <QtEndian>

#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

// A small video whose frames show their number, and that is as real ones can be: part of it is
// three times as slow, two frames have the same time, and the file says that it has kTooMany
// frames more than there are. OpenCV cannot write such a file, so its table of times is changed
// afterwards. Not on a Mac, where the system writes the file another way.
namespace UnevenVideo {

constexpr int kFrames = 300;
constexpr int kTooMany = 5;

// `even`: as it comes from OpenCV, with all frames at the same distance and the right number.
inline bool write(const QString &path, bool even = false)
{
    {
        const cv::Size size(640, 96);
        cv::VideoWriter writer(FileIO::narrowPath(path), cv::CAP_FFMPEG, cv::VideoWriter::fourcc('m', 'p', '4', 'v'), 25.0, size);
        if (!writer.isOpened())
            return false;
        for (int i = 0; i < kFrames; ++i) {
            cv::Mat frame(size, CV_8UC3, cv::Scalar(0, 0, 0));
            for (int b = 0; b < 10; ++b) {
                if (i & (1 << b))
                    frame(cv::Rect(b * 64, 0, 64, 96)).setTo(cv::Scalar(255, 255, 255));
            }
            writer.write(frame);
        }
    }
    if (even)
        return true;
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite))
        return false;
    QByteArray data = file.readAll();
    // The table lies in boxes within boxes; each begins with its size.
    qsizetype at = data.indexOf("mdat");
    if (at < 0 || data.lastIndexOf("moov") < at)
        return false;
    at = data.lastIndexOf("moov");
    const qsizetype edits = data.indexOf("edts", at);
    if (edits >= 0)
        data.replace(edits, 4, "free");   // it says where the video ends, by the old times
    constexpr quint32 kMore = 3 * 8;
    qsizetype box = at;
    for (const char *name : {"moov", "trak", "mdia", "minf", "stbl", "stts"}) {
        box = data.indexOf(name, box);
        if (box < 4)
            return false;
        char *size = data.data() + box - 4;
        qToBigEndian(qFromBigEndian<quint32>(size) + kMore, size);
    }
    const qsizetype table = box + 8;      // after the name and the version
    if (qFromBigEndian<quint32>(data.constData() + table) != 1)
        return false;
    const quint32 step = qFromBigEndian<quint32>(data.constData() + table + 8);
    const quint32 entries[] = {4, 100, step, 100, 3 * step, 1, 0, kFrames - 201 + kTooMany, step};
    QByteArray bytes(sizeof(entries), 0);
    for (size_t i = 0; i < std::size(entries); ++i)
        qToBigEndian(entries[i], bytes.data() + i * 4);
    data.replace(table, 12, bytes);
    return file.seek(0) && file.write(data) == data.size();
}

// The number a frame shows; -1 for none.
inline int numberOn(const QImage &image)
{
    if (image.isNull())
        return -1;
    int value = 0;
    for (int b = 0; b < 10; ++b)
        value |= qGray(image.pixel(b * 64 + 32, image.height() / 2)) > 128 ? 1 << b : 0;
    return value;
}

} // namespace UnevenVideo

#endif // UNEVENVIDEO_H
