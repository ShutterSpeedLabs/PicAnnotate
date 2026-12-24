// Public datasets, from a small server on this computer that has what the real ones have.
#define private public
#include "io/publicdatasets.h"
#undef private

#include <QEventLoop>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

static QStringList s_asked;

// Answers with what `content` gives for an address; nothing: "500" once more.
static QTcpServer *smallServer(QObject *parent, const std::function<std::optional<QByteArray>(const QString &path, const QByteArray &head)> &content)
{
    auto *server = new QTcpServer(parent);
    server->listen(QHostAddress::LocalHost);
    QObject::connect(server, &QTcpServer::newConnection, server, [server, content] {
        while (QTcpSocket *socket = server->nextPendingConnection()) {
            auto got = std::make_shared<QByteArray>();
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, got, content] {
                *got += socket->readAll();
                while (true) {
                    const qsizetype end = got->indexOf("\r\n\r\n");
                    if (end < 0) return;
                    const QByteArray head = got->left(end);
                    got->remove(0, end + 4);
                    const QString path = QString::fromUtf8(head.split(' ').value(1));
                    s_asked << path;
                    const auto body = content(path, head);
                    socket->write(body ? "HTTP/1.1 " + QByteArray(head.toLower().contains("\nrange:") ? "206 Partial Content" : "200 OK") + "\r\nContent-Length: " + QByteArray::number(body->size()) + "\r\n\r\n" + *body
                                       : QByteArray("HTTP/1.1 500 No\r\nContent-Length: 0\r\n\r\n"));
                }
            });
        }
    });
    return server;
}

