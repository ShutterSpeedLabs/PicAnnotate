#include "labelclass.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>

namespace {

// The plural of an English noun phrase, by its last word. Right for the names
// classes usually have; ClassWords::plural is for the rest.
QString englishPlural(const QString &name)
{
    static const QHash<QString, QString> kIrregular{
        {"person", "people"}, {"man", "men"}, {"woman", "women"}, {"child", "children"}, {"foot", "feet"},
        {"tooth", "teeth"}, {"mouse", "mice"}, {"knife", "knives"}, {"leaf", "leaves"}, {"shelf", "shelves"},
        {"sheep", "sheep"}, {"deer", "deer"}, {"fish", "fish"}, {"aircraft", "aircraft"}, {"scissors", "scissors"},
        {"skis", "skis"}, {"pants", "pants"}, {"glasses", "glasses"}, {"vegetation", "vegetation"},
        {"terrain", "terrain"}, {"sky", "sky"}, {"traffic", "traffic"}, {"luggage", "luggage"}, {"broccoli", "broccoli"},
        {"people", "people"}, {"men", "men"}, {"women", "women"}, {"children", "children"}};
    const qsizetype space = name.lastIndexOf(QLatin1Char(' '));
    const QString before = name.left(space + 1);
    const QString word = name.mid(space + 1);
    const QString lower = word.toLower();
    if (kIrregular.contains(lower))
        return before + kIrregular.value(lower);
    // "cars" is one already; "bus", "glass" and "iris" are not.
    static const QRegularExpression plural(QStringLiteral("[^sui]s$"));
    if (plural.match(lower).hasMatch())
        return name;
    static const QRegularExpression hissing(QStringLiteral("(s|x|z|ch|sh)$"));
    static const QRegularExpression consonantY(QStringLiteral("[^aeiou]y$"));
    if (hissing.match(lower).hasMatch())
        return name + QStringLiteral("es");
    if (consonantY.match(lower).hasMatch())
        return name.chopped(1) + QStringLiteral("ies");
    return name + QLatin1Char('s');
}

// "कार" -> "कारों": the form Hindi uses before "की संख्या". It ends in the same
// way whatever the gender of the noun, which nobody has told us.
QString hindiPlural(const QString &name)
{
    if (name.isEmpty())
        return name;
    static const QStringList kKeepTheVowel{"महिला", "माता", "नेता", "अभिनेता", "बालिका", "नौका"};
    const QString last = name.section(QLatin1Char(' '), -1);
    const QString most = name.chopped(1);
    if (kKeepTheVowel.contains(last))
        return name + QStringLiteral("ओं");
    switch (name.back().unicode()) {
    case 0x093E:   // aa: कुत्ता -> कुत्तों
    case 0x0947:   // e: चश्मे -> चश्मों
        return most + QStringLiteral("ों");
    case 0x093F:   // i: व्यक्ति -> व्यक्तियों
        return name + QStringLiteral("यों");
    case 0x0940:   // ii: गाड़ी -> गाड़ियों
        return most + QStringLiteral("ियों");
    case 0x0908:   // a vowel of its own: भाई -> भाइयों
        return most + QStringLiteral("इयों");
    case 0x0941:   // u and uu: वस्तु -> वस्तुओं
        return name + QStringLiteral("ओं");
    case 0x0942:
        return most + QStringLiteral("ुओं");
    default:
        break;
    }
    // A consonant takes the ending; anything else, such as "ऑटो", stays as it is.
    const ushort letter = name.back().unicode();
    const bool consonant = (letter >= 0x0915 && letter <= 0x0939) || letter == 0x093C
                           || (letter >= 0x0958 && letter <= 0x095F);
    return consonant ? name + QStringLiteral("ों") : name;
}

} // namespace

QJsonObject ClassWords::toJson() const
{
    QJsonObject obj;
    if (!name.isEmpty())
        obj["name"] = name;
    if (!plural.isEmpty())
        obj["plural"] = plural;
    if (!synonyms.isEmpty())
        obj["synonyms"] = QJsonArray::fromStringList(synonyms);
    if (!translations.isEmpty()) {
        QJsonObject list;
        for (auto it = translations.constBegin(); it != translations.constEnd(); ++it)
            list[it.key()] = it.value();
        obj["translations"] = list;
    }
    if (!translatedPlurals.isEmpty()) {
        QJsonObject list;
        for (auto it = translatedPlurals.constBegin(); it != translatedPlurals.constEnd(); ++it)
            list[it.key()] = it.value();
        obj["translatedPlurals"] = list;
    }
    return obj;
}

