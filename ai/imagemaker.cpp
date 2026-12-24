#include "imagemaker.h"

#include "../remote/remotetunnel.h"

#include "chatserver.h"

#include "../core/project.h"
#include "../io/datasetimporter.h"
#include "../io/exportloop.h"
#include "../io/frameexporter.h"

#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QPolygonF>
#include <QSaveFile>
#include <QUrl>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

namespace {

QByteArray packed(const QImage &image)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes.toBase64();
}

} // namespace

ImageMaker::ImageMaker(QObject *parent)
    : QObject(parent)
    , m_network(new QNetworkAccessManager(this))
{
    m_network->setProxy(QNetworkProxy::NoProxy);
    m_network->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
}

ImageMaker::~ImageMaker()
{
    if (m_reply)
        m_reply->disconnect(this);
}

QSize ImageMaker::sizeFor(const QSize &image)
{
    // Models want sides that 64 divides, and about a million pixels at most.
    const double scale = std::min(1.0, 1024.0 / std::max(1, std::max(image.width(), image.height())));
    const auto side = [scale](int length) { return std::max(256, int(std::lround(length * scale / 64.0)) * 64); };
    return {side(image.width()), side(image.height())};
}

QImage ImageMaker::areaAround(const FrameAnnotations &labels, const QSize &size, int margin)
{
    QImage area(size, QImage::Format_Grayscale8);
    area.fill(255);
    QPainter painter(&area);
    QPainterPath objects;
    for (const AnnoShape &shape : labels.shapes()) {
        QPainterPath one;
        const QVector<QPointF> ring = shape.outline();
        if (ring.size() >= 3) {
            one.addPolygon(QPolygonF(ring));
            one.closeSubpath();
        } else {
            // Points and lines: what lies closely around them.
            one.addRect(shape.boundingRect().adjusted(-12, -12, 12, 12));
        }
        objects = objects.united(one);
    }
    QPainterPathStroker stroker;
    stroker.setWidth(2.0 * margin);
    stroker.setJoinStyle(Qt::RoundJoin);
    painter.fillPath(objects, Qt::black);
    painter.setPen(Qt::NoPen);
    painter.fillPath(stroker.createStroke(objects), Qt::black);
    return area;
}

QImage ImageMaker::together(const QImage &original, const QImage &painted, const QImage &area)
{
    QImage base = original.convertToFormat(QImage::Format_RGB888);
    const QImage over = painted.convertToFormat(QImage::Format_RGB888).scaled(base.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const QImage where = area.convertToFormat(QImage::Format_Grayscale8);
    // The seam is soft, but only outward: the objects themselves keep every pixel.
    const cv::Mat hard(where.height(), where.width(), CV_8UC1, const_cast<uchar *>(where.constBits()), size_t(where.bytesPerLine()));
    cv::Mat soft;
    cv::distanceTransform(hard, soft, cv::DIST_L2, 3);
    constexpr float kSeam = 6.0f;
    for (int y = 0; y < base.height(); ++y) {
        uchar *to = base.scanLine(y);
        const uchar *from = over.constScanLine(y);
        const float *away = soft.ptr<float>(y);
        for (int x = 0; x < base.width(); ++x) {
            const float share = std::min(1.0f, away[x] / kSeam);
            for (int c = 0; c < 3; ++c)
                to[3 * x + c] = uchar(std::lround(to[3 * x + c] * (1.0f - share) + from[3 * x + c] * share));
        }
    }
    return base;
}

bool ImageMaker::start(const Project &project, const QList<int> &frames, const Setup &setup, QString *error)
{
    const auto refuse = [error](const QString &why) {
        *error = why;
        return false;
    };
    if (m_running)
        return refuse(tr("Images are being made already."));
    QString why;
    if (!ChatServer::isLocal(QUrl(setup.url), &why))
        return refuse(why);
    if (setup.prompts.isEmpty())
        return refuse(tr("Describe what the new images are to show."));
    m_jobs.clear();
    qint64 seed = setup.seed;
    if (setup.surroundings) {
        for (int frame : frames) {
            if (project.plainShapes(frame).isEmpty())
                continue;
            for (const QString &prompt : setup.prompts) {
                for (int i = 0; i < setup.each; ++i)
                    m_jobs.append({frame, prompt, seed++});
            }
        }
        if (m_jobs.isEmpty())
            return refuse(tr("There are no objects on these images that could stay."));
    } else {
        for (const QString &prompt : setup.prompts) {
            for (int i = 0; i < setup.each; ++i)
                m_jobs.append({-1, prompt, seed++});
        }
    }
    m_project = &project;
    m_setup = setup;
    m_at = 0;
    m_running = true;
    emit progress(0, total());
    QMetaObject::invokeMethod(this, &ImageMaker::next, Qt::QueuedConnection);
    return true;
}

void ImageMaker::stop()
{
    if (!m_running)
        return;
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    end(QString());
}

void ImageMaker::end(const QString &error)
{
    m_running = false;
    emit finished(error);
}

void ImageMaker::next()
{
    if (!m_running)
        return;
    if (m_at >= m_jobs.size()) {
        end(QString());
        return;
    }
    const Job &job = m_jobs.at(m_at);
    QJsonObject body{{"prompt", job.prompt}, {"negative_prompt", m_setup.negative}, {"seed", job.seed}, {"steps", m_setup.steps}, {"cfg_scale", m_setup.guidance}, {"batch_size", 1}, {"n_iter", 1}};
    QSize size = m_setup.size;
    if (job.frame >= 0) {
        m_original = m_project->frameAt(job.frame);
        if (m_original.isNull()) {
            end(tr("%1 could not be read.").arg(m_project->frameLabel(job.frame)));
            return;
        }
        const FrameAnnotations &stored = m_project->annotationsAt(job.frame);
        m_labels = FrameAnnotations();
        m_labels.setImageSize(m_original.size());
        for (AnnoShape shape : m_project->resolvedShapes(job.frame)) {
            shape.setTrackId(-1);
            m_labels.addShape(shape);
        }
        m_labels.setFields(stored.fields());
        m_area = areaAround(m_labels, m_original.size(), m_setup.margin);
        size = sizeFor(m_original.size());
        body["init_images"] = QJsonArray{QString::fromLatin1(packed(m_original.convertToFormat(QImage::Format_RGB888).scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)))};
        body["mask"] = QString::fromLatin1(packed(m_area.scaled(size, Qt::IgnoreAspectRatio, Qt::FastTransformation)));
        body["inpainting_mask_invert"] = 0;
        body["inpainting_fill"] = 1;          // begins with what is there
        body["denoising_strength"] = m_setup.strength;
    } else {
        m_original = QImage();
        m_labels = FrameAnnotations();
    }
    body["width"] = size.width();
    body["height"] = size.height();
    QString base = m_setup.url.trimmed();
    while (base.endsWith(QLatin1Char('/')))
        base.chop(1);
    QNetworkRequest request(RemoteTunnel::reach(QUrl(base + (job.frame >= 0 ? QStringLiteral("/sdapi/v1/img2img") : QStringLiteral("/sdapi/v1/txt2img")))));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setTransferTimeout(30 * 60 * 1000);
    m_reply = m_network->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(m_reply, &QNetworkReply::finished, this, [this] {
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        reply->deleteLater();
        const QByteArray body = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            const QJsonValue said = QJsonDocument::fromJson(body).object().value(QStringLiteral("error"));
            const bool none = reply->error() == QNetworkReply::ConnectionRefusedError || reply->error() == QNetworkReply::HostNotFoundError;
            end(none ? tr("No image server answers at %1. Start sd-server with a model first.").arg(m_setup.url)
                     : tr("The image server says: %1").arg(said.isString() ? said.toString() : said.isObject() ? said[QStringLiteral("message")].toString() : reply->errorString()));
            return;
        }
        take(body);
    });
}

