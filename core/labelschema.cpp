#include "labelschema.h"

#include <algorithm>
#include <functional>

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>

// Golden-angle hue stepping keeps consecutive classes far apart on the wheel,
// which matters more than hitting exact hues when one frame holds many labels.
// Value stays high and saturation moderate so every colour reads against the
// near-black canvas. Kept here rather than in ui/theme so core stays standalone.
QColor LabelSchema::suggestedColorForIndex(int index)
{
    const int hue = (index * 137 + 12) % 360;
    const int saturation = (index % 2 == 0) ? 165 : 200;
    const int value = (index % 3 == 0) ? 245 : 225;
    return QColor::fromHsv(hue, saturation, value);
}

int LabelSchema::addClass(const QString &name, const QColor &color)
{
    return addClass(name, color, AllShapeTypes);
}

int LabelSchema::addClass(const QString &name, const QColor &color, ShapeTypeFlags allowedTypes,
                          const QString &keypointTemplateId)
{
    LabelClass label;
    label.id = m_nextId++;
    label.name = name;
    label.color = color;
    label.allowedTypes = allowedTypes;
    label.keypointTemplateId = keypointTemplateId;
    label.exportIndex = m_nextExportIndex++;
    m_classes.append(label);
    return label.id;
}

bool LabelSchema::removeClass(int id)
{
    for (int i = 0; i < m_classes.size(); ++i) {
        if (m_classes.at(i).id == id) {
            m_classes.removeAt(i);
            return true;
        }
    }
    return false;
}

bool LabelSchema::insertClassAt(int index, const LabelClass &label)
{
    if (label.id < 0 || findClass(label.id))
        return false;

    LabelClass restored = label;
    bool indexTaken = restored.exportIndex < 0;
    for (const LabelClass &existing : m_classes)
        indexTaken = indexTaken || existing.exportIndex == restored.exportIndex;
    if (indexTaken)
        restored.exportIndex = m_nextExportIndex;
    m_nextExportIndex = qMax(m_nextExportIndex, restored.exportIndex + 1);

    m_classes.insert(qBound(0, index, m_classes.size()), restored);
    m_nextId = qMax(m_nextId, label.id + 1);
    return true;
}

bool LabelSchema::renameClass(int id, const QString &name)
{
    for (LabelClass &label : m_classes) {
        if (label.id == id) {
            label.name = name;
            return true;
        }
    }
    return false;
}

bool LabelSchema::setClassWords(int id, const ClassWords &words)
{
    for (LabelClass &label : m_classes) {
        if (label.id == id) {
            label.words = words;
            return true;
        }
    }
    return false;
}

bool LabelSchema::setClassFields(int id, const QVector<ClassField> &fields)
{
    for (LabelClass &label : m_classes) {
        if (label.id == id) {
            label.fields = fields;
            return true;
        }
    }
    return false;
}

bool LabelSchema::setClassParent(int id, int parentId)
{
    if (parentId >= 0 && (!findClass(parentId) || isKindOf(parentId, id)))
        return false;
    for (LabelClass &label : m_classes) {
        if (label.id == id) {
            label.parentId = parentId;
            return true;
        }
    }
    return false;
}

bool LabelSchema::isKindOf(int id, int ancestor) const
{
    // A file may hold a ring of parents; it is followed no further than there are classes.
    for (qsizetype step = 0; id >= 0 && step <= m_classes.size(); ++step) {
        if (id == ancestor)
            return true;
        const LabelClass *label = findClass(id);
        id = label ? label->parentId : -1;
    }
    return false;
}

int LabelSchema::depthOf(int id) const
{
    int depth = 0;
    const LabelClass *label = findClass(id);
    while (label && label->parentId >= 0 && findClass(label->parentId) && depth < m_classes.size()) {
        label = findClass(label->parentId);
        ++depth;
    }
    return depth;
}

QString LabelSchema::pathOf(int id) const
{
    QStringList names;
    const LabelClass *label = findClass(id);
    while (label && names.size() <= m_classes.size()) {
        names.prepend(label->name);
        label = label->parentId >= 0 ? findClass(label->parentId) : nullptr;
    }
    return names.join(QStringLiteral(" > "));
}

QVector<int> LabelSchema::treeOrder() const
{
    QVector<int> order;
    const std::function<void(int)> take = [&](int parent) {
        for (const LabelClass &label : m_classes) {
            const int above = label.parentId >= 0 && findClass(label.parentId) ? label.parentId : -1;
            if (above == parent && !order.contains(label.id)) {
                order.append(label.id);
                take(label.id);
            }
        }
    };
    take(-1);
    // Those in a ring of parents hang nowhere.
    for (const LabelClass &label : m_classes) {
        if (!order.contains(label.id))
            order.append(label.id);
    }
    return order;
}

bool LabelSchema::setClassColor(int id, const QColor &color)
{
    for (LabelClass &label : m_classes) {
        if (label.id == id) {
            label.color = color;
            return true;
        }
    }
    return false;
}

