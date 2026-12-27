#ifndef MCPTOOLS_H
#define MCPTOOLS_H

#include "mcpserver.h"

#include "../core/annoshape.h"
#include "../io/datasetdetector.h"

#include <QHash>
#include <QSet>
#include <QObject>
#include <QStringList>

#include <functional>
#include <optional>
#include <memory>

class PicAnnotate;
class QThreadPool;

// Everything the window can do, as MCP tools. Works on the window's own
// project, undo history and controllers, so an agent's edits look and behave
// exactly like the user's: they appear at once and Undo takes them back.
//
// Frames are numbered from 1 and geometry is in image pixels, as the window
// shows them. Nothing here opens a dialog: a plain message the app shows while
// a tool runs is closed and passed to the agent instead.
class McpTools : public QObject
{
    Q_OBJECT
public:
    // `headless`: no one is watching, so any message box is closed.
    McpTools(PicAnnotate *window, McpServer *server, bool headless, QObject *parent = nullptr);
    ~McpTools() override;

    static QString instructions();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    enum Need {
        NeedNothing = 0,
        NeedSource = 1,   // something open, in a folder agents may use
        NeedIdle = 2,     // no job running and no dialog open
        NeedBoth = NeedSource | NeedIdle
    };
    using Handler = std::function<void(const QJsonObject &, const McpDone &)>;
    using Simple = std::function<McpResult(const QJsonObject &)>;

    void add(const QString &name, const QString &title, const QString &description,
             const QJsonObject &schema, int needs, bool readOnly, bool destructive,
             const Handler &handler);
    void add(const QString &name, const QString &title, const QString &description,
             const QJsonObject &schema, int needs, bool readOnly, bool destructive,
             const Simple &handler);

    void addProjectTools();
    void addFrameTools();
    void addClassTools();
    void addShapeTools();
    void addTrackTools();
    void addModelTools();
    void addCurateTools();   // wrong labels, similar images, outlines, following
    void addExploreTools();  // searching, statistics, quality, tags
    void addSoundTools();
    void addTextTools();
    void addScreenTools();   // labelling screens and better answers
    void addVersionTools();  // versions, history, merging
    void addScoreTools();    // how good a model is, other labels, look-alikes
    void addDraftTools();
    void addMediaTools();
    void addWindowTools();

    // ---- jobs: work that outlives one call ---------------------------------
    struct Job
    {
        int id = 0;
        QString kind;
        bool running = true;
        bool cancelled = false;
        int done = 0;
        int total = 0;
        QString message;
        QString error;
        QJsonObject result;
        std::function<void()> cancel;
        std::function<void()> cleanup;   // disconnects what the job listened to
        QVector<std::pair<int, std::function<void()>>> waiters;
    };
    std::shared_ptr<Job> startJob(const QString &kind, int total);
    void finishJob(const std::shared_ptr<Job> &job, const QJsonObject &result,
                   const QString &error = QString());
    // Answers when the job ends, or with its progress after `seconds`.
    void answerWhenDone(const std::shared_ptr<Job> &job, double seconds, const McpDone &done);
    QJsonObject jobJson(const Job &job) const;

    // ---- helpers -----------------------------------------------------------
    QString sourceProblem() const;
    // What the user is doing in the window that must end first; empty when nothing.
    QString windowProblem() const;
    // Changes when frame number `frame` shows another picture than before: images were added to the
    // folder, or the file was written anew.
    static QString keyOfImage(const Project &project, int frame);
    // Text that is being typed and answers that are ticked on a labelling screen go into the
    // project now: they are unsaved work too.
    void takeWhatIsTyped();
    int frameFrom(const QJsonObject &args, QString *error,
                  const QString &key = QStringLiteral("frame")) const;   // 0-based, -1 on error
    void showFrame(int frame);
    void afterSourceOpened(const QString &projectPath, const ProjectPredictions &predictions = {});
    QString shapeRef(const AnnoShape &shape) const;
    int findShape(int frame, const QString &ref) const;
    QJsonObject shapeJson(const AnnoShape &shape, int number) const;
    QJsonObject frameJson(int frame, bool withShapes) const;
    QJsonObject stateJson() const;
    QJsonObject classesJson() const;
    bool readShape(const QJsonObject &from, AnnoShape *shape, bool isNew, bool createClasses,
                   QString *error);
    QImage renderFrame(int frame, const QJsonObject &args, QJsonObject *info) const;
    void classesChanged();
    // Opens the dataset found in a folder, as a job: reading a large one takes a
    // minute. `choice` holds the tool's arguments.
    void openDataset(const DatasetDetector::Result &found, const QJsonObject &choice, const McpDone &done);
    static QJsonArray sourcesJson(const DatasetDetector::Result &found);
    // Refuses a shape outside the image and, when the user keeps shapes inside
    // it, clips one that sticks out.
    bool placeInImage(int frame, AnnoShape *shape, QString *error) const;
    // Who wrote a text, from the arguments that came with it (their names start
    // with `prefix`). An agent's text is a draft for the user to accept, unless
    // the agent says a person wrote or checked it. `before` is the origin of
    // the same text when it was there already, which rewriting does not change.
    TextOrigin originFrom(const QJsonObject &from, const QString &prefix,
                          const std::optional<TextOrigin> &before) const;

    PicAnnotate *w;
    McpServer *m_server;
    bool m_headless;
    int m_toolDepth = 0;
    QStringList m_notices;   // messages the app showed during this call or job
    QHash<int, std::shared_ptr<Job>> m_jobs;
    std::shared_ptr<Job> m_active;
    int m_nextJob = 1;
    QHash<int, QSet<QString>> m_lastFindings;   // of check_quality, for searching
    QString m_findingsOf;                       // the source they are of
    std::unique_ptr<QThreadPool> m_pool;   // one thread: SAM keeps one image ready
    struct SamState;
    std::shared_ptr<SamState> m_sam;
};

#endif // MCPTOOLS_H
