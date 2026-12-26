#ifndef IMAGEINDEX_H
#define IMAGEINDEX_H

#include "clipclassifier.h"

#include <QHash>
#include <QList>
#include <QMetaType>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVector>

#include <functional>
#include <vector>

class PatientFrames;
class Project;
class QThread;

// What CLIP makes of each image of a project: one direction in space per image, and
// images that show similar things point in similar directions. So do words.
class ImageIndex
{
public:
    struct Match
    {
        int frame = -1;
        float likeness = 0.0f;   // cosine: 1 for the same image
    };

    void clear();
    int size() const { return int(m_frames.size()); }
    bool isEmpty() const { return m_frames.isEmpty(); }
    QList<int> frames() const { return m_frames; }

    // `vector` has length 1. `stamp` says which state of the image it is of.
    void set(int frame, const QVector<float> &vector, const QString &stamp);
    bool isCurrent(int frame, const QString &stamp) const;
    QVector<float> vectorOf(int frame) const;

    // The closest first.
    QVector<Match> like(const QVector<float> &vector, int count, const QSet<int> &without = {}) const;

    // Images that differ the most from those of `known` and from each other: labelling
    // these teaches a model more than labelling neighbours in a video.
    QList<int> mostDifferent(int count, const QSet<int> &known) const;

    // `nameOf` gives the name an image is kept under, and `frameOf` the way back (-1 when
    // the image is gone). load() leaves the index empty when the file is of another model.
    bool save(const QString &path, const QString &model, const std::function<QString(int)> &nameOf) const;
    bool load(const QString &path, const QString &model, const std::function<int(const QString &)> &frameOf);

private:
    const float *row(int index) const { return m_values.data() + size_t(index) * size_t(m_length); }

    int m_length = 0;
    QList<int> m_frames;
    QHash<int, int> m_rowOf;
    QStringList m_stamps;
    std::vector<float> m_values;   // one row of m_length numbers per image
};

class ImageIndexWorker : public QObject
{
    Q_OBJECT
public slots:
    void configure(const ClipClassifier::Config &config);
    void look(quint64 requestId, int frame, const cv::Mat &image);
    void lookFile(quint64 requestId, int frame, const QString &path);
    void read(quint64 requestId, const QString &words);
    void release();

signals:
    void configured(bool ok, const QString &error);
    void looked(quint64 requestId, int frame, const QVector<float> &vector, const QString &error);
    void wordsRead(quint64 requestId, const QVector<float> &vector, const QString &error);

private:
    ClipClassifier m_clip;
};

// Answers "which images are like this one", "which show that" and "which should be
// labelled first". Looks at every image once and keeps what it saw in the app's cache
// folder, never beside the images.
class SimilarImages : public QObject
{
    Q_OBJECT
public:
    // CLIP looks at 224 pixels; a whole photograph would only be carried around.
    static QImage small(const QImage &image);

    struct Question
    {
        enum class Kind { LikeFrame, Words, MostDifferent };
        Kind kind = Kind::LikeFrame;
        int frame = -1;       // LikeFrame
        QString words;        // Words
        int count = 50;
    };

    explicit SimilarImages(Project *project, QObject *parent = nullptr);
    ~SimilarImages() override;

    bool isRunning() const { return m_running; }

    // An object on an image, to be looked at by itself. `name` is another one when the box
    // or its image has changed.
    struct Object
    {
        int frame = -1;
        QRectF box;
        QString name;
    };
    // Looks at these, at those that were not looked at before; finished() comes without
    // matches, and objectIndex() has them by their place in `objects`.
    bool lookAt(const QVector<Object> &objects, QString *error);
    const ImageIndex &objectIndex() const { return m_objectIndex; }
    // Of the images, for when a question was answered.
    const ImageIndex &index() const { return m_index; }

    // The frames that take part: every image, and one a second of a video.
    QList<int> frames() const;
    // How many of them were not looked at yet.
    int stillToLookAt();

    bool ask(const Question &question, QString *error);
    void cancel();
    // Another source was opened.
    void abort();
    // Takes the model out of the memory; the next question loads it again.
    void release();
    // How many images of the last run could not be read, in words; mostly empty.
    QString warning() const;

signals:
    void started(int imagesToLookAt);
    void progress(int done, int total);
    void finished(const QVector<ImageIndex::Match> &matches, const QString &error);

private:
    void ensureWorker();
    void ensureIndex();
    QString modelName() const;
    bool begin(QString *error);
    QString stampOf(int frame) const;
    QString cachePath() const;
    void sendNext();
    void onLooked(quint64 requestId, int frame, const QVector<float> &vector, const QString &error);
    void onWordsRead(quint64 requestId, const QVector<float> &vector, const QString &error);
    void answer();
    void stop(const QVector<ImageIndex::Match> &matches, const QString &error);
    void saveIndex();

    Project *m_project;
    PatientFrames *m_frames;
    QThread *m_thread = nullptr;
    ImageIndexWorker *m_worker = nullptr;
    QString m_loadedKey;
    QString m_model;          // the file the index was made with
    QString m_indexOf;        // the source that m_index is of

    ImageIndex m_index;
    Question m_question;
    QVector<Object> m_objects;     // what is looked at instead of whole images, if any
    ImageIndex m_objectIndex;
    QList<int> m_queue;            // frames, or places in m_objects
    int m_sent = 0;
    int m_done = 0;
    QList<quint64> m_inFlight;
    quint64 m_nextRequestId = 1;
    bool m_changed = false;   // there is something to save
    bool m_running = false;
    bool m_cancelled = false;
};

Q_DECLARE_METATYPE(QVector<ImageIndex::Match>)

#endif // IMAGEINDEX_H
