#include "questionwordings.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>

QList<BoxQuestion> QuestionWordings::all()
{
    return {BoxQuestion::Present, BoxQuestion::Count, BoxQuestion::List,
            BoxQuestion::SideYesNo, BoxQuestion::Side, BoxQuestion::Place};
}

QString QuestionWordings::key(BoxQuestion question)
{
    switch (question) {
    case BoxQuestion::Present:
        return QStringLiteral("present");
    case BoxQuestion::Count:
        return QStringLiteral("count");
    case BoxQuestion::List:
        return QStringLiteral("list");
    case BoxQuestion::SideYesNo:
        return QStringLiteral("side_yes_no");
    case BoxQuestion::Side:
        return QStringLiteral("side");
    case BoxQuestion::Place:
        return QStringLiteral("place");
    }
    return QString();
}

bool QuestionWordings::fromKey(const QString &text, BoxQuestion *question)
{
    for (BoxQuestion one : all()) {
        if (key(one) == text) {
            *question = one;
            return true;
        }
    }
    return false;
}

// The first of the first three lists are the ones PaliGemma was pretrained with
// (paper, 3.2.5). The Hindi ones avoid words whose form depends on the gender of
// the noun, which a class name does not tell.
QStringList QuestionWordings::builtIn(BoxQuestion question, const QString &language)
{
    const bool hindi = language == QLatin1String("hi");
    switch (question) {
    case BoxQuestion::Present:
        return hindi ? QStringList{"क्या चित्र में कोई {class} है?", "क्या इस चित्र में कहीं कोई {class} मौजूद है?"}
                     : QStringList{"Is {a} in the image?", "Is there {a} in this image?",
                                   "Can you see {a} here?", "Does the image show {a}?"};
    case BoxQuestion::Count:
        return hindi ? QStringList{"चित्र में {classes} की संख्या कितनी है?", "इस चित्र में {classes} की गिनती बताइए।"}
                     : QStringList{"How many {classes}?", "How many {classes} are in the image?",
                                   "What is the number of {classes} in this image?", "Count the {classes} in the image."};
    case BoxQuestion::List:
        return hindi ? QStringList{"चित्र में कौन-कौन सी चीज़ें हैं?", "इस चित्र में दिखने वाली चीज़ों के नाम बताइए।"}
                     : QStringList{"What objects are in the image?", "Which objects can be seen in this image?",
                                   "List the objects in the image."};
    case BoxQuestion::SideYesNo:
        return hindi ? QStringList{"क्या {first}, {second} के {side} ओर है?"}
                     : QStringList{"Is the {first} to the {side} of the {second}?",
                                   "Is the {first} on the {side} side of the {second}?"};
    case BoxQuestion::Side:
        return hindi ? QStringList{"{first}, {second} के किस ओर है?"}
                     : QStringList{"Is the {first} to the left or to the right of the {second}?",
                                   "On which side of the {second} is the {first}?"};
    case BoxQuestion::Place:
        return hindi ? QStringList{"चित्र में {class} कहाँ है?", "{class} चित्र के किस हिस्से में है?"}
                     : QStringList{"Where is the {class} in the image?", "In which part of the image is the {class}?"};
    }
    return {};
}

QStringList QuestionWordings::of(BoxQuestion question, const QString &language) const
{
    const QStringList own = m_own.value(key(question) + QLatin1Char('.') + language);
    return own.isEmpty() ? builtIn(question, language) : own;
}

void QuestionWordings::set(BoxQuestion question, const QString &language, const QStringList &wordings)
{
    const QString where = key(question) + QLatin1Char('.') + language;
    if (wordings.isEmpty() || wordings == builtIn(question, language))
        m_own.remove(where);
    else
        m_own.insert(where, wordings);
}

QList<QStringList> QuestionWordings::needed(BoxQuestion question)
{
    switch (question) {
    case BoxQuestion::Present:
    case BoxQuestion::Place:
        return {{"{class}", "{a}"}};
    case BoxQuestion::Count:
        return {{"{classes}", "{class}"}};
    case BoxQuestion::List:
        return {};
    case BoxQuestion::SideYesNo:
        return {{"{first}"}, {"{second}"}, {"{side}"}};
    case BoxQuestion::Side:
        return {{"{first}"}, {"{second}"}};
    }
    return {};
}

QString QuestionWordings::problemWith(BoxQuestion question, const QString &wording)
{
    for (const QStringList &group : needed(question)) {
        bool there = false;
        for (const QString &word : group)
            there = there || wording.contains(word);
        if (!there) {
            return QCoreApplication::translate("QuestionWordings", "\"%1\" must hold %2.")
                .arg(wording, group.join(QCoreApplication::translate("QuestionWordings", " or ")));
        }
    }
    return QString();
}

QJsonObject QuestionWordings::toJson() const
{
    QJsonObject obj;
    for (auto it = m_own.constBegin(); it != m_own.constEnd(); ++it)
        obj[it.key()] = QJsonArray::fromStringList(it.value());
    return obj;
}

QuestionWordings QuestionWordings::fromJson(const QJsonObject &obj)
{
    QuestionWordings wordings;
    for (BoxQuestion question : all()) {
        for (const QString &language : languages()) {
            QStringList own;
            for (const QJsonValue &one : obj[key(question) + QLatin1Char('.') + language].toArray()) {
                if (problemWith(question, one.toString()).isEmpty())
                    own.append(one.toString());
            }
            wordings.set(question, language, own);
        }
    }
    return wordings;
}
