#include "remotesetup.h"

#include "remotelink.h"
#include "wire.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>

std::function<void(QProcess *, const RemoteComputer &, const QString &)> RemoteSetup::s_instead;

namespace {

const QString kApp = QStringLiteral("picannotate/helper-app");
const QString kIncoming = QStringLiteral("picannotate/incoming");

QString tr(const char *text)
{
    return QCoreApplication::translate("RemoteSetup", text);
}

void prepare(QProcess *process, const RemoteComputer &computer, const QString &command)
{
    if (RemoteSetup::s_instead) {
        RemoteSetup::s_instead(process, computer, command);
        return;
    }
    process->setProgram(RemoteComputers::sshProgram());
    process->setArguments(RemoteComputers::sshArguments(computer, command));
}

// Commands of our own are written for one shell of each system, whichever the user has there.
QString script(const RemoteComputer &computer, const QString &text)
{
    if (computer.system != QLatin1String("windows")) {
        QString safe = text;
        return QStringLiteral("sh -c '") + safe.replace(QLatin1Char('\''), QLatin1String("'\\''")) + QLatin1Char('\'');
    }
    // In this form no quote and no percent sign can be misread on the way.
    const QString all = QStringLiteral("$ProgressPreference='SilentlyContinue'; $ErrorActionPreference='Stop'; ") + text;
    const QByteArray wide(reinterpret_cast<const char *>(all.utf16()), all.size() * 2);
    return QStringLiteral("powershell -NoProfile -NonInteractive -EncodedCommand ") + QString::fromLatin1(wide.toBase64());
}

// What a failed command said, for people.
QString said(const RemoteSetup::Said &result, const RemoteComputer &computer, QString *code = nullptr)
{
    QString text = QString::fromUtf8(result.error + '\n' + result.out);
    QString kind;
    if (result.code == 255 || text.contains(QLatin1String("PICANNOTATE-PROBLEM"))) {
        const QString why = RemoteLink::explain(text, computer, &kind);
        if (code)
            *code = kind;
        return why;
    }
    if (code)
        *code = QStringLiteral("command");
    // PowerShell packs its errors into XML when nobody looks at it.
    if (text.contains(QLatin1String("#< CLIXML"))) {
        static const QRegularExpression piece(QStringLiteral("<S S=\"Error\">([^<]*)</S>"));
        QString plain;
        for (auto it = piece.globalMatch(text); it.hasNext();)
            plain += it.next().captured(1);
        text = plain.replace(QLatin1String("_x000D__x000A_"), QLatin1String("\n"));
    }
    QStringList rows;
    for (const QString &row : text.split(QLatin1Char('\n'))) {
        if (!row.trimmed().isEmpty())
            rows << row.trimmed();
    }
    return rows.mid(std::max<qsizetype>(0, rows.size() - 4)).join(QLatin1Char('\n')).left(600);
}

// PowerShell makes a 1 of every other number that a program ends with, so its words count.
bool refused(const RemoteSetup::Said &result)
{
    return result.code == 255 || result.out.contains("PICANNOTATE-PROBLEM") || result.error.contains("PICANNOTATE-PROBLEM");
}

QString inHome(const RemoteComputer &computer, const QString &path)
{
    return computer.system == QLatin1String("windows") ? QDir::toNativeSeparators(path).replace(QLatin1Char('/'), QLatin1Char('\\')) : path;
}

qint64 sizeOf(const QString &path)
{
    if (QFileInfo(path).isFile())
        return QFileInfo(path).size();
    qint64 sum = 0;
    QDirIterator all(path, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (all.hasNext()) {
        all.next();
        sum += all.fileInfo().size();
    }
    return sum;
}

QString tarProgram()
{
#ifdef Q_OS_WIN
    const QString own = QDir(qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows"))).filePath(QStringLiteral("System32/tar.exe"));
    if (QFileInfo::exists(own))
        return own;
#endif
    return QStandardPaths::findExecutable(QStringLiteral("tar"));
}

// Packs a folder, or one file, and unpacks it there while it is still being packed.
bool sendPacked(const RemoteComputer &computer, const QString &path, const QString &to, const QString &what, const RemoteSetup::Progress &progress, QString *error)
{
    const QFileInfo info(path);
    QProcess pack, there;
    pack.setProgram(tarProgram());
    if (pack.program().isEmpty()) {
        *error = tr("There is no tar on this computer, which packs the files.");
        return false;
    }
    // What the installer on Windows needs to take a program away belongs to this computer.
    pack.setArguments(info.isDir() ? QStringList{QStringLiteral("--exclude"), QStringLiteral("unins0*"), QStringLiteral("-cf"), QStringLiteral("-"), QStringLiteral("-C"), path, QStringLiteral(".")}
                                   : QStringList{QStringLiteral("-cf"), QStringLiteral("-"), QStringLiteral("-C"), info.absolutePath(), info.fileName()});
    prepare(&there, computer, QStringLiteral("tar -xf - -C ") + to);
    const qint64 total = std::max<qint64>(1, sizeOf(path));
    there.start();
    pack.start(QIODevice::ReadOnly);
    if (!there.waitForStarted(15000) || !pack.waitForStarted(15000)) {
        *error = there.state() == QProcess::NotRunning ? there.errorString() : pack.errorString();
        there.kill();
        there.waitForFinished(2000);
        return false;
    }
    qint64 sent = 0;
    bool cancelled = false;
    QElapsedTimer told;
    told.start();
    const auto tell = [&] {
        if (!progress || told.elapsed() < 200)
            return true;
        told.restart();
        return progress(tr("Sending %1: %2 of %3 MB").arg(what).arg(sent / 1000000).arg(total / 1000000), std::min(1.0, double(sent) / double(total)));
    };
    while (!cancelled && there.state() != QProcess::NotRunning && (pack.state() != QProcess::NotRunning || pack.bytesAvailable() > 0)) {
        if (pack.bytesAvailable() == 0)
            pack.waitForReadyRead(200);
        const QByteArray piece = pack.read(1 << 18);
        if (!piece.isEmpty())
            there.write(piece);
        while (there.bytesToWrite() > (1 << 20) && there.state() != QProcess::NotRunning && !cancelled) {
            there.waitForBytesWritten(300);
            cancelled = !tell();
        }
        sent += piece.size();
        cancelled = cancelled || !tell();
    }
    while (!cancelled && there.bytesToWrite() > 0 && there.state() != QProcess::NotRunning) {
        there.waitForBytesWritten(300);
        cancelled = !tell();
    }
    there.closeWriteChannel();
    pack.waitForFinished(cancelled ? 0 : 5000);
    if (pack.state() != QProcess::NotRunning) {
        pack.kill();
        pack.waitForFinished(2000);
    }
    if (cancelled) {
        there.kill();
        there.waitForFinished(2000);
        *error = tr("Cancelled.");
        return false;
    }
    there.waitForFinished(120000);
    if (there.state() != QProcess::NotRunning || there.exitStatus() != QProcess::NormalExit || there.exitCode() != 0) {
        *error = said({there.state() == QProcess::NotRunning ? there.exitCode() : 255, there.readAllStandardOutput(), there.readAllStandardError()}, computer);
        there.kill();
        there.waitForFinished(2000);
        if (error->isEmpty())
            *error = tr("%1 did not take the files. Is its disk full?").arg(computer.name);
        return false;
    }
    if (pack.exitCode() != 0) {
        *error = tr("The files could not be packed: %1").arg(QString::fromLocal8Bit(pack.readAllStandardError()).trimmed().left(300));
        return false;
    }
    return true;
}

} // namespace

RemoteSetup::Said RemoteSetup::run(const RemoteComputer &computer, const QString &command, const QByteArray &input, int timeoutMs)
{
    QProcess process;
    prepare(&process, computer, command);
    Said result;
    if (process.program().isEmpty()) {
        result.code = 255;
        result.error = "There is no SSH program on this computer.";
        return result;
    }
    process.start();
    if (!process.waitForStarted(15000)) {
        result.code = 255;
        result.error = process.errorString().toUtf8();
        return result;
    }
    if (!input.isEmpty())
        process.write(input);
    process.closeWriteChannel();
    const bool ended = process.waitForFinished(timeoutMs);
    if (!ended) {
        process.kill();
        process.waitForFinished(2000);
    }
    result.out = process.readAllStandardOutput();
    result.error = process.readAllStandardError();
    result.code = !ended ? 255 : process.exitStatus() == QProcess::NormalExit ? process.exitCode() : 255;
    if (!ended)
        result.error += "\nConnection timed out";
    return result;
}

RemoteSetup::Version RemoteSetup::read(const QString &text)
{
    Version out;
    static const QRegularExpression version(QStringLiteral("PicAnnotate ([0-9][^,\\s]*)")), helper(QStringLiteral("^helper: (\\d+)"), QRegularExpression::MultilineOption),
        card(QStringLiteral("^card: (.+)$"), QRegularExpression::MultilineOption);
    out.version = version.match(text).captured(1);
    out.helper = helper.match(text).captured(1).toInt();
    // A computer often has a small one in its processor too; the large one is what counts.
    for (auto it = card.globalMatch(text); it.hasNext();) {
        const QString name = it.next().captured(1).trimmed();
        if (out.card.isEmpty() || (name.contains(QLatin1String("NVIDIA")) && !out.card.contains(QLatin1String("NVIDIA"))))
            out.card = name;
    }
    return out;
}

bool RemoteSetup::look(RemoteComputer *computer, QString *error, QString *code)
{
    code->clear();
    if (const QString wrong = RemoteComputers::problem(*computer); !wrong.isEmpty()) {
        *error = wrong;
        *code = QStringLiteral("address");
        return false;
    }
    Said first = run(*computer, QStringLiteral("uname -sm"), {}, 40000);
    if (first.code == 255) {
        *error = said(first, *computer, code);
        return false;
    }
    const QString kernel = QString::fromUtf8(first.out).trimmed();
    if (kernel.startsWith(QLatin1String("Linux")) || kernel.startsWith(QLatin1String("Darwin"))) {
        computer->system = kernel.startsWith(QLatin1String("Linux")) ? QStringLiteral("linux") : QStringLiteral("mac");
        computer->shell = QStringLiteral("sh");
        const bool fits = computer->system == QLatin1String("linux") ? kernel.contains(QLatin1String("x86_64")) : kernel.contains(QLatin1String("arm64"));
        if (!fits) {
            *error = tr("%1 has another kind of processor (%2). PicAnnotate runs on 64-bit Intel and AMD with Linux or Windows, and on Apple's own chips.").arg(computer->name, kernel);
            *code = QStringLiteral("processor");
            return false;
        }
    } else {
        const Said second = run(*computer, QStringLiteral("echo %OS% $env:OS"), {}, 40000);
        // PowerShell writes every word on a line of its own.
        const QString words = QString::fromUtf8(second.out).simplified();
        if (words.contains(QLatin1String("Windows_NT $env:OS")))
            computer->shell = QStringLiteral("cmd");
        else if (words.contains(QLatin1String("%OS% Windows_NT")))
            computer->shell = QStringLiteral("powershell");
        else if (words.contains(QLatin1String("%OS%")))
            computer->shell = QStringLiteral("sh");       // Git's, chosen as the shell for SSH
        else {
            *error = tr("%1 answers, but in a way that PicAnnotate does not know: %2").arg(computer->name, (kernel + QLatin1Char(' ') + words).simplified().left(200));
            *code = QStringLiteral("system");
            return false;
        }
        computer->system = QStringLiteral("windows");
    }

    // One that the user has typed in is asked first.
    QString places;
    if (computer->system == QLatin1String("windows")) {
        QString own = computer->program;
        places = QStringLiteral("$own='%1'; foreach($p in @($own,\"$PWD\\picannotate\\helper-app\\PicAnnotate.exe\",\"$env:LOCALAPPDATA\\Programs\\PicAnnotate\\PicAnnotate.exe\","
                                "\"$env:ProgramFiles\\PicAnnotate\\PicAnnotate.exe\")){ if($p -and (Test-Path $p)){ \"@@$p\"; & $p --version 2>&1 | Out-String } }; exit 0")
                     .arg(own.replace(QLatin1Char('\''), QLatin1String("''")));
    } else {
        places = QStringLiteral("for p in %1 \"$PWD/picannotate/helper-app/bin/PicAnnotate\" \"$PWD/picannotate/helper-app/PicAnnotate\" "
                                "\"$PWD/picannotate/helper-app/PicAnnotate.app/Contents/MacOS/PicAnnotate\" \"$HOME/picannotate/app/PicAnnotate\" /usr/bin/PicAnnotate "
                                "/Applications/PicAnnotate.app/Contents/MacOS/PicAnnotate; do if [ -x \"$p\" ]; then echo \"@@$p\"; QT_QPA_PLATFORM=offscreen \"$p\" --version 2>&1; fi; done; exit 0")
                     .arg(computer->program.isEmpty() ? QString() : RemoteComputers::quoted(*computer, computer->program));
    }
    const Said found = run(*computer, script(*computer, places), {}, 90000);
    if (!found.ok()) {
        *error = said(found, *computer, code);
        return false;
    }
    computer->program.clear();
    computer->version.clear();
    Version best;
    for (const QString &block : QString::fromUtf8(found.out).split(QStringLiteral("@@"), Qt::SkipEmptyParts)) {
        const QString path = block.section(QLatin1Char('\n'), 0, 0).trimmed();
        const Version one = read(block);
        if (path.isEmpty() || one.version.isEmpty() || one.helper != RemoteWire::kProtocol)
            continue;
        const bool same = one.version == QLatin1String(APP_VERSION);
        if (!computer->program.isEmpty() && (best.version == QLatin1String(APP_VERSION) || !same))
            continue;
        best = one;
        computer->program = path;
    }
    computer->version = best.version;
    if (!best.card.isEmpty())
        computer->card = best.card;
    return true;
}

QString RemoteSetup::ownFolder(QString *why)
{
    const QDir app(QCoreApplication::applicationDirPath());
#if defined(Q_OS_WIN)
    if (QFileInfo::exists(app.filePath(QStringLiteral("Qt6Core.dll"))) && QFileInfo::exists(app.filePath(QStringLiteral("platforms"))))
        return app.absolutePath();
#elif defined(Q_OS_MACOS)
    const QString bundle = QDir::cleanPath(app.absoluteFilePath(QStringLiteral("../..")));
    if (QFileInfo::exists(bundle + QStringLiteral("/Contents/Frameworks/QtCore.framework")))
        return bundle;
#else
    for (const QString &root : {QDir::cleanPath(app.absoluteFilePath(QStringLiteral(".."))), app.absolutePath()}) {
        if (!QDir(root + QStringLiteral("/lib")).entryList({QStringLiteral("libQt6Core.so*")}, QDir::Files).isEmpty())
            return root;
    }
#endif
    *why = tr("This PicAnnotate was built here and does not have all its parts with it, so it cannot be copied. Take an installer instead.");
    return QString();
}

QString RemoteSetup::packageName(const QString &system)
{
    const QString version = QStringLiteral(APP_VERSION);
    return system == QLatin1String("windows") ? QStringLiteral("PicAnnotate-%1-windows-x64-setup.exe").arg(version)
           : system == QLatin1String("mac")   ? QStringLiteral("PicAnnotate-%1-mac-arm64.dmg").arg(version)
                                              : QStringLiteral("PicAnnotate-%1-x86_64.AppImage").arg(version);
}

QJsonObject RemoteSetup::published(const QString &system, QString *error)
{
    QNetworkAccessManager network;
    QNetworkRequest request(QUrl(QStringLiteral("https://api.github.com/repos/ShutterSpeedLabs/PicAnnotate/releases/tags/v" APP_VERSION)));
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("PicAnnotate"));
    request.setTransferTimeout(20000);
    std::unique_ptr<QNetworkReply> reply(network.get(request));
    QEventLoop loop;
    QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 404) {
        *error = tr("Version %1 has not been published yet.").arg(QStringLiteral(APP_VERSION));
        return {};
    }
    if (reply->error() != QNetworkReply::NoError) {
        *error = tr("GitHub could not be asked: %1").arg(reply->errorString());
        return {};
    }
    const QString name = packageName(system);
    const QJsonObject release = QJsonDocument::fromJson(reply->readAll()).object();
    for (const QJsonValue &one : release[QStringLiteral("assets")].toArray()) {
        if (one[QStringLiteral("name")].toString() == name) {
            return {{"name", name}, {"url", one[QStringLiteral("browser_download_url")]}, {"size", one[QStringLiteral("size")]},
                    {"sha256", one[QStringLiteral("digest")].toString().remove(QStringLiteral("sha256:"))}};
        }
    }
    *error = tr("The published version has no file %1.").arg(name);
    return {};
}