void ImageMaker::take(const QByteArray &body)
{
    const QString first = QJsonDocument::fromJson(body).object().value(QStringLiteral("images")).toArray().at(0).toString();
    const QImage painted = QImage::fromData(QByteArray::fromBase64(first.mid(first.startsWith(QLatin1String("data:")) ? first.indexOf(QLatin1Char(',')) + 1 : 0).toLatin1()));
    if (painted.isNull()) {
        end(tr("The image server's answer has no image in it."));
        return;
    }
    const Job job = m_jobs.at(m_at);
    Made one;
    one.frame = job.frame;
    one.prompt = job.prompt;
    one.seed = job.seed;
    one.image = job.frame >= 0 ? together(m_original, painted, m_area) : painted;
    one.labels = m_labels;
    one.labels.setImageSize(one.image.size());
    one.labels.setTags({tag()});
    ++m_at;
    emit made(one);
    emit progress(m_at, total());
    next();
}

bool ImageMaker::save(const Project &source, const QVector<Made> &made, const Setup &setup, const QString &folder, QString *error)
{
    const QDir root(folder);
    if (root.exists() && !root.isEmpty()) {
        *error = tr("%1 is not empty. Choose a new folder.").arg(QDir::toNativeSeparators(folder));
        return false;
    }
    if (!root.mkpath(QStringLiteral("images"))) {
        *error = tr("Could not make the folder %1.").arg(QDir::toNativeSeparators(folder));
        return false;
    }
    ImportedDataset dataset;
    dataset.imageDirectory = root.filePath(QStringLiteral("images"));
    dataset.schema = source.labelSchema();
    dataset.imageClasses = source.imageClasses();
    FrameExporter::NameAllocator names;
    QByteArray how = QByteArray("Made by an image model at ") + setup.url.toUtf8() + ". For training only: not for validation or test.\n\nfile\tmade from\tseed\tdescription\n";
    for (const Made &one : made) {
        const QString stem = one.frame >= 0 ? QFileInfo(source.frameLabel(one.frame)).completeBaseName() + QStringLiteral("-ai") : QStringLiteral("ai");
        const QString name = names.claim(QString(), QStringLiteral("%1-%2.jpg").arg(stem).arg(one.seed, 4, 10, QLatin1Char('0')));
        if (!one.image.save(root.filePath(QStringLiteral("images/") + name), "JPG", 95)) {
            *error = tr("Could not write %1. Is the disk full?").arg(name);
            return false;
        }
        dataset.imageFileNames << name;
        dataset.byFileName.insert(name, one.labels);
        dataset.parts.insert(name, DatasetPart::Train);
        how += name.toUtf8() + '\t' + (one.frame >= 0 ? source.frameLabel(one.frame).toUtf8() : QByteArray("words only")) + '\t' + QByteArray::number(one.seed) + '\t' + one.prompt.simplified().toUtf8() + '\n';
    }
    IoReport report;
    if (!ExportLoop::writeFile(root.filePath(QStringLiteral("HOW_THESE_WERE_MADE.txt")), how, &report)) {
        *error = report.error;
        return false;
    }
    Project project;
    const IoReport applied = DatasetImporter::apply(project, dataset, true, false, true);
    if (!applied.ok) {
        *error = applied.error;
        return false;
    }
    return project.save(root.filePath(QStringLiteral("project.json")), error);
}
