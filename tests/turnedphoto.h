#ifndef TURNEDPHOTO_H
#define TURNEDPHOTO_H

#include <QBuffer>
#include <QByteArray>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QString>

// A JPEG as phones write them: 80 x 40 pixels lying on their side, red on the left and blue on
// the right, and a mark to turn them. Upright it is 40 x 80, red above blue. Qt writes no such
// marks, so it is put in by hand.
inline bool writeTurnedPhoto(const QString &path)
{
    QImage image(80, 40, QImage::Format_RGB32);
    image.fill(Qt::red);
    {
        QPainter paint(&image);
        paint.fillRect(40, 0, 40, 40, Qt::blue);
    }
    QByteArray jpeg;
    {
        QBuffer buffer(&jpeg);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "JPEG", 95))
            return false;
    }
    static const unsigned char mark[] = {
        0xFF, 0xE1, 0x00, 0x22, 'E', 'x', 'i', 'f', 0x00, 0x00, 0x49, 0x49, 0x2A, 0x00, 0x08, 0x00, 0x00, 0x00,
        0x01, 0x00, 0x12, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    jpeg.insert(2, reinterpret_cast<const char *>(mark), sizeof(mark));
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(jpeg) == jpeg.size();
}

// As a program sees it that does not know of the mark.
inline bool isUprightPhoto(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray bytes = file.readAll();
    const QImage image = QImage::fromData(bytes);
    return !bytes.contains("Exif") && image.size() == QSize(40, 80) && image.pixelColor(20, 10).red() > 200 && image.pixelColor(20, 70).blue() > 200;
}

#endif // TURNEDPHOTO_H
