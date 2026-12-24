#include "soundproject.h"
#include "../remote/remotedisk.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kFormat = 1;

QString tr(const char *text)
{
    return QCoreApplication::translate("SoundProject", text);
}

double rounded(double seconds)
{
    return std::round(seconds * 10000.0) / 10000.0;
}

} // namespace

bool SoundMark::operator==(const SoundMark &other) const
{
    return id == other.id && from == other.from && to == other.to && lane == other.lane && labelId == other.labelId && speaker == other.speaker && text == other.text && language == other.language
           && origin == other.origin && fields == other.fields && score == other.score;
}

QJsonObject SoundMark::toJson(const LabelSchema &schema) const
{
    QJsonObject json{{"id", id}, {"from", rounded(from)}, {"to", rounded(to)}, {"lane", lane}};
    if (const LabelClass *label = schema.findClass(labelId))
        json["class"] = label->name;
    if (!speaker.isEmpty())
        json["speaker"] = speaker;
    if (!text.isEmpty()) {
        json["text"] = text;
        origin.writeTo(&json);
    }
    if (!language.isEmpty())
        json["language"] = language;
    if (!fields.isEmpty())
        json["fields"] = QJsonObject::fromVariantMap(fields);
    if (score >= 0.0)
        json["score"] = score;
    return json;
}

SoundMark SoundMark::fromJson(const QJsonObject &json, LabelSchema *schema)
{
    SoundMark mark;
    mark.id = json["id"].toString(QUuid::createUuid().toString(QUuid::WithoutBraces));
    mark.from = json["from"].toDouble();
    mark.to = std::max(mark.from, json["to"].toDouble());
    mark.lane = std::max(0, json["lane"].toInt());
    if (const QString name = json["class"].toString(); !name.isEmpty())
        mark.labelId = schema->ensureClass(name);
    mark.speaker = json["speaker"].toString();
    mark.text = json["text"].toString();
    mark.language = json["language"].toString();
    mark.origin = TextOrigin::readFrom(json);
    mark.fields = json["fields"].toObject().toVariantMap();
    mark.score = json["score"].toDouble(-1.0);
    return mark;
}

int SoundFile::indexOf(const QString &id) const
{
    for (int i = 0; i < marks.size(); ++i) {
        if (marks.at(i).id == id)
            return i;
    }
    return -1;
}

void SoundFile::sort()
{
    std::stable_sort(marks.begin(), marks.end(), [](const SoundMark &a, const SoundMark &b) { return a.from != b.from ? a.from < b.from : a.lane < b.lane; });
}

QStringList SoundProject::suffixes()
{
    return {"wav", "mp3", "flac", "ogg", "opus", "m4a", "aac", "wma", "aiff", "aif", "mp4", "mkv", "mov", "avi", "webm"};
}

bool SoundProject::isSoundProject(const QString &path)
{
    QFile file(path);
    if (!path.endsWith(QLatin1String(".json"), Qt::CaseInsensitive) || !file.open(QIODevice::ReadOnly))
        return false;
    // Qt writes the keys in the order of the alphabet, but the file may be long.
    const QByteArray head = file.read(400), all = file.size() < 50000000 ? head + file.readAll() : head;
    return all.contains("\"picannotate_sound\"");
}

bool SoundProject::openFolder(const QString &folder, QString *error)
{
    const QDir root(folder);
    QStringList names;
    QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (suffixes().contains(QFileInfo(path).suffix().toLower()))
            names << root.relativeFilePath(path);
    }
    if (names.isEmpty()) {
        *error = tr("There are no recordings in %1. WAV, MP3, FLAC, OGG and others are opened, and the sound of videos.").arg(QDir::toNativeSeparators(folder));
        return false;
    }
    names.sort(Qt::CaseInsensitive);
    const bool same = QDir::cleanPath(folder) == m_folder;
    QVector<SoundFile> files;
    for (const QString &name : std::as_const(names)) {
        const int known = same ? indexOf(name) : -1;
        SoundFile one;
        if (known >= 0)
            one = m_files.at(known);
        one.name = name;
        files.append(one);
    }
    // Labels of recordings that are gone stay in the project.
    if (same) {
        for (const SoundFile &one : std::as_const(m_files)) {
            if (!names.contains(one.name) && one.isLabelled())
                files.append(one);
        }
    }
    m_folder = QDir::cleanPath(folder);
    m_files = files;
    m_oneFile = false;
    return true;
}

