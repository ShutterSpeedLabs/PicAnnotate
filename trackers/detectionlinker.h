#ifndef DETECTIONLINKER_H
#define DETECTIONLINKER_H

#include <QMap>
#include <QRectF>
#include <QString>
#include <QVector>

// Links what a detector found on the frames of a video into objects, after ByteTrack
// (Zhang et al., "ByteTrack: Multi-Object Tracking by Associating Every Detection Box",
// 2022): sure detections continue the objects first, and unsure ones may still continue
// an object that the sure ones left without a box, as when somebody walks behind a pole.
//
// All frames are known beforehand, so an object can also be followed back from its
// first sure box to where it came into view.
namespace DetectionLinker {

struct Box
{
    QRectF rect;
    float score = 0.0f;
    QString className;
};

struct Options
{
    float sure = 0.5f;          // continues any object
    float unsure = 0.1f;        // may only continue one that has no sure box
    float beginning = 0.6f;     // begins a new one
    int patience = 30;          // frames an object may be out of sight
    int leastBoxes = 5;         // fewer is taken for a mistake of the detector
};

struct Step
{
    int frame = 0;
    QRectF rect;
    float score = 0.0f;
};

struct Object
{
    QString className;          // the one it was taken for most, weighed by score
    QVector<Step> steps;        // by frame; frames without a box are left out
    float score = 0.0f;         // mean
};

QVector<Object> link(const QMap<int, QVector<Box>> &frames, const Options &options);

// The few steps between which a straight line stays within `tolerance` of the others, as
// a part of the object's size. A detector's boxes tremble, so they are smoothed first.
struct Keyframe
{
    int frame = 0;
    QRectF rect;
    bool gone = false;          // from here to the next one it is out of sight
};
QVector<Keyframe> keyframes(const Object &object, double tolerance, int longestGap);

// Pairs of rows and columns with the smallest sum of costs. Pairs costing more than
// `most` are left out. Public for tests.
QVector<QPair<int, int>> assign(const QVector<QVector<double>> &costs, double most);

} // namespace DetectionLinker

#endif // DETECTIONLINKER_H
