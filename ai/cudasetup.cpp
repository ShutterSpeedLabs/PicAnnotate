#include "cudasetup.h"

#include "graphicscards.h"
#include "onnxsession.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QProcess>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QThreadPool>

#include <algorithm>

namespace {

QJsonObject catalogue()
{
    QFile file(QStringLiteral(":/ai/cuda.json"));
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

bool isWanted(const QString &name)
{
    const QString lower = name.toLower();
    return lower.endsWith(QLatin1String(".dll")) || lower.contains(QLatin1String(".so"))
           || lower.startsWith(QLatin1String("license")) || lower.startsWith(QLatin1String("thirdparty"))
           || lower.endsWith(QLatin1String("eula.txt"));
}

} // namespace

CudaSetup::CudaSetup()
    : m_network(new QNetworkAccessManager(this))
{
}

double CudaSetup::leastDriver()
{
    return catalogue().value(QLatin1String("least_driver")).toDouble();
}

void CudaSetup::setWay(const ModelDownload::Way &way)
{
    m_way = way;
    m_network->setProxy(way ? QNetworkProxy(QNetworkProxy::NoProxy) : QNetworkProxy(QNetworkProxy::DefaultProxy));
}

CudaSetup &CudaSetup::instance()
{
    static CudaSetup setup;
    return setup;
}

QVector<CudaSetup::Package> CudaSetup::packages()
{
#if defined(Q_OS_WIN)
    const QString system = QStringLiteral("windows");
#elif defined(Q_OS_LINUX)
    const QString system = QStringLiteral("linux");
#else
    const QString system;   // NVIDIA makes none for Macs
#endif
    QVector<Package> found;
    for (const QJsonValue &value : catalogue().value(system).toArray()) {
        const QJsonObject o = value.toObject();
        found.append({o[QLatin1String("name")].toString(), o[QLatin1String("url")].toString(), o[QLatin1String("sha256")].toString(),
                      qint64(o[QLatin1String("bytes")].toDouble())});
    }
    return found;
}

qint64 CudaSetup::downloadBytes()
{
    qint64 sum = 0;
    for (const Package &package : packages())
        sum += package.bytes;
    return sum;
}

QString CudaSetup::folder()
{
    static const QString set = [] {
        QCryptographicHash hash(QCryptographicHash::Sha256);
        for (const Package &package : packages())
            hash.addData(package.sha256.toLatin1());
        return QString::fromLatin1(hash.result().toHex().left(8));
    }();
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/gpu-%1/cuda").arg(set);
}

double CudaSetup::nvidiaDriver(const QString &version)
{
    const QStringList parts = version.split(QLatin1Char('.'));
    if (parts.size() != 4)
        return version.section(QLatin1Char('.'), 0, 1).toDouble();
    // Windows counts otherwise: the last five digits of 32.0.16.1017 are 610.17.
    const QString digits = (parts.at(2) + parts.at(3).rightJustified(4, QLatin1Char('0'))).right(5);
    return digits.toDouble() / 100.0;
}

QString CudaSetup::obstacle()
{
    QString driver;
    for (const GraphicsCard &card : GraphicsCards::list()) {
        if (card.maker == GraphicsCard::Maker::Nvidia)
            driver = card.driver;
    }
    return obstacle(GraphicsCards::has(GraphicsCard::Maker::Nvidia), driver,
                    !OnnxSession::partPath(ExecutionProvider::Cuda).isEmpty(), packages());
}

QString CudaSetup::obstacle(bool hasNvidia, const QString &driver, bool isThere, const QVector<Package> &packages)
{
    if (!hasNvidia)
        return tr("CUDA is for NVIDIA cards, and this computer has none.");
    if (packages.isEmpty())
        return tr("There is no CUDA for this system.");
    if (isThere)
        return tr("CUDA is there already.");
    const double number = nvidiaDriver(driver);
    if (number > 0.0 && number < leastDriver()) {
        return tr("CUDA needs NVIDIA's driver %1 or later; this computer has %2. Update the driver first.")
            .arg(leastDriver(), 0, 'f', 0).arg(number, 0, 'f', 2);
    }
    return QString();
}

void CudaSetup::start()
{
    if (m_running)
        return;
    m_running = true;
    const QVector<Package> all = packages();
    const QString downloads = folder() + QStringLiteral(".new/downloads");
    QDir().mkpath(downloads);
    // The packages, and the same again unpacked.
    const QStorageInfo disk(downloads);
    if (disk.isValid() && disk.bytesAvailable() < 3 * downloadBytes()) {
        done(false, tr("There is not enough room on %1: %2 GB are needed for a while.").arg(disk.rootPath())
                        .arg(3.0 * double(downloadBytes()) / 1e9, 0, 'f', 1));
        return;
    }
    if (all.isEmpty()) {
        done(false, tr("There is no CUDA for this system."));
        return;
    }
    ModelSpec spec;
    spec.id = QStringLiteral("cuda");
    spec.downloadUrl = all.first().url;
    spec.sha256 = all.first().sha256;
    spec.downloadBytes = all.first().bytes;
    for (int i = 1; i < all.size(); ++i) {
        ModelSpec::ExtraFile file;
        file.url = all.at(i).url;
        file.fileName = all.at(i).name;
        file.sha256 = all.at(i).sha256;
        file.bytes = all.at(i).bytes;
        spec.extraFiles.append(file);
    }
    m_download = new ModelDownload(spec, downloads + QLatin1Char('/') + all.first().name, m_network, this);
    m_download->setWay(m_way);
    connect(m_download, &ModelDownload::progress, this, &CudaSetup::progress);
    connect(m_download, &ModelDownload::finished, this, [this](bool ok, const QString &error) {
        m_download->deleteLater();
        m_download = nullptr;
        if (ok)
            unpackAll();
        else
            done(false, error);
    });
    m_download->start();
}

void CudaSetup::cancel()
{
    if (m_download)
        m_download->cancel();
}

void CudaSetup::unpackAll()
{
    emit unpacking();
    const QString place = folder();
    QStringList archives;
    for (const Package &package : packages())
        archives.append(place + QStringLiteral(".new/downloads/") + package.name);
    // 2 GB: beside the window, not in it.
    QThreadPool::globalInstance()->start([this, place, archives] {
        QString error;
        const QString fresh = place + QStringLiteral(".new/cuda");
        bool ok = QDir().mkpath(fresh);
        for (const QString &archive : archives)
            ok = ok && unpack(archive, fresh, &error);
        if (ok) {
            QDir(place).removeRecursively();
            ok = QDir().rename(fresh, place);
            if (!ok)
                error = tr("The libraries could not be put into %1.").arg(place);
        }
        if (ok) {
            // Sets of earlier versions; what another window still uses stays.
            const QFileInfo mine(QFileInfo(place).path());
            for (const QFileInfo &other : mine.dir().entryInfoList({QStringLiteral("gpu-????????")}, QDir::Dirs | QDir::NoDotAndDotDot)) {
                if (other.fileName() != mine.fileName())
                    QDir(other.absoluteFilePath()).removeRecursively();
            }
        }
        QMetaObject::invokeMethod(this, [this, ok, error] { done(ok, error); }, Qt::QueuedConnection);
    });
}

void CudaSetup::done(bool ok, const QString &error)
{
    // Made by start(); the packages are of no more use, or not whole.
    QDir(folder() + QStringLiteral(".new")).removeRecursively();
    m_running = false;
    emit finished(ok, error);
}

bool CudaSetup::unpack(const QString &archive, const QString &target, QString *error)
{
    QTemporaryDir scratch(target + QStringLiteral("/.unpack-XXXXXX"));
    if (!scratch.isValid()) {
        *error = tr("Could not write to %1.").arg(target);
        return false;
    }
    // A Python package is a zip file. Windows' own tar reads those too; on Linux Python
    // does, which every desktop has, or else unzip.
    QVector<QPair<QString, QStringList>> ways;
    const bool zip = archive.endsWith(QLatin1String(".whl")) || archive.endsWith(QLatin1String(".zip"));
#ifdef Q_OS_WIN
    // By its full name: another tar, such as Git's, may come first and cannot read zip files.
    ways.append({qEnvironmentVariable("SystemRoot", QStringLiteral("C:\\Windows")) + QStringLiteral("\\System32\\tar.exe"),
                 {QStringLiteral("-xf"), QDir::toNativeSeparators(archive), QStringLiteral("-C"), QDir::toNativeSeparators(scratch.path())}});
#else
    if (zip) {
        ways.append({QStringLiteral("python3"), {QStringLiteral("-m"), QStringLiteral("zipfile"), QStringLiteral("-e"), archive, scratch.path()}});
        ways.append({QStringLiteral("unzip"), {QStringLiteral("-q"), archive, QStringLiteral("-d"), scratch.path()}});
    } else {
        ways.append({QStringLiteral("tar"), {QStringLiteral("-xf"), archive, QStringLiteral("-C"), scratch.path()}});
    }
#endif
    Q_UNUSED(zip);
    bool unpacked = false;
    QString said;
    for (const auto &[program, arguments] : std::as_const(ways)) {
        QProcess process;
        process.start(program, arguments);
        if (!process.waitForStarted(10000)) {
            said = tr("%1 was not found").arg(program);
            continue;
        }
        process.waitForFinished(600000);
        unpacked = process.state() == QProcess::NotRunning && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
        if (unpacked)
            break;
        said = QString::fromLocal8Bit(process.readAllStandardError()).trimmed().left(300);
    }
    if (!unpacked) {
        *error = tr("%1 could not be unpacked: %2").arg(QFileInfo(archive).fileName(), said);
        return false;
    }
    const QString package = QFileInfo(archive).fileName().section(QLatin1Char('-'), 0, 0);
    int taken = 0;
    QDirIterator files(scratch.path(), QDir::Files, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const QString path = files.next();
        QString name = QFileInfo(path).fileName();
        if (!isWanted(name))
            continue;
        const bool library = name.contains(QLatin1String(".so")) || name.endsWith(QLatin1String(".dll"), Qt::CaseInsensitive);
        if (!library)
            name = package + QLatin1Char('-') + name;   // every package has a "License.txt"
        const QString to = target + QLatin1Char('/') + name;
        QFile::remove(to);
        if (!QFile::rename(path, to)) {
            *error = tr("Could not write %1.").arg(to);
            return false;
        }
        taken += library ? 1 : 0;
    }
    if (taken == 0) {
        *error = tr("%1 holds no library.").arg(QFileInfo(archive).fileName());
        return false;
    }
    return true;
}
