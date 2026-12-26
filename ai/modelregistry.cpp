#include "modelregistry.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace {

const char *kBuiltInCatalog = ":/ai/models.json";

// Parses a catalogue document of the form
//   { "labelSets": [ ... ], "models": [ ... ] }
// Both arrays are optional so a user catalogue can carry models alone. True with an error:
// some of the models lack what each of them needs, the others are there.
bool readCatalog(const QByteArray &data, QVector<LabelSet> *labelSets,
                 QVector<ModelSpec> *models, QString *error)
{
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
    if (doc.isNull()) {
        if (error)
            *error = QCoreApplication::translate("ModelRegistry", "%1 in line %2").arg(parseError.errorString()).arg(data.left(parseError.offset).count('\n') + 1);
        return false;
    }
    if (!doc.isObject()) {
        if (error)
            *error = QStringLiteral("Expected a JSON object at the top level.");
        return false;
    }

    const QJsonObject root = doc.object();

    const QJsonArray sets = root.value(QStringLiteral("labelSets")).toArray();
    for (const QJsonValue &value : sets) {
        const LabelSet set = LabelSet::fromJson(value.toObject());
        if (!set.id.isEmpty())
            labelSets->append(set);
    }

    const QJsonArray entries = root.value(QStringLiteral("models")).toArray();
    for (const QJsonValue &value : entries) {
        const ModelSpec spec = ModelSpec::fromJson(value.toObject());
        if (spec.isValid())
            models->append(spec);
        else if (error)
            *error = QCoreApplication::translate("ModelRegistry", "a model needs an id and a file name");
    }

    return true;
}

} // namespace

ModelRegistry::ModelRegistry()
{
    reload();
}

void ModelRegistry::reload()
{
    m_order.clear();
    m_models.clear();
    m_labelSets.clear();
    m_userIds.clear();
    m_userSets.clear();
    m_problem.clear();

    loadBuiltIn();
    loadUserCatalog();
}

void ModelRegistry::loadBuiltIn()
{
    QFile file(QString::fromLatin1(kBuiltInCatalog));
    if (!file.open(QIODevice::ReadOnly))
        return;

    QVector<LabelSet> labelSets;
    QVector<ModelSpec> models;
    if (!readCatalog(file.readAll(), &labelSets, &models, nullptr))
        return;

    // Never in place of what is there: that is the user's.
    for (const LabelSet &set : labelSets) {
        if (!m_labelSets.contains(set.id))
            m_labelSets.insert(set.id, set);
    }
    for (const ModelSpec &spec : models) {
        if (!m_models.contains(spec.id))
            mergeSpec(spec, false);
    }
}

void ModelRegistry::loadUserCatalog()
{
    QFile file(userCatalogPath());
    if (!file.exists())
        return;

    QVector<LabelSet> labelSets;
    QVector<ModelSpec> models;
    QString why;
    const bool read = file.open(QIODevice::ReadOnly) ? readCatalog(file.readAll(), &labelSets, &models, &why) : false;
    if (!read || !why.isEmpty()) {
        m_problem = QCoreApplication::translate("ModelRegistry", "Models that you added are missing: %1 could not be read (%2). Correct the file and start PicAnnotate "
                                                "again. If you add or remove a model before that, the file as it is now is kept beside it, with .bak at the end.")
                        .arg(QDir::toNativeSeparators(file.fileName()), why.isEmpty() ? file.errorString() : why);
    }

    for (const LabelSet &set : labelSets)
        addUserLabelSet(set);
    for (const ModelSpec &spec : models)
        mergeSpec(spec, true);
}

void ModelRegistry::mergeSpec(const ModelSpec &spec, bool userDefined)
{
    if (!m_models.contains(spec.id))
        m_order.append(spec.id);

    m_models.insert(spec.id, spec);
    if (userDefined)
        m_userIds.insert(spec.id);
    else
        m_userIds.remove(spec.id);
}

QVector<ModelSpec> ModelRegistry::allModels() const
{
    QVector<ModelSpec> result;
    result.reserve(m_order.size());
    for (const QString &id : m_order) {
        const auto it = m_models.constFind(id);
        if (it != m_models.constEnd())
            result.append(it.value());
    }
    return result;
}

