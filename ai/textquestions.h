#ifndef TEXTQUESTIONS_H
#define TEXTQUESTIONS_H

#include "chatserver.h"

#include "../core/textproject.h"

#include <QList>
#include <QObject>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>

// Has a language model suggest questions with answers about texts.
namespace TextQuestions {

// A long text in parts that a model can read at once, cut between paragraphs or sentences.
QStringList passages(const QString &text, int most = 6000);

struct Wanted
{
    int questions = 5;
    QString language = QStringLiteral("en");
    QString about;                 // what the user says about the texts
    QStringList asked;             // questions that are there already
};
ChatServer::Request request(const QString &passage, const Wanted &wanted);
// The pairs in an answer, as drafts by `model`. What is empty, in another language or there
// already is left out; `problem` says so, or that nothing could be read.
QVector<TextPair> read(const QString &answer, const Wanted &wanted, const QString &model, QString *problem);

} // namespace TextQuestions

// Works through texts, several at once.
class TextQuestionRun : public QObject
{
    Q_OBJECT
public:
    struct Options
    {
        int questions = 5;         // for each text; long ones get more, by their length
        QStringList languages{QStringLiteral("en")};
        QString about;
        bool onlyMissing = true;   // leave alone texts that have questions
    };
    struct Summary
    {
        int texts = 0;
        int pairs = 0;
        int failed = 0;
        QStringList problems;      // the first few
        QString error;             // why it ended early
        bool stopped = false;
    };

    explicit TextQuestionRun(QObject *parent = nullptr);

    // `give` is called with what was suggested for a text; the project itself is not changed.
    bool start(const TextProject &project, const QList<int> &files, const Options &options, const ChatServer::Settings &server, QString *error);
    void stop();
    bool isRunning() const { return m_running; }
    const Summary &summary() const { return m_summary; }
    int total() const { return m_total; }

signals:
    void suggested(int file, const QVector<TextPair> &pairs);
    void progress(int done, int total);
    void finished();

private:
    struct Work;
    void next();
    void ask(const std::shared_ptr<Work> &work);
    void end();

    ChatServer *m_server;
    ChatServer::Settings m_settings;
    Options m_options;
    QList<std::shared_ptr<Work>> m_queue;
    int m_working = 0;
    int m_total = 0;
    int m_failuresInARow = 0;
    bool m_running = false;
    quint64 m_run = 0;             // answers to an earlier run are ignored
    Summary m_summary;
};

#endif // TEXTQUESTIONS_H
