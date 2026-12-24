#ifndef HELPERWORK_H
#define HELPERWORK_H

#include "helper.h"

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QThreadPool>

#include <atomic>
#include <memory>

// Large work on images that lie on this computer, for a window on another one: measuring
// them for the quality check, and making the changed images of an export. The images stay;
// numbers and labels travel (see remotework.h).
class HelperWork : public QObject
{
    Q_OBJECT
public:
    explicit HelperWork(RemoteHelper *helper);
    ~HelperWork() override;

    static QString exportsFolder();

private:
    void prepareExport(const HelperCallPtr &call);

    RemoteHelper *m_helper;
    QThreadPool m_pool;
    QThreadPool m_long;                                               // one large thing after the other
    QHash<QString, std::shared_ptr<std::atomic_bool>> m_stops;        // by the number of the work
};

#endif // HELPERWORK_H
