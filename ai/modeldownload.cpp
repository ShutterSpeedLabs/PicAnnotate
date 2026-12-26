#include "modeldownload.h"

#include "../remote/remotelink.h"

#include <QDir>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>

#include <algorithm>

int ModelDownload::s_quietMs = 30000;
int ModelDownload::s_pauseMs = 2000;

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

    resetHashes();
    m_received = 0;
    m_before = 0;
    m_tries = 0;
    ask(url, 0);
}

void ModelDownload::resetHashes()
{
    const Item &item = m_items.at(m_current);
    m_hash.reset();
    m_gitHash.reset();
    // A git blob id is the SHA-1 of "blob <size>\0" followed by the content.
    if (!item.gitBlobSha1.isEmpty())
        m_gitHash.addData(QByteArray("blob ") + QByteArray::number(item.bytes) + QByteArray(1, '\0'));
}

void ModelDownload::ask(const QUrl &url, int redirects)
{
    const Item &item = m_items.at(m_current);
    QNetworkRequest request(url);
    // Release URLs on GitHub and Hugging Face both redirect to a CDN host. That is followed in
    // onReplyFinished(), since `m_way` has to lead there as well.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("PicAnnotate"));
    request.setTransferTimeout(s_quietMs);
    const qint64 first = std::max<qint64>(0, item.offset) + m_received;
    if (item.offset >= 0 && item.bytes > 0)
        request.setRawHeader("Range", "bytes=" + QByteArray::number(first) + '-' + QByteArray::number(item.offset + item.bytes - 1));
    else if (m_received > 0)
        request.setRawHeader("Range", "bytes=" + QByteArray::number(first) + '-');
    if (m_way) {
        QString error;
        const quint16 port = m_way(url, &error);
        if (port == 0) {
            if (m_received == 0 || !goOn())
                fail(error);
            return;
        }
        QUrl door = url;
        door.setHost(QStringLiteral("127.0.0.1"));
        door.setPort(port);
        request.setUrl(door);
        request.setRawHeader("Host", url.port() > 0 ? url.host().toUtf8() + ':' + QByteArray::number(url.port()) : url.host().toUtf8());
        request.setPeerVerifyName(url.host());
        // It would name the door instead of the place.
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    }
    m_url = url.toString();
    m_redirects = redirects;
    m_from = m_received;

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
    if (chunk.isEmpty() || !isFile())
        return;
    if (m_from > 0 && m_received == m_from && m_items.at(m_current).offset < 0
        && m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200) {
        // This server does not know parts and begins anew.
        m_file->seek(0);
        m_file->resize(0);
        resetHashes();
        m_received = 0;
        m_from = 0;
    }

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
    if (!m_reply || !isFile())
        return;
    received += m_from;
    if (total > 0)
        total += m_from;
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

    // Anything still buffered when finished() fires would otherwise be dropped,
    // producing a file that is short by a few KB and fails the hash check.
    onReadyRead();
    if (m_finished)
        return;

    const Item &item = m_items.at(m_current);
    // A connection may still break after the last byte: that is no loss.
    const bool whole = item.bytes > 0 && m_received == item.bytes && isFile();
    if (m_reply->error() != QNetworkReply::NoError && (m_cancelled || !whole)) {
        // The other end of the way knows better why it led nowhere.
        if (QString why; !m_cancelled && m_received == 0 && m_way && m_way(QUrl(m_url), &why) == 0) {
            fail(why);
            return;
        }
        if (!m_cancelled && isPassing() && goOn())
            return;
        fail(m_cancelled                                                   ? tr("Download cancelled.")
             : m_reply->error() == QNetworkReply::OperationCanceledError ? tr("Nothing came from %1 any more.").arg(QUrl(m_url).host())
                                                                           : m_reply->errorString());
        return;
    }
    if (const QUrl to = m_reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl(); !to.isEmpty()) {
        const QUrl next = QUrl(m_url).resolved(to);
        m_reply->deleteLater();
        m_reply = nullptr;
        if (next.scheme() != QLatin1String("https") || m_redirects >= 10)
            fail(tr("%1 leads to an address that is not safe, or from one to the next without end.").arg(item.url));
        else
            ask(next, m_redirects + 1);
        return;
    }
    if (item.offset >= 0 && m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 206) {
        fail(tr("The server sent another part of %1 than was asked for.").arg(QFileInfo(item.path).fileName()));
        return;
    }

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

bool ModelDownload::isFile() const
{
    const int status = m_reply ? m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() : 0;
    return status == 200 || status == 206;
}

bool ModelDownload::isPassing() const
{
    // Too many ask at once. The other numbers from 400 say that something is wrong with the question.
    if (m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 429)
        return true;
    switch (m_reply->error()) {
    case QNetworkReply::RemoteHostClosedError:
    case QNetworkReply::OperationCanceledError:      // nothing came for too long
    case QNetworkReply::TimeoutError:
    case QNetworkReply::TemporaryNetworkFailureError:
    case QNetworkReply::NetworkSessionFailedError:
    case QNetworkReply::InternalServerError:         // the server has a trouble of its own, with a number from 500
    case QNetworkReply::ServiceUnavailableError:
    case QNetworkReply::UnknownServerError:
    case QNetworkReply::ProtocolFailure:             // HTTP/2: the server gave up this one file
        return true;
    case QNetworkReply::HostNotFoundError:           // a wireless network that is gone for a moment
    case QNetworkReply::ConnectionRefusedError:
    case QNetworkReply::UnknownNetworkError:
        return m_received > 0;
    default:
        return false;
    }
}

bool ModelDownload::goOn()
{
    if (m_received > m_before)
        m_tries = 0;
    m_before = m_received;
    if (++m_tries > (m_received > 0 ? 5 : 2))
        return false;
    int pause = s_pauseMs << (m_tries - 1);
    if (m_reply) {
        // Busy servers say when to come back, in seconds.
        pause = std::max(pause, 1000 * std::clamp(m_reply->rawHeader("Retry-After").toInt(), 0, 60));
        m_reply->deleteLater();
    }
    m_reply = nullptr;
    // From its first address: the one that it leads to is often good for some minutes only.
    QTimer::singleShot(pause, this, [this] {
        if (!m_finished)
            ask(QUrl(m_items.at(m_current).url), 0);
    });
    return true;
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
