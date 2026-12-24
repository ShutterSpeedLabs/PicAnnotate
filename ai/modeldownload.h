#ifndef MODELDOWNLOAD_H
#define MODELDOWNLOAD_H

#include "modelspec.h"

#include <QCryptographicHash>
#include <QObject>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;
class QSaveFile;
class RemoteLink;

// One model file being fetched, then any extra files its spec lists.
//
// The bytes are streamed straight to a QSaveFile and hashed as they arrive, so a
// 400MB encoder never sits in memory and a truncated or tampered download is
// caught before it is committed — a half-written .onnx that loads and then emits
// nonsense is far worse than a download that plainly failed.
class ModelDownload : public QObject
{
    Q_OBJECT
public:
    ModelDownload(const ModelSpec &spec, const QString &destinationPath,
                  QNetworkAccessManager *network, QObject *parent = nullptr);
    // The same for another computer, which downloads it itself.
    ModelDownload(const ModelSpec &spec, RemoteLink *there, QObject *parent = nullptr);
    ~ModelDownload() override;

    const ModelSpec &spec() const { return m_spec; }
    QString destinationPath() const { return m_destinationPath; }

    void start();
    void cancel();

    bool isFinished() const { return m_finished; }
    bool wasCancelled() const { return m_cancelled; }

signals:
    // `total` is -1 while the server has not said how big the file is.
    void progress(qint64 received, qint64 total);

    // Exactly once per download, whatever the outcome. `error` is empty on
    // success and carries a user-facing reason otherwise.
    void finished(bool ok, const QString &error);

private slots:
    void onReadyRead();
    void onDownloadProgress(qint64 received, qint64 total);
    void onReplyFinished();

private:
    // One file to fetch: the model first, then its extras.
    struct Item
    {
        QString url;
        QString path;
        QString sha256;
        QString gitBlobSha1;
        qint64 bytes = 0;
        qint64 offset = -1;   // see ModelSpec::ExtraFile
    };

    void startItem();
    // Empty when the finished item checks out, else why not.
    QString verifyItem() const;
    void fail(const QString &error);
    void cleanUpPartialFile();

    ModelSpec m_spec;
    QString m_destinationPath;
    QNetworkAccessManager *m_network = nullptr;
    RemoteLink *m_there = nullptr;
    QNetworkReply *m_reply = nullptr;
    QSaveFile *m_file = nullptr;

    QVector<Item> m_items;
    int m_current = 0;
    qint64 m_received = 0;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    QCryptographicHash m_gitHash{QCryptographicHash::Sha1};

    bool m_finished = false;
    bool m_cancelled = false;
};

#endif // MODELDOWNLOAD_H
