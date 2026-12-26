#ifndef REMOTECOMPUTER_H
#define REMOTECOMPUTER_H

#include <QList>
#include <QString>
#include <QStringList>
#include <QVector>

// Another computer of the user's own that does heavy work for this one: how it is reached,
// and what is known about it. No password and no key is ever kept, only where a key file is.
struct RemoteComputer
{
    QString id;                 // "computer-1"
    QString name;               // "Workstation"
    QString host;               // a name, an address, or an entry of ~/.ssh/config
    QString user;               // empty: what SSH takes by itself
    int port = 0;               // 0: the same
    QString keyFile;            // the same

    // Found out when it was looked at, or set up.
    QString system;             // "linux", "windows" or "mac"
    QString shell;              // what reads commands there: "sh", "cmd" or "powershell"
    QString program;            // PicAnnotate there; empty as long as it is not set up
    QString version;
    QString card;               // "NVIDIA GeForce RTX 5090, 32 GB"

    // Servers there that may be reached from here, besides the usual ones.
    QList<int> ports;

    // What it was called before: projects may know its folders by that (see RemoteDisk).
    QStringList formerNames;

    bool isValid() const { return !id.isEmpty() && !host.isEmpty(); }
    bool isSetUp() const { return !program.isEmpty(); }
    // "anna@workstation"
    QString address() const { return user.isEmpty() ? host : user + QLatin1Char('@') + host; }
};

namespace RemoteComputers {

QVector<RemoteComputer> all();
RemoteComputer byId(const QString &id);
void save(const RemoteComputer &computer);
RemoteComputer add(const RemoteComputer &computer);    // gives it an id
void remove(const QString &id);

// What is wrong with what was typed in, or nothing.
QString problem(const RemoteComputer &computer);

// The system's own ssh; empty when there is none.
QString sshProgram();
// Its arguments to run `command` there. It never asks anything: there is nobody who could
// answer in a window, and a password would have to go through this program.
QStringList sshArguments(const RemoteComputer &computer, const QString &command);
// A command line that the shell there takes for `program` with `arguments`.
QString commandLine(const RemoteComputer &computer, const QString &program, const QStringList &arguments);
QString quoted(const RemoteComputer &computer, const QString &text);
// Commands for PowerShell on Windows as one word without quotes or signs that a shell on the way,
// here or there, would read for itself.
QString encodedForWindows(const QString &text);

// A terminal window in which the user connects by hand: to see whether it is the right
// computer, the first time, and to enter a password. `allowKey` also puts the user's own
// key there, so that no password is needed again. False with `error` where none opens.
// `command`: what is run there instead, with a terminal of its own, so that it can ask for a
// password. It must have no double quotes.
bool openTerminal(const RemoteComputer &computer, bool allowKey, QString *error, const QString &command = {});
// The same as text, for those who rather type it themselves.
QString byHand(const RemoteComputer &computer, bool allowKey, const QString &command = {});
// The public key that would be used, or empty when there is none yet.
QString publicKeyFile(const RemoteComputer &computer);
// SSH wants the private key, but the public one lies beside it under nearly the same name and
// is easily taken for it: that of the pair which is meant.
QString privateKeyFile(const QString &path);

} // namespace RemoteComputers

#endif // REMOTECOMPUTER_H
