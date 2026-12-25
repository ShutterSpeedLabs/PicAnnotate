#include "publicdatasets.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThread>
#include <QTimer>
#include <QtCore/private/qzipreader_p.h>
#include <QtEndian>

#include <algorithm>
#include <random>
#include <utility>

std::function<QString(const QString &)> PublicDatasetFetch::s_redirect;

namespace {

constexpr int kAtOnce = 6;
constexpr int kTries = 3;
const char kAbout[] = "ABOUT_THIS_DATASET.txt";     // also tells our own folder again

QString tr(const char *text)
{
    return QCoreApplication::translate("PublicDatasets", text);
}

// The part of COCO's archive of labels in which one file lies: 6 MB instead of 240.
struct CocoFile
{
    const char *id;
    const char *name;
    qint64 offset;
    qint64 packed;
    const char *images;
};
const CocoFile kCoco[] = {
    {"coco-val", "instances_val2017.json", 152757923, 6529031, "val2017"},
    {"coco-train", "instances_train2017.json", 0, 152757829, "train2017"},
};
const char kCocoArchive[] = "https://s3.amazonaws.com/images.cocodataset.org/annotations/annotations_trainval2017.zip";
const char kCocoImages[] = "https://s3.amazonaws.com/images.cocodataset.org/%1/%2";

const CocoFile *cocoFile(const QString &id)
{
    for (const CocoFile &one : kCoco) {
        if (id == QLatin1String(one.id))
            return &one;
    }
    return nullptr;
}

struct VocFile
{
    const char *id;
    const char *url;
    const char *md5;
    qint64 bytes;
};
const VocFile kVoc[] = {
    {"voc-2007", "https://thor.robots.ox.ac.uk/pascal/VOC/voc2007/VOCtrainval_06-Nov-2007.tar", "c52e279531787c972589f7e41ab4ae64", 460032000},
    {"voc-2007", "https://thor.robots.ox.ac.uk/pascal/VOC/voc2007/VOCtest_06-Nov-2007.tar", "b6e924de25625d8de591ea690078ad9f", 451020800},
    {"voc-2012", "https://thor.robots.ox.ac.uk/pascal/VOC/voc2012/VOCtrainval_11-May-2012.tar", "6cd6e144f989b92b3379bac3b3de84fd", 1999639040},
};

QVector<VocFile> vocFiles(const QString &id)
{
    QVector<VocFile> files;
    for (const VocFile &one : kVoc) {
        if (id == QLatin1String(one.id))
            files.append(one);
    }
    return files;
}

QString openImagesPart(const QString &id)
{
    return id == QLatin1String("openimages-test") ? QStringLiteral("test") : QStringLiteral("validation");
}

// "/m/0k4j" and "Car", in the order of the table.
QVector<QPair<QString, QString>> openImagesClasses()
{
    QVector<QPair<QString, QString>> out;
    QFile table(QStringLiteral(":/datasets/openimages-classes.csv"));
    if (!table.open(QIODevice::ReadOnly))
        return out;
    table.readLine();
    while (!table.atEnd()) {
        const QString line = QString::fromUtf8(table.readLine()).trimmed();
        const int comma = int(line.indexOf(QLatin1Char(',')));
        QString name = line.mid(comma + 1);
        if (name.startsWith(QLatin1Char('"')) && name.endsWith(QLatin1Char('"')))
            name = name.mid(1, name.size() - 2);
        if (comma > 0)
            out.append({line.left(comma), name});
    }
    return out;
}

QStringList cocoClasses()
{
    QFile file(QStringLiteral(":/ai/models.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QStringList names;
    for (const QJsonValue &set : QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("labelSets")).toArray()) {
        if (set.toObject().value(QStringLiteral("id")).toString() == QLatin1String("coco80")) {
            for (const QJsonValue &name : set.toObject().value(QStringLiteral("classes")).toArray())
                names << name.toString();
        }
    }
    return names;
}

// Calls `take` with every object of the array that `key` names. The file may be half a
// gigabyte: it is read through once, and only one object at a time is taken apart.
bool eachObject(const char *data, qint64 size, const QByteArray &key, const std::function<bool(const QByteArray &)> &take)
{
    const QByteArrayView all(data, size);
    qint64 at = all.indexOf(QByteArray('"' + key + '"'));
    while (at >= 0) {
        qint64 next = at + key.size() + 2;
        while (next < size && (data[next] == ':' || isspace(uchar(data[next]))))
            ++next;
        if (next < size && data[next] == '[') {
            at = next + 1;
            break;
        }
        at = all.indexOf(QByteArray('"' + key + '"'), next);
    }
    if (at < 0)
        return false;
    int depth = 0;
    bool quoted = false;
    qint64 start = -1;
    for (qint64 i = at; i < size; ++i) {
        const char c = data[i];
        if (quoted) {
            if (c == '\\')
                ++i;
            else if (c == '"')
                quoted = false;
        } else if (c == '"') {
            quoted = true;
        } else if (c == '{') {
            if (depth++ == 0)
                start = i;
        } else if (c == '}') {
            if (--depth == 0 && !take(QByteArray::fromRawData(data + start, i - start + 1)))
                return true;
        } else if (c == ']' && depth == 0) {
            return true;
        }
    }
    return false;
}

// The number after `"key":` in one object, without taking it apart.
qint64 numberIn(const QByteArray &object, const QByteArray &key)
{
    qint64 at = object.indexOf('"' + key + '"');
    if (at < 0)
        return -1;
    at += key.size() + 2;
    while (at < object.size() && !isdigit(uchar(object.at(at))))
        ++at;
    qint64 value = 0;
    for (; at < object.size() && isdigit(uchar(object.at(at))); ++at)
        value = value * 10 + (object.at(at) - '0');
    return value;
}

bool writeFile(const QString &path, const QByteArray &bytes, QString *error)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit())
        return true;
    *error = tr("Could not write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
    return false;
}

} // namespace

