#ifndef CLASSIFICATIONFORMAT_H
#define CLASSIFICATIONFORMAT_H

#include "datasetformat.h"

// Classes of whole images as folders: train/cat/1.jpg. An image has one class
// there; a project whose images have several is written as a table instead.
class ClassificationFormat : public IDatasetFormat
{
public:
    QString id() const override { return QStringLiteral("classification"); }
    QString displayName() const override { return QStringLiteral("Classification folders"); }
    QString description() const override
    {
        return QStringLiteral("One folder per class with its images, as ImageNet, PyTorch and YOLO classification use.");
    }

    bool supportsExport() const override { return true; }
    bool supportsImport() const override { return true; }
    QSet<DatasetTask> supportedTasks() const override { return {DatasetTask::Classification}; }
    bool importsDirectory() const override { return true; }

    IoReport exportDataset(const Project &project, const ExportOptions &options) const override;
    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;
    QVector<DatasetSource> detect(const FolderScan &scan) const override;
    QStringList filesReplacedByExport(const Project &project,
                                      const ExportOptions &options) const override;
};

#endif // CLASSIFICATIONFORMAT_H
