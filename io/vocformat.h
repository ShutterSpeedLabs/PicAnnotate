#ifndef VOCFORMAT_H
#define VOCFORMAT_H

#include "datasetformat.h"

// Pascal VOC: Annotations/x.xml beside JPEGImages/x.jpg, and the train/val/test
// division in ImageSets/Main. Also reads roLabelImg's rotated boxes.
class VocFormat : public IDatasetFormat
{
public:
    QString id() const override { return QStringLiteral("voc"); }
    QString displayName() const override { return QStringLiteral("Pascal VOC (XML)"); }
    QString description() const override
    {
        return QStringLiteral("One XML file per image with boxes, as labelImg and the Pascal VOC datasets use.");
    }

    bool supportsExport() const override { return true; }
    bool supportsImport() const override { return true; }
    QSet<DatasetTask> supportedTasks() const override { return {DatasetTask::Detection}; }
    bool importsDirectory() const override { return true; }

    IoReport exportDataset(const Project &project, const ExportOptions &options) const override;
    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;
    QVector<DatasetSource> detect(const FolderScan &scan) const override;
    QStringList filesReplacedByExport(const Project &project,
                                      const ExportOptions &options) const override;
};

#endif // VOCFORMAT_H