QVector<ModelSpec> ModelRegistry::modelsForTask(ModelTask task) const
{
    QVector<ModelSpec> result;
    for (const QString &id : m_order) {
        const auto it = m_models.constFind(id);
        if (it != m_models.constEnd() && it.value().task == task)
            result.append(it.value());
    }
    return result;
}

const ModelSpec *ModelRegistry::model(const QString &id) const
{
    const auto it = m_models.constFind(id);
    return it == m_models.constEnd() ? nullptr : &it.value();
}

const LabelSet *ModelRegistry::labelSet(const QString &id) const
{
    const auto it = m_labelSets.constFind(id);
    return it == m_labelSets.constEnd() ? nullptr : &it.value();
}

QStringList ModelRegistry::classNamesFor(const ModelSpec &spec) const
{
    const LabelSet *set = labelSet(spec.labelSetId);
    return set ? set->classNames : QStringList();
}

bool ModelRegistry::isUserModel(const QString &id) const
{
    return m_userIds.contains(id);
}

void ModelRegistry::addUserLabelSet(const LabelSet &set)
{
    m_labelSets.insert(set.id, set);
    m_userSets.insert(set.id);
}

bool ModelRegistry::addUserModel(const ModelSpec &spec, QString *error)
{
    if (!spec.isValid()) {
        if (error)
            *error = QStringLiteral("A model needs at least an id and a file name.");
        return false;
    }

    mergeSpec(spec, true);
    return saveUserCatalog(error);
}

bool ModelRegistry::removeUserModel(const QString &id, QString *error)
{
    if (!m_userIds.contains(id)) {
        if (error)
            *error = QStringLiteral("Only models you added yourself can be removed.");
        return false;
    }

    const QString classes = m_models.value(id).labelSetId;
    m_userIds.remove(id);
    m_models.remove(id);
    m_order.removeAll(id);
    if (m_userSets.contains(classes)
        && std::none_of(m_models.cbegin(), m_models.cend(), [&classes](const ModelSpec &other) { return other.labelSetId == classes; })) {
        m_userSets.remove(classes);
        m_labelSets.remove(classes);
    }

    if (!saveUserCatalog(error))
        return false;

    // The user's entry may have been shadowing a built-in one; bring that back.
    loadBuiltIn();
    return true;
}

bool ModelRegistry::saveUserCatalog(QString *error)
{
    const QString path = userCatalogPath();
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        if (error)
            *error = QStringLiteral("Could not create %1.").arg(QFileInfo(path).absolutePath());
        return false;
    }

    // What was not understood would be gone with the first save.
    if (!m_problem.isEmpty()) {
        QString kept = path + QStringLiteral(".bak");
        for (int i = 2; QFile::exists(kept); ++i)
            kept = path + QStringLiteral(".bak%1").arg(i);
        if (!QFile::copy(path, kept)) {
            if (error)
                *error = m_problem;
            return false;
        }
        m_problem.clear();
    }

    QJsonArray models;
    for (const QString &id : m_order) {
        if (!m_userIds.contains(id))
            continue;
        const auto it = m_models.constFind(id);
        if (it != m_models.constEnd())
            models.append(it.value().toJson());
    }

    // Those that a model still uses, and those that somebody wrote in by hand.
    QJsonArray sets;
    for (const QString &id : m_userSets) {
        if (const LabelSet *set = labelSet(id))
            sets.append(set->toJson());
    }

    QJsonObject root;
    if (!sets.isEmpty())
        root.insert(QStringLiteral("labelSets"), sets);
    root.insert(QStringLiteral("models"), models);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = QStringLiteral("Could not write %1: %2").arg(path, file.errorString());
        return false;
    }

    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        if (error)
            *error = QStringLiteral("Could not save %1: %2").arg(path, file.errorString());
        return false;
    }
    return true;
}

QString ModelRegistry::userCatalogPath()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return base + QStringLiteral("/models/custom-models.json");
}
