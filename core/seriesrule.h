#ifndef SERIESRULE_H
#define SERIESRULE_H

#include <QJsonObject>
#include <QString>

// Which images follow each other, as the frames of one recording do. An export keeps a
// recording whole: neighbouring frames are nearly the same, and one of them in training
// makes the score of the other in validation worthless.
//
// Mostly the names tell (see splitplanner.cpp). Where they do not, the user says it here.
struct SeriesRule
{
    enum class Kind {
        Automatic,   // from the names
        Folder,      // everything in one folder, and below it, is a recording
        Name,        // the names are the same but for one number, which counts
        Alone        // photographs: no image has to do with another
    };
    Kind kind = Kind::Automatic;
    int above = 0;    // Folder: 0 for the folder the image is in, 1 for the one above that
    int number = 0;   // Name: which of the numbers in the name counts, from 0

    // The recording an image is in, the same text for all of them, and what to sort it by
    // there. `path` with forward slashes. Not for Automatic.
    struct Place
    {
        QString series;
        QString order;
    };
    Place placeOf(const QString &path) const;

    QJsonObject toJson() const;
    static SeriesRule fromJson(const QJsonObject &json);

    bool operator==(const SeriesRule &other) const { return kind == other.kind && above == other.above && number == other.number; }
    bool operator!=(const SeriesRule &other) const { return !(*this == other); }
};

#endif // SERIESRULE_H
