#ifndef DATASETFORMAT_H
#define DATASETFORMAT_H

#include "../core/datasetsplit.h"
#include "../core/frameannotations.h"
#include "../core/labelschema.h"
#include "../core/project.h"

#include <functional>
#include <memory>
#include <optional>

#include "vlmrecords.h"
#include "vlmtalks.h"

#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

class FolderScan;
struct CustomFormat;

// The annotation tasks the formats can carry. A format advertises which of
// these it supports, and the export dialog only offers the intersection.
enum class DatasetTask {
    Detection,
    OrientedDetection,   // angle-aware boxes; four corners rather than x/y/w/h
    Segmentation,
    Keypoints,
    Classification       // classes of whole images
};

// Every task, in the order the UI should offer them.
inline QVector<DatasetTask> allDatasetTasks()
{
    return {DatasetTask::Detection, DatasetTask::OrientedDetection,
            DatasetTask::Segmentation, DatasetTask::Keypoints, DatasetTask::Classification};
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
    // frame whose boxes were marked complete is known to be empty; an unvisited
    // frame may simply not have been annotated yet, and exporting it as
    // background teaches a model that its objects are not there.
    enum class EmptyFrames { Skip, ReviewedOnly, All };
    EmptyFrames emptyFrames = EmptyFrames::Skip;
    bool includesEmptyFrames() const { return emptyFrames != EmptyFrames::Skip; }

    // Frames with captions, questions or image text but no shapes. Set by the
    // formats that can write text.
    bool includeTextFrames = false;

    // Fractions of the exported frames held out for validation and for test,
    // 0 for none. splitplanner.h says how frames are chosen: a project keeps
    // the split of its first export unless `newSplit` asks for another.
    // `splitSeed` only matters when a split is made.
    double valSplit = 0.0;
    double testSplit = 0.0;
    quint32 splitSeed = 0;
    bool newSplit = false;
    // A split that is made anew holds out each class in the same share, as well as videos
    // that stay together allow it.
    bool keepClassShares = true;
    bool hasSplits() const { return valSplit > 0.0 || testSplit > 0.0; }

    // Only every so-manieth frame of the source, 1 for all: neighbouring frames of a
    // video are nearly the same, and teach nothing new.
    int everyNth = 1;

    // What came of the review: leave out what needs fixing, or everything that nobody
    // has checked yet.
    bool leaveOutNeedsFix = true;
    bool onlyChecked = false;

    // Delete what an earlier export left in the output folder before writing
    // (see IDatasetFormat::filesReplacedByExport). Without it, a frame dropped
    // since then keeps its old label file and trains as if it were current.
    bool replacePreviousExport = false;

    // Called once per exported frame with (frames done, total), on the thread
    // doing the export. Returning false stops it: the export then ends with
    // "Export cancelled." and whatever it had written stays in the folder.
    std::function<bool(int done, int total)> progress;
    bool keepGoing(int done, int total) const { return !progress || progress(done, total); }

    // Exports for vision-language models only.
    struct Vlm
    {
        ::Vlm::Options records;           // which kinds of sample to write
        bool writeTrainingScript = true;  // starter train_<model>.py beside the data
        bool otherTrainers = true;        // Qwen, InternVL: also for LLaMA-Factory and ms-swift
        // How large the model will get the images, one of VlmModels::imageSizes(); 0
        // for the usual size. Nothing is resized; it says which objects are too small.
        int imageSize = 0;
        // Where there are such objects, parts of the image become training images
        // too, at most so many across and down. Below 2 there are none.
        int parts = 0;
        ::Vlm::TalkOptions talks;         // chats about several images and clips, timed events
        // PaliGemma "segment" answers need the model's mask codes; empty when
        // the encoder is not set up, and segmentation samples are then skipped.
        ::Vlm::MaskTokenizer maskTokenizer;
    };
    Vlm vlm;
};

// FrameExporter::framesToExport() and those frames without shapes for which `also` holds: for
// formats that write more than shapes, such as classes of whole images. What the review
// leaves out and "one in so many" count for these frames as well.
QList<int> framesToExportAnd(const Project &project, const ExportOptions &options, const std::function<bool(const FrameAnnotations &)> &also);
bool hasImageClasses(const FrameAnnotations &frame);

// The project's own images that lie in these folders, by frame, as the disk knows them. No
// export may rename or replace one of them.
QMap<int, QString> originalsIn(const Project &project, const QStringList &folders);
struct IoReport;
// For exports whose labels are pictures, called like the images: false, after failing the
// report, when one of these folders, relative to the output folder, holds images of the project.
bool mayHoldLabels(const Project &project, const ExportOptions &options, const QStringList &folders, IoReport *report);

