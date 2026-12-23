#ifndef NATURALORDER_H
#define NATURALORDER_H

#include <QString>
#include <QStringList>

#include <algorithm>

// File names as a person would order them: frame_2 before frame_10, capitals like small
// letters, and signs before digits before letters.
//
// Not QCollator: whether it can count depends on how Qt was built, and its order on the
// system's language. A folder's order is the order of a project's frames, which must be
// the same on every computer.
namespace NaturalOrder {

inline int compare(const QString &a, const QString &b)
{
    const auto isDigit = [](QChar c) { return c >= QLatin1Char('0') && c <= QLatin1Char('9'); };
    const auto rank = [&](QChar c) { return isDigit(c) ? 1 : c.isLetter() || c.unicode() > 0x7f ? 2 : 0; };
    qsizetype i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (isDigit(a.at(i)) && isDigit(b.at(j))) {
            // Of any length, so not as a number: without zeros in front, the longer is more.
            while (i < a.size() && a.at(i) == QLatin1Char('0'))
                ++i;
            while (j < b.size() && b.at(j) == QLatin1Char('0'))
                ++j;
            qsizetype endA = i, endB = j;
            while (endA < a.size() && isDigit(a.at(endA)))
                ++endA;
            while (endB < b.size() && isDigit(b.at(endB)))
                ++endB;
            if (endA - i != endB - j)
                return endA - i < endB - j ? -1 : 1;
            for (; i < endA; ++i, ++j) {
                if (a.at(i) != b.at(j))
                    return a.at(i) < b.at(j) ? -1 : 1;
            }
            continue;
        }
        const QChar x = a.at(i).toCaseFolded(), y = b.at(j).toCaseFolded();
        if (x != y) {
            if (rank(x) != rank(y))
                return rank(x) < rank(y) ? -1 : 1;
            return x < y ? -1 : 1;
        }
        ++i;
        ++j;
    }
    // The one that goes on is later.
    return int(i < a.size()) - int(j < b.size());
}

// Names that differ only in capitals or zeros in front keep one order too.
inline bool less(const QString &a, const QString &b)
{
    const int order = compare(a, b);
    return order != 0 ? order < 0 : a < b;
}

inline void sort(QStringList *names)
{
    std::sort(names->begin(), names->end(), less);
}

} // namespace NaturalOrder

#endif // NATURALORDER_H
