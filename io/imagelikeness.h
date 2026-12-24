#ifndef IMAGELIKENESS_H
#define IMAGELIKENESS_H

#include <QImage>
#include <QString>

#include <array>

// A few hundred bytes that say what an image looks like, to find images that
// show almost the same thing.
struct ImageLikeness
{
    quint64 gradient = 0;               // where brightness rises from left to right, 8 x 8
    std::array<qint8, 256> tones{};     // 16 x 16 in grey, mean taken out, contrast evened
    quint8 mean = 0;
    bool flat = false;                  // hardly any contrast: a dark or empty image
    bool valid = false;

    static ImageLikeness ofFile(const QString &path);
    static ImageLikeness ofImage(const QImage &image);

    // Neighbouring frames of a video that barely moved; the same photo saved twice.
    static bool nearlySame(const ImageLikeness &a, const ImageLikeness &b);
    // Of two that are nearly the same: whether something in them is at another place, such as
    // people passing a camera that stands still.
    static bool somethingMoved(const ImageLikeness &a, const ImageLikeness &b);
};

#endif // IMAGELIKENESS_H
