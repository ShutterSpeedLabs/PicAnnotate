#ifndef SOUNDPROJECT_H
#define SOUNDPROJECT_H

#include "imagetext.h"
#include "labelschema.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

// Labels on recordings: what is heard from when to when, who speaks, and what is said.

struct SoundMark
{
    QString id;
    double from = 0.0;          // seconds
    double to = 0.0;
    int lane = 0;
    int labelId = -1;           // class; -1 for none
    QString speaker;
    QString text;               // what is said
    QString language;
    TextOrigin origin;          // a text that a model wrote is a draft until it is checked
    QVariantMap fields;         // of the class
    double score = -1.0;        // of a model; -1 for marks by hand

    double seconds() const { return to - from; }
    bool operator==(const SoundMark &other) const;
    QJsonObject toJson(const LabelSchema &schema) const;
    static SoundMark fromJson(const QJsonObject &json, LabelSchema *schema);
};

struct SoundFile
{
    QString name;               // relative to the folder
    double seconds = 0.0;       // 0 until it was opened once
    QVector<SoundMark> marks;   // in the order of time
    QStringList classes;        // of the recording as a whole
    bool done = false;
    QString note;

    bool isLabelled() const { return !marks.isEmpty() || !classes.isEmpty() || done; }
    bool operator==(const SoundFile &other) const
    {
        return name == other.name && marks == other.marks && classes == other.classes && done == other.done && note == other.note;
    }
    int indexOf(const QString &id) const;
    void sort();
};

// A folder of recordings with their labels. A project of its own beside those of images; it
// can also be the sound of one video.
class SoundProject
{
public:
    static QStringList suffixes();
    static bool isSoundProject(const QString &file);

    // Every recording in the folder and below. Labels of files that are there already stay.
    bool openFolder(const QString &folder, QString *error);
    bool openFile(const QString &file, QString *error);
    bool load(const QString &file, QString *error);
    bool save(const QString &file, QString *error) const;

    QString folder() const { return m_folder; }
    QString pathOf(int index) const;
    int count() const { return int(m_files.size()); }
    const SoundFile &file(int index) const { return m_files.at(index); }
    void setFile(int index, const SoundFile &file) { m_files[index] = file; }
    int indexOf(const QString &name) const;

    LabelSchema &classes() { return m_classes; }
    const LabelSchema &classes() const { return m_classes; }
    // Of whole recordings.
    const QStringList &fileClasses() const { return m_fileClasses; }
    void setFileClasses(const QStringList &names) { m_fileClasses = names; }
    // Lines below each other on which marks lie: "speech", "noises".
    const QStringList &lanes() const { return m_lanes; }
    void setLanes(const QStringList &names) { m_lanes = names.isEmpty() ? QStringList{QString()} : names; }
    // Names of speakers that were used, in the order of the alphabet.
    QStringList speakers() const;

private:
    QString m_folder;
    bool m_oneFile = false;
    QVector<SoundFile> m_files;
    LabelSchema m_classes;
    QStringList m_fileClasses;
    QStringList m_lanes{QStringLiteral("speech"), QStringLiteral("sounds")};
};

#endif // SOUNDPROJECT_H
