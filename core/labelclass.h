#ifndef LABELCLASS_H
#define LABELCLASS_H

#include "annoshape.h"

#include <QColor>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>

class QJsonObject;

// What a class is called in the prompts and questions of a training set, where
// "ped_occl_01" would teach a model nothing. Everything is optional.
struct ClassWords
{
    QString name;            // instead of the class's own name
    QString plural;          // when adding an "s" is not right; the same as the
                             // name for what nobody counts, such as vegetation
    QStringList synonyms;    // other words for it, used in questions only
    QMap<QString, QString> translations;   // language code -> name
    QMap<QString, QString> translatedPlurals;   // when it is not worked out right

    bool isEmpty() const
    {
        return name.isEmpty() && plural.isEmpty() && synonyms.isEmpty() && translations.isEmpty()
               && translatedPlurals.isEmpty();
    }
    bool operator==(const ClassWords &other) const
    {
        return name == other.name && plural == other.plural && synonyms == other.synonyms
               && translations == other.translations && translatedPlurals == other.translatedPlurals;
    }

    QJsonObject toJson() const;
    static ClassWords fromJson(const QJsonObject &obj);
};

// Something that is said about every object of a class: its colour, whether it is
// damaged, how many wheels it has. The value lies in the shape's attributes, under the
// field's name: true or false, one of the choices, a number or a text.
struct ClassField
{
    enum class Kind { YesNo, Choice, Number, Text };

    QString name;
    Kind kind = Kind::Choice;
    QStringList choices;       // for Choice
    bool mayChange = false;    // on a track, from keyframe to keyframe, such as "braking"
    // Only asked for when another field has a value: "plate visible = yes". Empty: always.
    QString onlyWhen;

    bool operator==(const ClassField &other) const
    {
        return name == other.name && kind == other.kind && choices == other.choices && mayChange == other.mayChange
               && onlyWhen == other.onlyWhen;
    }

    // `value` as this field keeps it, from a text, a number or a truth value; invalid
    // when it is none that the field can have.
    QVariant accepted(const QVariant &value) const;
    // Whether it is asked for when the other fields are as in `values`.
    bool applies(const QVariantMap &values) const;
    // "other field = value" apart; false when it is not written so.
    static bool readCondition(const QString &text, QString *field, QString *value);
    // A name that a field may have: not empty, and none that shapes use for other things.
    static bool isGoodName(const QString &name);

    static QString kindToString(Kind kind);
    static Kind kindFromString(const QString &s);
    QJsonObject toJson() const;
    static ClassField fromJson(const QJsonObject &obj);
};

struct LabelClass
{
    int id = -1;
    QString name;
    QColor color;

    // Which geometries this class may be drawn with. Mirrors how Label Studio
    // binds a label set to one control tag; AllShapeTypes keeps the pre-existing
    // "any label on any shape" behaviour for older projects.
    ShapeTypeFlags allowedTypes = AllShapeTypes;

    // The class this one is a kind of: a van is a car, and a car a vehicle. -1 for none.
    int parentId = -1;

    // Skeleton layout used when this class is drawn as a Skeleton. Empty means
    // "fall back to the built-in COCO-17 template".
    QString keypointTemplateId;

    // YOLO class index / COCO category id - 1 this class exports with. Set
    // once when the class is created and never renumbered, so removing or
    // reordering classes does not change what earlier exports' ids mean.
    int exportIndex = -1;

    ClassWords words;

    QVector<ClassField> fields;
    const ClassField *field(const QString &fieldName) const;
    // Fields of this class that `shape` has no value for.
    QStringList emptyFields(const AnnoShape &shape) const;

    // The class's name in a training set, in a language or, without one, in the
    // language of the class names. Empty when it has none in that language.
    QString trainingName(const QString &language = QString()) const;
    // In Hindi the form that goes before "की संख्या", the number of.
    QString trainingPlural(const QString &language = QString()) const;
    // "How many vegetation?" is not a question.
    bool isCountable() const;
    // `name`, one of this class's names, as a sentence needs it: "a car",
    // "an umbrella", "vegetation".
    QString withArticle(const QString &name) const;

    bool allows(ShapeType type) const { return allowedTypes.testFlag(shapeTypeToFlag(type)); }

    QJsonObject toJson() const;
    static LabelClass fromJson(const QJsonObject &obj);
};

#endif // LABELCLASS_H
