#ifndef DATASETFORMAT_H
#define DATASETFORMAT_H

#include "../core/frameannotations.h"
#include "../core/labelschema.h"

#include <functional>

#include "vlmrecords.h"

#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

class Project;

// The three annotation tasks the formats can carry. A format advertises which of
// these it supports, and the export dialog only offers the intersection.
enum class DatasetTask {
    Detection,
    OrientedDetection,   // angle-aware boxes; four corners rather than x/y/w/h
    Segmentation,
    Keypoints
};

// Every task, in the order the UI should offer them.
inline QVector<DatasetTask> allDatasetTasks()
{
    return {DatasetTask::Detection, DatasetTask::OrientedDetection,
            DatasetTask::Segmentation, DatasetTask::Keypoints};
}

QString datasetTaskToString(DatasetTask task);
QString datasetTaskDisplayName(DatasetTask task);

struct ExportOptions
{
    QString outputDir;
    DatasetTask task = DatasetTask::Detection;

    // Write the image files alongside the labels. Required for video sources,
    // which have no on-disk frames to point at.
    bool copyImages = true;

    // Which frames without shapes become negative/background samples. Only a
    // frame someone marked as done is known to be empty; an unvisited frame may
    // simply not have been annotated yet, and exporting it as background
    // teaches a model that its objects are not there.
    enum class EmptyFrames { Skip, ReviewedOnly, All };
    EmptyFrames emptyFrames = EmptyFrames::Skip;
    bool includesEmptyFrames() const { return emptyFrames != EmptyFrames::Skip; }

    // Fractions of the exported frames held out for validation and for test,
    // 0 for none. Frames are shuffled with `splitSeed`, so exporting the same
    // project again gives the same split. Video frames move in runs of nearby
    // frames, so near-identical neighbours never straddle train and val.
    double valSplit = 0.0;
    double testSplit = 0.0;
    quint32 splitSeed = 0;
    bool hasSplits() const { return valSplit > 0.0 || testSplit > 0.0; }

    // Delete what an earlier export left in the output folder before writing
    // (see IDatasetFormat::filesReplacedByExport). Without it, a frame dropped
    // since then keeps its old label file and trains as if it were current.
    bool replacePreviousExport = false;

    // Called once per exported frame with (frames done, total), on the thread
    // doing the export. Returning false stops it: the export then ends with
    // "Export cancelled." and whatever it had written stays in the folder.
    std::function<bool(int done, int total)> progress;
    bool keepGoing(int done, int total) const { return !progress || progress(done, total); }

    // PaliGemma / Gemma 4 exports only.
    struct Vlm
    {
        ::Vlm::Options records;           // which kinds of sample to write
        bool writeTrainingScript = true;  // starter train_<model>.py beside the data
        // PaliGemma "segment" answers need the model's mask codes; empty when
        // the encoder is not set up, and segmentation samples are then skipped.
        ::Vlm::MaskTokenizer maskTokenizer;
    };
    Vlm vlm;
};

struct ImportOptions
{
    QString path;                  // annotation file, or dataset root directory
    bool replaceExisting = true;   // drop current annotations before applying

    // Fold annotations sharing a track id into one track per object, so a video
    // dataset comes back as tracks rather than as unrelated per-frame shapes.
    // Datasets with no track ids are unaffected either way.
    bool groupTracks = true;
};

struct IoReport
{
    bool ok = false;
    QString error;
    QStringList warnings;
    int frames = 0;
    int shapes = 0;
    int tracks = 0;
    int skipped = 0;
    QStringList outputs;

    void warn(const QString &message);
    void fail(const QString &message);
    QString toText() const;

    static constexpr int kMaxWarnings = 40;
};

// What an importer produces: annotations keyed by image file name, plus the
// label schema the dataset declared. Keeping this separate from Project means an
// importer never has to know how sources are opened.
struct ImportedDataset
{
    QString imageDirectory;
    QStringList imageFileNames;                    // dataset order, base names
    LabelSchema schema;
    QMap<QString, FrameAnnotations> byFileName;    // keyed by base name

    bool isEmpty() const { return byFileName.isEmpty(); }
};

class IDatasetFormat
{
public:
    virtual ~IDatasetFormat() = default;

    virtual QString id() const = 0;
    virtual QString displayName() const = 0;
    virtual QString description() const { return QString(); }

    virtual bool supportsExport() const = 0;
    virtual bool supportsImport() const = 0;
    virtual QSet<DatasetTask> supportedTasks() const = 0;
    bool supportsTask(DatasetTask task) const { return supportedTasks().contains(task); }

    // True when import expects a directory rather than a single file.
    virtual bool importsDirectory() const = 0;
    virtual QString importFileFilter() const { return QString(); }

    virtual IoReport exportDataset(const Project &project, const ExportOptions &options) const = 0;

    // Files from an earlier export in options.outputDir that this export would
    // delete when options.replacePreviousExport is set, for the UI to confirm.
    // Never includes the project's own source images.
    virtual QStringList filesReplacedByExport(const Project &project,
                                              const ExportOptions &options) const
    {
        Q_UNUSED(project);
        Q_UNUSED(options);
        return {};
    }
    virtual IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const = 0;
};

#endif // DATASETFORMAT_H
