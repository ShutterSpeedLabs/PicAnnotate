#include "frameexporter.h"
#include "datasetformat.h"

#include "../core/fileio.h"
#include "../remote/remotedisk.h"
#include "../core/project.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QMutex>

#include <algorithm>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace FrameExporter {

namespace {

// The same for one folder whatever way leads to it. Its name alone is not enough: with a link
// to it, the images of the project would look like those of an earlier export.
QString placeOf(const QString &folder)
{
    if (RemoteDisk::isRemote(folder)) {
        const QString real = RemoteDisk::real(folder);
        return (real.isEmpty() ? QDir::cleanPath(folder) : real).toLower();
    }
#ifdef Q_OS_WIN
    const std::wstring native = QDir::toNativeSeparators(folder).toStdWString();
    const HANDLE handle = CreateFileW(native.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION info;
        const bool known = GetFileInformationByHandle(handle, &info) != 0;
        CloseHandle(handle);
        if (known && (info.nFileIndexHigh != 0 || info.nFileIndexLow != 0))
            return QStringLiteral("%1:%2:%3").arg(info.dwVolumeSerialNumber).arg(info.nFileIndexHigh).arg(info.nFileIndexLow);
    }
#else
    struct stat info;
    if (::stat(QFile::encodeName(folder).constData(), &info) == 0)
        return QStringLiteral("%1:%2").arg(quint64(info.st_dev)).arg(quint64(info.st_ino));
#endif
    return QDir::cleanPath(folder).toLower();
}

struct Way
{
    QString folder, name;
};

Way wayTo(const QString &path)
{
    const QFileInfo info(path);
    return {info.absolutePath(), info.fileName().toLower()};
}

QString plainKey(const Way &way)
{
    return way.folder.toLower() + QLatin1Char('/') + way.name;
}

QString realFile(const QString &path)
{
    return RemoteDisk::isRemote(path) ? RemoteDisk::real(path) : QFileInfo(path).canonicalFilePath();
}

} // namespace

// Capitals never count. Where they do on the disk, one file more is left alone than need be.
struct OwnImages::Files
{
    QSet<QString> files;
    QElapsedTimer age;

    explicit Files(const FrameSource &source)
    {
        QHash<QString, QString> places;
        for (int i = 0; i < source.frameCount(); ++i) {
            const QString path = source.framePath(i);
            if (path.isEmpty())
                continue;
            const Way way = wayTo(path);
            auto place = places.find(way.folder);
            if (place == places.end())
                place = places.insert(way.folder, placeOf(way.folder));
            files.insert(*place + QLatin1Char('/') + way.name);
            files.insert(plainKey(way));     // the folder may be a new one by now
        }
        // Images that are links: what they lead to is the image.
        for (auto place = places.constBegin(); place != places.constEnd(); ++place) {
            for (QDirIterator it(place.key(), QDir::Files); it.hasNext();) {
                it.next();
                if (!it.fileInfo().isSymLink())
                    continue;
                const QString real = realFile(it.filePath());
                if (real.isEmpty())
                    continue;
                const Way way = wayTo(real);
                files.insert(placeOf(way.folder) + QLatin1Char('/') + way.name);
            }
        }
        age.start();
    }
};

OwnImages::OwnImages(const Project &project)
{
    // An export asks once for each image that it writes; a project may have a hundred thousand.
    static QMutex mutex;
    static QVector<std::pair<std::weak_ptr<const FrameSource>, std::shared_ptr<const Files>>> known;
    QMutexLocker lock(&mutex);
    known.removeIf([](const auto &one) { return one.first.expired() || one.second->age.elapsed() > 60000; });
    for (const std::shared_ptr<const FrameSource> &source : {project.source(), project.madeFrom()}) {
        if (!source)
            continue;
        const auto there = std::find_if(known.cbegin(), known.cend(), [&source](const auto &one) { return one.first.lock() == source; });
        if (there != known.cend()) {
            m_files.append(there->second);
            continue;
        }
        m_files.append(std::make_shared<const Files>(*source));
        known.emplaceBack(source, m_files.last());
    }
}

bool OwnImages::contains(const QString &path)
{
    const Way way = wayTo(path);
    auto place = m_places.constFind(way.folder);
    if (place == m_places.constEnd())
        place = m_places.insert(way.folder, placeOf(way.folder));
    const QString key = *place + QLatin1Char('/') + way.name, plain = plainKey(way);
    return std::any_of(m_files.cbegin(), m_files.cend(), [&](const auto &one) { return one->files.contains(key) || one->files.contains(plain); });
}

QString ownImagesText()
{
    return QCoreApplication::translate("FrameExporter", "This folder holds the images of your project, and the export would replace them. Choose another folder.");
}

QString imageFileName(const Project &project, int index)
{
    const QString sourceFile = project.framePath(index);
    if (!sourceFile.isEmpty())
        return QFileInfo(sourceFile).fileName();

    // Video frames have no file of their own, so mint a stable, sortable name.
    return QStringLiteral("frame_%1.png").arg(index, 6, 10, QChar('0'));
}

