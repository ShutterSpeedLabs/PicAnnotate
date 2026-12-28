#include "pythonfinder.h"

#include <QDir>
#include <QDirListing>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QThread>
#include <QWaitCondition>

#include <algorithm>
#include <memory>
#include <vector>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {

#ifdef Q_OS_WIN
constexpr Qt::CaseSensitivity kCase = Qt::CaseInsensitive;
const QString kProgram = QStringLiteral("python.exe");
#else
constexpr Qt::CaseSensitivity kCase = Qt::CaseSensitive;
const QString kProgram = QStringLiteral("python3");
#endif

QString firstText(const QString &path, qint64 most)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.read(most)) : QString();
}

bool isMarked(const QString &folder)
{
    return QFileInfo::exists(folder + QStringLiteral("/pyvenv.cfg")) || QFileInfo::exists(folder + QStringLiteral("/conda-meta"));
}

QString versionOf(const QString &folder, PythonFinder::Found::Kind kind)
{
    using Kind = PythonFinder::Found::Kind;
    if (kind == Kind::Venv) {
        static const QRegularExpression line(QStringLiteral("^version(?:_info)?\\s*=\\s*(\\d+\\.\\d+(?:\\.\\d+)?)"), QRegularExpression::MultilineOption);
        return line.match(firstText(folder + QStringLiteral("/pyvenv.cfg"), 4000)).captured(1);
    }
    if (kind == Kind::Conda) {
        static const QRegularExpression name(QStringLiteral("^python-(\\d+\\.\\d+(?:\\.\\d+)?)"));
        for (const QString &one : QDir(folder + QStringLiteral("/conda-meta")).entryList({QStringLiteral("python-3*.json")}, QDir::Files)) {
            if (const auto match = name.match(one); match.hasMatch())
                return match.captured(1);
        }
    }
#ifdef Q_OS_WIN
    static const QRegularExpression library(QStringLiteral("^python3(\\d+)\\.dll$"), QRegularExpression::CaseInsensitiveOption);
    for (const QString &one : QDir(folder).entryList({QStringLiteral("python3*.dll")}, QDir::Files)) {
        if (const auto match = library.match(one); match.hasMatch())
            return QStringLiteral("3.") + match.captured(1);
    }
#else
    static const QRegularExpression library(QStringLiteral("^python(3\\.\\d+)$"));
    for (const QString &one : QDir(folder + QStringLiteral("/lib")).entryList({QStringLiteral("python3.*")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed)) {
        if (const auto match = library.match(one); match.hasMatch())
            return match.captured(1);
    }
#endif
    return QString();
}

QStringList packageFolders(const QString &folder)
{
#ifdef Q_OS_WIN
    return {folder + QStringLiteral("/Lib/site-packages")};
#else
    QStringList all;
    for (const QString &one : QDir(folder + QStringLiteral("/lib")).entryList({QStringLiteral("python3.*")}, QDir::Dirs | QDir::NoDotAndDotDot))
        all << folder + QStringLiteral("/lib/") + one + QStringLiteral("/site-packages");
    return all;
#endif
}

// Never of use, and large: the system's own folders, and what environments are made of.
bool isSkipped(const QString &name, bool atRoot)
{
    static const QStringList everywhere{QStringLiteral("node_modules"), QStringLiteral(".git"), QStringLiteral("__pycache__"), QStringLiteral("site-packages"), QStringLiteral("dist-packages"),
                                        QStringLiteral("WinSxS"), QStringLiteral("$Recycle.Bin"), QStringLiteral(".Trash")};
#if defined(Q_OS_WIN)
    static const QStringList top{QStringLiteral("Windows"), QStringLiteral("System Volume Information"), QStringLiteral("$WinREAgent"), QStringLiteral("Recovery"), QStringLiteral("Windows.old")};
#elif defined(Q_OS_MACOS)
    static const QStringList top{QStringLiteral("System"), QStringLiteral("dev"), QStringLiteral("private"), QStringLiteral("cores"), QStringLiteral("Volumes")};
#else
    static const QStringList top{QStringLiteral("proc"), QStringLiteral("sys"), QStringLiteral("dev"), QStringLiteral("boot"), QStringLiteral("snap"), QStringLiteral("lost+found"), QStringLiteral("tmp")};
#endif
    return everywhere.contains(name, kCase) || (atRoot && top.contains(name, kCase));
}

// What a folder of its own kind of place holds: environments, side by side.
void addInside(QStringList &found, const QString &folder)
{
    if (folder.isEmpty())
        return;
    // Links lead to one that is beside them, such as "cpython-3.14" to the newest of these.
    for (const QFileInfo &one : QDir(folder).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
#ifdef Q_OS_WIN
        if (one.isJunction())
            continue;
#endif
        if (const QString python = PythonFinder::pythonIn(folder + QLatin1Char('/') + one.fileName()); !python.isEmpty())
            found << python;
    }
}

QStringList withoutTwins(const QStringList &paths)
{
    QStringList kept;
    QSet<QString> seen;
    for (const QString &path : paths) {
        const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(path));
        // Not where links lead to: the Python of an environment is often a link to the system's.
        const QString key = kCase == Qt::CaseInsensitive ? clean.toLower() : clean;
        if (clean.isEmpty() || seen.contains(key))
            continue;
        seen.insert(key);
        kept << clean;
    }
    return kept;
}

} // namespace

