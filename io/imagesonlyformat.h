#ifndef IMAGESONLYFORMAT_H
#define IMAGESONLYFORMAT_H

#include "datasetformat.h"

// Not a dataset format: the images of a folder and its subfolders, for when the
// labels are not wanted or there are none.
class ImagesOnlyFormat : public IDatasetFormat
{
public:
    QString id() const override { return QStringLiteral("images"); }
    QString displayName() const override { return QStringLiteral("Images only"); }
    QString description() const override
    {
        return QStringLiteral("Every image below the folder, without labels.");
    }

    bool supportsExport() const override { return false; }
    bool supportsImport() const override { return true; }
    QSet<DatasetTask> supportedTasks() const override { return {}; }
    bool importsDirectory() const override { return true; }

    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;
    QVector<DatasetSource> detect(const FolderScan &scan) const override;
};

#endif // IMAGESONLYFORMAT_H
