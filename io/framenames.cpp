#include "framenames.h"

#include <algorithm>

namespace {

QString stemOf(const QString &name)
{
    const qsizetype dot = name.lastIndexOf(QLatin1Char('.'));
    return dot > 0 ? name.left(dot) : name;
}

// The folders of a path in small letters, and its last part.
QPair<QString, QString> taken(const QString &path)
{
    const QString plain = QString(path).replace(QLatin1Char('\\'), QLatin1Char('/')).toLower();
    const qsizetype stroke = plain.lastIndexOf(QLatin1Char('/'));
    return {stroke < 0 ? QString() : plain.left(stroke), plain.mid(stroke + 1)};
}

QStringList foldersIn(const QString &path)
{
    QStringList folders = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    folders.removeAll(QStringLiteral("."));
    return folders;
}

} // namespace

FrameNames::FrameNames(const QStringList &paths)
{
    m_entries.reserve(paths.size());
    m_byPath.reserve(paths.size());
    m_byStem.reserve(paths.size());
    QHash<QString, int> folders;
    for (int i = 0; i < paths.size(); ++i) {
        const auto [folder, name] = taken(paths.at(i));
        auto known = folders.constFind(folder);
        if (known == folders.constEnd()) {
            known = folders.insert(folder, int(m_folders.size()));
            m_folders.append(foldersIn(folder));
        }
        m_entries.append({known.value(), name});
        m_byPath.insert(paths.at(i).toLower(), i);
        m_byStem[stemOf(name)].append(i);
    }
}

int FrameNames::best(const QString &stem, const QString &name, const QStringList &folders) const
{
    int found = kNone;
    qsizetype most = -1;
    for (int i : m_byStem.value(stem)) {
        const Entry &one = m_entries.at(i);
        if (!name.isEmpty() && one.name != name)
            continue;
        // From the end, as the beginnings of two disks differ; and from the beginning, as in
        // set00/V000/visible and set00/V000/lwir.
        const QStringList &own = m_folders.at(one.folder);
        const qsizetype length = std::min(own.size(), folders.size());
        qsizetype same = 0;
        while (same < length && own.at(own.size() - 1 - same) == folders.at(folders.size() - 1 - same))
            ++same;
        for (qsizetype k = 0; same < length && own.at(k) == folders.at(k); ++k)
            ++same;
        if (same > most) {
            most = same;
            found = i;
        } else if (same == most) {
            found = kSeveral;
        }
    }
    return found;
}

int FrameNames::find(const QString &path, bool anyType) const
{
    if (const auto it = m_byPath.constFind(path.toLower()); it != m_byPath.constEnd())
        return it.value();
    const auto [folder, name] = taken(path);
    if (name.isEmpty())
        return kNone;
    const QStringList folders = foldersIn(folder);
    int found = best(stemOf(name), name, folders);
    // A name without a type may have a dot of its own: "view.2" is view.2.jpg, not view.jpg.
    if (found == kNone && anyType)
        found = best(name, QString(), folders);
    if (found == kNone && anyType)
        found = best(stemOf(name), QString(), folders);
    return found;
}