bool RemoteSetup::download(const QJsonObject &what, const QString &to, const Progress &progress, QString *error)
{
    const QUrl url(what[QStringLiteral("url")].toString());
    if (url.scheme() != QLatin1String("https") || url.host() != QLatin1String("github.com")) {
        *error = tr("This is not an address of the published version.");
        return false;
    }
    QDir().mkpath(QFileInfo(to).absolutePath());
    QSaveFile file(to);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = tr("Could not write %1.").arg(QDir::toNativeSeparators(to));
        return false;
    }
    QNetworkAccessManager network;
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("PicAnnotate"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(60000);
    std::unique_ptr<QNetworkReply> reply(network.get(request));
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QEventLoop loop;
    bool cancelled = false;
    QObject::connect(reply.get(), &QNetworkReply::readyRead, &loop, [&] {
        const QByteArray piece = reply->readAll();
        hash.addData(piece);
        file.write(piece);
    });
    QObject::connect(reply.get(), &QNetworkReply::downloadProgress, &loop, [&](qint64 received, qint64 total) {
        if (progress && !progress(tr("Downloading %1: %2 of %3 MB").arg(what[QStringLiteral("name")].toString()).arg(received / 1000000).arg(total / 1000000),
                                  total > 0 ? double(received) / double(total) : -1.0)) {
            cancelled = true;
            reply->abort();
        }
    });
    QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    if (cancelled || reply->error() != QNetworkReply::NoError) {
        *error = cancelled ? tr("Cancelled.") : tr("The download failed: %1").arg(reply->errorString());
        return false;
    }
    if (const QString wanted = what[QStringLiteral("sha256")].toString(); !wanted.isEmpty() && QString::fromLatin1(hash.result().toHex()) != wanted) {
        *error = tr("What was downloaded is not the published file. It was thrown away.");
        return false;
    }
    if (!file.commit()) {
        *error = tr("Could not write %1.").arg(QDir::toNativeSeparators(to));
        return false;
    }
    return true;
}