qint64 PublicDataset::bytesFor(int wanted, bool cached) const
{
    return (cached ? 0 : labelBytes) + qint64(std::min(wanted, images)) * imageBytes;
}

QVector<PublicDataset> PublicDataset::all()
{
    static const QVector<PublicDataset> list = [] {
        const QStringList coco = cocoClasses();
        QStringList open;
        for (const auto &[code, name] : openImagesClasses())
            open << name;
        open.sort(Qt::CaseInsensitive);
        const QString cocoLicence = tr("Labels: CC BY 4.0. Images: each under the licence that its photographer chose on Flickr; it is written beside each one.");
        const QString openLicence = tr("Labels: CC BY 4.0 by Google. Images: listed as CC BY 2.0; the authors are in the tables on the website.");
        const QString vocLicence = tr("Images come from Flickr, whose terms apply to them; for research.");
        return QVector<PublicDataset>{
            {"coco-val", tr("COCO 2017, validation"), tr("Everyday photographs with boxes and outlines of 80 kinds of things. Many models are measured with it: good to try something out."), cocoLicence,
             "https://cocodataset.org", Kind::Coco, 5000, 6529031, 163000, coco},
            {"coco-train", tr("COCO 2017, training"), tr("The same 80 kinds of things in 118,000 photographs, to add to your own images."), cocoLicence, "https://cocodataset.org", Kind::Coco, 118287, 152757829,
             163000, coco},
            {"openimages-validation", tr("Open Images V7, validation"), tr("Photographs with boxes of 600 kinds of things, also rare ones."), openLicence, "https://storage.googleapis.com/openimages/web/index.html",
             Kind::OpenImages, 41620, 25105048, 300000, open},
            {"openimages-test", tr("Open Images V7, test"), tr("Three times as many images as the validation part."), openLicence, "https://storage.googleapis.com/openimages/web/index.html", Kind::OpenImages,
             125436, 77484237, 300000, open},
            {"voc-2007", tr("Pascal VOC 2007"), tr("9,963 photographs with boxes of 20 kinds of things, all of them."), vocLicence, "http://host.robots.ox.ac.uk/pascal/VOC/", Kind::Voc, 9963, 460032000 + 451020800,
             0, {}},
            {"voc-2012", tr("Pascal VOC 2012"), tr("17,125 photographs with boxes of 20 kinds of things, some also with outlines, all of them."), vocLicence, "http://host.robots.ox.ac.uk/pascal/VOC/", Kind::Voc,
             17125, 1999639040, 0, {}},
            {"flir-adas", tr("FLIR ADAS, thermal"), tr("Streets seen by a thermal camera, with boxes. Its owner asks for a registration: fetch it on the website, then open its folder here."),
             tr("See the website."), "https://oem.flir.com/solutions/automotive/adas-dataset-form/", Kind::Website, 0, 0, 0, {}},
            {"llvip", tr("LLVIP, thermal and visible"), tr("Pairs of thermal and visible images of people at night. Asked for on the website."), tr("See the website."), "https://github.com/bupt-ai-cz/LLVIP",
             Kind::Website, 0, 0, 0, {}},
            {"kaist", tr("KAIST, thermal and visible"), tr("People on streets by day and night, as pairs of thermal and visible images."), tr("See the website."),
             "https://soonminhwang.github.io/rgbt-ped-detection/", Kind::Website, 0, 0, 0, {}},
            {"hit-uav", tr("HIT-UAV, thermal from the air"), tr("People and vehicles seen by a drone's thermal camera."), tr("See the website."), "https://github.com/suojiashun/HIT-UAV-Infrared-Thermal-Dataset",
             Kind::Website, 0, 0, 0, {}},
            {"visdrone", tr("VisDrone, from the air"), tr("Streets and places seen by drones, with very many small objects."), tr("See the website."), "https://github.com/VisDrone/VisDrone-Dataset", Kind::Website, 0, 0,
             0, {}},
        };
    }();
    return list;
}

