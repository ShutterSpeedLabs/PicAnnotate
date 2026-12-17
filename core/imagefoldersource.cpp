#include "imagefoldersource.h"
#include "fileio.h"

#include <QCollator>
#include <QFileInfo>
#include <QImageReader>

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

    // Numeric-aware, case-insensitive: frame_2 before frame_10, as a file
    // manager would show them. Ties fall back to the raw name so the order is
    // total and stable across runs.
    QCollator collator;
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(files.begin(), files.end(), [&collator](const QString &a, const QString &b) {
        const int order = collator.compare(a, b);
        return order != 0 ? order < 0 : a < b;
    });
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

    QStringList present;
    present.reserve(fileNames.size());
    for (const QString &name : fileNames) {
        if (dir.exists(name))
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
    return FileIO::readImage(m_directory.absoluteFilePath(m_fileList.at(index)));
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

    const auto cached = m_sizeCache.constFind(index);
    if (cached != m_sizeCache.constEnd())
        return cached.value();

    // Header only, so sizing a whole folder for export does not decode a single
    // pixel. EXIF orientation is applied, matching frameAt().
    const QSize size = FileIO::imageSize(m_directory.absoluteFilePath(m_fileList.at(index)));
    m_sizeCache.insert(index, size);
    return size;
}

QString ImageFolderSource::framePath(int index) const
{
    if (index < 0 || index >= m_fileList.size())
        return QString();
    return m_directory.absoluteFilePath(m_fileList.at(index));
}
