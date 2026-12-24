#include "modeldownload.h"

#include "../remote/remotelink.h"

#include <QDir>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QUrl>

ModelDownload::ModelDownload(const ModelSpec &spec, const QString &destinationPath,
                             QNetworkAccessManager *network, QObject *parent)
    : QObject(parent)
    , m_spec(spec)
    , m_destinationPath(destinationPath)
    , m_network(network)
{
    m_items.append({spec.downloadUrl, destinationPath, spec.sha256, QString(), spec.downloadBytes});

    const QDir folder = QFileInfo(destinationPath).absoluteDir();
    for (const ModelSpec::ExtraFile &extra : spec.extraFiles)
        m_items.append({extra.url, folder.filePath(extra.fileName), extra.sha256,
                        extra.gitBlobSha1, extra.bytes, extra.offset});
}

ModelDownload::ModelDownload(const ModelSpec &spec, RemoteLink *there, QObject *parent)
    : QObject(parent)
    , m_spec(spec)
    , m_there(there)
{
    connect(there, &RemoteLink::said, this, [this](const QJsonObject &message) {
        if (message[QStringLiteral("event")].toString() == QLatin1String("fetch") && message[QStringLiteral("model")].toString() == m_spec.id)
            emit progress(message[QStringLiteral("received")].toInteger(), message[QStringLiteral("total")].toInteger());
    });
}

ModelDownload::~ModelDownload()
{
    cleanUpPartialFile();
}

void ModelDownload::start()
{
    if (m_finished || m_reply)
        return;
    if (m_there) {
        // Longer than any download takes: progress tells whether it goes on.
        m_there->ask({{"op", "model.fetch"}, {"model", m_spec.id}}, {}, this, [this](const RemoteAnswer &answer) {
            if (m_finished)
                return;
            m_finished = true;
            emit finished(answer.ok, answer.ok ? QString() : answer.error);
        }, 24 * 3600 * 1000);
        return;
    }
    m_current = 0;
    startItem();
}

void ModelDownload::startItem()
{
    const Item &item = m_items.at(m_current);

    const QUrl url(item.url);
    if (!url.isValid() || url.scheme() != QLatin1String("https")) {
        // Model files are executable graphs in all but name. Fetching one over
        // plain HTTP would let anything on the path decide what the app runs.
        fail(tr("%1 is not a valid https:// download URL.").arg(item.url));
        return;
    }
    if (!item.gitBlobSha1.isEmpty() && item.sha256.isEmpty() && item.bytes <= 0) {
        fail(tr("The catalogue gives a git checksum for %1 but not its size, so it cannot "
                "be verified.")
                 .arg(QFileInfo(item.path).fileName()));
        return;
    }

    const QFileInfo info(item.path);
    if (!QDir().mkpath(info.absolutePath())) {
        fail(tr("Could not create the model folder %1.").arg(info.absolutePath()));
        return;
    }

    m_file = new QSaveFile(item.path, this);
    if (!m_file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail(tr("Could not write to %1: %2").arg(item.path, m_file->errorString()));
        return;
    }

    m_hash.reset();
    m_gitHash.reset();
    // A git blob id is the SHA-1 of "blob <size>\0" followed by the content.
    if (!item.gitBlobSha1.isEmpty())
        m_gitHash.addData(QByteArray("blob ") + QByteArray::number(item.bytes) + QByteArray(1, '\0'));
    m_received = 0;

    QNetworkRequest request(url);
    // Release URLs on GitHub and Hugging Face both redirect to a CDN host.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("PicAnnotate"));
    if (item.offset >= 0 && item.bytes > 0)
        request.setRawHeader("Range", "bytes=" + QByteArray::number(item.offset) + '-' + QByteArray::number(item.offset + item.bytes - 1));

    m_reply = m_network->get(request);
    m_reply->setParent(this);

    connect(m_reply, &QNetworkReply::readyRead, this, &ModelDownload::onReadyRead);
    connect(m_reply, &QNetworkReply::downloadProgress, this, &ModelDownload::onDownloadProgress);
    connect(m_reply, &QNetworkReply::finished, this, &ModelDownload::onReplyFinished);
}

void ModelDownload::cancel()
{
    if (m_finished)
        return;

    m_cancelled = true;
    if (m_there)
        m_there->tell({{"op", "model.fetch.cancel"}, {"model", m_spec.id}});
    if (m_reply)
        m_reply->abort();   // lands in onReplyFinished with OperationCanceledError
    else
        fail(tr("Download cancelled."));
}

