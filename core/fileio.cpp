#include "fileio.h"

#include <QDir>
#include <QImageIOHandler>
#include <QImageReader>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace FileIO {

QImage readImage(const QString &path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    return reader.read();
}

QSize imageSize(const QString &path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    QSize size = reader.size();

    // size() reports the stored pixel grid; a 90 or 270 degree orientation
    // swaps it for what readImage() will actually produce.
    if (size.isValid() && (reader.transformation() & QImageIOHandler::TransformationRotate90))
        size.transpose();
    return size;
}

std::string narrowPath(const QString &path)
{
    const QString native = QDir::toNativeSeparators(path);

    bool ascii = true;
    for (const QChar c : native) {
        if (c.unicode() > 0x7f) {
            ascii = false;
            break;
        }
    }
    if (ascii)
        return native.toStdString();

#ifdef Q_OS_WIN
    const std::wstring wide = native.toStdWString();
    const DWORD needed = GetShortPathNameW(wide.c_str(), nullptr, 0);
    if (needed > 0) {
        std::wstring shortPath(needed, L'\0');
        const DWORD written = GetShortPathNameW(wide.c_str(), shortPath.data(), needed);
        if (written > 0 && written < needed) {
            shortPath.resize(written);
            const QString result = QString::fromStdWString(shortPath);
            bool shortIsAscii = true;
            for (const QChar c : result) {
                if (c.unicode() > 0x7f) {
                    shortIsAscii = false;
                    break;
                }
            }
            if (shortIsAscii)
                return result.toStdString();
        }
    }
#endif
    return native.toUtf8().toStdString();
}

} // namespace FileIO