bool LabelSchema::setClassAllowedTypes(int id, ShapeTypeFlags allowedTypes)
{
    for (LabelClass &label : m_classes) {
        if (label.id == id) {
            label.allowedTypes = allowedTypes;
            return true;
        }
    }
    return false;
}

bool LabelSchema::setClassKeypointTemplate(int id, const QString &templateId)
{
    for (LabelClass &label : m_classes) {
        if (label.id == id) {
            label.keypointTemplateId = templateId;
            return true;
        }
    }
    return false;
}

const LabelClass *LabelSchema::findClass(int id) const
{
    for (const LabelClass &label : m_classes) {
        if (label.id == id)
            return &label;
    }
    return nullptr;
}

const LabelClass *LabelSchema::findClassByName(const QString &name) const
{
    for (const LabelClass &label : m_classes) {
        if (label.name.compare(name, Qt::CaseInsensitive) == 0)
            return &label;
    }
    return nullptr;
}

const LabelClass *LabelSchema::findClassByAnyName(const QString &name) const
{
    if (const LabelClass *label = findClassByName(name))
        return label;
    for (const LabelClass &label : m_classes) {
        if (label.words.name.compare(name, Qt::CaseInsensitive) == 0 || label.words.synonyms.contains(name, Qt::CaseInsensitive))
            return &label;
    }
    return nullptr;
}

int LabelSchema::ensureClass(const QString &name, ShapeTypeFlags allowedTypes,
                            const QString &keypointTemplateId)
{
    for (LabelClass &label : m_classes) {
        if (label.name.compare(name, Qt::CaseInsensitive) != 0)
            continue;

        // An existing class widens to accept the imported geometry rather than
        // rejecting it, and adopts a keypoint template if it had none.
        label.allowedTypes |= allowedTypes;
        if (label.keypointTemplateId.isEmpty() && !keypointTemplateId.isEmpty())
            label.keypointTemplateId = keypointTemplateId;
        return label.id;
    }

    return addClass(name, suggestedColorForIndex(m_classes.size()),
                    allowedTypes, keypointTemplateId);
}

namespace {

// `now` with what differs between `from` and `to` as it is in `to`.
LabelClass classAfterStep(const LabelClass &now, const LabelClass &from, const LabelClass &to)
{
    const QJsonObject before = from.toJson();
    const QJsonObject after = to.toJson();
    QJsonObject result = now.toJson();
    const QStringList keys = before.keys() + after.keys();
    for (const QString &key : keys) {
        if (before.value(key) == after.value(key))
            continue;
        if (after.contains(key))
            result.insert(key, after.value(key));
        else
            result.remove(key);
    }
    return LabelClass::fromJson(result);
}

} // namespace

bool LabelSchema::stepClass(const LabelClass &from, const LabelClass &to)
{
    const int at = classIndex(to.id);
    if (at < 0)
        return false;
    LabelClass result = classAfterStep(m_classes.at(at), from, to);
    const bool taken = std::any_of(m_classes.cbegin(), m_classes.cend(), [&result](const LabelClass &other) {
        return other.id != result.id && other.name.compare(result.name, Qt::CaseInsensitive) == 0;
    });
    if (taken)
        result.name = m_classes.at(at).name;
    if (result.parentId >= 0 && isKindOf(result.parentId, result.id))
        result.parentId = m_classes.at(at).parentId;
    m_classes[at] = result;
    return true;
}

LabelSchema LabelSchema::afterStep(const LabelSchema &from, const LabelSchema &to) const
{
    const auto templatesOf = [](const LabelSchema &schema) {
        QJsonArray list;
        for (const KeypointTemplate &tmpl : schema.m_keypointTemplates)
            list.append(tmpl.toJson());
        return list;
    };
    if (toJson() == from.toJson() && templatesOf(*this) == templatesOf(from)) {
        // Nothing came between, so it is `to` exactly, in its order.
        LabelSchema result = to;
        result.m_nextId = qMax(m_nextId, to.m_nextId);
        return result;
    }

    LabelSchema result = *this;
    for (const LabelClass &was : from.m_classes) {
        if (!to.findClass(was.id))
            result.removeClass(was.id);
    }
    for (int i = 0; i < to.m_classes.size(); ++i) {
        const LabelClass &wanted = to.m_classes.at(i);
        const LabelClass *was = from.findClass(wanted.id);
        const int at = result.classIndex(wanted.id);
        if (!was && at < 0) {
            result.insertClassAt(i, wanted);
        } else if (was && at >= 0) {
            // Its name may be the step's, and its colour somebody's choice since then.
            result.m_classes[at] = classAfterStep(result.m_classes.at(at), *was, wanted);
        }
    }
    for (const KeypointTemplate &tmpl : to.m_keypointTemplates) {
        const KeypointTemplate *was = from.findKeypointTemplate(tmpl.id);
        if (!was || was->toJson() != tmpl.toJson())
            result.addKeypointTemplate(tmpl);
    }
    result.m_keypointTemplates.removeIf([&](const KeypointTemplate &tmpl) {
        const bool used = std::any_of(result.m_classes.cbegin(), result.m_classes.cend(),
                                      [&tmpl](const LabelClass &label) { return label.keypointTemplateId == tmpl.id; });
        return !used && from.findKeypointTemplate(tmpl.id) && !to.findKeypointTemplate(tmpl.id);
    });
    result.keepNumbersOf(to);
    return result;
}

