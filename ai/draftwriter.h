#ifndef DRAFTWRITER_H
#define DRAFTWRITER_H

#include "chatserver.h"
#include "textreader.h"

#include "../core/imagetext.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QThreadPool>

#include <memory>

class AnnotationController;
class Project;

// Writes captions, questions, the text in images and phrases for shapes as drafts:
// with a vision-language model on a server of the user's own, and the text also with
// the built-in reader. Works through the images in the background, several at once,
// while the user goes on labelling.
//
// What it writes stays marked as not reviewed, and so out of training sets, until a
// person accepts or edits it. Each image is one undo step.
class DraftWriter : public QObject
{
    Q_OBJECT
public:
    enum class Words { None, Reader, Model };   // who reads the text in the images

    struct Options
    {
        bool captions = true;
        int questions = 3;             // for each image; 0 for none
        bool phrases = false;          // for shapes that have no text yet
        Words words = Words::None;
        bool wordShapes = false;       // Reader only: also a shape around each line, with its words
        int wordClass = -1;            // the class of those shapes
        QStringList languages{QStringLiteral("en")};
        QString about;                 // what the user says about the images
        bool useLabels = true;         // tell the model what a person has labelled
        bool onlyMissing = true;       // leave alone what an image has already

        bool needsServer() const { return captions || questions > 0 || phrases || words == Words::Model; }
        bool isEmpty() const { return !needsServer() && words == Words::None; }
    };

    struct Summary
    {
        int frames = 0;                // looked at
        int texts = 0;                 // drafts written about images
        int phrases = 0;
        int shapes = 0;
        int failed = 0;                // images where something went wrong
        QStringList problems;          // the first few, as "image 12: ..."
        QString error;                 // why the run ended early; empty when it did not
        bool stopped = false;          // by the user
    };

    // What one image is given, before it goes into the project.
    struct Draft
    {
        QSize imageSize;
        QVector<ImageText> texts;
        QVector<QPair<QString, ShapeText>> phrases;   // shape id, text
        QVector<TextReader::Line> lines;              // to become shapes
        QStringList problems;
        QString error;                                // nothing could be asked
        bool isEmpty() const { return texts.isEmpty() && phrases.isEmpty() && lines.isEmpty(); }
    };

    DraftWriter(Project *project, AnnotationController *annotations, QObject *parent = nullptr);
    ~DraftWriter() override;

    // False with a reason when it cannot start.
    bool start(const QList<int> &frames, const Options &options, const ChatServer::Settings &server, QString *error);
    // Ends now. Images that are being worked on are left as they were.
    void stop();
    bool isRunning() const { return m_running; }

    // While one of these exists nothing is read from the project or written to it: an
    // export reads it on another thread. Answers that arrive meanwhile are kept.
    class Hold
    {
    public:
        explicit Hold(DraftWriter *writer) : m_writer(writer) { ++m_writer->m_holds; }
        ~Hold() { if (m_writer && --m_writer->m_holds == 0) m_writer->goOn(); }
        Hold(const Hold &) = delete;
        Hold &operator=(const Hold &) = delete;
    private:
        QPointer<DraftWriter> m_writer;
    };
    int done() const { return m_summary.frames; }
    int total() const { return m_total; }
    double secondsLeft() const;        // -1 while there is nothing to tell from
    const Summary &summary() const { return m_summary; }
    // Takes the reader out of the memory, after the image it is on; it is loaded again when needed.
    void release();

    // Whether the built-in reader can be used, and why not.
    static bool readerReady(QString *reason = nullptr);

    // Puts `draft` into the project as one undo step. Returns what was added.
    static Summary apply(Project *project, AnnotationController *annotations, int frame, const Draft &draft,
                         int wordClass);

    // ---- what is still to be reviewed ----------------------------------------
    static int draftsOn(const Project &project, int frame);
    // Of image `frame`, or of all with -1, as one undo step. Returns how many.
    static int acceptDrafts(Project *project, AnnotationController *annotations, int frame);
    static int discardDrafts(Project *project, AnnotationController *annotations, int frame);

signals:
    void progress(int done, int total);
    void drafted(int frame);
    void finished();

private:
    struct Work;                       // one image that is being worked on
    void next();
    void step(const std::shared_ptr<Work> &work);
    void ask(const std::shared_ptr<Work> &work, const ChatServer::Request &request,
             const std::function<void(const QString &)> &use);
    void readWithReader(const std::shared_ptr<Work> &work);
    void finishFrame(const std::shared_ptr<Work> &work);
    void end();
    void goOn();

    Project *m_project;
    AnnotationController *m_annotations;
    ChatServer *m_server;
    ChatServer::Settings m_settings;
    Options m_options;

    QList<int> m_queue;
    QList<std::shared_ptr<Work>> m_working;
    QList<std::shared_ptr<Work>> m_finished;   // during a Hold
    int m_holds = 0;
    int m_total = 0;
    int m_failuresInARow = 0;
    bool m_running = false;
    quint64 m_run = 0;                 // answers that belong to an earlier run are ignored
    QElapsedTimer m_clock;
    Summary m_summary;

    // The reader has a thread of its own; only that thread touches it.
    std::unique_ptr<QThreadPool> m_readerThread;
    std::shared_ptr<TextReader> m_reader;
    QString m_readerKey;
};

#endif // DRAFTWRITER_H