bool RemoteSetup::install(RemoteComputer *computer, const QString &package, const Progress &progress, QString *error)
{
    const auto step = [&progress](const QString &text) { return !progress || progress(text, -1.0); };
    const bool windows = computer->system == QLatin1String("windows");
    const QFileInfo info(package);
    const bool bundle = info.isDir() && package.endsWith(QLatin1String(".app"));
    const QString kind = info.isDir() ? QStringLiteral("folder") : info.suffix().toLower();
    const QStringList wanted = windows ? QStringList{QStringLiteral("folder"), QStringLiteral("exe")}
                               : computer->system == QLatin1String("mac") ? QStringList{QStringLiteral("folder"), QStringLiteral("dmg")}
                                                                          : QStringList{QStringLiteral("folder"), QStringLiteral("appimage"), QStringLiteral("deb")};
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9_][A-Za-z0-9_.+-]*$"));
    if (!info.exists() || !wanted.contains(kind) || (!info.isDir() && !plain.match(info.fileName()).hasMatch())) {
        *error = tr("%1 needs the file %2.").arg(computer->name, packageName(computer->system));
        return false;
    }

    if (!step(tr("Looking at %1 ...").arg(computer->name))) {
        *error = tr("Cancelled.");
        return false;
    }
    // One that runs cannot be replaced, and one that trains is not disturbed.
    if (computer->isSetUp()) {
        const Said stopped = run(*computer, RemoteComputers::commandLine(*computer, computer->program, {QStringLiteral("--helper-stop")}), {}, 40000);
        if (refused(stopped)) {
            *error = said(stopped, *computer);
            return false;
        }
    }
    const QString to = info.isDir() ? kApp + QStringLiteral(".new") : kIncoming;
    const QString target = bundle ? to + QStringLiteral("/PicAnnotate.app") : to;
    const Said made = run(*computer, script(*computer, windows ? QStringLiteral("if(Test-Path '%1'){Remove-Item -Recurse -Force '%1'}; New-Item -ItemType Directory -Force '%2' | Out-Null").arg(inHome(*computer, to), inHome(*computer, target))
                                                               : QStringLiteral("rm -rf %1 && mkdir -p %2").arg(to, target)));
    if (!made.ok()) {
        *error = said(made, *computer);
        return false;
    }
    if (!sendPacked(*computer, package, target, info.isDir() ? QStringLiteral("PicAnnotate") : info.fileName(), progress, error))
        return false;

    if (!step(tr("Unpacking there ..."))) {
        *error = tr("Cancelled.");
        return false;
    }
    const QString name = info.fileName();
    QString unpack;
    if (windows && info.isDir()) {
        // Windows lets go of a program's files some moments after it has ended.
        unpack = QStringLiteral("$a='%1'; for($i=0; (Test-Path $a) -and $i -lt 30; $i++){ try{ Remove-Item -Recurse -Force $a }catch{ if($i -eq 29){throw}; Start-Sleep -Milliseconds 400 } }; "
                                "for($i=0; $i -lt 30; $i++){ try{ Move-Item '%2' $a; break }catch{ if($i -eq 29){throw}; Start-Sleep -Milliseconds 400 } }").arg(inHome(*computer, kApp), inHome(*computer, to));
    } else if (windows) {
        // Into the place that the installer always takes; Windows lists it among its programs.
        unpack = QStringLiteral("$p=Start-Process -Wait -PassThru -FilePath \"$PWD\\%1\" -ArgumentList '/VERYSILENT','/SUPPRESSMSGBOXES','/CURRENTUSER','/NORESTART'; "
                                "Remove-Item -Recurse -Force '%2'; exit $p.ExitCode").arg(inHome(*computer, kIncoming + QLatin1Char('/') + name), inHome(*computer, kIncoming));
    } else if (info.isDir()) {
        unpack = QStringLiteral("rm -rf %1 && mv %2 %1").arg(kApp, to);
    } else if (kind == QLatin1String("dmg")) {
        // Opened outside of the folder that is cleared afterwards, so that clearing never gets
        // to it. The system looks through every new disk, and does not let go of it meanwhile.
        unpack = QStringLiteral("cd %1 && d=$(mktemp -d /tmp/picannotate.XXXXXX) && hdiutil attach -nobrowse -readonly -noautoopen -mountpoint \"$d\" %2 >/dev/null && rm -rf new && mkdir new && "
                                "cp -R \"$d/PicAnnotate.app\" new/; ended=$?; "
                                "for i in 1 2 3 4 5 6 7 8; do hdiutil detach \"$d\" >/dev/null 2>&1 && break; sleep 1; if [ $i = 7 ]; then hdiutil detach -force \"$d\" >/dev/null 2>&1 && break; fi; done; "
                                "rmdir \"$d\" 2>/dev/null; [ $ended = 0 ] && xattr -dr com.apple.quarantine new 2>/dev/null; "
                                "cd - >/dev/null; [ $ended = 0 ] && rm -rf %3 && mv %1/new %3 && rm -rf %1").arg(kIncoming, name, kApp);
    } else if (kind == QLatin1String("deb")) {
        unpack = QStringLiteral("rm -rf %1/x && dpkg-deb -x %1/%2 %1/x && rm -rf %3 && mv %1/x/opt/picannotate %3 && rm -rf %1").arg(kIncoming, name, kApp);
    } else {
        unpack = QStringLiteral("(cd %1 && chmod +x %2 && ./%2 --appimage-extract >/dev/null) && rm -rf %3 && mv %1/squashfs-root/usr %3 && rm -rf %1").arg(kIncoming, name, kApp);
    }
    const Said unpacked = run(*computer, script(*computer, unpack), {}, 600000);
    if (!unpacked.ok()) {
        *error = tr("It could not be unpacked there: %1").arg(said(unpacked, *computer));
        return false;
    }

    if (!step(tr("Trying it ..."))) {
        *error = tr("Cancelled.");
        return false;
    }
    computer->program.clear();
    QString code;
    if (!look(computer, error, &code))
        return false;
    if (computer->isSetUp())
        return true;
    // It is there and does not start. On Linux a library is missing then, and it says which.
    QString start = windows ? QStringLiteral("& '%1\\PicAnnotate.exe' --version 2>&1 | Out-String").arg(inHome(*computer, kApp))
                            : QStringLiteral("for p in %1/bin/PicAnnotate %1/PicAnnotate %1/PicAnnotate.app/Contents/MacOS/PicAnnotate; do [ -x $p ] && ./$p --version 2>&1; done; ldd %1/bin/PicAnnotate 2>/dev/null | grep 'not found'; exit 0").arg(kApp);
    const QString says = QString::fromUtf8(run(*computer, script(*computer, start)).out).trimmed();
    if (says.contains(QLatin1String("error while loading shared libraries")) || says.contains(QLatin1String("not found"))) {
        *error = tr("PicAnnotate is there, but the system lacks some libraries. Type this there once, then press Test:\n"
                    "sudo apt install libgl1 libegl1 libfontconfig1 libfreetype6 libdbus-1-3 libx11-xcb1 libxcb1 libglib2.0-0 libpulse0 libvulkan1\n\n%1").arg(says.left(400));
    } else {
        *error = tr("PicAnnotate is there, but does not start: %1").arg(says.isEmpty() ? tr("it says nothing.") : says.left(500));
    }
    return false;
}

