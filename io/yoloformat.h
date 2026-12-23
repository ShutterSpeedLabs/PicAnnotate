#ifndef YOLOFORMAT_H
#define YOLOFORMAT_H

#include "datasetformat.h"

// Ultralytics YOLO layout: one .txt per image plus a data.yaml describing the
// class list. All coordinates are normalised to the image size.
//
//   detect   -> cls cx cy w h
//   obb      -> cls x1 y1 x2 y2 x3 y3 x4 y4          (four corners, clockwise)
//   segment  -> cls x1 y1 x2 y2 ... (polygon ring)
//   pose     -> cls cx cy w h  px py v  px py v ...   (with kpt_shape: [K, 3])
//
// Pose datasets carry a single kpt_shape for the whole dataset, so skeletons
// whose template is shorter than the dataset's K are padded with unlabeled
// points and reported as a warning.
//
// OBB is export-only. An 8-value row is indistinguishable from a 4-point polygon
// on disk — the two tasks share a row shape — and data.yaml records no task, so
// guessing on import would silently mangle one of them.
class YoloFormat : public IDatasetFormat
{
public:
    QString id() const override { return QStringLiteral("yolo"); }
    QString displayName() const override { return QStringLiteral("YOLO (Ultralytics)"); }
    QString description() const override
    {
        return QStringLiteral("Normalised .txt labels plus data.yaml — detect, segment or pose.");
    }

    bool supportsExport() const override { return true; }
    bool supportsImport() const override { return true; }
    QSet<DatasetTask> supportedTasks() const override
    {
        return {DatasetTask::Detection, DatasetTask::OrientedDetection,
                DatasetTask::Segmentation, DatasetTask::Keypoints};
    }

    bool importsDirectory() const override { return true; }

    IoReport exportDataset(const Project &project, const ExportOptions &options) const override;

    // Label files, Ultralytics label caches and images under labels/ and
    // images/ (train, val, test) of the output folder. Ultralytics trains on
    // every image it finds there, so leftovers from an earlier export become
    // stale labels or false background images.
    QStringList filesReplacedByExport(const Project &project,
                                      const ExportOptions &options) const override;

    // YOLO-pose flip_idx for a template: for each point, the index of its
    // mirror image, found by swapping left/right in the point names
    // ("left_eye" <-> "right_eye", "l_hand" <-> "r_hand", "wingL" <-> "wingR").
    // Empty when no name has a left/right counterpart, since an identity list
    // would tell Ultralytics that flipping changes nothing.
    static QVector<int> flipIndices(const QStringList &pointNames);
    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;
    QVector<DatasetSource> detect(const FolderScan &scan) const override;
};

#endif // YOLOFORMAT_H
