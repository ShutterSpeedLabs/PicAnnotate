#include "projectversions.h"

#include "parallelfor.h"

#include "../core/project.h"
#include "../remote/remotedisk.h"
#include "../core/fileio.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QTemporaryDir>

#include <algorithm>

namespace {

constexpr quint32 kMagic = 0x50415652;   // "PAVR"

QString tr(const char *text)
{
    return QCoreApplication::translate("ProjectVersions", text);
}

QString pathOf(const QString &projectFile, const QString &id)
{
    // Ids come from agents too: only what save() makes.
    if (id.isEmpty() || !std::all_of(id.begin(), id.end(), [](QChar c) { return c.isDigit() || c == QLatin1Char('-'); }))
        return QString();
    return ProjectVersions::folderFor(projectFile) + QLatin1Char('/') + id + QStringLiteral(".version");
}

struct Content
{
    QJsonObject about;
    QByteArray project;       // as in a project file
    QHash<QString, QString> prints;
};

bool readVersion(const QString &path, Content *content, bool onlyAbout)
{
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly))
        return false;
    QDataStream in(&file);
    in.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0;
    QByteArray about, project, prints;
    in >> magic;
    if (magic != kMagic)
        return false;
    in >> about;
    content->about = QJsonDocument::fromJson(about).object();
    if (onlyAbout)
        return in.status() == QDataStream::Ok && !content->about.isEmpty();
    in >> project >> prints;
    content->project = qUncompress(project);
    const QJsonObject table = QJsonDocument::fromJson(qUncompress(prints)).object();
    for (auto it = table.constBegin(); it != table.constEnd(); ++it)
        content->prints.insert(it.key(), it.value().toString());
    return in.status() == QDataStream::Ok && !content->project.isEmpty();
}

// One for each image file, or one for a whole video.
QStringList filesOf(const Project &project)
{
    if (project.isVideoSource())
        return {project.sourcePath()};
    QStringList files;
    for (int frame = 0; frame < project.frameCount(); ++frame)
        files << project.framePath(frame);
    return files;
}

bool fingerprints(const Project &project, QHash<QString, QString> *out, const ProjectVersions::Progress &progress)
{
    const QStringList files = filesOf(project);
    QVector<QString> prints(files.size());
    QString *print = prints.data();
    const bool finished = parallelFor(int(files.size()), [&](int i) { print[i] = ProjectVersions::fingerprint(files.at(i)); }, progress);
    for (int i = 0; i < files.size(); ++i)
        out->insert(project.isVideoSource() ? QFileInfo(files.at(i)).fileName() : project.frameLabel(i), prints.at(i));
    return finished;
}

} // namespace

QString ProjectVersions::folderFor(const QString &projectFile)
{
    const QFileInfo info(projectFile);
    return info.absolutePath() + QLatin1Char('/') + info.completeBaseName() + QStringLiteral(".versions");
}

QString ProjectVersions::fingerprint(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    constexpr qint64 kPart = 65536;
    QCryptographicHash hash(QCryptographicHash::Sha1);
    hash.addData(QByteArray::number(file.size()));
    if (file.size() <= 3 * kPart) {
        hash.addData(file.readAll());
    } else {
        for (qint64 at : {qint64(0), file.size() / 2, file.size() - kPart}) {
            file.seek(at);
            hash.addData(file.read(kPart));
        }
    }
    return QString::fromLatin1(hash.result().toHex());
}

QVector<ProjectVersion> ProjectVersions::list(const QString &projectFile)
{
    QVector<ProjectVersion> versions;
    if (projectFile.isEmpty())
        return versions;
    for (const QFileInfo &file : QDir(folderFor(projectFile)).entryInfoList({QStringLiteral("*.version")}, QDir::Files)) {
        Content content;
        if (!readVersion(file.filePath(), &content, true))
            continue;
        ProjectVersion one;
        one.id = file.completeBaseName();
        one.name = content.about["name"].toString();
        one.note = content.about["note"].toString();
        one.when = QDateTime::fromString(content.about["when"].toString(), Qt::ISODate);
        one.images = content.about["images"].toInt();
        one.labelled = content.about["labelled"].toInt();
        one.objects = content.about["objects"].toInt();
        versions.append(one);
    }
    std::sort(versions.begin(), versions.end(), [](const ProjectVersion &a, const ProjectVersion &b) { return a.when != b.when ? a.when > b.when : a.id > b.id; });
    return versions;
}

