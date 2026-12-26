#ifndef IMAGECLASSIFIER_H
#define IMAGECLASSIFIER_H

#include "modelspec.h"
#include "onnxsession.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QPair>
#include <QStringList>
#include <QVector>

#include <opencv2/core.hpp>

#include <memory>

class RemoteModel;
class PatientFrames;
class Project;
class QThread;

// Says what class a whole image is, with a network that was trained for it: one of
// PicAnnotate's own training, or any ONNX file with one image in and one row of numbers
// out. The names of the classes stand in the file or in the catalogue.
class ImageClassifier
{
public:
    void setProvider(ExecutionProvider provider) { m_provider = provider; }
    bool load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error);
    void unload();
    const QStringList &classNames() const { return m_names; }

    // How sure it is of each class, 0 to 1, in the order of classNames().
    QVector<float> classify(const cv::Mat &bgrImage, QString *error);
    // The same for a file on the computer where the model runs.
    QVector<float> classifyFile(const QString &path, QString *error);

    // Numbers that are no shares yet are made such; `alone` when only one can be true.
    static QVector<float> asShares(QVector<float> values, bool alone);

private:
    std::shared_ptr<RemoteModel> m_there;    // while it runs on another computer
    OnnxSession m_session;
    ExecutionProvider m_provider = ExecutionProvider::Cpu;
    QString m_input;
    cv::Size m_size{224, 224};
    QStringList m_names;
    bool m_plain = false;    // YOLO's classifiers: 0 to 1, cut from the middle
    bool m_alone = true;
};

class ImageClassWorker : public QObject
{
    Q_OBJECT
public slots:
    void configure(const ModelSpec &spec, const QString &path, const QStringList &names, int provider);
    void classify(quint64 id, int frame, const cv::Mat &image);
    void classifyFile(quint64 id, int frame, const QString &path);
    void release();
signals:
    void configured(const QStringList &names, const QString &error);
    void classified(quint64 id, int frame, const QVector<float> &shares, const QString &error);
private:
    ImageClassifier m_classifier;
};

// Runs it over images on a thread of its own.
class ImageClassRun : public QObject
{
    Q_OBJECT
public:
    struct Answer
    {
        int frame = -1;
        QVector<QPair<QString, float>> classes;   // the surest first
    };

    explicit ImageClassRun(Project *project, QObject *parent = nullptr);
    ~ImageClassRun() override;

    bool isRunning() const { return m_running; }
    bool start(const QList<int> &frames, QString *error);
    void cancel() { m_cancelled = true; }
    void abort();
    // Takes the model out of the memory; every run loads its own.
    void release();
    // How many images of the last run could not be read, in words; mostly empty.
    QString warning() const;

signals:
    void started(int frames);
    void progress(int done, int total);
    void finished(const QVector<ImageClassRun::Answer> &answers, const QString &error);

private:
    void next();
    void stop(const QString &error);

    Project *m_project;
    PatientFrames *m_wanted;
    QThread *m_thread = nullptr;
    ImageClassWorker *m_worker = nullptr;
    QList<int> m_frames;
    QStringList m_names;
    QVector<Answer> m_answers;
    int m_done = 0;
    quint64 m_id = 0;
    bool m_running = false;
    bool m_cancelled = false;
};

#endif // IMAGECLASSIFIER_H
