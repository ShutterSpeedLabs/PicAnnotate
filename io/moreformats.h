#ifndef MOREFORMATS_H
#define MOREFORMATS_H

#include "datasetformat.h"

#include <functional>
#include <memory>

// A format in three functions: finding it in a folder, reading and writing it.
class SimpleFormat : public IDatasetFormat
{
public:
    struct Parts
    {
        QString id;
        QString name;
        QString description;
        QSet<DatasetTask> tasks;
        QString fileFilter;       // of the label file; empty when a folder is read
        std::function<QVector<DatasetSource>(const FolderScan &)> detect;
        std::function<IoReport(const ImportOptions &, ImportedDataset *)> read;
        std::function<IoReport(const Project &, const ExportOptions &)> write;
        // Asked before the files of an earlier export are deleted; false after failing the report.
        std::function<bool(const Project &, const ExportOptions &, IoReport *)> allowed;
        // Folders and files of an earlier export: folder, filters.
        QVector<QPair<QString, QStringList>> made;
    };
    explicit SimpleFormat(const Parts &parts) : m_parts(parts) {}

    QString id() const override { return m_parts.id; }
    QString displayName() const override { return m_parts.name; }
    QString description() const override { return m_parts.description; }
    bool supportsExport() const override { return bool(m_parts.write); }
    bool supportsImport() const override { return bool(m_parts.read); }
    QSet<DatasetTask> supportedTasks() const override { return m_parts.tasks; }
    bool writesEveryTask() const override { return true; }
    bool importsDirectory() const override { return m_parts.fileFilter.isEmpty(); }
    QString importFileFilter() const override { return m_parts.fileFilter; }

    QVector<DatasetSource> detect(const FolderScan &scan) const override;
    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;
    IoReport exportDataset(const Project &project, const ExportOptions &options) const override;
    QStringList filesReplacedByExport(const Project &project, const ExportOptions &options) const override;

private:
    Parts m_parts;
};

namespace MoreFormats {

// KITTI, Open Images, CreateML, VGG Image Annotator, VoTT, Supervisely, Labelbox, WIDER
// Face, ICDAR, MOTS, COCO panoptic, masks that number the objects, and TFRecord.
QVector<std::shared_ptr<IDatasetFormat>> all();

// The checksum of TFRecord files, for tests.
quint32 maskedCrc32c(const QByteArray &bytes);

} // namespace MoreFormats

#endif // MOREFORMATS_H
