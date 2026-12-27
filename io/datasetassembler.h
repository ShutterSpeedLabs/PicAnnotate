#ifndef DATASETASSEMBLER_H
#define DATASETASSEMBLER_H

#include "datasetformat.h"
#include "folderscan.h"

#include <QSize>
#include <QString>
#include <QVector>

#include <deque>
#include <functional>
#include <memory>
#include <optional>

// The half of reading a dataset that is the same for every format: finding the
// image behind each name in the label files, choosing between several versions
// of the images, checking sizes, and working out which part (train, validation,
// test) each image is in. A reader adds what the label files say; finish() turns
// that into an ImportedDataset.
class DatasetAssembler
{
public:
    DatasetAssembler(const ImportOptions &options, ImportedDataset *out, IoReport *report);

    struct Image
    {
        QString name;          // as the label file writes it: a path, a name or a URL
        QString labelFile;     // relative to the scan's root
        QSize declaredSize;    // what the label file says; empty when it does not
        int channels = 0;      // the same: 1 for grey, 3 for colour, 0 unknown
        bool normalised = false;               // shapes are in 0-1 of the image's size
        std::optional<DatasetPart> part;       // when the dataset says so itself
        // It has a label file with nothing in it, not even something that could not be read.
        bool saysNothing = false;
        bool doubtful = false;     // see ImportedDataset::doubtful
        FrameAnnotations content;
        QVector<int> tracksLeave;              // see ImportedDataset::tracksLeave
    };

    // The reference stays valid while more images are added.
    Image &add(const QString &name, const QString &labelFile);
    int count() const { return int(m_images.size()); }

    // The files being read; scanned here when the caller named only a file.
    const FolderScan &scan() const { return *m_scan; }

    // For formats with one label file per image: the images beside the labelled
    // ones that have no label file are part of the dataset too. They may be
    // empty, or not labelled yet, so nothing is claimed about them.
    void alsoTakeUnlabelledImages() { m_takeUnlabelled = true; }
    // The same for the frames of a video, where every one belongs to it, however few
    // have something on them. Otherwise a few labels among many images are taken for a
    // dataset of those few.
    void alsoTakeAllFrames() { m_takeUnlabelled = m_takeAllFrames = true; }

    // The names are the images' own paths in the scan: nothing has to be looked for, and folders
    // with equal names, such as videos whose frames all begin at 0, are no versions of each other.
    void namesArePaths() { m_pathsGiven = true; }

    // Folders that hold the labels themselves as pictures, never images to label.
    void setLabelFolders(const QStringList &folders) { m_labelFolders = folders; }

    // What the dataset itself says about the part of an image, by its path relative to the
    // scan's root. It counts more than the names of folders.
    void setStatedParts(std::function<std::optional<DatasetPart>(const QString &image)> stated) { m_stated = std::move(stated); }

    // Fills the dataset and the report. Fails, saying why, when no image was
    // found, unless `mayStayUnmatched`: labels without images can still be put
    // on the images that are open.
    bool finish(bool mayStayUnmatched = false);

private:
    struct Chosen;
    void chooseVersions();
    bool checkSizes();
    QSize sizeOf(int image) const;

    const ImportOptions &m_options;
    ImportedDataset *m_out;
    IoReport *m_report;
    std::shared_ptr<const FolderScan> m_scan;
    std::deque<Image> m_images;
    bool m_takeUnlabelled = false;
    bool m_pathsGiven = false;
    bool m_takeAllFrames = false;
    QStringList m_labelFolders;
    std::function<std::optional<DatasetPart>(const QString &)> m_stated;
    QVector<QString> m_paths;    // per image, relative to the scan's root; "" when missing
};

// Shared by the readers.
namespace DatasetReading {

// Adds a polygon, or a box when the points are just a box's corners. Points of
// no area are dropped. Returns whether anything was added.
bool addOutline(FrameAnnotations *frame, const QVector<QPointF> &points, int labelId,
                int *boxesFromPolygons, const QVariantMap &attributes = {},
                double tolerance = 0.5);

// One label file of many.
struct LabelFile
{
    QString folder;     // relative to the scan's root
    QString name;
    QByteArray text;
    bool read = false;

    // What to give DatasetAssembler::add() as the label file: the folder without
    // the name, as "test_7.xml" says nothing about which part an image is in.
    QString place() const { return DatasetPath::join(folder, QString()); }
};

// Reads every file with the extension in the folders, several at a time. Fails
// the report and returns nothing when cancelled.
std::optional<QVector<LabelFile>> readAll(const ImportOptions &options, const QStringList &folders,
                                          const QString &extension, IoReport *report);

// The files of a format whose dataset is one or a few label files: those that
// detect() found, or the one the user picked, relative to the scan's root.
struct SingleFiles
{
    QStringList relative;
    QStringList absolute;
};
SingleFiles singleFiles(const ImportOptions &options, const FolderScan &scan);

// For a format read from folders, given only a path: scans it and takes what
// `format` finds. Fails the report when that is nothing.
std::optional<ImportOptions> withDetectedSource(const ImportOptions &options,
                                                const IDatasetFormat &format, IoReport *report);

// A class of whole images, made when it is new.
int imageClass(ImportedDataset *out, const QString &name);

} // namespace DatasetReading

#endif // DATASETASSEMBLER_H
