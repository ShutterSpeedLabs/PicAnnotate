#include "serverdetector.h"

#include "chatserver.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QPolygonF>
#include <QSaveFile>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTransform>
#include <QUrl>
#include <QUuid>

#include <opencv2/imgcodecs.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("ServerDetector", text);
}

} // namespace

bool ServerDetector::write(const QString &path, const Address &address, QString *error)
{
    QSaveFile file(path);
    const QByteArray text = QJsonDocument(QJsonObject{{"url", address.url}, {"classes", QJsonArray::fromStringList(address.classNames)}, {"outlines", address.outlines}}).toJson();
    if (file.open(QIODevice::WriteOnly) && file.write(text) == text.size() && file.commit())
        return true;
    *error = tr("Could not write %1: %2").arg(path, file.errorString());
    return false;
}

ServerDetector::Address ServerDetector::read(const QString &path)
{
    Address address;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return address;
    const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
    address.url = json.value(QStringLiteral("url")).toString();
    address.outlines = json.value(QStringLiteral("outlines")).toBool();
    for (const QJsonValue &one : json.value(QStringLiteral("classes")).toArray())
        address.classNames << one.toString();
    return address;
}

QString ServerDetector::labelConfig(const Address &address)
{
    const QString kind = address.outlines ? QStringLiteral("PolygonLabels") : QStringLiteral("RectangleLabels");
    QString labels;
    for (const QString &name : address.classNames)
        labels += QStringLiteral("<Label value=\"%1\"/>").arg(name.toHtmlEscaped());
    return QStringLiteral("<View><Image name=\"image\" value=\"$image\"/><%1 name=\"label\" toName=\"image\">%2</%1></View>").arg(kind, labels);
}

// Plain HTTP by hand: this runs on a thread that has no event loop of its own to spare, and
// two connections are open at once, the question and the image that the server fetches.
ServerDetector::Reply ServerDetector::request(const QString &address, const QByteArray &verb, const QByteArray &path, const QByteArray &body, const QByteArray &image, const QString &name, int seconds,
                                              quint16 port)
{
    Reply reply;
    QUrl url(address);
    QString why;
    if (!ChatServer::isLocal(url, &why)) {
        reply.error = tr("%1 is not on this computer or your own network.").arg(url.host());
        return reply;
    }
    if (url.scheme() != QLatin1String("http")) {
        reply.error = tr("The address of a model server begins with http://.");
        return reply;
    }
    QTcpServer door;
    QTcpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    door.setProxy(QNetworkProxy::NoProxy);
    socket.connectToHost(url.host(), quint16(url.port(80)));
    if (!socket.waitForConnected(5000)) {
        reply.error = tr("No model server answers at %1.").arg(address);
        return reply;
    }
    QByteArray sent = body;
    if (!image.isEmpty()) {
        // Where the server reaches this computer is the address that it is talked to from.
        if (!door.listen(socket.localAddress(), port)) {
            reply.error = door.errorString();
            return reply;
        }
        QUrl place;
        place.setScheme(QStringLiteral("http"));
        place.setHost(socket.localAddress().toString());
        place.setPort(door.serverPort());
        place.setPath(QLatin1Char('/') + name);
        sent.replace("$IMAGE$", place.toEncoded());
    }
    QByteArray base = url.path().toUtf8();
    while (base.endsWith('/'))
        base.chop(1);
    socket.write(verb + ' ' + base + path + " HTTP/1.0\r\nHost: " + url.authority().toUtf8() + "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " + QByteArray::number(sent.size())
                 + "\r\n\r\n" + sent);
    QByteArray got;
    std::vector<std::unique_ptr<QTcpSocket>> guests;
    QElapsedTimer clock;
    clock.start();
    qsizetype end = -1;
    qint64 length = -1;
    while (true) {
        if (clock.elapsed() > qint64(seconds) * 1000) {
            reply.error = tr("The model server did not answer within %1 seconds.").arg(seconds);
            return reply;
        }
        if (socket.bytesToWrite() > 0)
            socket.waitForBytesWritten(20);
        else if (socket.state() == QAbstractSocket::ConnectedState)
            socket.waitForReadyRead(image.isEmpty() ? 200 : 15);
        got += socket.readAll();
        if (end < 0 && (end = got.indexOf("\r\n\r\n")) >= 0) {
            const QByteArray head = got.left(end).toLower();
            const qsizetype at = head.indexOf("\ncontent-length:");
            length = at < 0 ? -1 : head.mid(at + 16).split('\r').first().trimmed().toLongLong();
        }
        if ((end >= 0 && length >= 0 && got.size() >= end + 4 + length) || (socket.state() == QAbstractSocket::UnconnectedState && socket.bytesAvailable() == 0))
            break;
        if (!door.isListening())
            continue;
        if (door.hasPendingConnections() || door.waitForNewConnection(5)) {
            if (QTcpSocket *guest = door.nextPendingConnection()) {
                guest->setParent(nullptr);
                guests.emplace_back(guest);
            }
        }
        for (const std::unique_ptr<QTcpSocket> &guest : guests) {
            if (guest->state() != QAbstractSocket::ConnectedState)
                continue;
            guest->waitForReadyRead(1);
            if (!guest->peek(8192).contains("\r\n\r\n"))
                continue;
            const QByteArray wanted = guest->readAll().split('\r').first();
            const bool right = wanted.contains(" /" + name.toUtf8()) && (wanted.startsWith("GET ") || wanted.startsWith("HEAD "));
            guest->write(right ? "HTTP/1.0 200 OK\r\nContent-Type: image/jpeg\r\nContent-Length: " + QByteArray::number(image.size()) + "\r\nConnection: close\r\n\r\n"
                               : QByteArray("HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"));
            if (right && wanted.startsWith("GET "))
                guest->write(image);
            while (guest->bytesToWrite() > 0 && guest->waitForBytesWritten(5000)) { }
            guest->disconnectFromHost();
        }
    }
    if (end < 0) {
        reply.error = tr("The model server ended the connection without an answer.");
        return reply;
    }
    reply.status = got.left(end).split(' ').value(1).toInt();
    reply.body = length >= 0 ? got.mid(end + 4, length) : got.mid(end + 4);
    if (reply.status < 200 || reply.status >= 300)
        reply.error = tr("The model server says: %1").arg(QString::fromUtf8(reply.body).simplified().left(300).prepend(QString::number(reply.status) + QLatin1Char(' ')));
    return reply;
}