bool RemoteSetup::uninstall(RemoteComputer *computer, bool models, QString *error)
{
    if (computer->isSetUp()) {
        QStringList arguments{QStringLiteral("--helper-forget")};
        if (models)
            arguments << QStringLiteral("everything");
        const Said forgotten = run(*computer, RemoteComputers::commandLine(*computer, computer->program, arguments), {}, 300000);
        if (refused(forgotten)) {
            *error = said(forgotten, *computer);
            return false;
        }
    }
    const Said removed = run(*computer, script(*computer, computer->system == QLatin1String("windows")
                                                              ? QStringLiteral("foreach($a in @('%1','%2')){ for($i=0; (Test-Path $a) -and $i -lt 30; $i++){ try{ Remove-Item -Recurse -Force $a }catch{ if($i -eq 29){throw}; Start-Sleep -Milliseconds 400 } } }")
                                                                    .arg(inHome(*computer, kApp), inHome(*computer, kIncoming))
                                                              : QStringLiteral("rm -rf %1 %1.new %2").arg(kApp, kIncoming)), {}, 120000);
    if (!removed.ok()) {
        *error = said(removed, *computer);
        return false;
    }
    computer->program.clear();
    computer->version.clear();
    return true;
}

bool RemoteSetup::getCuda(const RemoteComputer &computer, const Progress &progress, QString *error)
{
    QProcess process;
    prepare(&process, computer, RemoteComputers::commandLine(computer, computer.program, {QStringLiteral("--get-cuda")}));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start();
    if (!process.waitForStarted(15000)) {
        *error = process.errorString();
        return false;
    }
    process.closeWriteChannel();
    QByteArray all;
    static const QRegularExpression part(QStringLiteral("(\\d+) of (\\d+) MB"));
    while (process.state() != QProcess::NotRunning) {
        process.waitForReadyRead(500);
        all += process.readAll();
        QRegularExpressionMatch last;
        for (auto it = part.globalMatch(QString::fromUtf8(all.right(400))); it.hasNext();)
            last = it.next();
        const double total = last.captured(2).toDouble();
        if (progress && !progress(total > 0 ? tr("Downloading CUDA there: %1 of %2 MB").arg(last.captured(1), last.captured(2)) : tr("Downloading CUDA there ..."),
                                  total > 0 ? last.captured(1).toDouble() / total : -1.0)) {
            process.kill();
            process.waitForFinished(2000);
            *error = tr("Cancelled.");
            return false;
        }
    }
    all += process.readAll();
    if (process.exitCode() == 0)
        return true;
    *error = said({process.exitCode(), all, {}}, computer);
    return false;
}