void LabelSchema::keepNumbersOf(const LabelSchema &other)
{
    m_nextId = qMax(m_nextId, other.m_nextId);
    m_nextExportIndex = qMax(m_nextExportIndex, other.m_nextExportIndex);
}

QVector<int> LabelSchema::orderedClassIds() const
{
    QVector<int> ids;
    ids.reserve(m_classes.size());
    for (const LabelClass &label : m_classes)
        ids.append(label.id);
    return ids;
}

int LabelSchema::exportIndex(int id) const
{
    const LabelClass *label = findClass(id);
    return label ? label->exportIndex : -1;
}

int LabelSchema::exportClassCount() const
{
    int count = 0;
    for (const LabelClass &label : m_classes)
        count = qMax(count, label.exportIndex + 1);
    return count;
}

QStringList LabelSchema::exportClassNames() const
{
    QStringList names;
    for (int i = 0; i < exportClassCount(); ++i)
        names.append(QStringLiteral("unused_%1").arg(i));
    for (const LabelClass &label : m_classes) {
        if (label.exportIndex >= 0)
            names[label.exportIndex] = label.name;
    }
    return names;
}

void LabelSchema::normalizeExportIndices()
{
    QSet<int> used;
    QVector<int> needIndex;
    for (int i = 0; i < m_classes.size(); ++i) {
        const int index = m_classes.at(i).exportIndex;
        if (index >= 0 && !used.contains(index))
            used.insert(index);
        else
            needIndex.append(i);
    }

    int highest = -1;
    for (int index : std::as_const(used))
        highest = qMax(highest, index);

    for (int i : std::as_const(needIndex)) {
        // A project from before export indices existed exported by position.
        int index = i;
        if (used.contains(index))
            index = ++highest;
        used.insert(index);
        highest = qMax(highest, index);
        m_classes[i].exportIndex = index;
    }
    m_nextExportIndex = qMax(m_nextExportIndex, highest + 1);
}

int LabelSchema::classIndex(int id) const
{
    for (int i = 0; i < m_classes.size(); ++i) {
        if (m_classes.at(i).id == id)
            return i;
    }
    return -1;
}

void LabelSchema::addKeypointTemplate(const KeypointTemplate &tmpl)
{
    if (!tmpl.isValid())
        return;

    for (KeypointTemplate &existing : m_keypointTemplates) {
        if (existing.id == tmpl.id) {
            existing = tmpl;
            return;
        }
    }
    m_keypointTemplates.append(tmpl);
}

const KeypointTemplate *LabelSchema::findKeypointTemplate(const QString &id) const
{
    for (const KeypointTemplate &tmpl : m_keypointTemplates) {
        if (tmpl.id == id)
            return &tmpl;
    }
    return nullptr;
}

KeypointTemplate LabelSchema::templateForClass(int labelId) const
{
    const LabelClass *label = findClass(labelId);
    if (label && !label->keypointTemplateId.isEmpty()) {
        if (const KeypointTemplate *tmpl = findKeypointTemplate(label->keypointTemplateId))
            return *tmpl;
    }
    return KeypointTemplate::coco17();
}

QJsonArray LabelSchema::toJson() const
{
    QJsonArray array;
    for (const LabelClass &label : m_classes)
        array.append(label.toJson());
    return array;
}

LabelSchema LabelSchema::fromJson(const QJsonArray &array)
{
    LabelSchema schema;
    int maxId = -1;
    for (const QJsonValue &v : array) {
        LabelClass label = LabelClass::fromJson(v.toObject());
        schema.m_classes.append(label);
        if (label.id > maxId)
            maxId = label.id;
    }
    schema.m_nextId = maxId + 1;
    schema.normalizeExportIndices();
    return schema;
}

QJsonObject LabelSchema::toJsonObject() const
{
    QJsonArray templatesArray;
    for (const KeypointTemplate &tmpl : m_keypointTemplates)
        templatesArray.append(tmpl.toJson());

    QJsonObject obj;
    obj["classes"] = toJson();
    obj["keypointTemplates"] = templatesArray;
    obj["nextExportIndex"] = m_nextExportIndex;
    obj["nextId"] = m_nextId;
    return obj;
}

LabelSchema LabelSchema::fromJsonObject(const QJsonObject &obj)
{
    LabelSchema schema = fromJson(obj["classes"].toArray());
    // Remembers numbers of classes removed since, so they are not handed out again: the
    // history of an image keeps its objects by them. (Older files have no nextId.)
    schema.m_nextExportIndex = qMax(schema.m_nextExportIndex, obj["nextExportIndex"].toInt(0));
    schema.m_nextId = qMax(schema.m_nextId, obj["nextId"].toInt(0));

    const QJsonArray templatesArray = obj["keypointTemplates"].toArray();
    for (const QJsonValue &v : templatesArray)
        schema.addKeypointTemplate(KeypointTemplate::fromJson(v.toObject()));

    return schema;
}
