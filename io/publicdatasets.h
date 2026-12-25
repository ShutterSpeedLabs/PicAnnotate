#ifndef PUBLICDATASETS_H
#define PUBLICDATASETS_H

#include <QByteArray>
#include <QCryptographicHash>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;
class QThread;

// Well-known datasets that anybody may fetch: what is in them, how large they are, and
// under which licence. Of COCO and Open Images only the chosen classes and only as many
// images as wanted are fetched, one by one, not archives of many gigabytes.
struct PublicDataset
{
    enum class Kind { Coco, OpenImages, Voc, Website };

    QString id;
    QString name;
    QString about;
    QString licence;
    QString website;
    Kind kind = Kind::Website;
    int images = 0;                 // that there are to choose from
    qint64 labelBytes = 0;          // fetched whatever is chosen, once
    qint64 imageBytes = 0;          // of one image, about; 0: all are in labelBytes
    QStringList classes;            // to choose from; empty: all of it or nothing

    bool canBeFetched() const { return kind != Kind::Website; }
    // About how much comes over the line for so many images; `cached`: labels are here.
    qint64 bytesFor(int images, bool cached) const;

    static QVector<PublicDataset> all();
};

// Fetches one of them into a folder. Whatever is there already is not fetched twice, so a
// stopped one goes on where it was.
class PublicDatasetFetch : public QObject
{
    Q_OBJECT
public:
    struct Request
    {
        PublicDataset dataset;
        QStringList classes;        // empty: all
        int most = 500;             // images
        QString folder;             // new, empty, or of an earlier try
        QString cache;              // for the tables of labels
        quint32 seed = 1;           // another number, other images
    };

    explicit PublicDatasetFetch(QObject *parent = nullptr);
    ~PublicDatasetFetch() override;

    void start(const Request &request);
    void cancel();
    static bool labelsAreHere(const PublicDataset &dataset, const QString &cache);
    // Why this folder cannot be used, or nothing.
    static QString folderProblem(const QString &folder);

    // For tests: another address for each.
    static std::function<QString(const QString &)> s_redirect;

signals:
    // `total` is 0 while it is not known.
    void progress(const QString &what, qint64 done, qint64 total);
    // Once. The error is empty when it was stopped.
    void finished(bool ok, const QString &error, int images);

private:
    struct Wanted
    {
        QString url;
        QString path;
        int tries = 0;
    };

    void begin();
    void fetchLabels();
    // From `offset` so many bytes, or all of it.
    void fetchTable(const QString &url, const QString &path, qint64 offset, qint64 length, const std::function<void()> &then);
    void choose();
    void fetchArchives();
    bool takeTar(const QByteArray &bytes);
    void fetchImages();
    void nextImages();
    void finish(bool ok, const QString &error);
    QNetworkReply *get(const QString &url, qint64 offset = -1, qint64 length = 0);
    // Work that would hold up the window, on a thread.
    void aside(const std::function<QString()> &work, const std::function<void()> &then);

    Request m_request;
    QNetworkAccessManager *m_network;
    QThread *m_thread = nullptr;
    QSet<QNetworkReply *> m_replies;
    QVector<Wanted> m_images;
    int m_next = 0;
    int m_done = 0;
    int m_failed = 0;
    bool m_running = false;
    bool m_beginLater = false;   // once m_thread is done with the last one

    // The archive that is being read.
    int m_archive = 0;
    QByteArray m_rest;
    std::unique_ptr<QFile> m_file;
    qint64 m_fileLeft = 0;
    qint64 m_padding = 0;
    qint64 m_archiveDone = 0;
    QCryptographicHash m_hash{QCryptographicHash::Md5};
};

#endif // PUBLICDATASETS_H