// One set of labels found in a folder, and the format that reads it. A folder
// can hold several: thermal and visible images each with their own labels, or
// the same objects both as polygons and as masks.
//
// Some datasets leave something to choose before they are read: which cameras, which set of
// classes. What is chosen travels with the source.
struct ImportChoice
{
    QString id;            // for agents
    QString title;
    QString tip;
    QStringList values;
    QStringList shown;     // for people, one for each value
    bool several = false;  // any number of them, else exactly one
    QStringList chosen;

    bool has(const QString &value) const { return chosen.contains(value); }
};

struct DatasetSource
{
    QString formatId;
    QString name;          // tells it from others of the same format; may be empty
    QStringList files;     // label files, or folders of them, relative to the scan's root
    int confidence = 0;    // the likeliest comes first
    int labelFileCount = 0;
    std::shared_ptr<const CustomFormat> custom;    // how to read them, for a custom format
    QVector<ImportChoice> choices;

    const ImportChoice *choice(const QString &id) const
    {
        for (const ImportChoice &one : choices) {
            if (one.id == id)
                return &one;
        }
        return nullptr;
    }
};

struct ImportOptions
{
    QString path;                  // annotation file, or dataset root directory
    bool replaceExisting = true;   // drop current annotations before applying

    // Set to read what IDatasetFormat::detect() found. `path` is then the
    // folder that was scanned.
    std::shared_ptr<const FolderScan> scan;
    DatasetSource source;

    // Which version of the images to use when the same ones are there in several,
    // such as infrared and visible; one of ImportedDataset::versions. Empty: the
    // one the labels were made on, as far as that can be told.
    QString imageVersion;

    // Called now and then with (done, total) on the reading thread, total 0 when
    // unknown. Returning false stops the reading.
    std::function<bool(int done, int total)> progress;
    bool keepGoing(int done, int total) const { return !progress || progress(done, total); }

    // Fold annotations sharing a track id into one track per object, so a video
    // dataset comes back as tracks rather than as unrelated per-frame shapes.
    // Datasets with no track ids are unaffected either way.
    bool groupTracks = true;
};

struct IoReport
{
    bool ok = false;
    QString error;
    QStringList warnings;   // may need something done
    QStringList notes;      // only good to know
    QStringList problems;   // label files that could not be read, or only in part: "file: why"
    QString summary;        // what was done, where frames and shapes do not say it
    int frames = 0;
    int shapes = 0;
    int tracks = 0;
    int skipped = 0;
    QStringList outputs;

    // The split an export used. The caller stores it in the project when the
    // export worked; the export itself only reads the project.
    std::optional<DatasetSplit> split;

    void warn(const QString &message);
    void note(const QString &message) { notes.append(message); }
    void fail(const QString &message);
    void useSplit(const DatasetSplit &used, const QStringList &notes);
    QString toText() const;

    static constexpr int kMaxWarnings = 40;
};

// What an importer produces: annotations keyed by image file name, plus the
// label schema the dataset declared. Keeping this separate from Project means an
// importer never has to know how sources are opened.
struct ImportedDataset
{
    // It comes from projects of one's own: images stay done, checked and left out.
    bool keepReview = false;
    QString imageDirectory;
    // Relative to imageDirectory, in the dataset's order. A plain file name
    // unless the images are spread over subfolders ("train/a.jpg").
    QStringList imageFileNames;
    LabelSchema schema;
    bool ownColours = false;    // those of the classes are the dataset's, not made up here
    ImageClassSet imageClasses;
    QMap<QString, FrameAnnotations> byFileName;    // keyed as imageFileNames

    // The part of the dataset each image is in, when the dataset has parts.
    QHash<QString, DatasetPart> parts;

    // The versions the images are there in, and the one used. Empty when there
    // is only one.
    QStringList versions;
    QString version;

    // Images that have a label file, or are named in one, with nothing on them; and their
    // sizes. There is nothing to see on them, or nobody has labelled them yet: only the user
    // knows (see DatasetLayout).
    QHash<QString, QSize> emptyLabels;
    // What belongs to one recording, when the names do not tell.
    SeriesRule series;

    // Images with labels that could only be read in part: not every object has its box.
    QSet<QString> doubtful;

    int missingImages = 0;   // labelled, but no such file

    // Track gaps, as (image, track id): the object is out of view from here on.
    QVector<QPair<QString, int>> tracksLeave;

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

    // Writes every kind of shape at once, so there is no task to choose.
    virtual bool writesEveryTask() const { return false; }

    // The sets of labels of this format in a folder.
    virtual QVector<DatasetSource> detect(const FolderScan &scan) const
    {
        Q_UNUSED(scan);
        return {};
    }

    // True when import expects a directory rather than a single file.
    virtual bool importsDirectory() const = 0;
    virtual QString importFileFilter() const { return QString(); }

    // Formats that are only read need not write this.
    virtual IoReport exportDataset(const Project &project, const ExportOptions &options) const;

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
