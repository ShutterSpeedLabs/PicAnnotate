#include "fileio.h"

#include "../remote/remotedisk.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QImageIOHandler>
#include <QImageReader>

#ifdef Q_OS_LINUX
#include <QCoreApplication>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#endif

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
    // For one on another computer only its size travels, and those of its neighbours.
    if (RemoteDisk::isRemote(path))
        return RemoteDisk::imageSize(path);
    QImageReader reader(path);
    reader.setAutoTransform(true);
    QSize size = reader.size();

    // size() reports the stored pixel grid; a 90 or 270 degree orientation
    // swaps it for what readImage() will actually produce.
    if (size.isValid() && (reader.transformation() & QImageIOHandler::TransformationRotate90))
        size.transpose();
    return size;
}

QString localPath(const QString &path)
{
    return RemoteDisk::isRemote(path) ? RemoteDisk::fetch(path, nullptr) : path;
}

bool makePath(const QString &folder)
{
    if (!RemoteDisk::isRemote(folder))
        return QDir().mkpath(folder);
    const std::optional<RemoteDisk::Entry> there = RemoteDisk::stat(folder);
    return (there && there->folder) || RemoteDisk::makeFolder(folder, true, nullptr);
}

bool copyFile(const QString &from, const QString &to)
{
    if (RemoteDisk::isRemote(from) || RemoteDisk::isRemote(to))
        return RemoteDisk::copyFile(from, to, false, nullptr);
    return QFile::copy(from, to);
}

#ifdef Q_OS_LINUX
namespace {

// Beside the file, under a name that nobody else has.
QString besideFor(const QString &path)
{
    static std::atomic<quint64> number{0};
    return path + QStringLiteral(".%1-%2.part").arg(QCoreApplication::applicationPid()).arg(++number);
}

} // namespace
#endif

bool copyForExport(const QString &from, const QString &to)
{
#ifdef Q_OS_LINUX
    if (!RemoteDisk::isRemote(from) && !RemoteDisk::isRemote(to) && !from.startsWith(QLatin1Char(':'))) {
        if (QFile::exists(to))
            return false;
        const QString part = besideFor(to);
        std::error_code error;
        std::filesystem::copy_file(QFile::encodeName(from).toStdString(), QFile::encodeName(part).toStdString(), error);
        // rename() of the system, not Qt's: nothing to look up again for each of a hundred thousand.
        if (!error && std::rename(QFile::encodeName(part).constData(), QFile::encodeName(to).constData()) == 0)
            return true;
        QFile::remove(part);
        return false;
    }
#endif
    return copyFile(from, to);
}

bool writeForExport(const QString &path, const QByteArray &content, QString *error)
{
#ifdef Q_OS_LINUX
    if (!RemoteDisk::isRemote(path)) {
        const QString part = besideFor(path);
        QFile file(part);
        const bool written = file.open(QIODevice::WriteOnly) && file.write(content) == content.size() && file.flush();
        if (!written && error)
            *error = file.errorString();
        file.close();
        if (written && std::rename(QFile::encodeName(part).constData(), QFile::encodeName(path).constData()) == 0)
            return true;
        if (written && error)
            *error = QString::fromLocal8Bit(std::strerror(errno));
        QFile::remove(part);
        return false;
    }
#endif
    SaveFile file(path);
    if (file.open(QIODevice::WriteOnly) && file.write(content) == content.size() && file.commit())
        return true;
    if (error)
        *error = file.errorString();
    return false;
}

std::string narrowPath(const QString &path)
{
    if (RemoteDisk::isRemote(path))
        return narrowPath(localPath(path));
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

QString FileIO::fingerprint(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    constexpr qint64 kPart = 65536;
    QCryptographicHash hash(QCryptographicHash::Sha1);
    hash.addData(QByteArray::number(file.size()));
    if (file.size() <= 3 * kPart) {
        hash.addData(file.readAll());
    } else {
        for (qint64 at : {qint64(0), file.size() / 2, file.size() - kPart}) {
            file.seek(at);
            hash.addData(file.read(kPart));
        }
    }
    return QString::fromLatin1(hash.result().toHex());
}
