#ifndef HELPERDISK_H
#define HELPERDISK_H

#include "helper.h"

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QThreadPool>

// The folders and files of this computer for a window on another one (see RemoteDisk): to
// look into them, to read and write, to copy, rename and delete. It can do what the account
// that it runs under can do, and no more.
class HelperDisk : public QObject
{
    Q_OBJECT
public:
    explicit HelperDisk(RemoteHelper *helper);
    // What is never deleted from another computer: the topmost folders, disks and the home
    // folder, and for good also what lies directly under the topmost. Deletes nothing itself.
    static bool isProtected(const QString &path, bool bin);
    // Whether two names that differ in the case of their letters at most are one file: they are
    // where the system does not tell them apart, and two files on Linux.
    static bool isSame(const QString &one, const QString &other);
    // A file, or a folder with everything in it. Of links only the link goes, never what it
    // leads to: QDir::removeRecursively() goes through the junctions of Windows.
    static bool removeAll(const QString &path);
    ~HelperDisk() override;

private:
    // Answered on threads of its own: a disk that sleeps must not hold up the models.
    void handle(const char *op, void (*work)(const HelperCallPtr &));

    RemoteHelper *m_helper;
    QThreadPool m_pool;
};

#endif // HELPERDISK_H
