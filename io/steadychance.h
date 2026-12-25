#ifndef STEADYCHANCE_H
#define STEADYCHANCE_H

#include <QtTypes>

#include <random>
#include <utility>

// Chance that is the same on every computer. The standard says what std::mt19937 gives, but not
// how std::shuffle and std::uniform_int_distribution use it: with Apple's library the same
// project got other samples than elsewhere. These two do it as GCC's library does, so that
// nothing changed for Windows and Linux.
namespace SteadyChance {

// 0 to count - 1.
inline quint32 below(std::mt19937 &random, quint32 count)
{
    quint64 product = quint64(quint32(random())) * count;
    if (quint32(product) < count) {
        const quint32 least = (0u - count) % count;
        while (quint32(product) < least)
            product = quint64(quint32(random())) * count;
    }
    return quint32(product >> 32);
}

template<typename List>
void shuffle(List *list, std::mt19937 &random)
{
    const quint32 size = quint32(list->size());
    quint32 i = 1;
    if (size < 65536) {
        if (size > 0 && size % 2 == 0) {
            std::swap((*list)[i], (*list)[qsizetype(below(random, 2))]);
            ++i;
        }
        // Two places from one number.
        for (; i + 1 < size; i += 2) {
            const quint32 both = below(random, (i + 1) * (i + 2));
            std::swap((*list)[i], (*list)[both / (i + 2)]);
            std::swap((*list)[i + 1], (*list)[both % (i + 2)]);
        }
        return;
    }
    for (; i < size; ++i)
        std::swap((*list)[i], (*list)[below(random, i + 1)]);
}

} // namespace SteadyChance

#endif // STEADYCHANCE_H
