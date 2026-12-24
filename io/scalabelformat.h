#ifndef SCALABELFORMAT_H
#define SCALABELFORMAT_H

#include "datasetformat.h"

// BDD100K's JSON, which Scalabel also writes: a list of images, each with its
// labels. The images are told apart by file name only.
class ScalabelFormat : public IDatasetFormat
{
public:
    QString id() const override { return QStringLiteral("bdd100k"); }
    QString displayName() const override { return QStringLiteral("BDD100K / Scalabel (JSON)"); }
    QString description() const override
    {
        return QStringLiteral("BDD100K labels: boxes, polygons, lanes and run-length masks, with weather, scene and time of day.");
    }

    bool supportsExport() const override { return true; }
    bool writesEveryTask() const override { return true; }
    bool supportsImport() const override { return true; }
    QSet<DatasetTask> supportedTasks() const override { return {DatasetTask::Detection, DatasetTask::Segmentation, DatasetTask::Keypoints}; }
    bool importsDirectory() const override { return false; }
    QString importFileFilter() const override { return QStringLiteral("BDD100K labels (*.json)"); }

    IoReport exportDataset(const Project &project, const ExportOptions &options) const override;
    QStringList filesReplacedByExport(const Project &project, const ExportOptions &options) const override;
    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;
    QVector<DatasetSource> detect(const FolderScan &scan) const override;
};

#endif // SCALABELFORMAT_H
