#ifndef NUIMAGESFORMAT_H
#define NUIMAGESFORMAT_H

#include "datasetformat.h"

#include <QStringList>

// nuImages, photographs of six cameras on a car: tables in JSON that point at each other by
// tokens, in a folder each for v1.0-train, v1.0-val, v1.0-test and v1.0-mini, and the images in
// samples/ and, those that nobody has labelled, in sweeps/.
//
// An object has a box around all of it, with its hidden part, and an outline of what is visible.
// Both are kept (see SkeletonBox). The tables can have hundreds of megabytes, so they are read
// row by row.
class NuImagesFormat : public IDatasetFormat
{
public:
    QString id() const override { return QStringLiteral("nuimages"); }
    QString displayName() const override { return QStringLiteral("nuImages"); }
    QString description() const override
    {
        return QStringLiteral("Tables in folders such as v1.0-train, with boxes, outlines, surfaces and properties, as the nuScenes devkit reads them. Choose the folder that holds them and samples.");
    }
    bool supportsExport() const override { return true; }
    bool supportsImport() const override { return true; }
    bool writesEveryTask() const override { return true; }
    bool importsDirectory() const override { return true; }
    QSet<DatasetTask> supportedTasks() const override { return {DatasetTask::Segmentation, DatasetTask::Detection}; }

    QVector<DatasetSource> detect(const FolderScan &scan) const override;
    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;
    IoReport exportDataset(const Project &project, const ExportOptions &options) const override;
    QStringList filesReplacedByExport(const Project &project, const ExportOptions &options) const override;
};

namespace NuImages {

// The folders of such a dataset that hold only images without labels, or none when the folder
// is no such dataset.
QStringList unlabelledFolders(const QString &root);
// For one of the folders with tables, the folder of the whole dataset; else empty.
QString datasetOf(const QString &tables);

// What the official scores call a class, or empty for one that does not count.
QString officialClass(const QString &name);

} // namespace NuImages

#endif // NUIMAGESFORMAT_H