ClassWords ClassWords::fromJson(const QJsonObject &obj)
{
    ClassWords words;
    words.name = obj["name"].toString();
    words.plural = obj["plural"].toString();
    for (const QJsonValue &one : obj["synonyms"].toArray())
        words.synonyms.append(one.toString());
    const QJsonObject list = obj["translations"].toObject();
    for (auto it = list.constBegin(); it != list.constEnd(); ++it)
        words.translations.insert(it.key(), it->toString());
    const QJsonObject plurals = obj["translatedPlurals"].toObject();
    for (auto it = plurals.constBegin(); it != plurals.constEnd(); ++it)
        words.translatedPlurals.insert(it.key(), it->toString());
    return words;
}

QString LabelClass::trainingName(const QString &language) const
{
    if (!language.isEmpty() && language != QLatin1String("en"))
        return words.translations.value(language);
    return words.name.isEmpty() ? name : words.name;
}

QString LabelClass::trainingPlural(const QString &language) const
{
    if (!language.isEmpty() && language != QLatin1String("en")) {
        const QString given = words.translatedPlurals.value(language);
        const QString name = trainingName(language);
        return !given.isEmpty() ? given : language == QLatin1String("hi") ? hindiPlural(name) : name;
    }
    return words.plural.isEmpty() ? englishPlural(trainingName()) : words.plural;
}

bool LabelClass::isCountable() const
{
    static const QStringList kSameForMany{"sheep", "deer", "fish", "aircraft", "people", "men", "women", "children"};
    const QString plural = trainingPlural();
    return plural != trainingName() || plural.endsWith(QLatin1Char('s'))
           || kSameForMany.contains(plural.section(QLatin1Char(' '), -1).toLower());
}

QString LabelClass::withArticle(const QString &text) const
{
    static const QStringList kOneOfMany{"sheep", "deer", "fish", "aircraft"};
    const QString plural = trainingPlural();
    if (text.isEmpty() || (plural == trainingName()
                           && !kOneOfMany.contains(plural.section(QLatin1Char(' '), -1).toLower()))) {
        return text;
    }
    // By sound: "a unicycle", "an hour", "an SUV".
    static const QRegularExpression soundsLikeConsonant(
        QStringLiteral("^(uni([^mn]|$)|use|usu|uti|eu|one)"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression soundsLikeVowel(QStringLiteral("^([aeiouAEIOU]|hour|heir|[FHLMNRSX][A-Z]{1,2}\\b)"));
    const bool an = soundsLikeVowel.match(text).hasMatch() && !soundsLikeConsonant.match(text).hasMatch();
    return (an ? QStringLiteral("an ") : QStringLiteral("a ")) + text;
}

QJsonObject LabelClass::toJson() const
{
    QJsonObject obj;
    obj["id"] = id;
    obj["name"] = name;
    obj["color"] = color.name();
    obj["allowedTypes"] = static_cast<int>(allowedTypes);
    if (!keypointTemplateId.isEmpty())
        obj["keypointTemplateId"] = keypointTemplateId;
    if (exportIndex >= 0)
        obj["exportIndex"] = exportIndex;
    if (!words.isEmpty())
        obj["words"] = words.toJson();
    return obj;
}

LabelClass LabelClass::fromJson(const QJsonObject &obj)
{
    LabelClass label;
    label.id = obj["id"].toInt(-1);
    label.name = obj["name"].toString();
    label.color = QColor(obj["color"].toString());
    // Projects saved before per-class type restrictions existed allowed every
    // geometry, so that is the right default when the field is absent.
    label.allowedTypes = ShapeTypeFlags(obj["allowedTypes"].toInt(AllShapeTypes));
    label.keypointTemplateId = obj["keypointTemplateId"].toString();
    // Absent in older projects; LabelSchema assigns their list position, which
    // is what exports used then.
    label.exportIndex = obj["exportIndex"].toInt(-1);
    label.words = ClassWords::fromJson(obj["words"].toObject());
    return label;
}
