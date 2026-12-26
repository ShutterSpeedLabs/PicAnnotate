#ifndef MODELDOWNLOAD_H
#define MODELDOWNLOAD_H

#include "modelspec.h"

#include <QCryptographicHash>
#include <QObject>
#include <QString>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QSaveFile;
class QUrl;
class RemoteLink;

// One model file being fetched, then any extra files its spec lists.
//
// The bytes are streamed straight to a QSaveFile and hashed as they arrive, so a
// 400MB encoder never sits in memory and a truncated or tampered download is
// caught before it is committed — a half-written .onnx that loads and then emits
// nonsense is far worse than a download that plainly failed.
//
// When the connection breaks off, nothing comes any more or the server is busy, it goes on from there.
class ModelDownload : public QObject
{
    Q_OBJECT
public:
    ModelDownload(const ModelSpec &spec, const QString &destinationPath,
                  QNetworkAccessManager *network, QObject *parent = nullptr);
    // The same for another computer, which downloads it itself.
    ModelDownload(const ModelSpec &spec, RemoteLink *there, QObject *parent = nullptr);
    ~ModelDownload() override;

    // Another way than this computer's own: the port of this computer that leads to the place
    // of `url`, or 0 and why not. Certificates are still looked at under the place's name.
    using Way = std::function<quint16(const QUrl &url, QString *error)>;
    void setWay(const Way &way) { m_way = way; }

    // Shorter in tests: how long nothing may come, and the first pause before it goes on.
    static int s_quietMs, s_pauseMs;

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
    void ask(const QUrl &url, int redirects);
    // Whether the answer is the file, and not the way to another address or a page with an error.
    bool isFile() const;
    // Whether the error may be over in a moment, and nothing is wrong with what was asked for.
    bool isPassing() const;
    // Goes on in a moment; false when it was tried often enough.
    bool goOn();
    void resetHashes();
    // Empty when the finished item checks out, else why not.
    QString verifyItem() const;
    void fail(const QString &error);
    void cleanUpPartialFile();

    ModelSpec m_spec;
    QString m_destinationPath;
    QNetworkAccessManager *m_network = nullptr;
    RemoteLink *m_there = nullptr;
    Way m_way;
    QNetworkReply *m_reply = nullptr;
    QSaveFile *m_file = nullptr;

    QVector<Item> m_items;
    int m_current = 0;
    qint64 m_received = 0;
    qint64 m_from = 0;        // where this answer begins
    qint64 m_before = 0;      // received when it broke off the last time
    int m_tries = 0;          // since something came
    int m_redirects = 0;
    QString m_url;            // asked for now
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    QCryptographicHash m_gitHash{QCryptographicHash::Sha1};

    bool m_finished = false;
    bool m_cancelled = false;
};

#endif // MODELDOWNLOAD_H
