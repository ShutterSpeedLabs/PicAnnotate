#ifndef PROJECT_H
#define PROJECT_H

#include "datasetsplit.h"
#include "seriesrule.h"
#include "framecache.h"
#include "framesource.h"
#include "frameannotations.h"
#include "labelschema.h"
#include "mediatexts.h"
#include "prediction.h"
#include "projectnotes.h"
#include "screens.h"
#include "questionwordings.h"
#include "tracktimeline.h"

#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QSize>
#include <QStringList>
#include <memory>
#include <mutex>

// The classes an image as a whole can have. Kept apart from the classes shapes
// have: they are counted, exported and numbered separately. The schema only
// uses names, colours and export indices.
struct ImageClassSet
{
    LabelSchema schema;
    bool onlyOne = false;   // choosing a class takes the image's other one off
    // What can be said about an image besides its classes: a temperature, a place, whether
    // it was taken by hand. The values lie in FrameAnnotations::fields().
    QVector<ClassField> fields;

    bool isEmpty() const { return schema.classes().isEmpty() && fields.isEmpty(); }
    const ClassField *field(const QString &name) const
    {
        for (const ClassField &one : fields) {
            if (one.name.compare(name, Qt::CaseInsensitive) == 0)
                return &one;
        }
        return nullptr;
    }
};

// Outcome of opening a project file. A missing source is reported separately
// from other failures so the caller can ask the user where it went and retry
// with an override instead of giving up on the annotations.
// Everything an import or other bulk edit can change, captured whole so the
// change can be undone as one step.
struct ProjectAnnotationState
{
    QMap<int, FrameAnnotations> frames;
    TrackTimeline tracks;
    LabelSchema schema;
    ImageClassSet imageClasses;
    QuestionWordings wordings;
    MediaTexts media;
    QJsonObject orphanFrames;
    QJsonArray orphanTracks;

    // FrameAnnotations::relink() for every frame from `first` on.
    void relink(const QHash<QString, QString> &names, int first = 0);
};

// Everything a project file holds, copied out of the project so it can be
// turned into JSON and written on another thread while editing goes on. The
// Qt containers inside share their data with the project until one of them
// changes, so taking a snapshot is cheap.
struct ProjectSnapshot
{
    QJsonObject source;
    LabelSchema schema;
    ImageClassSet imageClasses;
    QuestionWordings wordings;
    MediaTexts media;
    TrackTimeline tracks;
    QMap<int, FrameAnnotations> frames;
    QJsonObject orphanFrames;
    QJsonArray orphanTracks;
    DatasetSplit split;
    SeriesRule series;
    ProjectNotes notes;
    ScreenBook screens;
    // Images that have labels, by name, and what tells them from others whatever they are called
    // (FileIO::fingerprint). Those that are still to be looked at come with their paths; the saving
    // does that, and hands what it found to the project for the next time.
    struct Prints
    {
        std::mutex mutex;
        QHash<QString, QString> known;
    };
    std::shared_ptr<Prints> prints;
    QHash<QString, QString> toPrint;
    // What models found and nobody has accepted yet. The project itself does not have
    // them: whoever saves puts them in, and takes them from ProjectLoadResult.
    ProjectPredictions predictions;
};

struct ProjectLoadResult
{
    bool ok = false;
    bool sourceMissing = false;
    QString sourceType;      // "folder", "image" or "video", as recorded
    QString recordedPath;    // the source path the file recorded
    QString error;
    QStringList warnings;    // remapping, orphaned frames, count mismatches
    int formatVersion = 0;
    ProjectPredictions predictions;
};

// What a resolved shape index on a frame actually points at. Shapes shown on a
// frame come from two places — shapes annotated on that frame alone, and tracks
// resolved at that frame — and an edit has to be written back to the right one.
struct ShapeTarget
{
    enum class Kind { None, Frame, Track };

    Kind kind = Kind::None;
    int frameShapeIndex = -1;   // index into FrameAnnotations, when kind == Frame
    int trackId = -1;           // when kind == Track

    bool isFrameShape() const { return kind == Kind::Frame; }
    bool isTrackShape() const { return kind == Kind::Track; }
    bool isValid() const { return kind != Kind::None; }
};

class Project
{
public:
    enum class SourceKind { None, Folder, Image, Video };

    bool openFolder(const QString &path, QString *error);
    bool openImage(const QString &filePath, QString *error);
    bool openVideo(const QString &path, QString *error);

    // Opens an explicit, ordered list of image files under `folderPath`. Dataset
    // imports use this so frame order follows the dataset's own order.
    bool openImageList(const QString &folderPath, const QStringList &fileNames, QString *error);

