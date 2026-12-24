#ifndef REMOTESETUP_H
#define REMOTESETUP_H

#include "remotecomputer.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>

class QProcess;

// Brings PicAnnotate onto another computer through SSH, keeps it at this version, and takes
// it away again. It goes into the folder ~/picannotate/helper-app there; nothing needs an
// administrator. One that is installed there already is used as it is when it fits.
//
// Every function blocks, so none is for a window's thread.
namespace RemoteSetup {

// `text`: what is done now; `share`: how much of it, 0 to 1, or below 0 when that cannot be
// told. False ends it.
using Progress = std::function<bool(const QString &text, double share)>;

struct Said
{
    int code = -1;              // of the program there; 255 when SSH itself failed
    QByteArray out;
    QByteArray error;
    bool ok() const { return code == 0; }
};

// Runs a command there, and gives it `input`.
Said run(const RemoteComputer &computer, const QString &command, const QByteArray &input = {}, int timeoutMs = 60000);

// Which system it is, what reads commands there, and whether there is a PicAnnotate that
// fits: fills system, shell, program, version and card. False when it cannot be reached;
// `code` as in RemoteLink::explain().
bool look(RemoteComputer *computer, QString *error, QString *code);

// This program as a folder that runs on another computer of the same kind; empty with `why`
// when it is none, such as a program that was just built.
QString ownFolder(QString *why);
// Which file a computer needs that is of another kind: "PicAnnotate-0.1.0-x86_64.AppImage".
QString packageName(const QString &system);
// Its address, size and fingerprint in the published version, as {"url", "size", "sha256"}.
// Empty with `error` when there is none (yet).
QJsonObject published(const QString &system, QString *error);
bool download(const QJsonObject &file, const QString &to, const Progress &progress, QString *error);

// Sends it there and unpacks it: `package` is ownFolder() or an installer. Sets program and
// version. A helper that is at work there is ended first, unless it trains something.
bool install(RemoteComputer *computer, const QString &package, const Progress &progress, QString *error);
// Takes everything away that was sent. `models`: also the models and the Python that were
// downloaded there.
bool uninstall(RemoteComputer *computer, bool models, QString *error);
// Fetches there what an NVIDIA card needs (see CudaSetup), about 2 GB.
bool getCuda(const RemoteComputer &computer, const Progress &progress, QString *error);

// What --version says there, taken apart. `helper` is the protocol, 0 for one that cannot
// be a helper.
struct Version
{
    QString version, card;
    int helper = 0;
};
Version read(const QString &said);

// For tests: starts a shell here instead of one there.
extern std::function<void(QProcess *process, const RemoteComputer &computer, const QString &command)> s_instead;

} // namespace RemoteSetup

#endif // REMOTESETUP_H
