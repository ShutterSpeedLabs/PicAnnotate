#include "bundledmodels.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QResource>
#include <QSaveFile>
#include <QStandardPaths>

namespace BundledModels {

QString directory()
{
    return QStringLiteral(":/models");
}

bool isEmbedded(const QString &path)
{
    return path.startsWith(QStringLiteral(":/")) || path.startsWith(QStringLiteral("qrc:/"));
}

int count()
{
    return QDir(directory()).entryList(QDir::Files).size();
}

QByteArray bytes(const QString &path, QString *error)
{
    const QString resourcePath = path.startsWith(QStringLiteral("qrc:/")) ? path.mid(3) : path;
    if (isEmbedded(resourcePath)) {
        const QResource resource(resourcePath);
        if (resource.isValid() && resource.compressionAlgorithm() == QResource::NoCompression
            && resource.data() && resource.size() > 0) {
            return QByteArray::fromRawData(reinterpret_cast<const char *>(resource.data()),
                                           qsizetype(resource.size()));
        }
    }
    QFile file(resourcePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QObject::tr("Could not open %1: %2").arg(path, file.errorString());
        return {};
    }
    return file.readAll();
}

QString onDisk(const QString &path, QString *error)
{
    if (!isEmbedded(path))
        return path;

    QString cacheRoot = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cacheRoot.isEmpty())
        cacheRoot = QDir::tempPath() + QStringLiteral("/PicAnnotate");
    const QString folder = cacheRoot + QStringLiteral("/bundled-models");
    const QString target = folder + QLatin1Char('/') + QFileInfo(path).fileName();

    const QByteArray data = bytes(path, error);
    if (data.isEmpty())
        return {};
    // A copy of the right size is taken to be this build's: the models are
    // fixed per build, and a different model of the same name and size is not
    // something the bundle produces.
    if (QFileInfo(target).size() == data.size())
        return target;

    if (!QDir().mkpath(folder)) {
        if (error)
            *error = QObject::tr("Could not create %1").arg(folder);
        return {};
    }
    QSaveFile out(target);
    if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit()) {
        if (error)
            *error = QObject::tr("Could not write %1: %2").arg(target, out.errorString());
        return {};
    }
    return target;
}

} // namespace BundledModels
