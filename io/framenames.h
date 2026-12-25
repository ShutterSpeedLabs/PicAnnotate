#ifndef FRAMENAMES_H
#define FRAMENAMES_H

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

// Finds images by the names that other files give them. The whole path is seldom the same:
// datasets are moved, and labels, results and second images name their folders differently. The
// name alone is not enough either, as every sequence may have an I00000.jpg. Of several with
// the same name it is the one whose folders have the most in common with those asked for, and
// none when two fit equally well: a wrong image is worse than none.
class FrameNames
{
public:
    static constexpr int kNone = -1;
    static constexpr int kSeveral = -2;

    FrameNames() = default;
    // The answers are places in this list.
    explicit FrameNames(const QStringList &paths);

    // `anyType`: "a.txt" and "a" are the image a.jpg as well. Capitals never count.
    int find(const QString &path, bool anyType = false) const;
    bool isEmpty() const { return m_entries.isEmpty(); }

private:
    struct Entry
    {
        int folder = 0;
        QString name;
    };
    // `name` may be empty for any type.
    int best(const QString &stem, const QString &name, const QStringList &folders) const;

    QVector<QStringList> m_folders;
    QVector<Entry> m_entries;
    QHash<QString, int> m_byPath;
    QHash<QString, QVector<int>> m_byStem;
};

#endif // FRAMENAMES_H