PublicDatasetFetch::PublicDatasetFetch(QObject *parent)
    : QObject(parent)
    , m_network(new QNetworkAccessManager(this))
{
}

PublicDatasetFetch::~PublicDatasetFetch()
{
    m_running = false;
    for (QNetworkReply *reply : std::as_const(m_replies))
        reply->disconnect(this);
    if (m_thread)
        m_thread->wait();
}

bool PublicDatasetFetch::labelsAreHere(const PublicDataset &dataset, const QString &cache)
{
    if (const CocoFile *coco = cocoFile(dataset.id))
        return QFile::exists(cache + QLatin1Char('/') + QLatin1String(coco->name));
    return dataset.kind == PublicDataset::Kind::OpenImages && QFile::exists(cache + QLatin1Char('/') + openImagesPart(dataset.id) + QStringLiteral("-annotations-bbox.csv"));
}

QString PublicDatasetFetch::folderProblem(const QString &folder)
{
    const QDir dir(folder);
    if (folder.isEmpty())
        return tr("Choose a folder for it.");
    if (dir.exists() && !dir.isEmpty() && !dir.exists(QLatin1String(kAbout)))
        return tr("%1 is not empty. Choose a new folder.").arg(QDir::toNativeSeparators(folder));
    return QString();
}

void PublicDatasetFetch::start(const Request &request)
{
    if (m_running)
        return;
    m_request = request;
    m_running = true;
    m_done = 0;
    if (m_thread) {
        // The last one was stopped, but its thread goes on to the end of its work. Two of them
        // would write the same files.
        m_beginLater = true;
        emit progress(tr("Waiting for the last one to end"), 0, 0);
        return;
    }
    begin();
}

void PublicDatasetFetch::begin()
{
    const Request request = m_request;
    m_images.clear();
    m_next = m_done = m_failed = m_archive = 0;
    QString error = folderProblem(request.folder);
    const PublicDataset &d = request.dataset;
    const QString about = d.name + QStringLiteral("\n\n") + d.about + QStringLiteral("\n\n") + d.licence + QLatin1Char('\n') + d.website + QLatin1Char('\n');
    if (error.isEmpty())
        writeFile(request.folder + QLatin1Char('/') + QLatin1String(kAbout), about.toUtf8(), &error);
    if (!error.isEmpty()) {
        finish(false, error);
        return;
    }
    if (d.kind == PublicDataset::Kind::Voc)
        fetchArchives();
    else
        fetchLabels();
}

void PublicDatasetFetch::cancel()
{
    if (m_running)
        finish(false, QString());
}

