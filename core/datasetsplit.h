#ifndef DATASETSPLIT_H
#define DATASETSPLIT_H

#include <QMap>
#include <QString>
#include <QtGlobal>

// Which part of a dataset an image trains, or is held out for.
enum class DatasetPart { Train, Val, Test };

// The part each frame was given by the first export that split the project.
// Kept in the project so that later exports repeat it: a frame that moved from
// validation into training would make the new scores look better than they are,
// and no longer comparable with the old ones.
struct DatasetSplit
{
    quint32 seed = 0;
    double val = 0.0;    // the fractions that were asked for
    double test = 0.0;
    QMap<int, DatasetPart> frames;
    // Of images that are not in the folder now, by their files. They have it again when
    // they come back.
    QMap<QString, DatasetPart> missing;

    bool isEmpty() const { return frames.isEmpty(); }
    int count(DatasetPart part) const
    {
        int n = 0;
        for (DatasetPart p : frames)
            n += p == part ? 1 : 0;
        return n;
    }
    bool operator==(const DatasetSplit &other) const
    {
        return seed == other.seed && val == other.val && test == other.test
               && frames == other.frames && missing == other.missing;
    }
    bool operator!=(const DatasetSplit &other) const { return !(*this == other); }
};

#endif // DATASETSPLIT_H
