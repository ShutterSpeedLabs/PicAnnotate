#ifndef DETECTORDATASET_H
#define DETECTORDATASET_H

#include "../core/datasetsplit.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

class Project;

// Writes the open project as a folder that a detector is trained on, with the scripts that
// do it: images in train/, valid/ and test/, their labels as RF-DETR reads them, and
// task.json that says what is to be learnt. See resources/detector.
namespace DetectorDataset {

enum class Task {
    Boxes,
    Outlines,
    Turned,       // boxes that may be turned
    Keypoints,
    Classes       // of whole images
};

struct Options
{
    Task task = Task::Boxes;
    QString name;                 // of the model that comes of it
    double val = 0.15;            // held out; the project's own split comes first
    double test = 0.0;
    bool onlyChecked = false;     // only images that the review found right
    bool link = false;            // hard links instead of copies, where the disk can
    std::function<bool(int done, int total)> progress;
};

struct Result
{
    bool ok = false;
    QString error;                // empty as well when it was stopped
    int images[3] = {0, 0, 0};    // training, validation, test
    int objects = 0;
    QStringList classes;
    QStringList notes;            // what was left out, and why
    DatasetSplit split;           // to be stored in the project
};

// "boxes", "outlines", "turned", "keypoints", "classes": as in task.json.
QString nameOf(Task task);
// What there is to learn from: how many images and objects each task would have.
struct Supply
{
    int images = 0;
    int objects = 0;
};
Supply supplyFor(const Project &project, Task task);

Result write(const Project &project, const QString &folder, const Options &options);

// Which points change places when an image is mirrored: "left eye" and "right eye". As
// pairs one after the other.
QList<int> mirrored(const QStringList &pointNames);

} // namespace DetectorDataset

#endif // DETECTORDATASET_H
