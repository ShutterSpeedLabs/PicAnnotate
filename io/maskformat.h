#ifndef MASKFORMAT_H
#define MASKFORMAT_H

#include "datasetformat.h"

// Semantic segmentation stored as one picture per image: class numbers as pixel
// values (Cityscapes, BDD100K, most training code) or a colour per class (Pascal
// VOC, CamVid). Read as one polygon per connected region, holes included, so the
// regions can be edited like any other shape.
class MaskFormat : public IDatasetFormat
{
public:
    QString id() const override { return QStringLiteral("masks"); }
    QString displayName() const override { return QStringLiteral("Mask images (PNG)"); }
    QString description() const override
    {
        return QStringLiteral("Segmentation as pictures: one PNG per image whose pixel values or colours are classes.");
    }

    bool supportsExport() const override { return true; }
    bool supportsImport() const override { return true; }
    QSet<DatasetTask> supportedTasks() const override { return {DatasetTask::Segmentation}; }
    bool importsDirectory() const override { return true; }

    IoReport exportDataset(const Project &project, const ExportOptions &options) const override;
    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;
    QVector<DatasetSource> detect(const FolderScan &scan) const override;
    QStringList filesReplacedByExport(const Project &project,
                                      const ExportOptions &options) const override;

    // What Cityscapes, and KITTI after it, call the class with this number. Empty for what
    // is no class, such as the edge of the picture.
    static QString cityscapesName(int id);
};

#endif // MASKFORMAT_H
