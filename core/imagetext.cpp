#include "imagetext.h"

#include <QLocale>

bool ImageText::isEmpty() const
{
    if (kind == Kind::Question)
        return text.trimmed().isEmpty() || answer.trimmed().isEmpty();
    return text.trimmed().isEmpty();
}

bool ImageText::operator==(const ImageText &other) const
{
    return kind == other.kind && text == other.text && answer == other.answer
           && language == other.language;
}

QString ImageText::kindToString(Kind kind)
{
    switch (kind) {
    case Kind::Caption:
        return QStringLiteral("caption");
    case Kind::Question:
        return QStringLiteral("question");
    case Kind::Ocr:
        return QStringLiteral("ocr");
    }
    return QStringLiteral("caption");
}

ImageText::Kind ImageText::kindFromString(const QString &text)
{
    if (text == QLatin1String("question"))
        return Kind::Question;
    if (text == QLatin1String("ocr"))
        return Kind::Ocr;
    return Kind::Caption;
}

QJsonObject ImageText::toJson() const
{
    QJsonObject obj;
    obj["kind"] = kindToString(kind);
    obj["text"] = text;
    if (kind == Kind::Question)
        obj["answer"] = answer;
    obj["lang"] = language;
    return obj;
}

ImageText ImageText::fromJson(const QJsonObject &obj)
{
    ImageText entry;
    entry.kind = kindFromString(obj["kind"].toString());
    entry.text = obj["text"].toString();
    entry.answer = obj["answer"].toString();
    entry.language = obj["lang"].toString(QStringLiteral("en"));
    return entry;
}

bool ShapeText::operator==(const ShapeText &other) const
{
    return kind == other.kind && text == other.text && language == other.language;
}

QJsonObject ShapeText::toJson() const
{
    QJsonObject obj;
    obj["kind"] = kind == Kind::Words ? QStringLiteral("words") : QStringLiteral("description");
    obj["text"] = text;
    obj["lang"] = language;
    return obj;
}

ShapeText ShapeText::fromJson(const QJsonObject &obj)
{
    ShapeText entry;
    entry.kind = obj["kind"].toString() == QLatin1String("words") ? Kind::Words : Kind::Description;
    entry.text = obj["text"].toString();
    entry.language = obj["lang"].toString(QStringLiteral("en"));
    return entry;
}

QString languageDisplayName(const QString &code)
{
    // QLocale knows the English names of languages; a code it does not know
    // is shown as typed.
    const QLocale locale(code);
    if (locale.language() == QLocale::C || code.isEmpty())
        return code;
    const QString name = QLocale::languageToString(locale.language());
    return name.isEmpty() ? code : name;
}