QStringList PythonFinder::needed(bool detectors)
{
    return detectors ? QStringList{QStringLiteral("torch"), QStringLiteral("torchvision"), QStringLiteral("rfdetr"), QStringLiteral("pytorch_lightning"), QStringLiteral("onnx")}
                     : QStringList{QStringLiteral("torch"), QStringLiteral("transformers"), QStringLiteral("peft"), QStringLiteral("accelerate")};
}

QStringList PythonFinder::Found::lacks(bool detectors) const
{
    QStringList missing = needed(detectors);
    missing.removeIf([this](const QString &name) { return packages.contains(name); });
    return missing;
}

bool PythonFinder::Found::isNewEnough() const
{
    return version.section(QLatin1Char('.'), 0, 0).toInt() == 3 && version.section(QLatin1Char('.'), 1, 1).toInt() >= 11;
}

QString PythonFinder::pythonIn(const QString &folder)
{
#ifdef Q_OS_WIN
    // conda has it at the top, and a folder "Scripts" without it.
    for (const char *inside : {"/Scripts/python.exe", "/python.exe"})
#else
    for (const char *inside : {"/bin/python3", "/bin/python"})
#endif
    {
        const QString path = QDir::cleanPath(folder + QLatin1String(inside));
        if (QFileInfo::exists(path))
            return path;
    }
    return QString();
}

std::optional<PythonFinder::Found> PythonFinder::look(const QString &python, bool isKnown)
{
    const QString path = QDir::cleanPath(QDir::fromNativeSeparators(python));
    if (!QFileInfo(path).isFile())
        return std::nullopt;
    // Windows has one that only opens its shop; environments are made from templates; and conda
    // keeps the packages that it has unpacked.
    if (path.contains(QLatin1String("/WindowsApps/"), kCase) || path.contains(QLatin1String("/venv/scripts/"), kCase) || path.contains(QLatin1String("/pkgs/")))
        return std::nullopt;
    Found found;
    found.path = path;
    found.folder = QFileInfo(path).path();
    if (const QString last = QFileInfo(found.folder).fileName(); last.compare(QLatin1String("Scripts"), kCase) == 0 || (last == QLatin1String("bin") && kCase == Qt::CaseSensitive))
        found.folder = QFileInfo(found.folder).path();
    static const QRegularExpression usual(QStringLiteral("^(python|cpython)-?3[\\d.]+"), QRegularExpression::CaseInsensitiveOption);
    found.kind = QFileInfo::exists(found.folder + QStringLiteral("/pyvenv.cfg"))   ? Found::Kind::Venv
                 : QFileInfo::exists(found.folder + QStringLiteral("/conda-meta")) ? Found::Kind::Conda
                 : isKnown || usual.match(QFileInfo(found.folder).fileName()).hasMatch() ? Found::Kind::Installed
                                                                                   : Found::Kind::Program;
    // Environments that a program has made for itself: tools of uv and pipx, plug-ins of KiCad.
    static const QStringList theirs{QStringLiteral("/uv/tools/"), QStringLiteral("/pipx/"), QStringLiteral("/python-environments/"), QStringLiteral("/site-packages/")};
    if (!isKnown && found.kind == Found::Kind::Venv && std::any_of(theirs.cbegin(), theirs.cend(), [&path](const QString &one) { return path.contains(one, kCase); }))
        found.kind = Found::Kind::Program;
    found.version = versionOf(found.folder, found.kind);
    const QStringList wanted = needed(true) + needed(false);
    for (const QString &place : packageFolders(found.folder)) {
        for (const QString &name : wanted) {
            if (!found.packages.contains(name) && QFileInfo(place + QLatin1Char('/') + name).isDir())
                found.packages << name;
        }
        if (const QStringList info = QDir(place).entryList({QStringLiteral("torch-*.dist-info"), QStringLiteral("torch-*.egg-info")}, QDir::Dirs); !info.isEmpty())
            found.torch = info.first().section(QLatin1Char('-'), 1, 1).remove(QStringLiteral(".dist")).remove(QStringLiteral(".egg"));
    }
    if (found.torch.isEmpty() && found.packages.contains(QLatin1String("torch")))
        found.torch = QStringLiteral("?");
    return found;
}