bool ServerDetector::look(const QString &url, QString *model, QString *error)
{
    const Reply reply = request(url, "GET", "/health", {}, {}, {}, 5);
    if (!reply.error.isEmpty()) {
        *error = reply.error;
        return false;
    }
    const QJsonObject json = QJsonDocument::fromJson(reply.body).object();
    if (json.value(QStringLiteral("status")).toString() != QLatin1String("UP")) {
        *error = tr("There is a server at %1, but no model server of this kind.").arg(url);
        return false;
    }
    *model = json.value(QStringLiteral("model_class")).toString();
    return true;
}

bool ServerDetector::load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error)
{
    m_address = read(modelPath);
    if (m_address.classNames.isEmpty())
        m_address.classNames = classNames;
    QString model, why;
    if (!look(m_address.url, &model, &why)) {
        if (error)
            *error = QStringLiteral("%1: %2").arg(spec.displayName, why);
        return false;
    }
    // Many keep what they know about the project from this; one that does not is as good.
    request(m_address.url, "POST", "/setup",
            QJsonDocument(QJsonObject{{"project", "1.0"}, {"schema", labelConfig(m_address)}, {"hostname", ""}, {"access_token", ""}, {"extra_params", QJsonValue()}}).toJson(QJsonDocument::Compact), {}, {}, 120);
    return true;
}

