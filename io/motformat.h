#ifndef MOTFORMAT_H
#define MOTFORMAT_H

#include "datasetformat.h"

#include <QHash>

// The images of a sequence, written under the names that trackers read: 000001.jpg,
// 000002.jpg ... whatever the frames are called. The project's own images are never
// renamed or replaced, also when the dataset is written to where it came from.
class SequenceImages
{
public:
    static QString nameOf(const Project &project, int frame, int number);

    // To be asked before anything is deleted or written. `targets` gives each frame its
    // file. Fails the report when images of the project lie in these folders under
    // other names.
    bool plan(const Project &project, const QHash<int, QString> &targets, IoReport *report);

    // Writes one image. False when it was not written; a report without an error can go on.
    bool write(const Project &project, int frame, const QString &target, IoReport *report) const;

private:
    QHash<QString, int> m_originals;   // files that are to stay, and their frames
};

// The tracks of a video as MOTChallenge has them, which trackers are trained and scored
// on, and which CVAT and others write too:
//
//   SEQUENCE/seqinfo.ini            name, size, frames per second
//   SEQUENCE/img1/000001.jpg ...    every frame
//   SEQUENCE/gt/gt.txt              frame, object, left, top, width, height, counts, class, visible part
//   SEQUENCE/gt/labels.txt          the names of the classes, one to a line, as CVAT writes
class MotFormat : public IDatasetFormat
{
public:
    QString id() const override { return QStringLiteral("mot"); }
    QString displayName() const override { return QStringLiteral("MOT (tracks)"); }
    QString description() const override
    {
        return QStringLiteral("The tracks of a video with all of its frames, as MOTChallenge has them, for training "
                              "and scoring trackers.");
    }

    bool supportsExport() const override { return true; }
    bool supportsImport() const override { return true; }
    QSet<DatasetTask> supportedTasks() const override { return {DatasetTask::Detection}; }
    bool writesEveryTask() const override { return true; }
    bool importsDirectory() const override { return true; }

    IoReport exportDataset(const Project &project, const ExportOptions &options) const override;
    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;
    QVector<DatasetSource> detect(const FolderScan &scan) const override;
    QStringList filesReplacedByExport(const Project &project, const ExportOptions &options) const override;

    // The name of the sequence an export writes: the video's or the folder's.
    static QString sequenceName(const Project &project);
};

#endif // MOTFORMAT_H
