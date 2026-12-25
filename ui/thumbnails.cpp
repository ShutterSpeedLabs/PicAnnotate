#include "thumbnails.h"

#include "../core/project.h"
#include "../remote/remotedisk.h"

#include <QImageReader>
#include <QPointer>
#include <QThread>
#include <QTimer>

#include <algorithm>

Thumbnails::Thumbnails(const Project &project, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_made(120 * 1024)   // KiB
{
    m_pool.setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 2, 1, 6));
}

Thumbnails::~Thumbnails()
{
    ++*m_generation;
    m_pool.clear();
    m_pool.waitForDone();
}

QString Thumbnails::keyOf(int frame, const QSize &size, const QRectF &part)
{
    QString key = QStringLiteral("%1 %2x%3").arg(frame).arg(size.width()).arg(size.height());
    if (part.isValid())
        key += QStringLiteral(" %1 %2 %3 %4").arg(part.x(), 0, 'f', 1).arg(part.y(), 0, 'f', 1).arg(part.width(), 0, 'f', 1).arg(part.height(), 0, 'f', 1);
    return key;
}

QRectF Thumbnails::shownPart(const QRectF &box, const QSize &imageSize)
{
    // With what is around it: a box of 12 pixels alone says little.
    const double margin = std::max(8.0, 0.2 * std::max(box.width(), box.height()));
    const QRectF part = box.adjusted(-margin, -margin, margin, margin);
    return imageSize.isEmpty() ? part : part.intersected(QRectF(QPointF(0, 0), QSizeF(imageSize)));
}

QImage Thumbnails::load(const QString &path, const std::function<QImage()> &decode, const QSize &size, const QRectF &part)
{
    // One on another computer is made there, unless the whole image is here already.
    if (!path.isEmpty() && RemoteDisk::isRemote(path) && !RemoteDisk::isKept(path))
        return RemoteDisk::thumbnail(path, size, part);
    QImage image;
    if (!path.isEmpty()) {
        QImageReader reader(path);
        reader.setAutoTransform(true);
        const QSize full = reader.size();
        // A reader that knows the size it is wanted in reads a photograph many times faster.
        if (!part.isValid() && full.isValid() && reader.transformation() == QImageIOHandler::TransformationNone
            && (full.width() > 2 * size.width() || full.height() > 2 * size.height()))
            reader.setScaledSize(full.scaled(size * 2, Qt::KeepAspectRatio));
        image = reader.read();
    } else if (decode) {
        image = decode();
    }
    if (image.isNull())
        return image;
    if (part.isValid())
        image = image.copy(part.toAlignedRect().intersected(image.rect()));
    // Small objects are enlarged, or nobody could tell what they are.
    const bool larger = part.isValid() && image.width() < size.width() && image.height() < size.height();
    if (larger || image.width() > size.width() || image.height() > size.height())
        image = image.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return image.convertToFormat(image.hasAlphaChannel() ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
}

QImage Thumbnails::get(int frame, const QSize &size, const QRectF &part)
{
    const QString key = keyOf(frame, size, part);
    if (const QImage *made = m_made.object(key))
        return *made;
    if (m_waiting.contains(key) || frame < 0 || frame >= m_project.frameCount())
        return QImage();
    if (!m_project.isFrameReady(frame)) {
        // A video that was just opened has not been read up to there. A thread that waited for
        // it would hold up the others, and closing the window: it is asked for again soon.
        if (!m_askAgain) {
            m_askAgain = true;
            QTimer::singleShot(500, this, [this] {
                m_askAgain = false;
                emit ready();
            });
        }
        return QImage();
    }
    m_waiting.insert(key);
    const QString path = m_project.isVideoSource() ? QString() : m_project.framePath(frame);
    const Project *project = &m_project;
    const auto generation = m_generation;
    const int now = *generation;
    QPointer<Thumbnails> self(this);
    // A higher number goes first: what was scrolled to last.
    m_pool.start([=] {
        if (*generation != now)
            return;
        const QImage image = load(path, [project, frame] { return project->frameAt(frame); }, size, part);
        if (*generation != now)
            return;
        QMetaObject::invokeMethod(self, [self, key, image] {
            if (!self || !self->m_waiting.remove(key))
                return;
            // An image that cannot be read gets an empty picture, not another try.
            self->m_made.insert(key, new QImage(image.isNull() ? QImage(1, 1, QImage::Format_ARGB32) : image),
                                int(std::max<qsizetype>(1, image.sizeInBytes() / 1024)));
            emit self->ready();
        }, Qt::QueuedConnection);
    }, ++m_order);
    return QImage();
}

void Thumbnails::forgetWaiting()
{
    ++*m_generation;
    m_pool.clear();
    m_waiting.clear();
}