void PublicDatasetFetch::finish(bool ok, const QString &error)
{
    if (!m_running)
        return;
    m_running = false;
    const QSet<QNetworkReply *> replies = m_replies;
    m_replies.clear();
    for (QNetworkReply *reply : replies) {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (m_file) {
        // Half an image would be taken for a whole one next time.
        const QString half = m_file->fileName();
        m_file.reset();
        QFile::remove(half);
    }
    emit finished(ok, error, m_done);
}

QNetworkReply *PublicDatasetFetch::get(const QString &url, qint64 offset, qint64 length)
{
    QNetworkRequest request(QUrl(s_redirect ? s_redirect(url) : url));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("PicAnnotate"));
    request.setTransferTimeout(60000);
    if (offset >= 0)
        request.setRawHeader("Range", "bytes=" + QByteArray::number(offset) + '-' + QByteArray::number(offset + length - 1));
    QNetworkReply *reply = m_network->get(request);
    m_replies.insert(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        m_replies.remove(reply);
        reply->deleteLater();
    });
    return reply;
}

void PublicDatasetFetch::aside(const std::function<QString()> &work, const std::function<void()> &then)
{
    const auto error = std::make_shared<QString>();
    m_thread = QThread::create([work, error] { *error = work(); });
    connect(m_thread, &QThread::finished, this, [this, error, then] {
        m_thread->deleteLater();
        m_thread = nullptr;
        const bool another = std::exchange(m_beginLater, false);
        if (!m_running)
            return;
        if (another) {
            begin();
            return;
        }
        if (error->isEmpty())
            then();
        else
            finish(false, *error);
    });
    m_thread->start();
}

// ---- tables of labels ------------------------------------------------------------------------

void PublicDatasetFetch::fetchTable(const QString &url, const QString &path, qint64 offset, qint64 length, const std::function<void()> &then)
{
    QNetworkReply *reply = get(url, offset, length);
    connect(reply, &QNetworkReply::downloadProgress, this, [this, length](qint64 done, qint64 total) {
        emit progress(tr("Fetching the labels"), done, length > 0 ? length : std::max<qint64>(0, total));
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, path, length, then] {
        if (reply->error() != QNetworkReply::NoError) {
            finish(false, tr("The labels could not be fetched: %1").arg(reply->errorString()));
            return;
        }
        const QByteArray bytes = reply->readAll();
        QString error;
        if (length > 0 && bytes.size() != length)
            error = tr("The labels came incomplete. Try again.");
        else
            writeFile(path, bytes, &error);
        if (!error.isEmpty())
            finish(false, error);
        else
            then();
    });
}

void PublicDatasetFetch::fetchLabels()
{
    if (labelsAreHere(m_request.dataset, m_request.cache)) {
        choose();
        return;
    }
    const CocoFile *coco = cocoFile(m_request.dataset.id);
    if (!coco) {
        const QString name = openImagesPart(m_request.dataset.id) + QStringLiteral("-annotations-bbox.csv");
        fetchTable(QStringLiteral("https://storage.googleapis.com/openimages/v5/") + name, m_request.cache + QLatin1Char('/') + name, -1, 0, [this] { choose(); });
        return;
    }
    // One file out of an archive: its own beginning, its name and what is packed. With a
    // table of contents behind it, that is an archive of one file.
    const QByteArray name = QByteArray("annotations/") + coco->name;
    const QString packed = m_request.cache + QLatin1Char('/') + QLatin1String(coco->name) + QStringLiteral(".packed"), plain = m_request.cache + QLatin1Char('/') + QLatin1String(coco->name);
    const qint64 room = 30 + name.size() + 64;      // and what may lie between
    fetchTable(QLatin1String(kCocoArchive), packed, coco->offset, room + coco->packed, [this, packed, plain, name, size = coco->packed] {
        emit progress(tr("Unpacking the labels"), 0, 0);
        aside([packed, plain, name, size]() -> QString {
            QFile file(packed);
            if (!file.open(QIODevice::ReadOnly))
                return file.errorString();
            QByteArray bytes = file.readAll();
            file.close();
            const auto number = [&bytes](int at) { return qFromLittleEndian<quint16>(bytes.constData() + at); };
            QFile::remove(packed);
            if (!bytes.startsWith("PK\x03\x04") || bytes.mid(30, number(26)) != name)
                return tr("COCO's archive is another one than this program knows.");
            const QByteArray head = bytes.left(30);
            bytes.truncate(30 + number(26) + number(28) + size);
            const quint32 start = quint32(bytes.size());
            QByteArray contents("PK\x01\x02\x14\x00", 6);
            contents += head.mid(4, 10);                                // needed version to the date
            contents += head.mid(14, 4);                                // checksum
            QByteArray sizes(8, 0);
            qToLittleEndian<quint32>(quint32(size), sizes.data());
            // How long it is once unpacked is at the end of its own beginning.
            sizes.replace(4, 4, head.mid(22, 4));
            contents += sizes + QByteArray(1, char(name.size())) + QByteArray(1, '\0') + QByteArray(16, '\0') + name;
            QByteArray end("PK\x05\x06\0\0\0\0\x01\0\x01\0", 12);
            QByteArray last(10, 0);
            qToLittleEndian<quint32>(quint32(contents.size()), last.data());
            qToLittleEndian<quint32>(start, last.data() + 4);
            bytes += contents + end + last;
            QBuffer buffer(&bytes);
            buffer.open(QIODevice::ReadOnly);
            QZipReader zip(&buffer);
            const QByteArray unpacked = zip.fileData(QString::fromLatin1(name));
            QString error;
            if (!unpacked.trimmed().endsWith('}'))
                error = tr("The labels could not be unpacked. Try again.");
            else
                writeFile(plain, unpacked, &error);
            return error;
        }, [this] { choose(); });
    });
}

