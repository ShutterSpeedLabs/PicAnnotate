#ifndef DETECTIONSCORES_H
#define DETECTIONSCORES_H

#include <QColor>
#include <QHash>
#include <QList>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class Project;

// How good a detector is, judged by the labels of this project: average precision by the
// rules of COCO, precision and recall, which classes are taken for each other, and which
// kinds of mistakes there are. Every number leads to its images.
namespace DetectionScores {

struct Found
{
    int frame = -1;
    int labelId = -1;             // -1 for a class that the project does not have
    QRectF box;
    QVector<QPointF> outline;     // empty for a box; several parts in one line, see joined()
    double score = 0.0;
};

struct Options
{
    bool byOutline = false;       // compares outlines rather than boxes
    double overlap = 0.5;         // for mistakes and the table of classes
    double threshold = -1.0;      // scores below it do not count there; -1 finds the best one
    QSet<int> classes;            // only these: those the model can find. Empty: all
    std::function<bool(int done, int total)> progress;
};

struct ClassScore
{
    int labelId = -1;
    QString name;
    QColor color;
    int labelled = 0;
    double ap = -1.0;             // over overlaps from 0.5 to 0.95; -1 without any label
    double ap50 = -1.0;
    double ap75 = -1.0;
    QVector<double> precision;    // at recall 0, 0.01 ... 1, with overlap 0.5
    double bestThreshold = 0.0;   // where F1 is highest
    double bestF1 = 0.0;
    // At the threshold that is used for all classes:
    int right = 0;
    int wrong = 0;
    int missed = 0;
    double precisionThere() const { return right + wrong > 0 ? double(right) / (right + wrong) : 0.0; }
    double recallThere() const { return right + missed > 0 ? double(right) / (right + missed) : 0.0; }
};

struct Mistake
{
    enum class Kind {
        Missed,          // a label that nothing was found for
        OtherClass,      // the right place, another class
        Place,           // the right class, but the box fits badly
        Doubled,         // found twice
        NothingThere     // nothing is labelled there
    };
    Kind kind = Kind::Missed;
    int frame = -1;
    QString shape;                // AnnoShape::ref() of the label it is about; may be empty
    int labelId = -1;             // the class of the label; -1 for NothingThere
    Found found;                  // not for Missed
};

struct Result
{
    bool finished = false;
    int images = 0;
    int labelled = 0;
    int found = 0;
    int unknown = 0;              // of classes that the project does not have
    QStringList notKnown;         // classes with labels that the model cannot find; not in the scores
    double ap = -1.0;             // the mean over classes: "mAP"
    double ap50 = -1.0;
    double ap75 = -1.0;
    double small = -1.0;          // labels up to 32 x 32 pixels
    double medium = -1.0;         // up to 96 x 96
    double large = -1.0;
    double threshold = 0.0;       // the one that was used
    QVector<ClassScore> classes;  // the most labels first
    QVector<QVector<int>> table;  // [labelled as][found as], in the order of `classes`; last: nothing
    QVector<Mistake> mistakes;
    QList<int> frames;

    int count(Mistake::Kind kind) const;
    const ClassScore *of(int labelId) const;
    // Mistakes on each image, for comparing two models.
    QHash<int, int> mistakesByFrame() const;
};

// Of `frames`, the images that the model looked at and whose labels are complete.
Result compute(const Project &project, const QVector<Found> &found, const QList<int> &frames, const Options &options = {});

// What a training program or an earlier run wrote: COCO results (a list with image_id,
// category_id, bbox and score, or with "image" and "class" by name), or a folder of YOLO
// .txt files with a sixth column for the score. The images it is about go into `frames`:
// those named in it, and complete ones of the same parts (training, validation, test), on
// which nothing was found. `notes` says what could not be matched and how it was understood.
QVector<Found> read(const Project &project, const QString &path, QList<int> *frames, QString *error, QStringList *notes = nullptr);

// Separate outlines as one line that goes over to each and back the same way, so that it
// fills just these.
QVector<QPointF> joined(const QVector<QVector<QPointF>> &rings);

QByteArray toCsv(const Result &result);

} // namespace DetectionScores

#endif // DETECTIONSCORES_H
