#ifndef VLMTALKS_H
#define VLMTALKS_H

#include "vlmmodels.h"

#include "../core/datasetsplit.h"

#include <QList>
#include <QMap>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

class Project;

// Training samples that are not about one image: chats about several, about a clip of
// a video or with many turns, and questions about what happens when. Only the chat
// models (Gemma 4, Qwen, InternVL) take them.
namespace Vlm {

struct TalkOptions
{
    bool chats = true;
    bool events = true;            // questions worked out from the timed events
    // How a clip becomes images: so many a second, evenly apart, and never more than
    // `mostFrames`, for which a long clip gets fewer a second.
    double perSecond = 2.0;
    int mostFrames = 32;
    double longestSeconds = 60.0;  // of the stretch around an event
    bool unreviewed = false;       // also what a model wrote and nobody has accepted
};

struct Talk
{
    QString task;                  // "images", "chat", "clip", "event_when", "event_what", "event_list"
    bool clip = false;
    QList<int> frames;             // of the project, in the order the model gets them
    double rate = 0.0;             // clip: how many of them a second
    QVector<QPair<QString, QString>> turns;   // question, answer
    QString language;
    DatasetPart part = DatasetPart::Train;

    double seconds(int index) const { return rate > 0.0 ? index / rate : 0.0; }   // from the start of the clip
};

struct TalkReport
{
    int unreviewed = 0;
    int otherModel = 0;            // left out, as this model takes one image at a time
    int noRate = 0;                // clips of a folder whose images per second are not known
    int tooLong = 0;               // events longer than `longestSeconds`
    bool listsLeftOut = false;     // events are not marked complete
    int sharedClips = 0;           // clips that show frames of another part as well
};

// `parts` are the parts of the dataset the images are in, `seed` that of the split.
QVector<Talk> talksOf(const Project &project, const TalkOptions &options, VlmModel model,
                      const QMap<int, DatasetPart> &parts, double valSplit, double testSplit, quint32 seed,
                      TalkReport *report);

// The frames of `from` to `to` that a model gets: evenly apart, and how many a second.
QList<int> framesOfClip(int from, int to, double videoRate, const TalkOptions &options, double *rate);

} // namespace Vlm

#endif // VLMTALKS_H
