#ifndef FILEIO_H
#define FILEIO_H

#include <QImage>
#include <QSize>
#include <QString>

#include <string>

// File access that behaves the same for every path and every image.
//
// Two traps live here. Images carry an EXIF orientation that QImage(path)
// ignores, while training tools (Ultralytics, OpenCV's imread) apply it: an
// annotation drawn on the unrotated pixels lands in the wrong place once the
// image is trained on. And OpenCV's file APIs take a narrow string, which on
// Windows breaks on paths outside the ANSI code page (a user name or folder in
// Chinese, Hindi, ...).
namespace FileIO {

// Decodes an image with its EXIF orientation applied, so pixels are in the
// orientation every viewer and trainer shows.
QImage readImage(const QString &path);

// Size of an image as readImage() would return it, from the header only.
QSize imageSize(const QString &path);

// A narrow path OpenCV can open. ASCII paths are returned as they are; other
// paths are given as their 8.3 short form on Windows when the volume has one,
// otherwise as UTF-8 (which OpenCV's FFmpeg backend understands).
// One on another computer is fetched for it.
std::string narrowPath(const QString &path);

// The file as one of this computer, for what cannot read any other: players, other programs.
// One of another computer is fetched; empty when that does not work.
QString localPath(const QString &path);

// QDir().mkpath() for every path: that one knows nothing of other computers.
bool makePath(const QString &folder);

// QFile::copy() for every path, also from one computer to another. Nothing is written over.
bool copyFile(const QString &from, const QString &to);

} // namespace FileIO

#endif // FILEIO_H
