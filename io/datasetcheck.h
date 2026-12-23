#ifndef DATASETCHECK_H
#define DATASETCHECK_H

#include "datasetformat.h"
#include "vlmformat.h"

#include "../core/datasetsplit.h"

#include <QList>
#include <QMap>
#include <QPair>
#include <QString>
#include <QVector>

class Project;

// Looks at what a fine-tuning export would hold and says what is likely to go
// wrong, before hours are spent training on it. Nothing is changed.
namespace DatasetCheck {

enum class Level {
    Problem,   // would teach something wrong, or make the scores meaningless
    Advice,    // worth a look
    Note       // good to know
};

struct Finding
{
    QString id;          // "small_objects" ...: does not change, for agents and tests
    Level level = Level::Advice;
    QString title;       // one line, with the numbers
    QString detail;      // why it matters, and what to do
    QList<int> frames;   // the images it is about
    QMap<int, QVector<int>> shapes;   // on those: which, counted as Project::resolvedShapes()
    QVector<QPair<int, int>> pairs;   // or two images that belong together: (training, held out)
};

struct Example
{
    int frame = -1;
    QString prompt;
    QString answer;
};

// One kind of sample the export would write.
struct Samples
{
    QString task;        // as Vlm::taskName()
    int train = 0;
    int val = 0;
    int test = 0;
    int total() const { return train + val + test; }
    QVector<Example> examples;
};

struct Options
{
    ExportOptions exporting;    // the samples and the split to look at; no folder needed
    VlmFormat::Model model = VlmFormat::Model::PaliGemma;
    int imageSize = 0;          // one of VlmModels::imageSizes(); 0 for the usual one
    // Compares the images themselves, which means reading every one of them.
    bool compareImages = true;
};

struct Result
{
    bool ok = false;
    QString error;
    int images = 0;
    int parts = 0;               // parts of them, as images of their own
    QVector<Finding> findings;   // the most serious first
    QVector<Samples> samples;
    DatasetSplit split;          // the one the export would use

    const Finding *find(const QString &id) const;
};

// Reports to options.exporting.progress and stops when that says so.
Result run(const Project &project, const Options &options);

// `split` with the held-out image of every pair moved into training.
DatasetSplit withPairsInTraining(DatasetSplit split, const QVector<QPair<int, int>> &pairs);

} // namespace DatasetCheck

#endif // DATASETCHECK_H