// ---- which images -----------------------------------------------------------------------------------

void PublicDatasetFetch::choose()
{
    emit progress(tr("Choosing images"), 0, 0);
    const Request request = m_request;
    const auto chosen = std::make_shared<QVector<Wanted>>();
    aside([request, chosen]() -> QString {
        QString error;
        std::mt19937 random(request.seed);
        const QDir folder(request.folder);
        if (const CocoFile *coco = cocoFile(request.dataset.id)) {
            QFile file(request.cache + QLatin1Char('/') + QLatin1String(coco->name));
            if (!file.open(QIODevice::ReadOnly))
                return file.errorString();
            const char *data = reinterpret_cast<const char *>(file.map(0, file.size()));
            const qint64 size = file.size();
            if (!data)
                return file.errorString();
            QJsonArray categories, images, annotations, licences;
            QSet<qint64> wantedClasses;
            eachObject(data, size, "categories", [&](const QByteArray &text) {
                const QJsonObject one = QJsonDocument::fromJson(text).object();
                if (request.classes.isEmpty() || request.classes.contains(one["name"].toString())) {
                    wantedClasses.insert(one["id"].toInteger());
                    categories.append(one);
                }
                return true;
            });
            QSet<qint64> candidates;
            if (!eachObject(data, size, "annotations", [&](const QByteArray &text) {
                    if (wantedClasses.contains(numberIn(text, "category_id")))
                        candidates.insert(numberIn(text, "image_id"));
                    return true;
                }))
                return tr("The labels are damaged. Delete %1 and try again.").arg(QDir::toNativeSeparators(file.fileName()));
            QVector<qint64> list(candidates.cbegin(), candidates.cend());
            std::sort(list.begin(), list.end());
            std::shuffle(list.begin(), list.end(), random);
            list.resize(std::min<qsizetype>(list.size(), request.most));
            const QSet<qint64> taken(list.cbegin(), list.cend());
            eachObject(data, size, "images", [&](const QByteArray &text) {
                if (taken.contains(numberIn(text, "id"))) {
                    const QJsonObject one = QJsonDocument::fromJson(text).object();
                    if (!taken.contains(one["id"].toInteger()))
                        return true;
                    const QString name = QFileInfo(one["file_name"].toString()).fileName();
                    images.append(one);
                    chosen->append({QString::fromLatin1(kCocoImages).arg(QLatin1String(coco->images), name), folder.filePath(QStringLiteral("images/") + name)});
                }
                return true;
            });
            eachObject(data, size, "licenses", [&](const QByteArray &text) {
                licences.append(QJsonDocument::fromJson(text).object());
                return true;
            });
            eachObject(data, size, "annotations", [&](const QByteArray &text) {
                if (taken.contains(numberIn(text, "image_id")) && wantedClasses.contains(numberIn(text, "category_id")))
                    annotations.append(QJsonDocument::fromJson(text).object());
                return true;
            });
            if (chosen->size() != taken.size())
                return tr("The labels are damaged. Delete %1 and try again.").arg(QDir::toNativeSeparators(file.fileName()));
            writeFile(folder.filePath(QStringLiteral("annotations/") + QLatin1String(coco->name)),
                      QJsonDocument(QJsonObject{{"info", QJsonObject{{"description", request.dataset.name}, {"url", request.dataset.website}}}, {"licenses", licences}, {"categories", categories},
                                                {"images", images}, {"annotations", annotations}}).toJson(QJsonDocument::Compact), &error);
            return error;
        }

        const QString part = openImagesPart(request.dataset.id), name = part + QStringLiteral("-annotations-bbox.csv");
        QSet<QByteArray> codes;
        QByteArray table;
        for (const auto &[code, label] : openImagesClasses()) {
            if (request.classes.isEmpty() || request.classes.contains(label)) {
                codes.insert(code.toUtf8());
                table += code.toUtf8() + ',' + (label.contains(QLatin1Char(',')) ? '"' + label.toUtf8() + '"' : label.toUtf8()) + '\n';
            }
        }
        QFile file(request.cache + QLatin1Char('/') + name);
        if (!file.open(QIODevice::ReadOnly))
            return file.errorString();
        const QByteArray heads = file.readLine();
        const auto cell = [](const QByteArray &line, int number) {
            qsizetype from = 0;
            for (int i = 0; i < number; ++i)
                from = line.indexOf(',', from) + 1;
            return line.mid(from, line.indexOf(',', from) - from);
        };
        if (!heads.startsWith("ImageID,Source,LabelName,"))
            return tr("The labels are damaged. Delete %1 and try again.").arg(QDir::toNativeSeparators(file.fileName()));
        QSet<QByteArray> candidates;
        while (!file.atEnd()) {
            const QByteArray line = file.readLine();
            if (codes.contains(cell(line, 2)))
                candidates.insert(cell(line, 0));
        }
        QList<QByteArray> list = candidates.values();
        std::sort(list.begin(), list.end());
        std::shuffle(list.begin(), list.end(), random);
        list.resize(std::min<qsizetype>(list.size(), request.most));
        const QSet<QByteArray> taken(list.cbegin(), list.cend());
        QByteArray rows = heads;
        file.seek(0);
        while (!file.atEnd()) {
            const QByteArray line = file.readLine();
            if (codes.contains(cell(line, 2)) && taken.contains(cell(line, 0)))
                rows += line;
        }
        static const QRegularExpression plain(QStringLiteral("^[0-9a-f]{1,32}$"));
        for (const QByteArray &id : std::as_const(list)) {
            const QString image = QString::fromLatin1(id) + QStringLiteral(".jpg");
            if (plain.match(QString::fromLatin1(id)).hasMatch())
                chosen->append({QStringLiteral("https://open-images-dataset.s3.amazonaws.com/%1/%2").arg(part, image), folder.filePath(QStringLiteral("images/") + image)});
        }
        writeFile(folder.filePath(name), rows, &error) && writeFile(folder.filePath(QStringLiteral("class-descriptions-boxable.csv")), table, &error);
        return error;
    }, [this, chosen] {
        m_images = *chosen;
        if (m_images.isEmpty())
            finish(false, tr("There is no image with these classes."));
        else
            fetchImages();
    });
}

