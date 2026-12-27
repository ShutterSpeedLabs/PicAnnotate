#ifndef SPLITPLANNER_H
#define SPLITPLANNER_H

#include "../core/datasetsplit.h"

#include <QList>
#include <QStringList>
#include <QVector>

class Project;
struct ExportOptions;

// Decides which exported images train and which are held out.
//
// Two things make held-out scores mean something, and this looks after both:
//
//  - Images that are nearly the same stay together. Frames of one video, or
//    numbered images such as clip_000120.jpg that were taken from one, go to
//    one part as a whole when there are enough videos for that. When there are
//    not, a video is cut into long runs of neighbouring frames, and the plan
//    says so. The changed copies that Roboflow makes of one photograph
//    (car_jpg.rf.<letters>.jpg) always stay together.
//  - An image keeps its part. The first split is stored in the project, and
//    later exports only place the images that are new since then. Asking for
//    other fractions moves as few images as it takes; ExportOptions::newSplit
//    starts afresh.
//
// Shuffling uses a generator whose output the C++ standard fixes, so the same
// project and seed give the same split with every compiler.
struct SplitPlan
{
    QVector<DatasetPart> parts;   // one per frame asked about, in that order
    DatasetSplit record;          // to store in the project after the export
    QStringList notes;            // what the user should know about the split
};

SplitPlan planSplit(const Project &project, const QList<int> &frames, const ExportOptions &options);

// How many recordings the names of images speak of; an image that belongs to none counts as one.
int recordingsIn(const QStringList &names);

// Which recording each of these frames belongs to, and where in it, both from 0. An image that
// belongs to none is a recording of its own.
struct RecordingPlace
{
    int recording = 0;
    int position = 0;
};
QVector<RecordingPlace> recordingPlaces(const Project &project, const QList<int> &frames);

#endif // SPLITPLANNER_H
