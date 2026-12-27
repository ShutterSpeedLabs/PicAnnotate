#ifndef LABELSCHEMA_H
#define LABELSCHEMA_H

#include "keypointtemplate.h"
#include "labelclass.h"

#include <QVector>

class QJsonArray;
class QJsonObject;

class LabelSchema
{
public:
    const QVector<LabelClass> &classes() const { return m_classes; }

    int addClass(const QString &name, const QColor &color);
    int addClass(const QString &name, const QColor &color, ShapeTypeFlags allowedTypes,
                 const QString &keypointTemplateId = QString());
    bool removeClass(int id);

    // Restores a class at a specific position. Class order is not cosmetic — it
    // determines COCO category ids and YOLO class indices — so undoing a removal
    // has to put the class back where it was, not append it.
    bool insertClassAt(int index, const LabelClass &label);

    // The one place class colours are generated. Both manual and imported classes
    // use it, so a project's labels stay visually consistent however they arrived.
    static QColor suggestedColorForIndex(int index);

    bool renameClass(int id, const QString &name);
    bool setClassColor(int id, const QColor &color);
    bool setClassAllowedTypes(int id, ShapeTypeFlags allowedTypes);
    bool setClassKeypointTemplate(int id, const QString &templateId);
    bool setClassWords(int id, const ClassWords &words);
    bool setClassFields(int id, const QVector<ClassField> &fields);
    // False when it would become its own ancestor.
    bool setClassParent(int id, int parentId);
    // "vehicle > car > van"; just the name for a class without a parent.
    QString pathOf(int id) const;
    // Whether `id` is `ancestor`, or a kind of it.
    bool isKindOf(int id, int ancestor) const;
    int depthOf(int id) const;
    // Every parent followed by its kinds, otherwise in the order they were made.
    QVector<int> treeOrder() const;

    const LabelClass *findClass(int id) const;
    const LabelClass *findClassByName(const QString &name) const;
    // Also by what it is called in training sets, and by its synonyms: what a model
    // found as "pedestrian" belongs to the class "ped_01" that is called so.
    const LabelClass *findClassByAnyName(const QString &name) const;

    // Returns the existing class with this name, or creates one. Used by every
    // importer so a dataset's category list merges instead of duplicating.
    int ensureClass(const QString &name, ShapeTypeFlags allowedTypes = AllShapeTypes,
                    const QString &keypointTemplateId = QString());

    // These classes after a step from `from` to `to` was undone or done again. Classes are
    // also made and changed without a step, so only what the step itself changed becomes as
    // in `to`; the rest stays as it is here.
    LabelSchema afterStep(const LabelSchema &from, const LabelSchema &to) const;
    // The same for one class that was edited from `from` to `to`. A name that another class
    // has got since then is left alone. False when the class is not here.
    bool stepClass(const LabelClass &from, const LabelClass &to);
    // Numbers that `other` has given to classes are not given again: undo, the history of an
    // image and earlier exports still know them.
    void keepNumbersOf(const LabelSchema &other);

    // Classes in declaration order, as the label panel lists them.
    QVector<int> orderedClassIds() const;
    int classIndex(int id) const;

    // The class's stable export index (YOLO class index, COCO category id - 1),
    // or -1 for an unknown id. Unlike classIndex() this never shifts.
    int exportIndex(int id) const;
    // One past the highest export index in use: YOLO's `nc`.
    int exportClassCount() const;
    // Names by export index, with "unused_N" where a removed class used to be,
    // so the list lines up with the indices.
    QStringList exportClassNames() const;

    const QVector<KeypointTemplate> &keypointTemplates() const { return m_keypointTemplates; }
    void addKeypointTemplate(const KeypointTemplate &tmpl);
    const KeypointTemplate *findKeypointTemplate(const QString &id) const;

    // Template a shape of the given class should use. Falls back to COCO-17 so
    // skeletons always have names and edges to draw and export with.
    KeypointTemplate templateForClass(int labelId) const;

    // Legacy array form: classes only, no keypoint templates.
    QJsonArray toJson() const;
    static LabelSchema fromJson(const QJsonArray &array);

    QJsonObject toJsonObject() const;
    static LabelSchema fromJsonObject(const QJsonObject &obj);

private:
    // Gives classes from older projects (no stored index) their list position,
    // and repairs duplicates.
    void normalizeExportIndices();

    QVector<LabelClass> m_classes;
    QVector<KeypointTemplate> m_keypointTemplates;
    int m_nextId = 0;
    // Never decreases, so an index freed by removing a class is not reused.
    int m_nextExportIndex = 0;
};

#endif // LABELSCHEMA_H
