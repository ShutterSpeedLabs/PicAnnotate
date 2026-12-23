#ifndef LABELCLASS_H
#define LABELCLASS_H

#include "annoshape.h"

#include <QColor>
#include <QMap>
#include <QString>
#include <QStringList>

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

struct LabelClass
{
    int id = -1;
    QString name;
    QColor color;

    // Which geometries this class may be drawn with. Mirrors how Label Studio
    // binds a label set to one control tag; AllShapeTypes keeps the pre-existing
    // "any label on any shape" behaviour for older projects.
    ShapeTypeFlags allowedTypes = AllShapeTypes;

    // Skeleton layout used when this class is drawn as a Skeleton. Empty means
    // "fall back to the built-in COCO-17 template".
    QString keypointTemplateId;

    // YOLO class index / COCO category id - 1 this class exports with. Set
    // once when the class is created and never renumbered, so removing or
    // reordering classes does not change what earlier exports' ids mean.
    int exportIndex = -1;

    ClassWords words;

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
