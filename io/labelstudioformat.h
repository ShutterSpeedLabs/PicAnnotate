#ifndef LABELSTUDIOFORMAT_H
#define LABELSTUDIOFORMAT_H

#include "datasetformat.h"

// Label Studio's JSON and JSON-MIN exports. Choices are classes of the whole
// image; text areas on the image become captions.
class LabelStudioFormat : public IDatasetFormat
{
public:
    QString id() const override { return QStringLiteral("labelstudio"); }
    QString displayName() const override { return QStringLiteral("Label Studio (JSON)"); }
    QString description() const override
    {
        return QStringLiteral("Label Studio\'s JSON and JSON-MIN exports: boxes, polygons, keypoints, brush masks and choices.");
    }

    bool supportsExport() const override { return true; }
    bool writesEveryTask() const override { return true; }
    bool supportsImport() const override { return true; }
    QSet<DatasetTask> supportedTasks() const override { return {DatasetTask::Detection, DatasetTask::Segmentation, DatasetTask::Keypoints}; }
    bool importsDirectory() const override { return false; }
    QString importFileFilter() const override { return QStringLiteral("Label Studio export (*.json)"); }

    IoReport exportDataset(const Project &project, const ExportOptions &options) const override;
    QStringList filesReplacedByExport(const Project &project, const ExportOptions &options) const override;
    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;
    QVector<DatasetSource> detect(const FolderScan &scan) const override;
};

#endif // LABELSTUDIOFORMAT_H
