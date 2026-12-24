#include "helperimages.h"

#include "remoteimages.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

qint64 HelperImages::s_mostOnDisk = 10LL << 30;
qint64 HelperImages::s_mostInMemory = 700LL << 20;

namespace {

qint64 sizeOf(const cv::Mat &image)
{
    return qint64(image.total() * image.elemSize());
}

} // namespace

HelperImages::HelperImages(const QString &folder)
    : m_folder(folder)
{
}

bool HelperImages::isFingerprint(const QString &text)
{
    // It becomes the name of a file, and it comes from outside.
    static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
    return hex.match(text).hasMatch();
}

void HelperImages::keep(const QString &fingerprint, const cv::Mat &image)
{
    if (m_images.contains(fingerprint)) {
        m_order.removeOne(fingerprint);
        m_order.append(fingerprint);
        return;
    }
    m_images.insert(fingerprint, image);
    m_order.append(fingerprint);
    m_bytes += sizeOf(image);
    while (m_bytes > s_mostInMemory && m_order.size() > 1)
        m_bytes -= sizeOf(m_images.take(m_order.takeFirst()));
}

cv::Mat HelperImages::find(const QString &fingerprint)
{
    if (!isFingerprint(fingerprint))
        return cv::Mat();
    {
        QMutexLocker lock(&m_mutex);
        const auto it = m_images.constFind(fingerprint);
        if (it != m_images.constEnd()) {
            const cv::Mat image = *it;
            keep(fingerprint, image);
            return image;
        }
    }
    const QStringList files = QDir(m_folder).entryList({fingerprint + QStringLiteral(".*")}, QDir::Files);
    if (files.isEmpty())
        return cv::Mat();
    const QString path = m_folder + QLatin1Char('/') + files.first();
    const cv::Mat image = RemoteImages::unpacked(path);
    if (image.empty() || RemoteImages::fingerprint(image) != fingerprint) {
        QFile::remove(path);
        return cv::Mat();
    }
    // Used now, so it is not among the first to go.
    QFile file(path);
    if (file.open(QIODevice::ReadWrite))
        file.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
    QMutexLocker lock(&m_mutex);
    keep(fingerprint, image);
    return image;
}

bool HelperImages::take(const QString &fingerprint, const QByteArray &bytes, const QString &kind)
{
    static const QStringList kinds{QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("png"), QStringLiteral("webp")};
    if (!isFingerprint(fingerprint) || !kinds.contains(kind) || bytes.isEmpty())
        return false;
    QDir().mkpath(m_folder);
    const QString path = QStringLiteral("%1/%2.%3").arg(m_folder, fingerprint, kind);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
        return false;
    file.close();
    const cv::Mat image = RemoteImages::unpacked(path);
    if (image.empty() || RemoteImages::fingerprint(image) != fingerprint) {
        file.remove();
        return false;
    }
    bool full = false;
    {
        QMutexLocker lock(&m_mutex);
        keep(fingerprint, image);
        full = ++m_taken % 200 == 1;
    }
    if (full)
        tidy();
    return true;
}

void HelperImages::tidy()
{
    qint64 sum = 0;
    // The newest first: those beyond the limit go.
    for (const QFileInfo &file : QDir(m_folder).entryInfoList(QDir::Files, QDir::Time)) {
        sum += file.size();
        if (sum > s_mostOnDisk)
            QFile::remove(file.absoluteFilePath());
    }
}