bool ProjectVersions::save(const Project &project, const QString &projectFile, const QString &name, const QString &note, ProjectVersion *made, QString *error, const Progress &progress)
{
    if (projectFile.isEmpty()) {
        *error = tr("Save the project first: its versions lie beside it.");
        return false;
    }
    QHash<QString, QString> prints;
    if (!fingerprints(project, &prints, progress)) {
        error->clear();
        return false;
    }
    ProjectVersion version;
    version.name = name;
    version.note = note;
    version.when = QDateTime::currentDateTime();
    version.id = version.when.toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
    version.images = project.frameCount();
    for (int frame = 0; frame < project.frameCount(); ++frame) {
        const int objects = int(project.resolvedShapes(frame).size());
        version.objects += objects;
        version.labelled += objects > 0 || project.annotationsAt(frame).hasContent() ? 1 : 0;
    }
    QTemporaryDir made1;
    const QString plain = made1.filePath(QStringLiteral("project.json"));
    if (!project.save(plain, error))
        return false;
    QFile saved(plain);
    if (!saved.open(QIODevice::ReadOnly)) {
        *error = saved.errorString();
        return false;
    }
    QJsonObject table;
    for (auto it = prints.constBegin(); it != prints.constEnd(); ++it)
        table.insert(it.key(), it.value());
    const QString path = pathOf(projectFile, version.id);
    FileIO::makePath(folderFor(projectFile));
    SaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = tr("Could not write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
        return false;
    }
    QDataStream out(&file);
    out.setVersion(QDataStream::Qt_6_0);
    out << kMagic
        << QJsonDocument(QJsonObject{{"name", name}, {"note", note}, {"when", version.when.toString(Qt::ISODateWithMs)}, {"images", version.images},
                                     {"labelled", version.labelled}, {"objects", version.objects}}).toJson(QJsonDocument::Compact)
        << qCompress(saved.readAll()) << qCompress(QJsonDocument(table).toJson(QJsonDocument::Compact));
    if (out.status() != QDataStream::Ok || !file.commit()) {
        *error = tr("Could not write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
        return false;
    }
    if (made)
        *made = version;
    return true;
}

bool ProjectVersions::open(const QString &projectFile, const QString &id, const Project &like, Project *out, QString *error)
{
    Content content;
    if (!readVersion(pathOf(projectFile, id), &content, false)) {
        *error = tr("This version cannot be read.");
        return false;
    }
    QTemporaryDir folder;
    const QString plain = folder.filePath(QStringLiteral("project.json"));
    QFile file(plain);
    if (!file.open(QIODevice::WriteOnly) || file.write(content.project) != content.project.size()) {
        *error = file.errorString();
        return false;
    }
    file.close();
    const ProjectLoadResult loaded = out->loadProject(plain, like.sourcePath());
    if (!loaded.ok) {
        *error = loaded.error;
        return false;
    }
    // Labels are kept by the number of the image, and that counts what lies there now.
    if (out->frameCount() != like.frameCount()) {
        *error = tr("There are other images in the folder than when the project was opened. Save the project, open it again, and try once more.");
        return false;
    }
    return true;
}

bool ProjectVersions::remove(const QString &projectFile, const QString &id)
{
    const QString path = pathOf(projectFile, id);
    return !path.isEmpty() && QFile::remove(path);
}

ProjectVersions::Changes ProjectVersions::compareImages(const Project &project, const QString &projectFile, const QString &id, const Progress &progress)
{
    Changes changes;
    Content content;
    QHash<QString, QString> now;
    if (!readVersion(pathOf(projectFile, id), &content, false) || !fingerprints(project, &now, progress))
        return changes;
    for (auto it = content.prints.constBegin(); it != content.prints.constEnd(); ++it) {
        const auto there = now.constFind(it.key());
        if (there == now.constEnd())
            changes.gone << it.key();
        else if (there.value() != it.value())
            changes.changed << it.key();
    }
    for (auto it = now.constBegin(); it != now.constEnd(); ++it)
        changes.isNew += content.prints.contains(it.key()) ? 0 : 1;
    changes.changed.sort();
    changes.gone.sort();
    return changes;
}