// ---- images, some at once ----------------------------------------------------------------------------

void PublicDatasetFetch::fetchImages()
{
    QDir().mkpath(m_request.folder + QStringLiteral("/images"));
    emit progress(tr("Fetching images"), 0, m_images.size());
    nextImages();
}

void PublicDatasetFetch::nextImages()
{
    if (!m_running)
        return;
    while (m_replies.size() < kAtOnce && m_next < m_images.size()) {
        const int index = m_next++;
        const Wanted one = m_images.at(index);
        if (QFileInfo(one.path).size() > 0) {
            ++m_done;
            continue;
        }
        QNetworkReply *reply = get(one.url);
        connect(reply, &QNetworkReply::finished, this, [this, reply, index] {
            Wanted &wanted = m_images[index];
            const QByteArray bytes = reply->readAll();
            const bool whole = reply->error() == QNetworkReply::NoError && bytes.startsWith("\xFF\xD8");
            QString error;
            if (whole && !writeFile(wanted.path, bytes, &error)) {
                finish(false, error);
                return;
            }
            if (whole) {
                ++m_done;
            } else if (++wanted.tries < kTries) {
                m_images.append(wanted);      // once more, later
            } else {
                ++m_failed;
                // Without the net there is no use in trying all of them.
                if (m_done == 0 && m_failed >= kAtOnce) {
                    finish(false, tr("The images cannot be fetched: %1").arg(reply->errorString()));
                    return;
                }
            }
            nextImages();
        });
    }
    const qint64 all = m_images.size();
    emit progress(tr("Fetching images"), m_done, std::max<qint64>(1, all));
    if (m_replies.isEmpty() && m_next >= m_images.size())
        finish(m_done > 0, m_done > 0 ? QString() : tr("None of the images could be fetched."));
}

