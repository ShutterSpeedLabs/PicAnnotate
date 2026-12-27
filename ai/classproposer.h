#ifndef CLASSPROPOSER_H
#define CLASSPROPOSER_H

#include "chatserver.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QStringList>
#include <QVector>

class Project;

// Has a model that sees look at some images and say what could be labelled on them, for the user
// to choose from: kinds of objects, and what can be said of an image as a whole.
class ClassProposer : public QObject
{
    Q_OBJECT
public:
    struct Class
    {
        QString name;
        int images = 0;            // on how many of those looked at
    };
    struct Proposal
    {
        QVector<Class> objects;    // the most frequent first
        QVector<Class> scenes;     // "night", "rain"
        int images = 0;
        QStringList problems;
        QString error;             // nothing came of it
    };

    ClassProposer(Project *project, QObject *parent = nullptr);

    // Images from all over the project, the same ones each time.
    static QList<int> someFrames(const Project &project, int count);

    bool start(const ChatServer::Settings &server, const QString &about, int images, QString *error);
    void stop();
    bool isRunning() const { return m_running; }

    // ---- apart from the network, to test ----
    static ChatServer::Request request(const QImage &image, const QString &about);
    // What an answer names: objects, scenes. False when it could not be read.
    static bool read(const QString &answer, QStringList *objects, QStringList *scenes);
    // Counted, with "cars" and "car" as one; without what is on one image alone, when there are many.
    static QVector<Class> counted(const QVector<QStringList> &perImage);
    // "Cars" -> "car", for English words.
    static QString singular(const QString &name);

signals:
    void progress(int done, int total);
    void finished(const ClassProposer::Proposal &proposal);

private:
    void next();
    void end(const QString &error);

    Project *m_project;
    ChatServer *m_server;
    ChatServer::Settings m_settings;
    QString m_about;
    QList<int> m_queue;
    QVector<QStringList> m_objects, m_scenes;
    QStringList m_problems;
    int m_working = 0;
    int m_total = 0;
    int m_done = 0;
    int m_failures = 0;
    bool m_running = false;
    quint64 m_run = 0;
};

#endif // CLASSPROPOSER_H
