#include "remotecomputer.h"

#include "remotedisk.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>

namespace {

const QString kGroup = QStringLiteral("remote/computers");

QString tr(const char *text)
{
    return QCoreApplication::translate("RemoteComputers", text);
}

#ifndef Q_OS_WIN
QString forShell(const QString &text)
{
    QString safe = text;
    return QLatin1Char('\'') + safe.replace(QLatin1Char('\''), QLatin1String("'\\''")) + QLatin1Char('\'');
}
#endif

} // namespace

QVector<RemoteComputer> RemoteComputers::all()
{
    QVector<RemoteComputer> list;
    QSettings settings;
    settings.beginGroup(kGroup);
    for (const QString &id : settings.childGroups()) {
        settings.beginGroup(id);
        RemoteComputer one;
        one.id = id;
        one.name = settings.value(QStringLiteral("name")).toString();
        one.host = settings.value(QStringLiteral("host")).toString();
        one.user = settings.value(QStringLiteral("user")).toString();
        one.port = settings.value(QStringLiteral("port")).toInt();
        one.keyFile = privateKeyFile(settings.value(QStringLiteral("keyFile")).toString());
        one.system = settings.value(QStringLiteral("system")).toString();
        one.shell = settings.value(QStringLiteral("shell")).toString();
        one.program = settings.value(QStringLiteral("program")).toString();
        one.version = settings.value(QStringLiteral("version")).toString();
        one.card = settings.value(QStringLiteral("card")).toString();
        one.formerNames = settings.value(QStringLiteral("formerNames")).toStringList();
        for (const QString &port : settings.value(QStringLiteral("ports")).toStringList())
            one.ports << port.toInt();
        settings.endGroup();
        if (one.isValid())
            list.append(one);
    }
    return list;
}

RemoteComputer RemoteComputers::byId(const QString &id)
{
    for (const RemoteComputer &one : all()) {
        if (one.id == id)
            return one;
    }
    return RemoteComputer();
}

void RemoteComputers::save(const RemoteComputer &computer)
{
    if (!computer.isValid())
        return;
    QStringList former = computer.formerNames;
    if (const RemoteComputer before = byId(computer.id); before.isValid() && RemoteDisk::prefixOf(before) != RemoteDisk::prefixOf(computer))
        former << RemoteDisk::prefixOf(before);
    former.removeDuplicates();
    QSettings settings;
    settings.beginGroup(kGroup);
    settings.beginGroup(computer.id);
    settings.setValue(QStringLiteral("formerNames"), former);
    settings.setValue(QStringLiteral("name"), computer.name);
    settings.setValue(QStringLiteral("host"), computer.host);
    settings.setValue(QStringLiteral("user"), computer.user);
    settings.setValue(QStringLiteral("port"), computer.port);
    settings.setValue(QStringLiteral("keyFile"), computer.keyFile);
    settings.setValue(QStringLiteral("system"), computer.system);
    settings.setValue(QStringLiteral("shell"), computer.shell);
    settings.setValue(QStringLiteral("program"), computer.program);
    settings.setValue(QStringLiteral("version"), computer.version);
    settings.setValue(QStringLiteral("card"), computer.card);
    QStringList ports;
    for (int port : computer.ports)
        ports << QString::number(port);
    settings.setValue(QStringLiteral("ports"), ports);
    settings.sync();
    RemoteDisk::forgetComputers();
}

RemoteComputer RemoteComputers::add(const RemoteComputer &computer)
{
    RemoteComputer one = computer;
    int number = 1;
    while (byId(QStringLiteral("computer-%1").arg(number)).isValid())
        ++number;
    one.id = QStringLiteral("computer-%1").arg(number);
    if (one.name.trimmed().isEmpty())
        one.name = one.host;
    save(one);
    return one;
}

void RemoteComputers::remove(const QString &id)
{
    if (id.isEmpty())
        return;
    QSettings settings;
    settings.beginGroup(kGroup);
    settings.remove(id);
    settings.sync();
    RemoteDisk::forgetComputers();
}

