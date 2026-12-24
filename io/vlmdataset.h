#ifndef VLMDATASET_H
#define VLMDATASET_H

#include "splitplanner.h"
#include "vlmmodels.h"
#include "vlmquestions.h"
#include "vlmtalks.h"

#include <QRect>

#include <QList>
#include <QMap>
#include <QSet>
#include <QStringList>

class Project;
struct ExportOptions;

// Everything a vision-language export is going to write, before any model's
// syntax and any file: the export writes it, and the dataset check looks at it.
// Both therefore speak about the same samples.
struct VlmDataset
{
    QMap<int, Vlm::Frame> content;        // every frame with shapes or text, or known to be empty
    QList<int> withoutSize;               // of those: the image could not be read
    QSet<int> labelsInUse;
    Vlm::DatasetClasses classes;

    QList<int> frames;                    // those that have samples
    QMap<int, QVector<Vlm::Record>> records;
    SplitPlan plan;                       // parts go with `frames`

    // Parts of images, as images of their own. Each has a number after the last frame's,
    // under which it is in `content`, `frames` and `records` like a frame.
    struct Part
    {
        int frame = -1;
        QRect area;                       // in the frame's pixels
        int number = 0;                   // 1, 2 ... within the frame
    };
    QMap<int, Part> parts;
    int cutObjects = 0;                   // lists left out as an object is cut by a part's edge
    // Per frame the shapes, counted as in `content`, that are too small in the whole
    // image but not in a part.
    QMap<int, QSet<int>> seenInParts;
    int frameOf(int key) const { return parts.contains(key) ? parts.value(key).frame : key; }

    QVector<Vlm::Talk> talks;             // samples about several images, clips and events
    Vlm::TalkReport talkReport;

    Vlm::LeftOut leftOut;
    Vlm::BoxQuestionReport fromBoxes;
};

// Samples `model` has no answer for are left out. `error` says why when there is
// nothing to write.
bool buildVlmDataset(const Project &project, const ExportOptions &options, VlmModel model, VlmDataset *out,
                     QString *error);

// What was left out and why, one line each.
QStringList leftOutText(const Vlm::LeftOut &out, VlmModel model);
QStringList leftOutText(const Vlm::TalkReport &report, VlmModel model);

#endif // VLMDATASET_H
