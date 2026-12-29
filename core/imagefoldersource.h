#ifndef IMAGEFOLDERSOURCE_H
#define IMAGEFOLDERSOURCE_H

#include "framesource.h"

#include <QDir>
#include <QHash>
#include <QMutex>
#include <QStringList>

class ImageFolderSource : public FrameSource
{
public:
    bool openFolder(const QString &path, QString *error);
    bool openSingleImage(const QString &filePath, QString *error);

    // Opens an explicit, ordered file list living under `path`. Dataset imports
    // use this so frame order matches the order the dataset declared.
    bool openFileList(const QString &path, const QStringList &fileNames, QString *error);

    static QStringList supportedNameFilters();

    // The image files in `path`, in the order openFolder() presents them:
    // natural order, so img2 sorts before img10.
    static QStringList listFolder(const QString &path);

    // The order format-3 projects assumed (plain QDir::Name), needed only to work
    // out which file each of their frame indices referred to.
    static QStringList legacyFolderOrder(const QString &path);

    int frameCount() const override;
    QImage frameAt(int index) const override;
    bool readsSideBySide() const override { return true; }
    QString frameLabel(int index) const override;
    QSize frameSize(int index) const override;
    QString framePath(int index) const override;

private:
    QDir m_directory;
    QStringList m_fileList;
    // An export asks on its own thread while the window paints.
    mutable QMutex m_sizeMutex;
    mutable QHash<int, QSize> m_sizeCache;
};

#endif // IMAGEFOLDERSOURCE_H