QStringList PythonFinder::known(QStringList *installed)
{
    const QString home = QDir::homePath();
    QStringList found;
#ifdef Q_OS_WIN
    // What installers have told the system, for everybody and for this person.
    for (const char *place : {"HKEY_CURRENT_USER\\Software\\Python", "HKEY_LOCAL_MACHINE\\Software\\Python", "HKEY_LOCAL_MACHINE\\Software\\WOW6432Node\\Python"}) {
        QSettings registry(QLatin1String(place), QSettings::NativeFormat);
        for (const QString &company : registry.childGroups()) {
            registry.beginGroup(company);
            for (const QString &version : registry.childGroups()) {
                const QString folder = registry.value(version + QStringLiteral("/InstallPath/.")).toString();
                if (!folder.isEmpty())
                    found << pythonIn(folder);
            }
            registry.endGroup();
        }
    }
    addInside(found, home + QStringLiteral("/AppData/Local/Programs/Python"));
    addInside(found, home + QStringLiteral("/AppData/Roaming/uv/python"));
    addInside(found, home + QStringLiteral("/.pyenv/pyenv-win/versions"));
    QStringList roots{home, QStringLiteral("C:/ProgramData"), home + QStringLiteral("/AppData/Local")};
#else
    for (const QString &one : QDir(QStringLiteral("/usr/bin")).entryList({QStringLiteral("python3"), QStringLiteral("python3.1?")}, QDir::Files))
        found << QStringLiteral("/usr/bin/") + one;
    addInside(found, home + QStringLiteral("/.local/share/uv/python"));
    addInside(found, home + QStringLiteral("/.pyenv/versions"));
    addInside(found, QStringLiteral("/opt/homebrew/opt"));
    QStringList roots{home, QStringLiteral("/opt"), QStringLiteral("/usr/local")};
#endif
    for (const char *name : {"python3", "python"}) {
        if (const QString path = QStandardPaths::findExecutable(QLatin1String(name)); !path.isEmpty())
            found << path;
    }
    found.removeAll(QString());
    if (installed)
        *installed = withoutTwins(found);
    // conda keeps a list of its environments, and says where others may be.
    QStringList conda = firstText(home + QStringLiteral("/.conda/environments.txt"), 1 << 20).split(QRegularExpression(QStringLiteral("[\\r\\n]+")), Qt::SkipEmptyParts);
    for (const QString &root : std::as_const(roots)) {
        for (const char *name : {"miniconda3", "anaconda3", "miniforge3", "mambaforge", "micromamba", "conda"})
            conda << root + QLatin1Char('/') + QLatin1String(name);
    }
    QStringList places{home + QStringLiteral("/.virtualenvs"), home + QStringLiteral("/venvs"), home + QStringLiteral("/envs"), home + QStringLiteral("/.conda/envs")};
    QStringList notes{home + QStringLiteral("/.condarc")};
    for (const QString &folder : std::as_const(conda)) {
        found << pythonIn(folder.trimmed());
        places << folder.trimmed() + QStringLiteral("/envs");
        notes << folder.trimmed() + QStringLiteral("/.condarc");
    }
    for (const QString &note : std::as_const(notes)) {
        static const QRegularExpression list(QStringLiteral("^envs_dirs:\\s*\\n((?:\\s*-\\s*.+\\n?)+)"), QRegularExpression::MultilineOption);
        const QString inside = list.match(firstText(note, 1 << 16).remove(QLatin1Char('\r'))).captured(1);
        for (const QString &line : inside.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
            places << line.trimmed().mid(1).trimmed().remove(QLatin1Char('"')).remove(QLatin1Char('\''));
    }
    // Two levels below each drive: "D:/PyEnv/one" is there, and this is still a matter of a moment.
    places << drives();
    for (const QString &drive : drives()) {
        const QString root = drive.endsWith(QLatin1Char('/')) ? drive : drive + QLatin1Char('/');
        for (const QString &one : QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
            if (!isSkipped(one, true) && !one.startsWith(QLatin1String("Program Files")))
                places << root + one;
        }
    }
    places.removeDuplicates();
    for (const QString &place : std::as_const(places))
        addInside(found, place);
    found.removeAll(QString());
    return withoutTwins(found);
}

QStringList PythonFinder::drives()
{
    QStringList all;
    for (const QStorageInfo &one : QStorageInfo::mountedVolumes()) {
        if (!one.isValid() || !one.isReady())
            continue;
        const QString root = one.rootPath();
#if defined(Q_OS_WIN)
        if (GetDriveTypeW(reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(root).utf16())) != DRIVE_FIXED)
            continue;
#elif defined(Q_OS_MACOS)
        if (root.startsWith(QLatin1String("/System/")) || root.startsWith(QLatin1String("/private/")) || !one.device().startsWith("/dev/"))
            continue;
#else
        // Real disks only: no memory, no network, no packed programs.
        static const QByteArrayList kinds{"ext4", "ext3", "ext2", "btrfs", "xfs", "zfs", "f2fs", "ntfs", "ntfs3", "fuseblk", "exfat", "vfat", "overlay"};
        if (!kinds.contains(one.fileSystemType()) || root.startsWith(QLatin1String("/boot")) || root.startsWith(QLatin1String("/snap")) || root.startsWith(QLatin1String("/var/")))
            continue;
#endif
        all << root;
    }
    all.removeDuplicates();
    return all;
}

