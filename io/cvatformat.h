#ifndef CVATFORMAT_H
#define CVATFORMAT_H

#include "datasetformat.h"

// CVAT's own XML, both kinds: annotations listed per image, or per track of a
// video whose frames were exported as images. Tags are classes of the whole image.
class CvatFormat : public IDatasetFormat
{
public:
    QString id() const override { return QStringLiteral("cvat"); }
    QString displayName() const override { return QStringLiteral("CVAT (XML)"); }
    QString description() const override
    {
        return QStringLiteral("\"CVAT for images\" and \"CVAT for video\" exports.");
    }

    bool supportsExport() const override { return true; }
    bool writesEveryTask() const override { return true; }
    bool supportsImport() const override { return true; }
    QSet<DatasetTask> supportedTasks() const override { return {DatasetTask::Detection, DatasetTask::Segmentation, DatasetTask::Keypoints}; }
    bool importsDirectory() const override { return false; }
    QString importFileFilter() const override { return QStringLiteral("CVAT annotations (*.xml)"); }

    IoReport exportDataset(const Project &project, const ExportOptions &options) const override;
    QStringList filesReplacedByExport(const Project &project, const ExportOptions &options) const override;
    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;
    QVector<DatasetSource> detect(const FolderScan &scan) const override;
};

#endif // CVATFORMAT_H