QString RemoteComputers::problem(const RemoteComputer &computer)
{
    // A name that begins with a dash would be an option for ssh, and some of its options
    // run programs.
    static const QRegularExpression host(QStringLiteral("^[A-Za-z0-9_\\[][A-Za-z0-9_.:%\\[\\]-]*$"));
    static const QRegularExpression user(QStringLiteral("^[^-\\s@\"'`$;&|<>][^@\"'`$;&|<>\\r\\n]*$"));
    if (computer.host.isEmpty())
        return tr("Enter the name or address of the computer, for example workstation or 192.168.1.20.");
    if (!host.match(computer.host).hasMatch())
        return tr("\"%1\" is not the name or address of a computer.").arg(computer.host);
    if (!computer.user.isEmpty() && !user.match(computer.user).hasMatch())
        return tr("\"%1\" is not a user name.").arg(computer.user);
    if (computer.port < 0 || computer.port > 65535)
        return tr("The port is a number up to 65535. Usually it is 22.");
    if (!computer.keyFile.isEmpty() && !QFileInfo::exists(computer.keyFile))
        return tr("There is no key file at %1.").arg(QDir::toNativeSeparators(computer.keyFile));
    if (computer.keyFile.endsWith(QLatin1String(".pub"), Qt::CaseInsensitive))
        return tr("%1 is the public half of a key, and the private one does not lie beside it. SSH needs the private one.").arg(QDir::toNativeSeparators(computer.keyFile));
    return QString();
}

QString RemoteComputers::sshProgram()
{
#ifdef Q_OS_WIN
    // The one of Windows first: one of Git's finds the keys, but not Windows' key agent.
    const QString own = QDir(qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows"))).filePath(QStringLiteral("System32/OpenSSH/ssh.exe"));
    if (QFileInfo::exists(own))
        return own;
#endif
    return QStandardPaths::findExecutable(QStringLiteral("ssh"));
}

QStringList RemoteComputers::sshArguments(const RemoteComputer &computer, const QString &command)
{
    QStringList arguments{QStringLiteral("-T"),
                          QStringLiteral("-o"), QStringLiteral("BatchMode=yes"),
                          QStringLiteral("-o"), QStringLiteral("ConnectTimeout=12"),
                          // A connection that has died is noticed within a minute.
                          QStringLiteral("-o"), QStringLiteral("ServerAliveInterval=15"),
                          QStringLiteral("-o"), QStringLiteral("ServerAliveCountMax=3"),
                          QStringLiteral("-o"), QStringLiteral("ForwardAgent=no"),
                          QStringLiteral("-o"), QStringLiteral("ForwardX11=no")};
    if (computer.port > 0)
        arguments << QStringLiteral("-p") << QString::number(computer.port);
    if (!computer.keyFile.isEmpty())
        arguments << QStringLiteral("-i") << QDir::toNativeSeparators(computer.keyFile);
    arguments << QStringLiteral("--") << computer.address();
    if (!command.isEmpty())
        arguments << command;
    return arguments;
}

QString RemoteComputers::quoted(const RemoteComputer &computer, const QString &text)
{
    QString safe = text;
    if (computer.system == QLatin1String("windows")) {
        if (computer.shell == QLatin1String("powershell"))
            return QLatin1Char('\'') + safe.replace(QLatin1Char('\''), QLatin1String("''")) + QLatin1Char('\'');
        // No path on Windows has one of these.
        return QLatin1Char('"') + safe.remove(QLatin1Char('"')).remove(QLatin1Char('%')) + QLatin1Char('"');
    }
    return QLatin1Char('\'') + safe.replace(QLatin1Char('\''), QLatin1String("'\\''")) + QLatin1Char('\'');
}

QString RemoteComputers::commandLine(const RemoteComputer &computer, const QString &program, const QStringList &arguments)
{
    // PowerShell takes a text in quotes for a text and not for a program.
    QString line = computer.shell == QLatin1String("powershell") ? QStringLiteral("& ") : QString();
    line += quoted(computer, program);
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9_./=-]+$"));
    for (const QString &argument : arguments)
        line += QLatin1Char(' ') + (plain.match(argument).hasMatch() ? argument : quoted(computer, argument));
    return line;
}

