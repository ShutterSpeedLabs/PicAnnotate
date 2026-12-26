#ifndef VLMCHECK_H
#define VLMCHECK_H

#include "chatserver.h"

#include "../io/qualitycheck.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QVector>

#include <memory>
#include <optional>

class Project;

// Has a vision-language model look for what measuring cannot find: a wrong class, an object
// without a label, a caption that is not true. A small model can look at everything and a
// strong one only at what the first objects to or is not sure of. The second is not told
// what the first said.
namespace VlmCheck {

enum class Ask { Label, Missing, Image, Text, Own };

// A question of the user's own.
struct OwnQuestion
{
    QString question;                 // answered with yes or no
    bool yesIsFinding = true;
    bool ofObjects = false;           // asked about each object rather than each image
    int labelId = -1;                 // with ofObjects: only about this class; -1 for all

    QJsonObject toJson() const;
    static OwnQuestion fromJson(const QJsonObject &obj);
};

struct Options
{
    bool labels = true;
    bool missing = false;
    bool images = false;
    bool texts = false;
    QVector<OwnQuestion> own;
    QString about;                    // what the user says the images are, in their words
    int leastSide = 0;                // objects smaller than this are not asked about

    bool isEmpty() const { return !labels && !missing && !images && !texts && own.isEmpty(); }
    static Options saved();
    void save() const;
};

// One thing to be judged.
struct Target
{
    Ask ask = Ask::Image;
    int frame = -1;
    QString shape;                    // Label, Own of an object
    int index = -1;                   // Text: which; Own: which question
};

enum class Verdict { Right, Wrong, Unsure };

struct Opinion
{
    Verdict verdict = Verdict::Unsure;
    QString why;
    QString seen;                     // Label: the class it is instead; Missing: which classes
    bool loose = false;               // Label: the class is right and the box is not
    QJsonObject toJson() const;
    static Opinion fromJson(const QJsonObject &obj);
};

QVector<Target> targetsOn(const Project &project, int frame, const Options &options);

// ---- questions and answers, apart from the network, for tests ---------------------------
ChatServer::Request request(const Project &project, const QImage &image, const Target &target, const Options &options);
// Nothing when the answer cannot be understood.
std::optional<Opinion> read(const Project &project, const QString &answer, const Target &target, const Options &options);

// What came of a target: the opinions of the first and, if it was asked, the second model.
struct Judged
{
    Target target;
    std::optional<Opinion> first;
    std::optional<Opinion> second;
};
// In the form of the other checks, what both object to first.
QVector<QualityCheck::Finding> findings(const Project &project, const QVector<Judged> &judged, const Options &options,
                                        const QString &firstName, const QString &secondName);

} // namespace VlmCheck

class VlmCheckRun : public QObject
{
    Q_OBJECT
public:
    explicit VlmCheckRun(Project *project, QObject *parent = nullptr);
    ~VlmCheckRun() override;

    struct Setup
    {
        VlmCheck::Options options;
        ChatServer::Settings first;
        std::optional<ChatServer::Settings> second;
    };
    struct Summary
    {
        int images = 0;
        int asked = 0;                // questions, both models together
        int remembered = 0;           // answered from an earlier run
        int failed = 0;
        double seconds = 0.0;
        int targets = 0;
        int doubted = 0;              // went on to the second model
        QString problem;              // of the first that failed
        QString error;                // why it ended early
        bool stopped = false;
    };

    bool start(const QList<int> &frames, const Setup &setup, QString *error);
    // What was judged by then is reported.
    void stop();
    void abort();
    bool isRunning() const { return m_running; }
    const Summary &summary() const { return m_summary; }
    const QVector<QualityCheck::Finding> &findings() const { return m_findings; }
    // How many questions there would be about these images.
    static int questionsFor(const Project &project, const QList<int> &frames, const VlmCheck::Options &options);

signals:
    // `second`: the strong model is at work.
    void progress(int done, int total, bool second);
    void finished();

private:
    struct Work;
    void next();
    void ask(const std::shared_ptr<Work> &work);
    void take(const std::shared_ptr<Work> &work, const std::optional<VlmCheck::Opinion> &opinion);
    void secondRound();
    void end();
    QString keyOf(const VlmCheck::Target &target, const QString &model) const;
    void loadMemory();
    void remember(const QString &key, const VlmCheck::Opinion &opinion);

    Project *m_project;
    ChatServer *m_server;
    Setup m_setup;
    QVector<VlmCheck::Judged> m_judged;
    QVector<int> m_queue;             // into m_judged
    int m_next = 0;
    int m_done = 0;
    int m_failuresInARow = 0;
    int m_unreadInARow = 0;           // answers that could not be read, also not at the second try
    bool m_second = false;
    bool m_running = false;
    quint64 m_run = 0;
    QList<std::shared_ptr<Work>> m_working;
    int m_imageOf = -1;
    QImage m_image;
    QHash<QString, VlmCheck::Opinion> m_memory;
    QString m_memoryPath;
    QElapsedTimer m_clock;
    Summary m_summary;
    QVector<QualityCheck::Finding> m_findings;
};

#endif // VLMCHECK_H