void ModelDownload::onReadyRead()
{
    if (!m_reply || !m_file)
        return;

    const QByteArray chunk = m_reply->readAll();
    if (chunk.isEmpty())
        return;

    if (m_file->write(chunk) != chunk.size()) {
        // Fail first, then abort: abort() finishes the reply at once, and
        // onReplyFinished would otherwise report the disk error as "Operation
        // canceled".
        fail(tr("Could not write to %1: %2")
                 .arg(m_items.at(m_current).path, m_file->errorString()));
        if (m_reply)
            m_reply->abort();
        return;
    }
    m_hash.addData(chunk);
    m_gitHash.addData(chunk);
    m_received += chunk.size();
    // A server that does not know parts would send all of it, gigabytes for a few numbers.
    const Item &item = m_items.at(m_current);
    if (item.offset >= 0 && m_received > item.bytes) {
        fail(tr("The server sent another part of %1 than was asked for.").arg(QFileInfo(item.path).fileName()));
        if (m_reply)
            m_reply->abort();
    }
}

void ModelDownload::onDownloadProgress(qint64 received, qint64 total)
{
    // Of all files together, where the catalogue knows every size.
    qint64 before = 0, all = 0;
    bool known = true;
    for (int i = 0; i < m_items.size(); ++i) {
        known = known && m_items.at(i).bytes > 0;
        before += i < m_current ? m_items.at(i).bytes : 0;
        all += m_items.at(i).bytes;
    }
    if (known) {
        emit progress(before + received, all);
        return;
    }
    // Else the bar follows the model file; the extras after it are small.
    if (m_current != 0)
        return;
    // Servers that omit Content-Length report -1; fall back to the size the
    // catalogue declared so the progress bar still means something.
    if (total <= 0 && m_spec.downloadBytes > 0)
        total = m_spec.downloadBytes;
    emit progress(received, total);
}

QString ModelDownload::verifyItem() const
{
    const Item &item = m_items.at(m_current);
    const QString name = QFileInfo(item.path).fileName();

    if (!item.sha256.isEmpty()) {
        const QString actual = QString::fromLatin1(m_hash.result().toHex());
        if (actual != item.sha256) {
            return tr("Checksum mismatch for %1.\n\nExpected SHA-256 %2\nbut the download hashed "
                      "to %3.\n\nThe file was discarded. Either the catalogue entry is out of date "
                      "or the download was corrupted.")
                .arg(name, item.sha256, actual);
        }
        return QString();
    }

    if (!item.gitBlobSha1.isEmpty()) {
        const QString actual = QString::fromLatin1(m_gitHash.result().toHex());
        if (m_received != item.bytes || actual != item.gitBlobSha1) {
            return tr("Checksum mismatch for %1: expected git blob %2 (%3 bytes), got %4 (%5 "
                      "bytes). The file was discarded.")
                .arg(name, item.gitBlobSha1)
                .arg(item.bytes)
                .arg(actual)
                .arg(m_received);
        }
    }
    return QString();
}

void ModelDownload::onReplyFinished()
{
    if (m_finished)
        return;

    if (!m_reply) {
        fail(tr("Download failed."));
        return;
    }

    if (m_reply->error() != QNetworkReply::NoError) {
        const QString reason = m_cancelled ? tr("Download cancelled.")
                                           : m_reply->errorString();
        fail(reason);
        return;
    }

    const Item &item = m_items.at(m_current);
    if (item.offset >= 0 && m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 206) {
        fail(tr("The server sent another part of %1 than was asked for.").arg(QFileInfo(item.path).fileName()));
        return;
    }

    // Anything still buffered when finished() fires would otherwise be dropped,
    // producing a file that is short by a few KB and fails the hash check.
    onReadyRead();

    const QString mismatch = verifyItem();
    if (!mismatch.isEmpty()) {
        fail(mismatch);
        return;
    }

    const QString path = m_items.at(m_current).path;
    if (!m_file->commit()) {
        const QString reason = m_file->errorString();
        m_file = nullptr;   // commit() failing already closed and removed it
        fail(tr("Could not save %1: %2").arg(path, reason));
        return;
    }
    m_file = nullptr;
    m_reply->deleteLater();
    m_reply = nullptr;

    if (++m_current < m_items.size()) {
        startItem();
        return;
    }

    m_finished = true;
    emit finished(true, QString());
}

void ModelDownload::fail(const QString &error)
{
    if (m_finished)
        return;

    cleanUpPartialFile();
    m_finished = true;
    emit finished(false, error);
}

void ModelDownload::cleanUpPartialFile()
{
    if (!m_file)
        return;

    // cancelWriting() means the real file on disk is never touched, so a failed
    // re-download cannot destroy a good copy that was already there.
    m_file->cancelWriting();
    m_file->deleteLater();
    m_file = nullptr;
}
