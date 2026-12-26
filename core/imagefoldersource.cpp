#include "imagefoldersource.h"

#include "naturalorder.h"
#include "fileio.h"

#include "../remote/remoteimages.h"
#include "../remote/workplace.h"

#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QSet>

#include <algorithm>

QStringList ImageFolderSource::supportedNameFilters()
{
    return {"*.png", "*.jpg", "*.jpeg", "*.bmp", "*.tif", "*.tiff", "*.webp"};
}

QStringList ImageFolderSource::legacyFolderOrder(const QString &path)
{
    QDir dir(path);
    dir.setNameFilters(supportedNameFilters());
    return dir.entryList(QDir::Files, QDir::Name);
}

QStringList ImageFolderSource::listFolder(const QString &path)
{
    QDir dir(path);
    dir.setNameFilters(supportedNameFilters());
    QStringList files = dir.entryList(QDir::Files, QDir::NoSort);

    NaturalOrder::sort(&files);
    return files;
}

bool ImageFolderSource::openFolder(const QString &path, QString *error)
{
    QDir dir(path);
    if (!dir.exists()) {
        if (error)
            *error = "Folder does not exist: " + path;
        return false;
    }

    const QStringList files = listFolder(path);
    if (files.isEmpty()) {
        if (error)
            *error = "No supported image files found in: " + path;
        return false;
    }

    m_directory = dir;
    m_fileList = files;
    m_sizeCache.clear();
    return true;
}

bool ImageFolderSource::openSingleImage(const QString &filePath, QString *error)
{
    const QFileInfo info(filePath);
    if (!info.exists() || !info.isFile()) {
        if (error)
            *error = "File does not exist: " + filePath;
        return false;
    }

    m_directory = info.absoluteDir();
    m_fileList = {info.fileName()};
    m_sizeCache.clear();
    return true;
}

bool ImageFolderSource::openFileList(const QString &path, const QStringList &fileNames, QString *error)
{
    QDir dir(path);
    if (!dir.exists()) {
        if (error)
            *error = "Image folder does not exist: " + path;
        return false;
    }

    // Each folder listed once: asking the disk about every file by itself takes
    // seconds for a dataset of ten thousand images.
    QHash<QString, QSet<QString>> listed;
    QStringList present;
    present.reserve(fileNames.size());
    for (const QString &name : fileNames) {
        const qsizetype slash = name.lastIndexOf(QLatin1Char('/'));
        const QString folder = slash < 0 ? QString() : name.left(slash);
        auto known = listed.constFind(folder);
        if (known == listed.constEnd()) {
            const QStringList names = QDir(dir.filePath(folder)).entryList(QDir::Files | QDir::Hidden);
            QSet<QString> lower;
            lower.reserve(names.size());
            for (const QString &one : names)
                lower.insert(one.toLower());
            known = listed.insert(folder, lower);
        }
        if (known->contains(name.mid(slash + 1).toLower()))
            present.append(name);
    }

    if (present.isEmpty()) {
        if (error)
            *error = "None of the dataset's images were found in: " + path;
        return false;
    }

    m_directory = dir;
    m_fileList = present;
    m_sizeCache.clear();
    return true;
}

int ImageFolderSource::frameCount() const
{
    return m_fileList.size();
}

QImage ImageFolderSource::frameAt(int index) const
{
    if (index < 0 || index >= m_fileList.size())
        return QImage();
    const QString path = m_directory.absoluteFilePath(m_fileList.at(index));
    const QImage image = FileIO::readImage(path);
    // Another computer is then sent the file, not its much larger pixels.
    if (WorkPlace::isAway())
        RemoteImages::note(image, path);
    return image;
}

QString ImageFolderSource::frameLabel(int index) const
{
    if (index < 0 || index >= m_fileList.size())
        return QString();
    return m_fileList.at(index);
}

QSize ImageFolderSource::frameSize(int index) const
{
    if (index < 0 || index >= m_fileList.size())
        return QSize();

    {
        const QMutexLocker lock(&m_sizeMutex);
        const auto cached = m_sizeCache.constFind(index);
        if (cached != m_sizeCache.constEnd())
            return cached.value();
    }

    // Header only, so sizing a whole folder for export does not decode a single
    // pixel. EXIF orientation is applied, matching frameAt().
    const QSize size = FileIO::imageSize(m_directory.absoluteFilePath(m_fileList.at(index)));
    // None at the moment is not for good: another computer may be out of reach.
    if (size.isEmpty())
        return size;
    const QMutexLocker lock(&m_sizeMutex);
    m_sizeCache.insert(index, size);
    return size;
}

QString ImageFolderSource::framePath(int index) const
{
    if (index < 0 || index >= m_fileList.size())
        return QString();
    return m_directory.absoluteFilePath(m_fileList.at(index));
}
