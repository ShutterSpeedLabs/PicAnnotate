#ifndef DATASETSTATISTICS_H
#define DATASETSTATISTICS_H

#include <QColor>
#include <QMap>
#include <QString>
#include <QVector>

#include <functional>

class Project;

// Counts what a project holds: how often each class is there, how large its objects are
// and where on the images they lie. Every number knows the images it comes from.
namespace DatasetStatistics {

struct Bar
{
    QString name;
    int count = 0;
    QVector<int> frames;      // ascending, each once
    QColor color;             // of the class it stands for; invalid for others
};

struct Chart
{
    QString id;               // "class_objects" ...: does not change, for agents and tests
    QString title;
    QString note;             // what to read from it
    QVector<Bar> bars;
    bool ordered = false;     // buckets of a measure, in their order; otherwise the most first
    int total() const;
};

constexpr int kHeat = 24;     // cells along each side

struct ClassStatistics
{
    int labelId = -1;
    QString name;
    QColor color;
    int objects = 0;
    int parts[3] = {0, 0, 0};            // objects in training, validation, test
    int tracks = 0;
    double typicalWidth = 0.0;           // medians, in pixels
    double typicalHeight = 0.0;
    double typicalShare = 0.0;           // of the image's area
    QVector<int> frames;
    QVector<Bar> sizes;                  // as in the chart of all sizes
    QVector<int> heat;                   // kHeat x kHeat: objects whose box covers the cell
    QMap<QString, QVector<Bar>> fields;  // by field: its values
};

struct Result
{
    bool finished = false;
    int images = 0;
    int labelled = 0;         // with a shape, a class or a text
    int empty = 0;            // looked at, with nothing on them
    int leftOut = 0;
    int objects = 0;
    int tracks = 0;
    bool hasParts = false;
    QVector<ClassStatistics> classes;    // the most objects first
    ClassStatistics all;                 // of all classes together
    QVector<Chart> charts;
    QVector<QVector<int>> together;      // images with both classes, in the order of `classes`

    const Chart *chart(const QString &id) const;
    const ClassStatistics *of(int labelId) const;
};

// Without the images that are left out, unless `withLeftOut`. Without `frames` every image.
Result compute(const Project &project, const QVector<int> &frames = {}, bool withLeftOut = false,
               const std::function<bool(int done, int total)> &progress = {});

// One table after the other, for a spreadsheet.
QByteArray toCsv(const Result &result);

} // namespace DatasetStatistics

#endif // DATASETSTATISTICS_H