bool SoundProject::openFile(const QString &path, QString *error)
{
    const QFileInfo info(path);
    if (!info.exists()) {
        *error = tr("%1 is not there.").arg(QDir::toNativeSeparators(path));
        return false;
    }
    m_folder = info.absolutePath();
    SoundFile one;
    one.name = info.fileName();
    m_files = {one};
    m_oneFile = true;
    return true;
}

QString SoundProject::pathOf(int index) const
{
    return index < 0 || index >= m_files.size() ? QString() : QDir(m_folder).filePath(m_files.at(index).name);
}

int SoundProject::indexOf(const QString &name) const
{
    for (int i = 0; i < m_files.size(); ++i) {
        if (m_files.at(i).name == name)
            return i;
    }
    return -1;
}

QStringList SoundProject::speakers() const
{
    QStringList names;
    for (const SoundFile &file : m_files) {
        for (const SoundMark &mark : file.marks) {
            if (!mark.speaker.isEmpty() && !names.contains(mark.speaker))
                names << mark.speaker;
        }
    }
    names.sort(Qt::CaseInsensitive);
    return names;
}

bool SoundProject::save(const QString &path, QString *error) const
{
    const QDir home = QFileInfo(path).absoluteDir();
    QJsonArray files;
    for (const SoundFile &one : m_files) {
        QJsonObject json{{"name", one.name}};
        if (one.seconds > 0.0)
            json["seconds"] = rounded(one.seconds);
        if (one.done)
            json["done"] = true;
        if (!one.note.isEmpty())
            json["note"] = one.note;
        if (!one.classes.isEmpty())
            json["classes"] = QJsonArray::fromStringList(one.classes);
        QJsonArray marks;
        for (const SoundMark &mark : one.marks)
            marks.append(mark.toJson(m_classes));
        if (!marks.isEmpty())
            json["marks"] = marks;
        files.append(json);
    }
    const QJsonObject root{{"picannotate_sound", kFormat}, {"folder", m_folder}, {"folder_from_here", home.relativeFilePath(m_folder)}, {"one_file", m_oneFile}, {"classes", m_classes.toJson()},
                           {"classes_of_recordings", QJsonArray::fromStringList(m_fileClasses)}, {"lanes", QJsonArray::fromStringList(m_lanes)}, {"files", files}};
    SaveFile file(path);
    const QByteArray text = QJsonDocument(root).toJson();
    if (file.open(QIODevice::WriteOnly) && file.write(text) == text.size() && file.commit())
        return true;
    *error = tr("Could not write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
    return false;
}

bool SoundProject::load(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = tr("Could not read %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
        return false;
    }
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    if (!root.contains("picannotate_sound")) {
        *error = tr("%1 is no project of recordings.").arg(QFileInfo(path).fileName());
        return false;
    }
    if (root["picannotate_sound"].toInt() > kFormat) {
        *error = tr("%1 was written by a newer version of the program.").arg(QFileInfo(path).fileName());
        return false;
    }
    SoundProject read;
    read.m_classes = LabelSchema::fromJson(root["classes"].toArray());
    for (const QJsonValue &one : root["classes_of_recordings"].toArray())
        read.m_fileClasses << one.toString();
    QStringList lanes;
    for (const QJsonValue &one : root["lanes"].toArray())
        lanes << one.toString();
    read.setLanes(lanes);
    read.m_oneFile = root["one_file"].toBool();
    // Beside the project first, for a folder that was moved with it.
    const QString beside = QDir::cleanPath(QFileInfo(path).absoluteDir().filePath(root["folder_from_here"].toString()));
    read.m_folder = QFileInfo::exists(beside) ? beside : root["folder"].toString();
    for (const QJsonValue &value : root["files"].toArray()) {
        const QJsonObject json = value.toObject();
        SoundFile one;
        one.name = json["name"].toString();
        one.seconds = json["seconds"].toDouble();
        one.done = json["done"].toBool();
        one.note = json["note"].toString();
        for (const QJsonValue &name : json["classes"].toArray())
            one.classes << name.toString();
        for (const QJsonValue &mark : json["marks"].toArray())
            one.marks.append(SoundMark::fromJson(mark.toObject(), &read.m_classes));
        one.sort();
        read.m_files.append(one);
    }
    // Recordings that came into the folder since.
    if (!read.m_oneFile) {
        QString none;
        read.openFolder(read.m_folder, &none);
    }
    *this = read;
    return true;
}
