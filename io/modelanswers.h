#ifndef MODELANSWERS_H
#define MODELANSWERS_H

#include <QList>
#include <QPair>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QVector>

class Project;

// Compares what a trained model answered (answers_val.jsonl, written by the training
// scripts) with the labels as they are now. Shows where the model is weak, and just
// as often where a label is wrong or missing.
namespace ModelAnswers {

struct Found
{
    int labelId = -1;       // -1 when the project has no class of that name
    QString label;
    QRectF box;             // in the frame's pixels
};

// One image whose objects the model was asked for. Shapes are counted as in
// Project::resolvedShapes(), what the model found by its place in `found`.
struct Image
{
    int frame = -1;
    QVector<Found> found;
    QVector<QPair<int, int>> right;        // shape, found
    QVector<QPair<int, int>> otherClass;   // the same place, but named differently
    QVector<int> missed;                   // shapes
    QVector<int> extra;                    // found
    int differences() const { return int(otherClass.size() + missed.size() + extra.size()); }
};

struct ClassResult
{
    QString name;
    int labelled = 0;
    int found = 0;
    int right = 0;
    double precision() const { return found ? double(right) / found : labelled ? 0.0 : 1.0; }
    double recall() const { return labelled ? double(right) / labelled : 1.0; }
};

// An answer in words, or about one phrase.
struct Text
{
    int frame = -1;
    QString task;
    QString prompt;
    QString want;
    QString got;
    bool right = false;
};

struct Result
{
    bool ok = false;
    QString error;
    QString format;                // "qwen" ...
    int answers = 0;
    int unreadable = 0;            // lists of objects that could not be read
    int otherImages = 0;           // answers about images that are not in this project
    QVector<ClassResult> classes;  // as in the schema
    QVector<Image> images;         // the most differences first
    QVector<Text> texts;           // wrong ones first
    int textsRight = 0;
};

// `overlap`: from how much on two boxes are the same object (intersection over union).
Result compare(const Project &project, const QString &path, double overlap = 0.5);

} // namespace ModelAnswers

#endif // MODELANSWERS_H
