#ifndef ANSWERRUN_H
#define ANSWERRUN_H

#include "../core/screens.h"
#include "chatserver.h"

#include <QList>
#include <QObject>
#include <QPointer>

class Project;

// Asks two or more models the same questions about images, for somebody to choose the better
// answer. The same model may be asked twice, at another temperature.
class AnswerRun : public QObject
{
    Q_OBJECT
public:
    struct Setup
    {
        QVector<ChatServer::Settings> models;
        QStringList prompts;                 // each about every image
        QString about;                       // what the images show
    };
    explicit AnswerRun(Project *project, QObject *parent = nullptr);
    ~AnswerRun() override;

    bool start(const QList<int> &frames, const Setup &setup, QString *error);
    void stop();
    bool isRunning() const { return m_running; }
    int total() const { return m_total; }
    // Those that all models have answered.
    const QVector<Comparison> &comparisons() const { return m_done; }
    const QString &error() const { return m_error; }

signals:
    void progress(int done, int total);
    void finished();

private:
    void next();
    void end();

    struct Work
    {
        Comparison comparison;
        int frame;
        int model = 0;
    };
    Project *m_project;
    ChatServer *m_server;
    Setup m_setup;
    QList<Work> m_queue;
    QVector<Comparison> m_done;
    QPointer<ChatCall> m_call;
    QString m_error;
    int m_total = 0;
    int m_asked = 0;
    int m_failed = 0;
    quint64 m_run = 0;
    bool m_running = false;
};

#endif // ANSWERRUN_H
