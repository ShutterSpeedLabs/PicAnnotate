#ifndef HELPERMODELS_H
#define HELPERMODELS_H

#include "helper.h"

#include <QHash>
#include <QObject>
#include <QString>

#include <memory>

class ModelDownload;
class QThread;

// Runs models for windows on other computers, with the same classes that the window uses
// here. Each window's object, such as a detector or SAM with the image it is on, has one of
// the same kind in here under a number of its own.
//
// They all take turns on one thread: there is one graphics card. A click with SAM waits for
// the image that a long run is on, and not for the run.
class HelperModels : public QObject
{
    Q_OBJECT
public:
    explicit HelperModels(RemoteHelper *helper);
    ~HelperModels() override;

private:
    struct Held;

    void load(const HelperCallPtr &call);
    void run(const HelperCallPtr &call);
    // On the thread of the models.
    void loadThere(const HelperCallPtr &call, const QHash<QString, QString> &paths);
    void runThere(const HelperCallPtr &call);
    void fetch(const HelperCallPtr &call);
    void dropAll();

    RemoteHelper *m_helper;
    QHash<QString, ModelDownload *> m_downloads;
    QThread *m_thread;
    QObject *m_there;                                   // lives on it
    QHash<QString, std::shared_ptr<Held>> m_held;       // touched only on it
};

#endif // HELPERMODELS_H