bool asksForTurn(const QString &path)
{
    if (RemoteDisk::isRemote(path)) {
        // Only what comes before the pixels has to travel. Where that is not enough to tell,
        // the file does.
        QByteArray start = RemoteDisk::beginning(path, 256 * 1024);
        QBuffer buffer(&start);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer);
        if (reader.size().isValid())
            return reader.transformation() != QImageIOHandler::TransformationNone;
    }
    return QImageReader(path).transformation() != QImageIOHandler::TransformationNone;
}

bool makeRoom(const Project &project, const QString &destPath, QString *error)
{
    if (!QFile::exists(destPath))
        return true;
    if (OwnImages(project).contains(destPath)) {
        if (error)
            *error = ownImagesText();
        return false;
    }
    // Not written over: it may be a second name of an image that lies elsewhere.
    QFile::remove(destPath);
    return true;
}

bool writeFrameImage(const Project &project, int index, const QString &destPath, QString *error)
{
    const QString sourceFile = project.framePath(index);

    if (!sourceFile.isEmpty() && QFile::exists(destPath)) {
        const Way from = wayTo(sourceFile), to = wayTo(destPath);
        if ((from.name == to.name && placeOf(from.folder) == placeOf(to.folder))
            || (QFileInfo(sourceFile).canonicalFilePath() == QFileInfo(destPath).canonicalFilePath() && !asksForTurn(sourceFile)))
            return true;
    }
    if (!makeRoom(project, destPath, error))
        return false;

    if (!sourceFile.isEmpty()) {
        if (!project.imagesAreTemporary() && asksForTurn(sourceFile)) {
            QImageReader reader(sourceFile);
            reader.setAutoTransform(true);
            const QByteArray format = reader.format();
            const QImage upright = reader.read();
            if (!upright.isNull() && QImageWriter::supportedImageFormats().contains(format)) {
                if (upright.save(destPath, format.constData(), format.startsWith("jp") ? 95 : -1))
                    return true;
                if (error)
                    *error = QStringLiteral("Could not write %1").arg(destPath);
                return false;
            }
        }
        const bool together = RemoteDisk::computerOf(sourceFile) == RemoteDisk::computerOf(destPath);
        if (project.imagesAreTemporary() && together && QFile::rename(sourceFile, destPath))
            return true;
        if (FileIO::copyForExport(sourceFile, destPath))
            return true;
        if (error)
            *error = QStringLiteral("Could not copy %1").arg(sourceFile);
        return false;
    }

    const QImage frame = project.frameAt(index);
    if (frame.isNull()) {
        if (error)
            *error = QStringLiteral("Frame %1 could not be decoded").arg(index);
        return false;
    }

    if (!frame.save(destPath)) {
        if (error)
            *error = QStringLiteral("Could not write %1").arg(destPath);
        return false;
    }
    return true;
}

QList<int> framesToExport(const Project &project, const ExportOptions &options)
{
    const int step = std::max(1, options.everyNth);
    const auto isKeptBack = [&](int frame) {
        const FrameAnnotations &stored = project.annotationsAt(frame);
        const ReviewStatus status = stored.status();
        return stored.isLeftOut() || (options.leaveOutNeedsFix && status == ReviewStatus::NeedsFix)
               || (options.onlyChecked && status != ReviewStatus::Checked);
    };
    if (options.emptyFrames == ExportOptions::EmptyFrames::All) {
        QList<int> all;
        const int count = project.frameCount();
        all.reserve(count / step + 1);
        for (int i = 0; i < count; i += step) {
            if (!isKeptBack(i))
                all.append(i);
        }
        return all;
    }

    // A caption alone puts a frame in a caption dataset, but in a detection one
    // it would be an image without objects, which nobody said it is.
    QSet<int> chosen;
    for (int frame : project.annotatedFrameIndices()) {
        const bool hasShapes = !project.annotationsAt(frame).shapes().isEmpty()
                               || !project.tracks().tracksOnFrame(frame).isEmpty();
        if (hasShapes || options.includeTextFrames)
            chosen.insert(frame);
    }
    if (options.emptyFrames == ExportOptions::EmptyFrames::ReviewedOnly) {
        for (int frame : project.framesWithBoxesComplete())
            chosen.insert(frame);
    }

    chosen.removeIf([&](int frame) { return frame % step != 0 || isKeptBack(frame); });
    QList<int> frames(chosen.begin(), chosen.end());
    std::sort(frames.begin(), frames.end());
    return frames;
}

QString splitName(Split split)
{
    switch (split) {
    case Split::Val:
        return QStringLiteral("val");
    case Split::Test:
        return QStringLiteral("test");
    case Split::Train:
        break;
    }
    return QStringLiteral("train");
}

QString NameAllocator::claim(const QString &folder, const QString &fileName)
{
    QSet<QString> &used = m_used[folder];
    const QFileInfo info(fileName);
    const QString stem = info.completeBaseName();
    const QString suffix = info.suffix();

    QString candidateStem = stem;
    for (int n = 1; used.contains(candidateStem.toLower()); ++n)
        candidateStem = QStringLiteral("%1_%2").arg(stem).arg(n);

    used.insert(candidateStem.toLower());
    if (candidateStem == stem)
        return fileName;

    ++m_renamed;
    return suffix.isEmpty() ? candidateStem : candidateStem + QLatin1Char('.') + suffix;
}

} // namespace FrameExporter
