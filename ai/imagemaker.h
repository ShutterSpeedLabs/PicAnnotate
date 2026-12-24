#ifndef IMAGEMAKER_H
#define IMAGEMAKER_H

#include "../core/frameannotations.h"

#include <QImage>
#include <QList>
#include <QObject>
#include <QStringList>

class Project;
class QNetworkAccessManager;
class QNetworkReply;

// Further training images from an image model on the own network: stable-diffusion.cpp's
// server, or any other that understands the requests of "Stable Diffusion WebUI"
// (AUTOMATIC1111, Forge).
//
// New surroundings: the labelled objects stay pixel for pixel, and everything around them is
// painted anew, so their labels still fit. Or whole images from words, without labels.
class ImageMaker : public QObject
{
    Q_OBJECT
public:
    // The tag that such images have. They are only for training: a score on images that a
    // model made says nothing (see planSplit()).
    static QString tag() { return QStringLiteral("AI-made"); }

    struct Setup
    {
        QString url = QStringLiteral("http://localhost:1234");
        bool surroundings = true;       // else from words alone
        QStringList prompts;
        QString negative;
        int each = 1;                   // of every image and prompt
        double strength = 0.9;          // how far the surroundings may change
        int steps = 20;
        double guidance = 7.0;
        QSize size{768, 512};           // of images from words
        int margin = 8;                 // pixels around an object that stay as well
        qint64 seed = 1;
    };
    struct Made
    {
        QImage image;
        int frame = -1;                 // it was made from; -1 for none
        FrameAnnotations labels;        // that still fit
        QString prompt;
        qint64 seed = 0;
    };

    explicit ImageMaker(QObject *parent = nullptr);
    ~ImageMaker() override;

    // `frames` for new surroundings: those without outlines or boxes are left out.
    bool start(const Project &project, const QList<int> &frames, const Setup &setup, QString *error);
    void stop();
    bool isRunning() const { return m_running; }
    int total() const { return int(m_jobs.size()); }

    // Parts, for tests: what may be repainted (white), and both together again.
    static QImage areaAround(const FrameAnnotations &labels, const QSize &size, int margin);
    static QImage together(const QImage &original, const QImage &painted, const QImage &area);
    // The size to ask for: as close as the models allow.
    static QSize sizeFor(const QSize &image);

    // Writes images, a project with their labels, and how they were made.
    static bool save(const Project &source, const QVector<Made> &made, const Setup &setup, const QString &folder, QString *error);

signals:
    void made(const ImageMaker::Made &one);
    void progress(int done, int total);
    void finished(const QString &error);

private:
    struct Job
    {
        int frame;
        QString prompt;
        qint64 seed;
    };
    void next();
    void take(const QByteArray &body);
    void end(const QString &error);

    const Project *m_project = nullptr;
    QNetworkAccessManager *m_network;
    QNetworkReply *m_reply = nullptr;
    Setup m_setup;
    QList<Job> m_jobs;
    int m_at = 0;
    bool m_running = false;
    QImage m_original;
    QImage m_area;
    FrameAnnotations m_labels;
};

#endif // IMAGEMAKER_H
