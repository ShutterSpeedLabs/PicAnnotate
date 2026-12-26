#ifndef MCPTOOLS_P_H
#define MCPTOOLS_P_H

// Shared by the mcptools_*.cpp files only.

#include "mcptools.h"

#include "../ai/samsegmenter.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

struct McpTools::SamState
{
    SamSegmenter segmenter;
    QString configKey;
    QString imageKey;
};

namespace McpSchema {

using Prop = std::pair<QString, QJsonObject>;

inline QJsonObject str(const QString &about, const QStringList &options = {})
{
    QJsonObject out{{"type", "string"}, {"description", about}};
    if (!options.isEmpty())
        out.insert("enum", QJsonArray::fromStringList(options));
    return out;
}
inline QJsonObject whole(const QString &about, int least = 0, int most = 100000000)
{
    return {{"type", "integer"}, {"description", about}, {"minimum", least}, {"maximum", most}};
}
inline QJsonObject num(const QString &about, double least = -1e7, double most = 1e7)
{
    return {{"type", "number"}, {"description", about}, {"minimum", least}, {"maximum", most}};
}
inline QJsonObject yes(const QString &about) { return {{"type", "boolean"}, {"description", about}}; }
inline QJsonObject list(const QString &about, const QJsonObject &items, int least = 0, int most = 0)
{
    QJsonObject out{{"type", "array"}, {"description", about}, {"items", items}};
    if (least > 0)
        out.insert("minItems", least);
    if (most > 0)
        out.insert("maxItems", most);
    return out;
}
inline QJsonObject object(const QList<Prop> &props, const QStringList &required = {},
                          const QString &about = QString())
{
    QJsonObject properties;
    for (const Prop &p : props)
        properties.insert(p.first, p.second);
    QJsonObject out{{"type", "object"}, {"properties", properties}, {"additionalProperties", false}};
    if (!required.isEmpty())
        out.insert("required", QJsonArray::fromStringList(required));
    if (!about.isEmpty())
        out.insert("description", about);
    return out;
}
inline QJsonObject coordinate() { return {{"type", "number"}, {"minimum", -1e7}, {"maximum", 1e7}}; }
inline QJsonObject box(const QString &about) { return list(about, coordinate(), 4, 4); }
inline QJsonObject points(const QString &about, int least = 0)
{
    return list(about, QJsonObject{{"type", "array"}, {"items", coordinate()}, {"minItems", 2}, {"maxItems", 2}},
                least, 10000);
}
inline Prop frame(const QString &extra = QString())
{
    return {"frame", whole("Frame number, from 1. The current frame if left out." + extra, 1)};
}
inline Prop frames(const QString &about) { return {"frames", list(about, whole("Frame number, from 1", 1), 1)}; }
inline Prop wait()
{
    return {"wait_seconds", num("How long to wait for the result before answering with a job_id "
                                "instead (default 45).", 0, 55)};
}

inline Prop overwrite(const QString &what)
{
    return {"overwrite", yes(what)};
}

} // namespace McpSchema

// Nothing that is there is replaced unless the agent says so. Empty when it may be written.
inline QString problemOfWriting(const QString &path, const QJsonObject &args)
{
    const QFileInfo there(path);
    if (args.value("overwrite").toBool() || !there.exists() || (there.isDir() && QDir(path).isEmpty()))
        return QString();
    return there.isDir() ? QString("\"%1\" already holds files. Choose a new folder or pass overwrite: true.").arg(path)
                         : QString("\"%1\" already exists. Choose another name or pass overwrite: true.").arg(path);
}

inline double waitSeconds(const QJsonObject &args) { return args.value("wait_seconds").toDouble(45); }

inline const QStringList &frameStatusNames()
{
    static const QStringList names{"unlabeled", "in_progress", "done", "skipped", "needs_fix", "checked"};
    return names;
}

#endif // MCPTOOLS_P_H
