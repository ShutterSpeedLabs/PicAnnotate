#ifndef LABELMEFORMAT_H
#define LABELMEFORMAT_H

#include "datasetformat.h"

// LabelMe's JSON: every kind of shape, one file beside each image. True flags
// are classes of the whole image.
class LabelMeFormat : public IDatasetFormat
{
public:
    QString id() const override { return QStringLiteral("labelme"); }
    QString displayName() const override { return QStringLiteral("LabelMe (JSON)"); }
    QString description() const override
    {
        return QStringLiteral("One JSON file beside each image, as LabelMe and X-AnyLabeling write.");
    }

    bool supportsExport() const override { return true; }
    bool supportsImport() const override { return true; }
    QSet<DatasetTask> supportedTasks() const override { return {DatasetTask::Segmentation}; }
    bool writesEveryTask() const override { return true; }
    bool importsDirectory() const override { return true; }

    IoReport exportDataset(const Project &project, const ExportOptions &options) const override;
    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;
    QVector<DatasetSource> detect(const FolderScan &scan) const override;
    QStringList filesReplacedByExport(const Project &project,
                                      const ExportOptions &options) const override;
};

#endif // LABELMEFORMAT_H
