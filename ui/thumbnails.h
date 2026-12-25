#ifndef THUMBNAILS_H
#define THUMBNAILS_H

#include <QCache>
#include <QImage>
#include <QObject>
#include <QRectF>
#include <QSet>
#include <QSize>
#include <QString>
#include <QThreadPool>

#include <atomic>
#include <functional>
#include <memory>

class Project;

// Small pictures of images, or of what a box on them holds. They are made on a few threads
// of their own, the last ones asked for first, and the newest thousands are kept.
class Thumbnails : public QObject
{
    Q_OBJECT
public:
    explicit Thumbnails(const Project &project, QObject *parent = nullptr);
    ~Thumbnails() override;

    // At most `size` large; null while it is still being made, then ready() tells. With a
    // `part`, in pixels of the image, only that and a little around it.
    QImage get(int frame, const QSize &size, const QRectF &part = QRectF());
    // Those that nobody waits for any more need not be made.
    void forgetWaiting();

    // The part that is shown for a box, and where: for drawing the box on it.
    static QRectF shownPart(const QRectF &box, const QSize &imageSize);

    static QImage load(const QString &path, const std::function<QImage()> &decode, const QSize &size, const QRectF &part);

signals:
    void ready();

private:
    static QString keyOf(int frame, const QSize &size, const QRectF &part);

    const Project &m_project;
    QCache<QString, QImage> m_made;
    QSet<QString> m_waiting;
    QThreadPool m_pool;
    int m_order = 0;
    bool m_askAgain = false;
    std::shared_ptr<std::atomic<int>> m_generation = std::make_shared<std::atomic<int>>(0);
};

#endif // THUMBNAILS_H
