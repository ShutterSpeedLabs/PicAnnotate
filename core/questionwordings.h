#ifndef QUESTIONWORDINGS_H
#define QUESTIONWORDINGS_H

#include <QMap>
#include <QString>
#include <QStringList>

class QJsonObject;

// The questions that can be asked about an image from its boxes alone.
enum class BoxQuestion {
    Present,      // is there one? yes or no
    Count,        // how many?
    List,         // what is there?
    SideYesNo,    // is this one left of that one? yes or no
    Side,         // on which side of that one is this one?
    Place         // in which part of the image is it?
};

// How each of them is worded, per language: several ways, so that a model learns
// to answer the question and not to recognise one sentence.
//
// {class} is the name, {a} the name with "a" or "an", {classes} the plural (in
// Hindi the form before "की संख्या", the number of);
// {first}, {second} and {side} are for questions about two objects.
class QuestionWordings
{
public:
    // The user's own, or the built-in ones where there are none.
    QStringList of(BoxQuestion question, const QString &language) const;
    // An empty list goes back to the built-in ones.
    void set(BoxQuestion question, const QString &language, const QStringList &wordings);

    bool isEmpty() const { return m_own.isEmpty(); }
    bool operator==(const QuestionWordings &other) const { return m_own == other.m_own; }

    static QStringList builtIn(BoxQuestion question, const QString &language);
    static QList<BoxQuestion> all();
    static QStringList languages() { return {QStringLiteral("en"), QStringLiteral("hi")}; }

    // The words a wording must hold, any one of each group.
    static QList<QStringList> needed(BoxQuestion question);
    // What is wrong with a wording, or nothing.
    static QString problemWith(BoxQuestion question, const QString &wording);

    // "present", "count" ...: for files and agents.
    static QString key(BoxQuestion question);
    static bool fromKey(const QString &key, BoxQuestion *question);

    QJsonObject toJson() const;
    static QuestionWordings fromJson(const QJsonObject &obj);

private:
    QMap<QString, QStringList> m_own;   // "count.en" -> wordings
};

#endif // QUESTIONWORDINGS_H