QVector<Detection> ServerDetector::readResults(const QJsonValue &results, const QStringList &classNames, const cv::Size &image, const DetectorOptions &options, int *skipped)
{
    // One list for each image, or the one prediction by itself.
    QJsonValue first = results.isArray() ? results.toArray().at(0) : results;
    while (first.isArray())
        first = first.toArray().at(0);
    const QJsonObject prediction = first.toObject();
    const double overall = prediction.value(QStringLiteral("score")).toDouble(1.0);
    QVector<Detection> found;
    *skipped = 0;
    for (const QJsonValue &value : prediction.value(QStringLiteral("result")).toArray()) {
        const QJsonObject one = value.toObject(), v = one.value(QStringLiteral("value")).toObject();
        const QString type = one.value(QStringLiteral("type")).toString().toLower();
        QString name;
        for (const char *key : {"rectanglelabels", "polygonlabels", "ellipselabels", "keypointlabels", "labels"}) {
            if (const QJsonArray names = v.value(QLatin1String(key)).toArray(); !names.isEmpty())
                name = names.at(0).toString();
        }
        Detection detection;
        detection.score = float(one.value(QStringLiteral("score")).toDouble(v.value(QStringLiteral("score")).toDouble(overall)));
        detection.classIndex = -1;
        for (int i = 0; i < classNames.size() && detection.classIndex < 0; ++i) {
            if (classNames.at(i).compare(name, Qt::CaseInsensitive) == 0)
                detection.classIndex = i;
        }
        detection.className = detection.classIndex >= 0 ? classNames.at(detection.classIndex) : name;
        if (detection.score < options.confidenceThreshold || (!options.classFilter.isEmpty() && !options.classFilter.contains(detection.classIndex)))
            continue;
        const double w = image.width / 100.0, h = image.height / 100.0;
        const QRectF whole(0, 0, image.width, image.height);
        const double angle = v.value(QStringLiteral("rotation")).toDouble();
        if (type.startsWith(QLatin1String("rectangle"))) {
            const QRectF box(v["x"].toDouble() * w, v["y"].toDouble() * h, v["width"].toDouble() * w, v["height"].toDouble() * h);
            if (angle == 0.0) {
                detection.box = box.intersected(whole);
            } else {
                // Turned about its first corner.
                QTransform turn;
                turn.translate(box.x(), box.y());
                turn.rotate(angle);
                turn.translate(-box.x(), -box.y());
                detection.box = turn.map(QPolygonF(box)).boundingRect().intersected(whole);
                detection.setTurned(turn.map(box.center()), box.size(), angle);
            }
        } else if (type.startsWith(QLatin1String("polygon"))) {
            for (const QJsonValue &p : v.value(QStringLiteral("points")).toArray())
                detection.polygon.append(QPointF(std::clamp(p.toArray().at(0).toDouble() * w, 0.0, double(image.width)), std::clamp(p.toArray().at(1).toDouble() * h, 0.0, double(image.height))));
            detection.box = QPolygonF(detection.polygon).boundingRect();
        } else if (type.startsWith(QLatin1String("ellipse"))) {
            const QPointF middle(v["x"].toDouble() * w, v["y"].toDouble() * h);
            const double a = v["radiusX"].toDouble() * w, b = v["radiusY"].toDouble() * h;
            QTransform turn;
            turn.translate(middle.x(), middle.y());
            turn.rotate(angle);
            for (int i = 0; i < 48; ++i)
                detection.polygon.append(turn.map(QPointF(a * std::cos(i * M_PI / 24), b * std::sin(i * M_PI / 24))));
            detection.box = QPolygonF(detection.polygon).boundingRect().intersected(whole);
        } else {
            ++*skipped;      // masks as runs, texts, classes of the image
            continue;
        }
        if (detection.box.width() < 1.0 || detection.box.height() < 1.0)
            continue;
        found.append(detection);
    }
    std::sort(found.begin(), found.end(), [](const Detection &a, const Detection &b) { return a.score > b.score; });
    if (found.size() > options.maxDetections)
        found.resize(options.maxDetections);
    return found;
}

QVector<Detection> ServerDetector::detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error)
{
    m_warning.clear();
    const auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return QVector<Detection>();
    };
    if (bgrImage.empty())
        return fail(tr("The frame could not be decoded."));
    std::vector<uchar> jpeg;
    cv::imencode(".jpg", bgrImage, jpeg, {cv::IMWRITE_JPEG_QUALITY, 95});
    const QByteArray image(reinterpret_cast<const char *>(jpeg.data()), qsizetype(jpeg.size()));
    const QString name = QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".jpg");
    const QJsonObject task{{"id", 1}, {"data", QJsonObject{{"image", "$IMAGE$"}}}, {"annotations", QJsonArray()}, {"predictions", QJsonArray()}};
    const QJsonObject question{{"tasks", QJsonArray{task}}, {"model_version", QJsonValue()}, {"project", "1.0"}, {"label_config", labelConfig(m_address)},
                               {"params", QJsonObject{{"login", QJsonValue()}, {"password", QJsonValue()}, {"context", QJsonValue()}}}};
    const Reply reply = request(m_address.url, "POST", "/predict", QJsonDocument(question).toJson(QJsonDocument::Compact), image, name, 300);
    if (!reply.error.isEmpty())
        return fail(reply.error);
    const QJsonObject answer = QJsonDocument::fromJson(reply.body).object();
    if (!answer.contains(QStringLiteral("results")))
        return fail(tr("The model server's answer could not be read."));
    int skipped = 0;
    const QVector<Detection> found = readResults(answer.value(QStringLiteral("results")), m_address.classNames, bgrImage.size(), options, &skipped);
    if (skipped > 0)
        m_warning = tr("%1 result(s) of the model server are of a kind that is not read here.").arg(skipped);
    return found;
}
