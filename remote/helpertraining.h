#ifndef HELPERTRAINING_H
#define HELPERTRAINING_H

#include "helper.h"

#include <QHash>
#include <QObject>
#include <QString>

class TrainRun;

// Trainings for windows on other computers. Each has a folder here with what it learns from
// and what it makes. It is a program of its own (see TrainRun), so it goes on whatever
// happens to the connection or to this helper; a new helper finds it again.
class HelperTraining : public QObject
{
    Q_OBJECT
public:
    explicit HelperTraining(RemoteHelper *helper);

    static QString folderOf(const QString &job);

private:
    void python(const HelperCallPtr &call);
    void prepare(const HelperCallPtr &call);
    void start(const HelperCallPtr &call);
    void makeEnvironment(const HelperCallPtr &call);
    void look(const HelperCallPtr &call);
    void get(const HelperCallPtr &call);
    void watch(const QString &job);
    // The word under which a window has begun it the last time.
    static QString begunFile(const QString &job);
    static QString begunAs(const QString &job);

    RemoteHelper *m_helper;
    QHash<QString, TrainRun *> m_runs;
};

#endif // HELPERTRAINING_H
