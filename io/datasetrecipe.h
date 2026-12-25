#ifndef DATASETRECIPE_H
#define DATASETRECIPE_H

#include "../core/annoshape.h"
#include "../core/datasetsplit.h"
#include "../core/frameannotations.h"

#include <QImage>
#include <QList>
#include <QMap>
#include <QSize>
#include <QStringList>
#include <QTransform>
#include <QVector>

#include <functional>

class Project;
class QJsonObject;
class IDatasetFormat;
struct ExportOptions;
struct IoReport;

// What an export changes on its way out: classes, the size and look of the images, parts
// cut out of them, and further training images that are turned, mirrored, darkened ... The
// project and its images stay as they are; labels move along with the pixels.
struct DatasetRecipe
{
    // ---- classes ---------------------------------------------------------------------
    QMap<QString, QString> rename;      // two that get the same name become one
    QStringList leaveOut;               // their labels are not written

    // ---- the image as a whole ------------------------------------------------------------
    enum class Fit {
        Keep,       // as it is
        Stretch,    // to exactly this size
        Pad,        // whole, with grey beside it
        Inside,     // whole, at most this size
        Crop        // fills the size; what sticks out is cut off
    };
    Fit fit = Fit::Keep;
    QSize size{640, 640};
    int columns = 1;                    // cut into so many parts
    int rows = 1;
    double overlap = 0.1;               // of a part, with its neighbour
    bool emptyParts = false;            // also parts on which nothing is
    bool grey = false;
    bool evenContrast = false;          // brings out what is in dark and flat images

    // ---- further training images --------------------------------------------------------------
    int copies = 0;                     // made of each training image
    bool mirror = true;                 // left and right
    bool upsideDown = false;
    bool quarterTurns = false;
    double turn = 0.0;                  // degrees, to either side
    double shear = 0.0;                 // degrees
    double crop = 0.0;                  // up to this share of the sides is cut off
    double brightness = 0.0;            // up to so much, 0 to 1
    double contrast = 0.0;
    double colour = 0.0;                // hue and saturation; not for infrared and grey images
    double blur = 0.0;                  // pixels
    double noise = 0.0;                 // 0 to 1
    int holes = 0;                      // grey patches
    double mosaic = 0.0;                // share of the copies that are put together from four

    // An object of which less than this is left on the image is not labelled there.
    double leastVisible = 0.3;
    quint32 seed = 1;

    bool changesClasses() const { return !rename.isEmpty() || !leaveOut.isEmpty(); }
    bool cuts() const { return columns > 1 || rows > 1; }
    bool changesImages() const { return fit != Fit::Keep || cuts() || grey || evenContrast; }
    bool isEmpty() const { return !changesClasses() && !changesImages() && copies == 0; }
    // In a few words, for the export window.
    QString summary() const;

    QJsonObject toJson() const;
    static DatasetRecipe fromJson(const QJsonObject &json);
};

namespace DatasetTransform {

struct Sample
{
    QImage image;
    QVector<AnnoShape> shapes;
    QString what;            // "part 2", "copy 1: mirrored, turned by 7 degrees"
    bool isCopy = false;
    bool sameView = true;    // shows what the original shows, so its texts still fit
    QList<int> others;       // put together with these: nothing said of the one image holds
    QVector<ShapeLink> links;
    int dropped = 0;         // labels that were hardly visible any more
};

// What becomes of one image. Copies are made of training images only.
QVector<Sample> samplesOf(const Project &project, int frame, DatasetPart part, const DatasetRecipe &recipe, const QList<int> &trainingFrames = {});

// A shape after `change`, on an image of `size`; nothing when too little of it is left.
// `mirrored`: which points of a skeleton change places, pairs one after the other.
std::optional<AnnoShape> moved(const AnnoShape &shape, const QTransform &change, const QSizeF &size, double leastVisible, const QList<int> &mirrored = {});

struct Result
{
    bool ok = false;
    QString error;           // empty as well when it was stopped
    int images = 0;
    int copies = 0;
    int dropped = 0;
    QStringList notes;
    DatasetSplit split;      // of the project itself, to be kept in it
};

// Writes the changed images into `folder` and opens them as `out`, with their labels and
// the parts that `options` divides them into. Any format can then export `out`.
Result prepare(const Project &project, const ExportOptions &options, const DatasetRecipe &recipe, const QString &folder, Project *out);

// The export with these changes: made in a folder of its own beside the result, which is
// gone afterwards.
IoReport exportWith(const IDatasetFormat &format, const Project &project, ExportOptions options, const DatasetRecipe &recipe);

} // namespace DatasetTransform

#endif // DATASETRECIPE_H