// ---- archives, unpacked as they come ----------------------------------------------------------------------

void PublicDatasetFetch::fetchArchives()
{
    const QVector<VocFile> files = vocFiles(m_request.dataset.id);
    if (m_archive >= files.size()) {
        finish(true, QString());
        return;
    }
    const VocFile file = files.at(m_archive);
    m_rest.clear();
    m_fileLeft = m_padding = m_archiveDone = 0;
    m_hash.reset();
    QNetworkReply *reply = get(QLatin1String(file.url));
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, file, count = int(files.size())] {
        const QByteArray bytes = reply->readAll();
        m_archiveDone += bytes.size();
        m_hash.addData(bytes);
        emit progress(tr("Fetching and unpacking, part %1 of %2").arg(m_archive + 1).arg(count), m_archiveDone, file.bytes);
        if (reply->error() == QNetworkReply::NoError)
            takeTar(bytes);
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, file] {
        if (reply->error() != QNetworkReply::NoError) {
            finish(false, tr("It could not be fetched: %1").arg(reply->errorString()));
            return;
        }
        if (m_hash.result().toHex() != file.md5) {
            finish(false, tr("What came is not the archive that it should be. Try again."));
            return;
        }
        ++m_archive;
        fetchArchives();
    });
}

bool PublicDatasetFetch::takeTar(const QByteArray &bytes)
{
    // Only these, and nothing that would lie outside of the folder.
    static const QRegularExpression kept(QStringLiteral("^VOCdevkit/VOC\\d{4}/(Annotations|JPEGImages|ImageSets/Main)/[A-Za-z0-9_][A-Za-z0-9_.-]*$"));
    m_rest += bytes;
    qsizetype at = 0;
    while (at < m_rest.size()) {
        if (m_fileLeft > 0) {
            const qsizetype part = qsizetype(std::min<qint64>(m_fileLeft, m_rest.size() - at));
            if (m_file && m_file->write(m_rest.constData() + at, part) != part) {
                finish(false, tr("Could not write %1: %2").arg(QDir::toNativeSeparators(m_file->fileName()), m_file->errorString()));
                return false;
            }
            at += part;
            m_fileLeft -= part;
            if (m_fileLeft == 0) {
                if (m_file && m_file->fileName().endsWith(QLatin1String(".jpg")))
                    ++m_done;
                m_file.reset();
            }
            continue;
        }
        if (m_padding > 0) {
            const qint64 part = std::min<qint64>(m_padding, m_rest.size() - at);
            at += qsizetype(part);
            m_padding -= part;
            continue;
        }
        if (m_rest.size() - at < 512)
            break;
        const QByteArray head = m_rest.mid(at, 512);
        at += 512;
        const QString name = QString::fromUtf8(head.constData(), qstrnlen(head.constData(), 100));
        if (name.isEmpty())
            continue;     // the end is filled with nothing
        const qint64 size = head.mid(124, 11).trimmed().toLongLong(nullptr, 8);
        const char type = head.at(156);
        m_fileLeft = size;
        m_padding = (512 - size % 512) % 512;
        if ((type != '0' && type != '\0') || size <= 0 || !kept.match(name).hasMatch())
            continue;
        const QString path = m_request.folder + QLatin1Char('/') + name;
        QDir().mkpath(QFileInfo(path).absolutePath());
        m_file = std::make_unique<QFile>(path);
        if (!m_file->open(QIODevice::WriteOnly)) {
            const QString why = m_file->errorString();
            m_file.reset();
            finish(false, tr("Could not write %1: %2").arg(QDir::toNativeSeparators(path), why));
            return false;
        }
    }
    m_rest.remove(0, at);
    return true;
}