QString RemoteComputers::encodedForWindows(const QString &text)
{
    const QByteArray wide(reinterpret_cast<const char *>(text.utf16()), text.size() * 2);
    return QStringLiteral("powershell -NoProfile -NonInteractive -EncodedCommand ") + QString::fromLatin1(wide.toBase64());
}

QString RemoteComputers::privateKeyFile(const QString &path)
{
    const QString other = path.endsWith(QLatin1String(".pub"), Qt::CaseInsensitive) ? path.chopped(4) : QString();
    return !other.isEmpty() && QFileInfo::exists(other) ? other : path;
}

QString RemoteComputers::publicKeyFile(const RemoteComputer &computer)
{
    if (!computer.keyFile.isEmpty())
        return QFileInfo::exists(computer.keyFile + QStringLiteral(".pub")) ? computer.keyFile + QStringLiteral(".pub") : QString();
    // The names that ssh tries by itself.
    for (const char *name : {"id_ed25519", "id_ecdsa", "id_rsa"}) {
        const QString path = QDir::homePath() + QStringLiteral("/.ssh/") + QLatin1String(name) + QStringLiteral(".pub");
        if (QFileInfo::exists(path))
            return path;
    }
    return QString();
}

QString RemoteComputers::byHand(const RemoteComputer &computer, bool allowKey, const QString &command)
{
    QString ssh = QStringLiteral("ssh");
    if (computer.port > 0)
        ssh += QStringLiteral(" -p %1").arg(computer.port);
    if (!computer.keyFile.isEmpty())
        ssh += QStringLiteral(" -i \"%1\"").arg(QDir::toNativeSeparators(computer.keyFile));
    // The name of a user on Windows may have a space.
    ssh += computer.address().contains(QLatin1Char(' ')) ? QStringLiteral(" \"%1\"").arg(computer.address()) : QLatin1Char(' ') + computer.address();
    // With a terminal there as well (-t): what runs there may ask for a password.
    if (!command.isEmpty()) {
        ssh.insert(3, QStringLiteral(" -t"));
#ifdef Q_OS_WIN
        return ssh + QStringLiteral(" \"%1\"").arg(command);
#else
        return ssh + QLatin1Char(' ') + forShell(command);
#endif
    }
    if (!allowKey)
        return ssh + QStringLiteral(" exit");
    const QString key = publicKeyFile(computer);
    const QString file = key.isEmpty() ? QDir::homePath() + QStringLiteral("/.ssh/id_ed25519.pub") : key;
    // Windows keeps the keys of administrators in one file for all of them. The groups go by their
    // numbers: their names are in the language of that computer.
    const QString there = computer.system == QLatin1String("windows")
        ? encodedForWindows(QStringLiteral("$ErrorActionPreference='Stop'; $k=[Console]::In.ReadToEnd().Trim(); "
                                           "$a=([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator); "
                                           "if($a){$f=$env:ProgramData+'\\ssh\\administrators_authorized_keys'}else{$f=$HOME+'\\.ssh\\authorized_keys'}; "
                                           "New-Item -ItemType Directory -Force (Split-Path $f) | Out-Null; Add-Content -Encoding ascii $f $k; "
                                           "if($a){icacls $f /inheritance:r /grant *S-1-5-32-544:F /grant *S-1-5-18:F | Out-Null; exit $LASTEXITCODE}"))
        : QStringLiteral("\"umask 077; mkdir -p ~/.ssh; cat >> ~/.ssh/authorized_keys\"");
#ifdef Q_OS_WIN
    const QString show = QStringLiteral("type \"%1\"").arg(QDir::toNativeSeparators(file));
#else
    const QString show = QStringLiteral("cat ") + forShell(file);
#endif
    return show + QStringLiteral(" | ") + ssh + QLatin1Char(' ') + there;
}

