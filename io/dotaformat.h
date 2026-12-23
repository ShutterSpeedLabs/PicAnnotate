#ifndef DOTAFORMAT_H
#define DOTAFORMAT_H

#include "datasetformat.h"

// Turned boxes, as the DOTA dataset of aerial images has them and as detectors of
// turned boxes read them (MMRotate, and many papers' code):
//
//   images/x.png
//   labelTxt/x.txt     x1 y1 x2 y2 x3 y3 x4 y4 class difficult, in pixels
//
// With parts there is a folder for each: train/images, train/labelTxt, val/...
class DotaFormat : public IDatasetFormat
{
public:
    QString id() const override { return QStringLiteral("dota"); }
    QString displayName() const override { return QStringLiteral("DOTA (turned boxes)"); }
    QString description() const override
    {
        return QStringLiteral("One text file per image with the four corners of each box, for detectors of turned boxes.");
    }

    bool supportsExport() const override { return true; }
    bool supportsImport() const override { return true; }
    QSet<DatasetTask> supportedTasks() const override { return {DatasetTask::OrientedDetection}; }
    bool writesEveryTask() const override { return true; }
    bool importsDirectory() const override { return true; }

    IoReport exportDataset(const Project &project, const ExportOptions &options) const override;
    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;
    QVector<DatasetSource> detect(const FolderScan &scan) const override;
    QStringList filesReplacedByExport(const Project &project, const ExportOptions &options) const override;
};

#endif // DOTAFORMAT_H
