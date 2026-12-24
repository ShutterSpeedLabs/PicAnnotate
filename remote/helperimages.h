#ifndef HELPERIMAGES_H
#define HELPERIMAGES_H

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QMutex>
#include <QString>

#include <opencv2/core.hpp>

// The images that windows on other computers have sent: the last ones in memory, the others
// on disk up to a limit, so that none is sent twice. For every thread.
class HelperImages
{
public:
    explicit HelperImages(const QString &folder);

    // Empty when it is not here (any more).
    cv::Mat find(const QString &fingerprint);
    // Takes one in. False when `bytes` give other pixels than the fingerprint says.
    bool take(const QString &fingerprint, const QByteArray &bytes, const QString &kind);

    static bool isFingerprint(const QString &text);

    static qint64 s_mostOnDisk;
    static qint64 s_mostInMemory;

private:
    void keep(const QString &fingerprint, const cv::Mat &image);    // with the mutex held
    void tidy();

    QString m_folder;
    QMutex m_mutex;
    QHash<QString, cv::Mat> m_images;
    QList<QString> m_order;              // the one used last at the end
    qint64 m_bytes = 0;
    int m_taken = 0;
};

#endif // HELPERIMAGES_H