    // Opens a video together with a separately-selected annotation JSON file,
    // so a dataset can be replayed without relying on the source path that
    // may be embedded (and possibly stale) inside the JSON itself. Only a
    // project of a video is taken: other JSON files are refused.
    ProjectLoadResult openDataset(const QString &videoPath, const QString &annotationPath);

    bool hasSource() const;
    SourceKind sourceKind() const { return m_sourceKind; }
    bool isVideoSource() const { return m_sourceKind == SourceKind::Video; }
    int frameCount() const;
    int currentIndex() const;
    double frameRate() const;

    // These wait, if need be, until it is certain which picture of a video the frame is.
    // Right after opening one that can take a while for a frame far into it: a window asks
    // isFrameReady() first and says so.
    QImage currentFrame() const;
    QImage frameAt(int index) const;
    bool isFrameReady(int index) const;
    int framesRead() const { return m_source ? m_source->readCount() : 0; }
    // Corrects frameCount() once a video has been read through; false until then.
    bool takeExactFrameCount();

    // Decodes the frames likely to be wanted next in the background: the next
    // two, and for an image folder the previous one too (stepping back in a
    // video costs a seek, which would compete with the frame being shown).
    void prefetchAround(int index);
    FrameCache &frameCache() { return *m_frames; }
    QString currentLabel() const;
    QString frameLabel(int index) const;
    QString framePath(int index) const;
    QStringList fileNames() const;

    // Pixel size of a frame. Prefers the size stored with that frame's
    // annotations and otherwise asks the source, caching the answer.
    QSize frameSize(int index) const;

    bool next();
    bool previous();
    bool goToFrame(int index);

    LabelSchema &labelSchema() { return m_labelSchema; }
    const LabelSchema &labelSchema() const { return m_labelSchema; }
    void setLabelSchema(const LabelSchema &schema) { m_labelSchema = schema; }

    const ImageClassSet &imageClasses() const { return m_imageClasses; }
    void setImageClasses(const ImageClassSet &classes) { m_imageClasses = classes; }

    // The user's own wordings of the questions made from boxes; empty for the
    // built-in ones.
    const QuestionWordings &questionWordings() const { return m_wordings; }
    void setQuestionWordings(const QuestionWordings &wordings) { m_wordings = wordings; }

    // Chats about clips and several images, and timed events.
    const MediaTexts &mediaTexts() const { return m_media; }
    void setMediaTexts(const MediaTexts &media) { m_media = media; }
    // Frames per second: the video's own, or what the user says of a folder with the
    // frames of one. 0 when time means nothing here.
    double clipRate() const { return isVideoSource() ? frameRate() : m_media.imagesPerSecond; }

    FrameAnnotations &currentAnnotations();
    const FrameAnnotations &currentAnnotations() const;

    // Access by explicit frame index, needed by undo commands (which may target
    // a frame the user has since navigated away from) and by importers.
    FrameAnnotations &annotationsAt(int index);
    const FrameAnnotations &annotationsAt(int index) const;
    void setAnnotations(int index, const FrameAnnotations &annotations);

    // ---- resolved view (frame shapes + tracks) ------------------------------
    //
    // Everything the UI and the exporters should read. Frame shapes come first,
    // then tracks in ascending id, so an index is stable for a given frame.
    QVector<AnnoShape> resolvedShapes(int index) const;
    // The same, with ellipses and curves as polygons: for whom only outlines mean something.
    QVector<AnnoShape> plainShapes(int index) const;
    QVector<ShapeTarget> shapeTargets(int index) const;
    ShapeTarget shapeTargetAt(int index, int shapeIndex) const;

    TrackTimeline &tracks() { return m_tracks; }
    const TrackTimeline &tracks() const { return m_tracks; }

    QList<int> annotatedFrameIndices() const;

    // Only the frames that have something stored, by index. Walking these
    // rather than 0..frameCount() matters on a 50k-image folder.
    const QMap<int, FrameAnnotations> &storedFrames() const { return m_annotations; }

    // Frames whose review status is `status`, ascending.
    QList<int> framesWithStatus(ReviewStatus status) const;

    // Frames whose boxes are marked complete, ascending.
    QList<int> framesWithBoxesComplete() const;

    // The train/validation/test split earlier exports used, to be repeated.
    const DatasetSplit &datasetSplit() const { return m_datasetSplit; }
    void setDatasetSplit(const DatasetSplit &split) { m_datasetSplit = split; }

    // Which images are one recording, where their names do not tell.
    const SeriesRule &seriesRule() const { return m_seriesRule; }
    void setSeriesRule(const SeriesRule &rule) { m_seriesRule = rule; }

    const ProjectNotes &notes() const { return m_notes; }
    void setNotes(const ProjectNotes &notes) { m_notes = notes; }

    // Labelling screens of one's own, and what was answered on them.
    const ScreenBook &screens() const { return m_screens; }
    ScreenBook &screens() { return m_screens; }
    void setScreens(const ScreenBook &screens) { m_screens = screens; }

