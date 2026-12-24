#ifndef REMOTEIMAGES_H
#define REMOTEIMAGES_H

#include <QByteArray>
#include <QImage>
#include <QString>

#include <opencv2/core.hpp>

// Images on their way to another computer.
//
// Both sides call an image by the fingerprint of its pixels, so that it is sent only once.
// What is sent is the file that the image was read from, where that is known: a JPEG of 100
// KB instead of a megabyte. The other side reads it in the same way and compares the
// fingerprint. Should it get other pixels, it says so and gets them exactly: a model has to
// give the same answer there as here.
namespace RemoteImages {

QString fingerprint(const cv::Mat &bgrImage);

// Tells that `image` was read from `path`. Called for every image that is read from a file
// while work is done elsewhere; cheap, as it only looks at a few pixels. Any thread.
void note(const QImage &image, const QString &path);

// The bytes to send, and what they are: "jpg", "png" ... `exact`: not the file, but the
// pixels themselves.
QByteArray packed(const cv::Mat &bgrImage, bool exact, QString *kind);

// The same reading on the other side. Empty when it is no image.
cv::Mat unpacked(const QString &file);

} // namespace RemoteImages

#endif // REMOTEIMAGES_H
