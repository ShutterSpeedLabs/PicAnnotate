#ifndef REMOTEDISK_H
#define REMOTEDISK_H

#include "remotelink.h"

#include <QByteArray>
#include <QDateTime>
#include <QImage>
#include <QRectF>
#include <QSaveFile>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <optional>

// The folders and files of the user's other computers, as if they were here.
//
// Their paths begin with the name of the computer: "workstation:/home/anna/images". After
// install() every class of Qt that takes a path takes such a one too, so that a dataset, an
// export or a project can lie there without the code that reads it knowing of it.
//
// A file is fetched as a whole when it is opened, and kept here for the next time as long as
// it does not change there; what is written goes there when it is closed. All of this blocks,
// so long work belongs on a thread. On the window's own thread nothing waits for a connection
// that is not there: it fails at once.
namespace RemoteDisk {

// Once, before the first path of another computer is used.
void install();

bool isRemote(const QString &path);
QString computerOf(const QString &path);                         // its id; empty for a path of this one
QString nativeOf(const QString &path);                           // "/home/anna/images", as it is called there
QString pathFor(const QString &computerId, const QString &native);
bool sameComputer(const QString &one, const QString &other);     // both on the same other one
// For people: with the separators of the system that it is on.
QString shown(const QString &path);
// The part before the colon. `computers` as of now is looked up anew after they changed.
QString prefixOf(const RemoteComputer &computer);
void forgetComputers();

struct Entry
{
    QString name;
    bool folder = false;
    qint64 size = 0;
    qint64 modified = 0;            // milliseconds since 1970
    bool readable = false, writable = false, link = false, hidden = false;
};

struct Place { QString kind, path, name; double freeGb = -1.0; };

// What is in a folder; remembered for some seconds, as hundreds of files are mostly asked
// about one after the other.
std::optional<QVector<Entry>> list(const QString &folder, QString *error, bool afresh = false);
std::optional<Entry> stat(const QString &path, QString *error = nullptr);
QVector<Place> places(const QString &computerId, QString *error);
// Whether a name that another computer has sent stays inside of the folder it is put into, `here`
// on this computer: somebody may have broken into that one.
bool isInside(const QString &name, bool here);
// Where it really leads, links there followed; empty when that cannot be told.
QString real(const QString &path);
bool makeFolder(const QString &path, bool parents, QString *error);
bool rename(const QString &from, const QString &to, QString *error, bool over = false);
// Into the bin there, or for good. `error` begins with "bin:" when there is no bin.
bool remove(const QString &path, bool bin, bool withContent, QString *error);
void forget(const QString &path);    // what is remembered of it, and of the folder it is in

// While one of these lives, its thread does not wait for a connection that is not there, as the
// window's own never does: for what is only read ahead, or tried again soon anyway.
class NoPatience
{
public:
    NoPatience();
    ~NoPatience();
    NoPatience(const NoPatience &) = delete;
    NoPatience &operator=(const NoPatience &) = delete;
    // Something was not there because of the connection: it may be later.
    bool lineFailed() const { return m_failed; }

    bool m_failed = false;

private:
    NoPatience *m_before;
};

// The file as one of this computer; empty when it could not be fetched. `progress` gets the
// bytes that are here; false ends it.
QString fetch(const QString &path, QString *error, const std::function<bool(qint64 done)> &progress = {});
bool isKept(const QString &path);    // whether it is here already
// The first `most` bytes of it, without fetching the rest.
QByteArray beginning(const QString &path, qint64 most);
// A local file to the path there, in place of the one that is there.
bool upload(const QString &local, const QString &path, QString *error);
bool setModified(const QString &path, qint64 when);

// Small pictures and sizes are made there: nothing but these travels.
QImage thumbnail(const QString &path, const QSize &size, const QRectF &part = {});
QSize imageSize(const QString &path);
// For whoever needs the sizes of just these: asked for together, so that imageSize() has them.
// False when `progress` stopped it.
bool learnSizes(const QStringList &paths, const std::function<bool(int done, int total)> &progress = {});

// Many small files of one folder with one question, for label files. `texts` has one for each
// name, nothing for those that have to be read by themselves. False when the helper there is too
// old to know this, or did not answer: then all of them do.
bool readTogether(const QString &folder, const QStringList &names, QVector<std::optional<QByteArray>> *texts);

// Files and folders between any two places. `progress` gets a text and a share from 0 to 1;
// false ends it. What is there already is asked about with `over`: true to replace it.
using Progress = std::function<bool(const QString &text, double share)>;
bool copyFile(const QString &from, const QString &to, bool over, QString *error);
bool copyInto(const QStringList &from, const QString &folder, const std::function<bool(const QString &name)> &over, const Progress &progress, QString *error);

// Where files are kept here, how much they take at most, and deleting the oldest.
QString keptFolder();
extern qint64 s_mostKept;
void tidyKept();

} // namespace RemoteDisk

// QSaveFile for every path: whole or not at all, also on another computer.
class SaveFile : public QSaveFile
{
    Q_OBJECT
public:
    explicit SaveFile(const QString &path, QObject *parent = nullptr);
    ~SaveFile() override;

    QString fileName() const { return m_path; }
    bool commit();
    QString errorString() const { return m_problem.isEmpty() ? QSaveFile::errorString() : m_problem; }

private:
    QString m_path;
    QString m_here;        // where it is written before it goes there
    QString m_problem;
};

#endif // REMOTEDISK_H