static void testPublicDatasets(const QString &r)
{
    std::printf("-- public datasets\n");
    const QVector<PublicDataset> all = PublicDataset::all();
    const auto dataset = [&all](const char *id) { for (const PublicDataset &d : all) if (d.id == QLatin1String(id)) return d; return PublicDataset(); };
    CHECK(all.size() >= 11 && dataset("coco-val").classes.size() == 80 && dataset("openimages-validation").classes.size() == 601 && dataset("openimages-test").classes.contains("Traffic light"));
    CHECK(dataset("coco-val").bytesFor(100, true) == 16300000 && dataset("coco-val").bytesFor(99999, false) == 6529031 + 5000ll * 163000 && !dataset("flir-adas").canBeFetched());
    for (const PublicDataset &d : all) CHECK(!d.licence.isEmpty() && d.website.startsWith("http"));

    // COCO's table of 40 images: every fourth has a car, each has a dog.
    QJsonArray images, annotations;
    for (int i = 1; i <= 40; ++i) {
        images.append(QJsonObject{{"license", 4}, {"file_name", QStringLiteral("%1.jpg").arg(i, 12, 10, QChar('0'))}, {"height", 48}, {"width", 64}, {"id", i}, {"flickr_url", "http://x/{y}\"]"}});
        annotations.append(QJsonObject{{"segmentation", QJsonArray{QJsonArray{1, 1, 9, 1, 9, 9}}}, {"area", 32}, {"iscrowd", 0}, {"image_id", i}, {"bbox", QJsonArray{1, 1, 8, 8}}, {"category_id", 18}, {"id", i}});
        if (i % 4 == 0) annotations.append(QJsonObject{{"segmentation", QJsonArray()}, {"area", 100}, {"iscrowd", 0}, {"image_id", i}, {"bbox", QJsonArray{20, 20, 10, 10}}, {"category_id", 3}, {"id", 100 + i}});
    }
    const QByteArray table = QJsonDocument(QJsonObject{{"info", QJsonObject()}, {"licenses", QJsonArray{QJsonObject{{"id", 4}, {"name", "Attribution License"}}}}, {"images", images}, {"annotations", annotations},
                                                       {"categories", QJsonArray{QJsonObject{{"id", 3}, {"name", "car"}, {"supercategory", "vehicle"}}, QJsonObject{{"id", 18}, {"name", "dog"}, {"supercategory", "animal"}}}}}).toJson(QJsonDocument::Compact);
    QByteArray packed = qCompress(table).mid(6);
    packed.chop(4);
    const QByteArray name = "annotations/instances_val2017.json";
    QByteArray local("PK\x03\x04\x14\0\0\0\x08\0\0\0\0\0", 14), sizes(12, 0);
    qToLittleEndian<quint32>(6529031, sizes.data() + 4);
    qToLittleEndian<quint32>(quint32(table.size()), sizes.data() + 8);
    local += sizes + QByteArray(1, char(name.size())) + QByteArray(1, '\0') + QByteArray("\x04\0", 2) + name + "xtra" + packed;
    QImage picture(64, 48, QImage::Format_RGB32); picture.fill(Qt::darkGreen);
    QByteArray jpeg; { QBuffer b(&jpeg); b.open(QIODevice::WriteOnly); picture.save(&b, "JPG"); }
    QSet<QString> refusedOnce;
    bool dead = false;
    QObject parent;
    QTcpServer *server = smallServer(&parent, [&](const QString &path, const QByteArray &head) -> std::optional<QByteArray> {
        if (dead) return std::nullopt;
        if (path.contains("annotations_trainval2017.zip")) {
            CHECK(head.contains("bytes=152757923-") || head.contains("152757923-"));
            QByteArray part = local;
            part.resize(30 + name.size() + 64 + 6529031, '\0');
            return part;
        }
        if (path.contains("validation-annotations-bbox.csv"))
            return QByteArray("ImageID,Source,LabelName,Confidence,XMin,XMax,YMin,YMax,IsOccluded,IsTruncated,IsGroupOf,IsDepiction,IsInside\n"
                              "00aa,xclick,/m/0k4j,1,0.1,0.5,0.1,0.5,0,0,0,0,0\n00aa,xclick,/m/01g317,1,0.5,0.9,0.1,0.5,0,0,0,0,0\n00bb,xclick,/m/01g317,1,0.5,0.9,0.1,0.5,0,0,0,0,0\n../../x,xclick,/m/0k4j,1,0,1,0,1,0,0,0,0,0\n");
        if (path.endsWith("4.jpg") && !refusedOnce.contains(path)) { refusedOnce.insert(path); return std::nullopt; }
        return jpeg;
    });
    PublicDatasetFetch::s_redirect = [server](const QString &url) { return QStringLiteral("http://127.0.0.1:%1/%2").arg(server->serverPort()).arg(QUrl(url).path().mid(1)); };
    struct Outcome { bool ok = false, ended = false; QString error; int images = 0; };
    const auto fetch = [&](PublicDatasetFetch::Request request, const std::function<void(PublicDatasetFetch &, const QString &, qint64)> &watch = {}) {
        PublicDatasetFetch job; Outcome out; QEventLoop loop;
        QObject::connect(&job, &PublicDatasetFetch::finished, &loop, [&](bool ok, const QString &error, int n) { out = {ok, true, error, n}; loop.quit(); }, Qt::QueuedConnection);
        if (watch) QObject::connect(&job, &PublicDatasetFetch::progress, &loop, [&](const QString &what, qint64 done, qint64) { watch(job, what, done); });
        QTimer::singleShot(30000, &loop, &QEventLoop::quit);
        job.start(request); loop.exec();
        if (!out.ok) std::printf("     said: %s\n", qPrintable(out.error));
        CHECK(out.ended);
        return out;
    };
    PublicDatasetFetch::Request request;
    request.dataset = dataset("coco-val"); request.classes = QStringList{"car"}; request.most = 6; request.folder = r + "/cars"; request.cache = r + "/cache";
    Outcome out = fetch(request);
    CHECK(out.ok && out.images == 6 && PublicDatasetFetch::labelsAreHere(request.dataset, request.cache) && !QFile::exists(r + "/cache/instances_val2017.json.packed"));
    auto l = load(r + "/cars");
    CHECK(l->format == "coco" && l->p.frameCount() == 6 && l->p.labelSchema().classes().size() == 1 && l->p.resolvedShapes(0).size() == 1 && near(l->p.resolvedShapes(0)[0].boundingRect(), QRectF(20, 20, 10, 10)));
    // Stopped, and on from there: the table is not fetched again, nor the images that came.
    request.classes = QStringList{"dog"}; request.most = 30; request.folder = r + "/dogs"; s_asked.clear();
    out = fetch(request, [](PublicDatasetFetch &job, const QString &, qint64 done) { if (done >= 5 && done < 30) job.cancel(); });
    CHECK(!out.ok && out.error.isEmpty() && out.images >= 5 && out.images < 30);
    const int first = int(s_asked.size());
    out = fetch(request);
    CHECK(out.ok && out.images == 30 && s_asked.filter(".zip").isEmpty() && s_asked.size() - first <= 30 && load(r + "/dogs")->p.frameCount() == 30);
    // Another folder of somebody's is not touched.
    QDir().mkpath(r + "/mine"); put(r + "/mine/x.txt", "mine"); request.folder = r + "/mine"; out = fetch(request); CHECK(!out.ok && !out.error.isEmpty() && QDir(r + "/mine").entryList(QDir::Files).size() == 1);

    request.dataset = dataset("openimages-validation"); request.classes = QStringList{"Car"}; request.folder = r + "/open"; request.most = 10;
    out = fetch(request);
    CHECK(out.ok && out.images == 1);
    l = load(r + "/open"); CHECK(l->format == "openimages" && l->p.frameCount() == 1 && l->p.resolvedShapes(0).size() == 1 && cls(l->p, l->p.resolvedShapes(0)[0]) == "Car");
    dead = true; request.folder = r + "/none"; request.classes.clear(); out = fetch(request); CHECK(!out.ok && !out.error.isEmpty());
    PublicDatasetFetch::s_redirect = {};

    // An archive that comes in pieces; what would lie outside of the folder stays out.
    const auto entry = [](const QByteArray &path, const QByteArray &body, char type = '0') {
        QByteArray head(512, '\0'); head.replace(0, path.size(), path); head.replace(124, 11, QByteArray::number(body.size(), 8).rightJustified(11, '0')); head[156] = type;
        QByteArray whole = head + body; whole.resize((whole.size() + 511) / 512 * 512, '\0'); return whole; };
    const QByteArray tar = entry("VOCdevkit/VOC2007/JPEGImages/", "", '5') + entry("VOCdevkit/VOC2007/JPEGImages/000001.jpg", jpeg) + entry("VOCdevkit/VOC2007/Annotations/../../../../out.xml", "no") + entry("VOCdevkit/VOC2007/SegmentationClass/a.png", QByteArray(1500, 'x'))
                           + entry("VOCdevkit/VOC2007/Annotations/000001.xml", "<annotation><filename>000001.jpg</filename><size><width>64</width><height>48</height><depth>3</depth></size><object><name>cat</name><bndbox><xmin>6</xmin><ymin>7</ymin><xmax>25</xmax><ymax>16</ymax></bndbox></object></annotation>") + QByteArray(1024, '\0');
    PublicDatasetFetch job; job.m_request.folder = r + "/voc"; job.m_running = true;
    for (qsizetype i = 0; i < tar.size(); i += 333) CHECK(job.takeTar(tar.mid(i, 333)));
    CHECK(job.m_done == 1 && !QFile::exists(r + "/out.xml") && !QFile::exists(r + "/voc/VOCdevkit/VOC2007/SegmentationClass/a.png"));
    { QFile f(r + "/voc/VOCdevkit/VOC2007/JPEGImages/000001.jpg"); CHECK(f.open(QIODevice::ReadOnly) && f.readAll() == jpeg); }
    l = load(r + "/voc"); CHECK(l->format == "voc" && l->p.resolvedShapes(0).size() == 1 && cls(l->p, l->p.resolvedShapes(0)[0]) == "cat");
}