    int totalShapeCount() const;
    // Whether there is something to export: shapes, classes or texts of images, or
    // chats and events, which a video can have without any shape.
    bool hasLabels() const;

    bool hasAnnotations(int index) const;
    void clearAnnotations(int index);
    void clearAllAnnotations();

    int nextTrackId() const;

    // The images were made for one export and are thrown away afterwards: it may take them
    // instead of copying them.
    void setImagesAreTemporary(bool temporary) { m_imagesAreTemporary = temporary; }
    bool imagesAreTemporary() const { return m_imagesAreTemporary; }
    // Which project they were made from: its images are as untouchable for that export as
    // they are for one of their own project. See FrameExporter::OwnImages.
    void setMadeFrom(const Project &original) { m_madeFrom = original.m_source; }
    std::shared_ptr<const FrameSource> madeFrom() const { return m_madeFrom; }
    std::shared_ptr<const FrameSource> source() const { return m_source; }

    QString sourcePath() const { return m_sourcePath; }
    // What a project file is about, without opening it: another computer may have to be
    // reached for it first.
    static QString sourceIn(const QString &filePath, bool *video);
    QString sourceDirectory() const;

    // Writes the project. The source is recorded both absolutely and relative
    // to `filePath`, and folder frames are recorded by file name, so the project
    // survives being moved together with its images and survives images being
    // added, removed or renamed.
    bool save(const QString &filePath, QString *error) const;

    // save() in two halves: snapshot() on the UI thread, writeSnapshot() on
    // any thread. The snapshot is specific to `filePath` (relative paths).
    ProjectSnapshot snapshot(const QString &filePath) const;
    static bool writeSnapshot(const ProjectSnapshot &snapshot, const QString &filePath,
                              QString *error);

    // Opens the project's source and applies its annotations. `sourceOverride`
    // replaces the recorded source location (used after the user relinks a
    // moved folder or video).
    ProjectLoadResult loadProject(const QString &filePath, const QString &sourceOverride = QString());
    bool load(const QString &filePath, QString *error);

    ProjectAnnotationState annotationState() const;
    void restoreAnnotationState(const ProjectAnnotationState &state);

    // Annotations kept for images that are no longer in the source folder. They
    // are written back on save and reattach if the images return.
    int orphanedFrameCount() const { return m_orphanFrames.size(); }

    // Format version stored in a project file, or 0 if it cannot be read.
    static int formatVersionOf(const QString &filePath);
    static int currentFormatVersion();

    // True for a JSON file written by Project::save (as opposed to, say, a COCO
    // file that happens to share its name).
    static bool isProjectFile(const QString &filePath);

private:
    void resetAnnotations();
    void stampImageSize(int index);
    void applyAnnotationsFromJson(const QJsonObject &root, QStringList *warnings = nullptr,
                                  ProjectPredictions *predictions = nullptr);

    // Pre-v3 projects stored a tracked object as a separate shape on every frame.
    // Folds those into real tracks, one keyframe per frame and none in between where it
    // was away, which is lossless.
    void migrateFrameShapesToTracks();

    // Shared with the frame cache's prefetch thread, which may still be
    // decoding from a source the project has just replaced.
    std::shared_ptr<FrameSource> m_source;
    std::unique_ptr<FrameCache> m_frames = std::make_unique<FrameCache>();
    SourceKind m_sourceKind = SourceKind::None;
    bool m_imagesAreTemporary = false;
    std::shared_ptr<const FrameSource> m_madeFrom;
    QString m_sourcePath;
    int m_currentIndex = -1;

    // Set when the folder was opened from an explicit file list (a dataset
    // import), so reopening keeps that list rather than every file present.
    bool m_explicitFileList = false;

    // All files of that list in their order, also those that are not in the folder now:
    // they take their places again when they are back.
    QStringList m_listedFiles;

    // Frame JSON for images missing from the folder, keyed by file name.
    QJsonObject m_orphanFrames;
    std::shared_ptr<ProjectSnapshot::Prints> m_prints = std::make_shared<ProjectSnapshot::Prints>();
    // Tracks with their keyframes on such images: "file" instead of "frame". Unless it is
    // a "whole" track without any others, they go when the track is deleted.
    QJsonArray m_orphanTracks;

    LabelSchema m_labelSchema;
    ImageClassSet m_imageClasses;
    QuestionWordings m_wordings;
    MediaTexts m_media;
    QMap<int, FrameAnnotations> m_annotations;
    TrackTimeline m_tracks;
    DatasetSplit m_datasetSplit;
    SeriesRule m_seriesRule;
    ProjectNotes m_notes;
    ScreenBook m_screens;
    mutable QHash<int, QSize> m_frameSizeCache;
};

#endif // PROJECT_H
