#ifndef TEXTPROJECT_H
#define TEXTPROJECT_H

#include "imagetext.h"

#include <QString>
#include <QStringList>
#include <QVector>

// Questions with answers about the texts of a folder, to train language models with.

struct TextPair
{
    QString id;
    QString question;
    QString answer;
    QString language = QStringLiteral("en");
    TextOrigin origin;          // one that a model wrote is a draft until somebody has checked it

    static TextPair make(const QString &question, const QString &answer, const QString &language, const TextOrigin &origin = {});
    bool isComplete() const { return !question.trimmed().isEmpty() && !answer.trimmed().isEmpty(); }
    bool operator==(const TextPair &other) const;
    QJsonObject toJson() const;
    static TextPair fromJson(const QJsonObject &json);
};

struct TextFile
{
    QString name;               // relative to the folder
    QVector<TextPair> pairs;
    bool done = false;

    int drafts() const;
    bool operator==(const TextFile &other) const { return name == other.name && pairs == other.pairs && done == other.done; }
};

// A folder of texts. A project of its own beside those of images and of recordings; the texts
// themselves stay where they are and are only read.
class TextProject
{
public:
    static QStringList suffixes();
    static bool isTextProject(const QString &file);
    // The texts in the folder and below; not licences and the like, and no tables of numbers.
    static QStringList textsIn(const QString &folder);
    // Where the project of a folder is kept: "handbook questions.json" beside "handbook".
    static QString besideName(const QString &folder);

    // What is written about texts that are there already stays.
    bool openFolder(const QString &folder, QString *error);
    bool load(const QString &file, QString *error);
    bool save(const QString &file, QString *error) const;

    QString folder() const { return m_folder; }
    QString pathOf(int index) const;
    QString textOf(int index, QString *error = nullptr) const;
    int count() const { return int(m_files.size()); }
    const TextFile &file(int index) const { return m_files.at(index); }
    void setFile(int index, const TextFile &file) { m_files[index] = file; }
    int indexOf(const QString &name) const;
    int pairCount() const;
    int draftCount() const;

private:
    QString m_folder;
    QVector<TextFile> m_files;
};

#endif // TEXTPROJECT_H