QStringList PythonFinder::search(const QStringList &roots, const std::atomic_bool &stop, const std::function<void(const QString &, int)> &told)
{
    // Several folders at once: most of the time is spent waiting for the disk.
    struct Shared
    {
        QMutex mutex;
        QWaitCondition more;
        std::vector<QString> open;
        int working = 0;
        QStringList found;
    } shared;
    QSet<QString> tops;
    for (const QString &root : roots) {
        tops.insert(QDir::cleanPath(root));
        shared.open.push_back(QDir::cleanPath(root));
    }
    const auto work = [&shared, &tops, &stop, &told] {
        int count = 0;
        for (;;) {
            QString folder;
            {
                QMutexLocker lock(&shared.mutex);
                while (shared.open.empty() && shared.working > 0 && !stop)
                    shared.more.wait(&shared.mutex, 200);
                if (stop || shared.open.empty()) {
                    shared.more.wakeAll();
                    return;
                }
                folder = shared.open.back();
                shared.open.pop_back();
                ++shared.working;
                if (told && ++count % 200 == 0)
                    told(folder, int(shared.found.size()));
            }
            const bool atRoot = tops.contains(folder);
            const QString base = folder.endsWith(QLatin1Char('/')) ? folder : folder + QLatin1Char('/');
            std::vector<QString> inside;
            QString python;
            bool marked = false;
            for (const auto &entry : QDirListing(folder, QDirListing::IteratorFlag::IncludeHidden)) {
                if (stop)
                    break;
                const QString name = entry.fileName();
                if (entry.isDir()) {
                    marked = marked || name == QLatin1String("conda-meta");
                    // Links lead to what is found elsewhere, or round in circles.
                    if (entry.isSymLink() || isSkipped(name, atRoot) || (!atRoot && tops.contains(base + name)))
                        continue;
#ifdef Q_OS_WIN
                    if (entry.fileInfo().isJunction())
                        continue;
#endif
                    inside.push_back(base + name);
                } else if (name == QLatin1String("pyvenv.cfg")) {
                    marked = true;
                } else if (name.compare(kProgram, kCase) == 0) {
                    python = base + name;
                }
            }
            if (marked) {
                python = pythonIn(folder);
                // Nothing else of use is in an environment, but conda's own has others in "envs".
                inside.erase(std::remove_if(inside.begin(), inside.end(), [&base](const QString &one) { return one != base + QLatin1String("envs"); }), inside.end());
            }
            QMutexLocker lock(&shared.mutex);
            if (!python.isEmpty())
                shared.found << python;
            shared.open.insert(shared.open.end(), inside.begin(), inside.end());
            --shared.working;
            shared.more.wakeAll();
        }
    };
    std::vector<std::unique_ptr<QThread>> threads;
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back(QThread::create(work));
        threads.back()->start(QThread::LowPriority);
    }
    for (const auto &thread : threads)
        thread->wait();
    QStringList found = withoutTwins(shared.found);
    found.sort(kCase);
    return found;
}

QProcessEnvironment PythonFinder::environment(const QString &python)
{
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    // What another Python has set would lead this one to the wrong packages.
    environment.remove(QStringLiteral("PYTHONHOME"));
    environment.remove(QStringLiteral("PYTHONPATH"));
    // Windows' own signs are not enough for what pip and others write.
    environment.insert(QStringLiteral("PYTHONUTF8"), QStringLiteral("1"));
#ifdef Q_OS_WIN
    const QString folder = QFileInfo(python).path();
    if (isMarked(folder) && QFileInfo::exists(folder + QStringLiteral("/conda-meta"))) {
        QStringList first;
        for (const char *inside : {"", "/Library/mingw-w64/bin", "/Library/usr/bin", "/Library/bin", "/Scripts", "/bin"})
            first << QDir::toNativeSeparators(folder + QLatin1String(inside));
        environment.insert(QStringLiteral("PATH"), first.join(QLatin1Char(';')) + QLatin1Char(';') + environment.value(QStringLiteral("PATH")));
        environment.insert(QStringLiteral("CONDA_PREFIX"), QDir::toNativeSeparators(folder));
    }
#else
    Q_UNUSED(python);
#endif
    return environment;
}