bool RemoteComputers::openTerminal(const RemoteComputer &computer, bool allowKey, QString *error, const QString &command)
{
    if (const QString wrong = problem(computer); !wrong.isEmpty()) {
        *error = wrong;
        return false;
    }
    if (sshProgram().isEmpty()) {
        *error = tr("There is no SSH program on this computer.");
        return false;
    }
    const bool makeKey = allowKey && publicKeyFile(computer).isEmpty();
    // A new key is made only where there is none: one that is there is never written over.
    const QString usual = QDir::homePath() + QStringLiteral("/.ssh/id_ed25519");
    if (makeKey && (!computer.keyFile.isEmpty() || QFileInfo::exists(usual))) {
        const QString key = computer.keyFile.isEmpty() ? usual : computer.keyFile;
        *error = tr("The public half of your key is missing: %1.pub. Type this in a terminal to make it from the private one, then try again:\n%2")
                     .arg(QDir::toNativeSeparators(key), QStringLiteral("ssh-keygen -y -f \"%1\" > \"%1.pub\"").arg(QDir::toNativeSeparators(key)));
        return false;
    }
    // As a file: the quotes of three programs in one command would never come out right.
#ifdef Q_OS_WIN
    const QString path = QDir::temp().filePath(QStringLiteral("picannotate-connect.cmd"));
    QString text = QStringLiteral("@echo off\r\ntitle PicAnnotate: %1\r\n").arg(computer.address());
    if (makeKey)
        text += QStringLiteral("echo You have no SSH key yet. One is made now; Enter takes what is suggested.\r\nssh-keygen -t ed25519 -f \"%USERPROFILE%\\.ssh\\id_ed25519\"\r\n");
    text += QStringLiteral("echo.\r\necho The first time you are asked whether it is the right computer. Compare the fingerprint, then answer yes.\r\n"
                           "echo A password that you type here goes to SSH only, not to PicAnnotate.\r\necho.\r\n");
    text += byHand(computer, allowKey, command).replace(QLatin1Char('%'), QLatin1String("%%")) + QStringLiteral("\r\necho.\r\n");
    text += QStringLiteral("if errorlevel 1 (echo It did not work. The lines above say why.) else (echo Done. You can close this window and go on in PicAnnotate.)\r\npause\r\n");
#else
    const QString path = QDir::temp().filePath(QStringLiteral("picannotate-connect.command"));
    QString text = QStringLiteral("#!/bin/sh\n");
    if (makeKey)
        text += QStringLiteral("echo 'You have no SSH key yet. One is made now; Enter takes what is suggested.'\nssh-keygen -t ed25519 -f ~/.ssh/id_ed25519\n");
    text += QStringLiteral("echo\necho 'The first time you are asked whether it is the right computer. Compare the fingerprint, then answer yes.'\n"
                           "echo 'A password that you type here goes to SSH only, not to PicAnnotate.'\necho\n");
    text += QStringLiteral("if ") + byHand(computer, allowKey, command) + QStringLiteral("; then echo; echo 'Done. You can close this window and go on in PicAnnotate.'\n"
                           "else echo; echo 'It did not work. The lines above say why.'; fi\nprintf 'Enter closes this window. '; read -r answer\n");
#endif
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(text.toUtf8()) < 0) {
        *error = tr("Could not write %1.").arg(QDir::toNativeSeparators(path));
        return false;
    }
    file.close();
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
#if defined(Q_OS_WIN)
    QProcess process;
    process.setProgram(qEnvironmentVariable("ComSpec", QStringLiteral("cmd.exe")));
    process.setNativeArguments(QStringLiteral("/c start \"\" \"%1\"").arg(QDir::toNativeSeparators(path)));
    const bool opened = process.startDetached();
#elif defined(Q_OS_MACOS)
    const bool opened = QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-a"), QStringLiteral("Terminal"), path});
#else
    bool opened = false;
    for (const char *terminal : {"x-terminal-emulator", "gnome-terminal", "ptyxis", "konsole", "xfce4-terminal", "xterm"}) {
        const QString program = QStandardPaths::findExecutable(QLatin1String(terminal));
        if (program.isEmpty())
            continue;
        const bool gnome = program.contains(QLatin1String("gnome-terminal")) || program.contains(QLatin1String("ptyxis"));
        opened = QProcess::startDetached(program, gnome ? QStringList{QStringLiteral("--"), path} : QStringList{QStringLiteral("-e"), path});
        if (opened)
            break;
    }
#endif
    if (!opened)
        *error = tr("No terminal window could be opened. Type this in one yourself:\n%1").arg(byHand(computer, allowKey, command));
    return opened;
}
