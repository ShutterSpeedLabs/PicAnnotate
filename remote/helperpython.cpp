#include "helperpython.h"

#include "../ai/pythonfinder.h"
#include "../ai/trainrun.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

QString HelperPython::system()
{
    for (const char *name : {"python3.14", "python3.13", "python3.12", "python3.11", "python3", "python"}) {
        QString path = QStandardPaths::findExecutable(QLatin1String(name));
#ifdef Q_OS_MACOS
        // What launchctl starts does not look where Homebrew and python.org put it.
        if (path.isEmpty() || path.startsWith(QLatin1String("/usr/bin/")))
            path = QStandardPaths::findExecutable(QLatin1String(name), {QStringLiteral("/opt/homebrew/bin"), QStringLiteral("/usr/local/bin"), QStringLiteral("/usr/bin")});
#endif
        // Windows has a "python" that only opens its shop.
        if (!path.isEmpty() && !path.contains(QLatin1String("WindowsApps")))
            return path;
    }
#ifdef Q_OS_WIN
    const QDir programs(QDir::homePath() + QStringLiteral("/AppData/Local/Programs/Python"));
    for (const QString &version : programs.entryList({QStringLiteral("Python3*")}, QDir::Dirs, QDir::Name | QDir::Reversed)) {
        const QString path = programs.filePath(version + QStringLiteral("/python.exe"));
        if (QFileInfo::exists(path))
            return path;
    }
#endif
    // One that is not in the path, but in a usual place: conda's, or one of uv.
    QStringList installed;
    QString conda;
    for (const QString &path : PythonFinder::known(&installed)) {
        const auto one = PythonFinder::look(path, installed.contains(path));
        if (!one || !one->isNewEnough())
            continue;
        if (one->kind == PythonFinder::Found::Kind::Installed)
            return path;
        // conda's own, not an environment of somebody's.
        if (one->kind == PythonFinder::Found::Kind::Conda && conda.isEmpty() && QFileInfo::exists(one->folder + QStringLiteral("/condabin")))
            conda = path;
    }
    return conda;
}

QString HelperPython::ownFolder()
{
    return TrainRun::homeFolder() + QStringLiteral("/python");
}

QString HelperPython::own()
{
#ifdef Q_OS_WIN
    const QString path = ownFolder() + QStringLiteral("/python.exe");
#else
    const QString path = ownFolder() + QStringLiteral("/bin/python3");
#endif
    return QFileInfo::exists(path) ? path : QString();
}

bool HelperPython::isEnough(const QString &python)
{
    if (python.isEmpty())
        return false;
#ifdef Q_OS_MACOS
    // Apple's own is a stand-in that opens a window which offers to install one.
    if (python.startsWith(QLatin1String("/usr/bin/")))
        return false;
#endif
    // Ubuntu leaves out what makes environments (python3-venv).
    QProcess process;
    process.start(python, {QStringLiteral("-c"), QStringLiteral("import sys, venv, ensurepip; sys.exit(0 if sys.version_info >= (3, 11) else 1)")});
    return process.waitForStarted(5000) && process.waitForFinished(15000) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

QString HelperPython::best()
{
    if (const QString mine = own(); !mine.isEmpty())
        return mine;
    return system();
}
