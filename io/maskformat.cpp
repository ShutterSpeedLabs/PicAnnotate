#include "maskformat.h"

#include "datasetassembler.h"
#include "exportloop.h"
#include "frameexporter.h"
#include "iogeometry.h"
#include "maskpolygons.h"
#include "parallelfor.h"

#include "../core/imagefoldersource.h"
#include "../core/project.h"
#include "../core/fileio.h"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QPolygonF>

#include <array>
#include <climits>

namespace {

// Endings that mask files add to the name of their image. The longer ones come
// first, as "_labelIds" also ends in what "_gtFine_labelIds" does.
const QStringList &maskSuffixes()
{
    static const QStringList list{
        "_gtFine_labelTrainIds", "_gtFine_labelIds", "_gtFine_color", "_gtFine_instanceIds",
        "_gtCoarse_labelTrainIds", "_gtCoarse_labelIds", "_gtCoarse_color", "_gtCoarse_instanceIds",
        "_labelTrainIds", "_labelIds", "_train_id", "_train_color", "_drivable_id", "_drivable_color",
        "_segmentation", "_masks", "_mask", "_labels", "_label", "_seg", "_gt", "_GT", "_L", "_P"};
    return list;
}

QString suffixOf(const QString &stem)
{
    for (const QString &suffix : maskSuffixes()) {
        if (stem.endsWith(suffix) && stem.size() > suffix.size())
            return suffix;
    }
    return QString();
}

// The image a mask belongs to: the same name without the mask's ending, or
// with the one Cityscapes gives its images.
QVector<FolderScan::Match> imagesOf(const FolderScan &scan, const QString &maskPath, QString *name)
{
    const QString stem = DatasetPath::stemOf(maskPath);
    const QString base = stem.chopped(suffixOf(stem).size());
    const QString place = DatasetPath::join(DatasetPath::folderOf(maskPath), QString());
    for (const QString &candidate : {base, base + QStringLiteral("_leftImg8bit")}) {
        QVector<FolderScan::Match> found;
        for (const FolderScan::Match &match : scan.findImages(candidate, place)) {
            if (DatasetPath::folderOf(match.path) != DatasetPath::folderOf(maskPath)
                && !DatasetPath::looksLikeMasks(DatasetPath::folderOf(match.path))) {
                found.append(match);
            }
        }
        if (!found.isEmpty()) {
            *name = candidate;
            return found;
        }
    }
    return {};
}

// A mask's pixels as small numbers with what each stands for.
struct MaskPixels
{
    int width = 0;
    int height = 0;
    QByteArray index;              // row by row
    QVector<int> values;           // per number: the pixel value, -1 for a colour picture
    QVector<QRgb> colors;          // per number: its colour
};

// Nothing when the picture has so many values that it cannot be a mask.
std::optional<MaskPixels> readMask(const QString &path)
{
    QImage image(path);
    if (image.isNull())
        return std::nullopt;
    if (image.format() == QImage::Format_Mono || image.format() == QImage::Format_MonoLSB)
        image = image.convertToFormat(QImage::Format_Indexed8);
    if (image.format() == QImage::Format_Grayscale16) {
        // Class numbers in 16 bits; anything above a byte is a number of an object.
        QImage small(image.size(), QImage::Format_Grayscale8);
        for (int y = 0; y < image.height(); ++y) {
            const auto *from = reinterpret_cast<const quint16 *>(image.constScanLine(y));
            uchar *to = small.scanLine(y);
            for (int x = 0; x < image.width(); ++x) {
                if (from[x] > 255)
                    return std::nullopt;
                to[x] = uchar(from[x]);
            }
        }
        image = small;
    }

    MaskPixels mask;
    mask.width = image.width();
    mask.height = image.height();
    mask.index.resize(qsizetype(mask.width) * mask.height);
    char *out = mask.index.data();
    const bool single = image.format() == QImage::Format_Indexed8 || image.format() == QImage::Format_Grayscale8;
    if (single) {
        const QVector<QRgb> table = image.colorTable();
        std::array<int, 256> number;
        number.fill(-1);
        for (int y = 0; y < mask.height; ++y) {
            const uchar *line = image.constScanLine(y);
            for (int x = 0; x < mask.width; ++x) {
                int &n = number[line[x]];
                if (n < 0) {
                    if (mask.values.size() >= 200)
                        return std::nullopt;
                    n = int(mask.values.size());
                    mask.values.append(line[x]);
                    mask.colors.append(line[x] < table.size() ? table.at(line[x]) | 0xff000000
                                                              : qRgb(line[x], line[x], line[x]));
                }
                *out++ = char(n);
            }
        }
        return mask;
    }

    const QImage rgb = image.convertToFormat(QImage::Format_RGB32);
    QHash<QRgb, int> number;
    QRgb last = 0;
    int lastNumber = -1;
    for (int y = 0; y < mask.height; ++y) {
        const auto *line = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
        for (int x = 0; x < mask.width; ++x) {
            const QRgb color = line[x] | 0xff000000;
            if (lastNumber < 0 || color != last) {
                auto it = number.constFind(color);
                if (it == number.constEnd()) {
                    if (mask.values.size() >= 64)
                        return std::nullopt;   // a photograph, or edges smoothed by JPEG
                    it = number.insert(color, int(mask.values.size()));
                    mask.values.append(-1);
                    mask.colors.append(color);
                }
                last = color;
                lastNumber = it.value();
            }
            *out++ = char(lastNumber);
        }
    }
    return mask;
}

// ---- what the values mean -----------------------------------------------------

struct Legend
{
    QHash<int, QString> byValue;
    QHash<QRgb, QString> byColor;
    bool known = false;          // the dataset says what each value is

    static bool isBackground(const QString &name)
    {
        static const QSet<QString> kNothing{"background", "_background_", "__background__", "unlabeled",
                                            "unlabelled", "void", "ignore", "bg", "none", "ego vehicle",
                                            "rectification border", "out of roi"};
        return kNothing.contains(name.toLower());
    }
};

QVector<QRgb> vocColors()
{
    // The bits of the class number, three at a time, dealt out to the high bits
    // of red, green and blue.
    QVector<QRgb> colors;
    for (int i = 0; i < 256; ++i) {
        int r = 0, g = 0, b = 0;
        for (int bit = 0, c = i; bit < 8; ++bit, c >>= 3) {
            r |= ((c >> 0) & 1) << (7 - bit);
            g |= ((c >> 1) & 1) << (7 - bit);
            b |= ((c >> 2) & 1) << (7 - bit);
        }
        colors.append(qRgb(r, g, b));
    }
    return colors;
}

const QStringList &vocNames()
{
    static const QStringList names{"background", "aeroplane", "bicycle", "bird", "boat", "bottle", "bus",
                                   "car", "cat", "chair", "cow", "diningtable", "dog", "horse", "motorbike",
                                   "person", "pottedplant", "sheep", "sofa", "train", "tvmonitor"};
    return names;
}

const QStringList &cityscapesIds()
{
    static const QStringList names{
        "unlabeled", "ego vehicle", "rectification border", "out of roi", "static", "dynamic", "ground",
        "road", "sidewalk", "parking", "rail track", "building", "wall", "fence", "guard rail", "bridge",
        "tunnel", "pole", "polegroup", "traffic light", "traffic sign", "vegetation", "terrain", "sky",
        "person", "rider", "car", "truck", "bus", "caravan", "trailer", "train", "motorcycle", "bicycle"};
    return names;
}

const QStringList &cityscapesTrainIds()
{
    static const QStringList names{"road", "sidewalk", "building", "wall", "fence", "pole", "traffic light",
                                   "traffic sign", "vegetation", "terrain", "sky", "person", "rider", "car",
                                   "truck", "bus", "train", "motorcycle", "bicycle"};
    return names;
}

// labelmap.txt as CVAT and PicAnnotate write it (name:r,g,b:...), class_dict.csv
// (name,r,g,b), or a plain list of names in the order of their values.
Legend legendBeside(const FolderScan &scan, const QStringList &folders)
{
    Legend legend;
    QStringList places;
    for (QString folder : folders) {
        for (;; folder = DatasetPath::folderOf(folder)) {
            places.append(folder);
            if (folder.isEmpty())
                break;
        }
    }
    places.removeDuplicates();
    static const QStringList kNames{"labelmap.txt", "label_map.txt", "class_dict.csv", "class_dict_seg.csv",
                                    "classes.csv", "label_colors.txt", "classes.txt", "codes.txt", "labels.txt", "class_names.txt"};
    for (const QString &place : std::as_const(places)) {
        for (const QString &wanted : kNames) {
            const QString extension = wanted.section(QLatin1Char('.'), -1);
            for (const QString &name : scan.files(extension).value(place)) {
                if (name.compare(wanted, Qt::CaseInsensitive) != 0)
                    continue;
                QFile file(scan.absolute(DatasetPath::join(place, name)));
                if (!file.open(QIODevice::ReadOnly))
                    continue;
                int row = 0;
                for (const QByteArray &raw : file.readAll().split('\n')) {
                    const QString line = QString::fromUtf8(raw).trimmed();
                    if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
                        continue;
                    // The name, and the first three numbers after it if there are any.
                    static const QRegularExpression withColor(
                        QStringLiteral("^(.+?)\\s*[:,;\\t ]\\s*(\\d{1,3})\\s*[, \\t]\\s*(\\d{1,3})\\s*[, \\t]\\s*(\\d{1,3})\\b"));
                    static const QRegularExpression colorFirst(
                        QStringLiteral("^(\\d{1,3})[, \\t]+(\\d{1,3})[, \\t]+(\\d{1,3})[, \\t]+(.+)$"));
                    QRegularExpressionMatch match = colorFirst.match(line);
                    if (match.hasMatch()) {
                        legend.byColor.insert(qRgb(match.captured(1).toInt(), match.captured(2).toInt(),
                                                   match.captured(3).toInt()), match.captured(4).trimmed());
                        legend.byValue.insert(row++, match.captured(4).trimmed());
                        continue;
                    }
                    match = withColor.match(line);
                    if (match.hasMatch()) {
                        legend.byColor.insert(qRgb(match.captured(2).toInt(), match.captured(3).toInt(),
                                                   match.captured(4).toInt()), match.captured(1).trimmed());
                        legend.byValue.insert(row++, match.captured(1).trimmed());
                    } else if (!line.startsWith(QLatin1String("name,"), Qt::CaseInsensitive)) {
                        legend.byValue.insert(row++, line.section(QLatin1Char(':'), 0, 0).trimmed());
                    }
                }
                if (!legend.byValue.isEmpty()) {
                    legend.known = true;
                    return legend;
                }
            }
        }
    }
    return legend;
}

Legend legendFor(const FolderScan &scan, const QStringList &folders, const QString &suffix)
{
    Legend legend = legendBeside(scan, folders);
    if (legend.known)
        return legend;
    const QString where = (scan.root() + QLatin1Char('/') + folders.value(0)).toLower();
    const auto use = [&legend](const QStringList &names) {
        for (int i = 0; i < names.size(); ++i)
            legend.byValue.insert(i, names.at(i));
        legend.known = true;
    };
    if (suffix.endsWith(QLatin1String("TrainIds")) || suffix == QLatin1String("_train_id")
        || (where.contains(QLatin1String("bdd100k")) && where.contains(QLatin1String("sem_seg")))) {
        use(cityscapesTrainIds());
    } else if (suffix.endsWith(QLatin1String("labelIds"))) {
        use(cityscapesIds());
    } else if (where.contains(QLatin1String("segmentationclass"))) {
        use(vocNames());
        const QVector<QRgb> colors = vocColors();
        for (int i = 0; i < vocNames().size(); ++i)
            legend.byColor.insert(colors.at(i), vocNames().at(i));
    }
    return legend;
}

} // namespace

QString MaskFormat::cityscapesName(int id)
{
    const QString name = cityscapesIds().value(id);
    return Legend::isBackground(name) ? QString() : name;
}

// A source's files are "folder" + kEnding + suffix: one folder can hold several
// masks per image, told apart by how their names end. With kEach behind it every value is an
// object, not a class.
static const QLatin1String kEnding("|");
static const QLatin1String kEach("|each");

// Whether the values number the objects of each image: 1, 2, 3 without a gap, each mostly in one
// piece, and more of them on some images than on others. Classes leave gaps, and three areas that
// are on every image are classes, too.
static bool numbersObjects(const FolderScan &scan, const QString &folder, const QStringList &names)
{
    int images = 0, most = 0, whole = 0, values = 0;
    QSet<int> counts;
    const int step = std::max(1, int(names.size()) / 24);
    for (int i = 0; i < names.size(); i += step) {
        const std::optional<MaskPixels> mask = readMask(scan.absolute(DatasetPath::join(folder, names.at(i))));
        if (!mask)
            return false;
        int highest = 0, there = 0;
        for (int value : mask->values) {
            if (value < 0)
                return false;    // colours
            highest = std::max(highest, value);
            there += value > 0 ? 1 : 0;
        }
        if (highest != there || highest > 60)
            return false;
        ++images;
        counts.insert(highest);
        most = std::max(most, highest);
        for (int n = 0; n < mask->values.size(); ++n) {
            if (mask->values.at(n) == 0)
                continue;
            QByteArray part(mask->index.size(), 0);
            for (qsizetype p = 0; p < part.size(); ++p)
                part[p] = uchar(mask->index.at(p)) == n ? 1 : 0;
            ++values;
            whole += MaskPolygons::ringsWithHoles(part, mask->width, mask->height, 12.0).size() <= 1 ? 1 : 0;
        }
    }
    return images >= 4 && counts.size() >= 2 && most >= 3 && whole * 10 >= values * 7;
}

QVector<DatasetSource> MaskFormat::detect(const FolderScan &scan) const
{
    QMap<QPair<QString, QString>, QStringList> sets;   // group, suffix -> files entries
    QMap<QPair<QString, QString>, QStringList> each;   // those whose values number the objects
    QMap<QPair<QString, QString>, int> counts;
    for (auto it = scan.images().constBegin(); it != scan.images().constEnd(); ++it) {
        // Pictures whose values number the objects, not the classes.
        static const QRegularExpression instances(
            QStringLiteral("bitmask|instance|ins_?seg|pan_?seg|panoptic|segmentationobject"),
            QRegularExpression::CaseInsensitiveOption);
        if (instances.match(it.key()).hasMatch())
            continue;
        QMap<QString, QStringList> bySuffix;
        for (const QString &name : it.value()) {
            const QString extension = name.section(QLatin1Char('.'), -1).toLower();
            if (extension == QLatin1String("png") || extension == QLatin1String("bmp")
                || extension.startsWith(QLatin1String("tif")))
                bySuffix[suffixOf(DatasetPath::stemOf(name))].append(name);
        }
        for (auto s = bySuffix.constBegin(); s != bySuffix.constEnd(); ++s) {
            if (s.key().contains(QLatin1String("instance")))
                continue;
            int looked = 0;
            int right = 0;
            const int step = std::max(1, int(s->size()) / 4);
            for (int i = 0; i < s->size() && looked < 4; i += step) {
                const QString path = DatasetPath::join(it.key(), s->at(i));
                QString image;
                ++looked;
                if (imagesOf(scan, path, &image).isEmpty())
                    continue;
                const std::optional<MaskPixels> mask = readMask(scan.absolute(path));
                right += mask && mask->values.size() <= 64 ? 1 : 0;
            }
            if (right * 2 <= looked)
                continue;
            const QPair<QString, QString> set{DatasetPath::withoutPart(it.key()), s.key()};
            sets[set].append(it.key() + kEnding + s.key());
            counts[set] += int(s->size());
            if (!s.key().contains(QLatin1String("abel")) && !legendFor(scan, {it.key()}, s.key()).known && numbersObjects(scan, it.key(), *s))
                each[set].append(it.key() + kEnding + s.key() + kEach);
        }
    }
    QVector<DatasetSource> found;
    for (auto it = sets.constBegin(); it != sets.constEnd(); ++it) {
        DatasetSource source;
        source.formatId = id();
        source.name = DatasetPath::describe(it.key().first);
        if (!it.key().second.isEmpty())
            source.name += QStringLiteral(" ") + it.key().second.mid(1);
        source.files = it.value();
        source.labelFileCount = counts.value(it.key());
        // Pictures of the colours show the same as the numbers, less exactly.
        source.confidence = source.name.contains(QLatin1String("color"), Qt::CaseInsensitive) ? 55 : 60;
        // The likelier way first; the other one can be chosen.
        if (each.value(it.key()).size() == it->size()) {
            DatasetSource objects = source;
            objects.name += QStringLiteral(" (each number an object)");
            objects.files = each.value(it.key());
            objects.confidence = source.confidence + 1;
            found.append(objects);
            source.name += QStringLiteral(" (each number a class)");
        }
        found.append(source);
    }
    return found;
}

IoReport MaskFormat::importDataset(const ImportOptions &given, ImportedDataset *out) const
{
    IoReport report;
    const std::optional<ImportOptions> options = DatasetReading::withDetectedSource(given, *this, &report);
    if (!options)
        return report;
    const FolderScan &scan = *options->scan;

    struct Region
    {
        int value = -1;
        QRgb color = 0;
        QVector<QVector<QPointF>> rings;
    };
    struct Item
    {
        QString path;
        QString image;
        QSize size;
        QVector<Region> regions;
        int dropped = 0;
        bool read = false;
    };
    QVector<Item> items;
    QStringList folders;
    QString suffix;
    bool each = false;
    for (const QString &entry : options->source.files) {
        const QString folder = entry.section(kEnding, 0, 0);
        suffix = entry.section(kEnding, 1, 1);
        each = entry.endsWith(kEach);
        folders.append(folder);
        for (const QString &name : scan.images().value(folder)) {
            if (suffixOf(DatasetPath::stemOf(name)) != suffix)
                continue;
            Item item;
            item.path = DatasetPath::join(folder, name);
            if (!imagesOf(scan, item.path, &item.image).isEmpty())
                items.append(item);
        }
    }

    Item *data = items.data();
    constexpr double kSmallest = 12.0;   // pixels; less is noise along edges
    const bool finished = parallelFor(int(items.size()), [&scan, data](int i) {
        Item &item = data[i];
        const std::optional<MaskPixels> mask = readMask(scan.absolute(item.path));
        if (!mask)
            return;
        item.read = true;
        item.size = QSize(mask->width, mask->height);
        // The rectangle each value covers, so that only that much is traced.
        QVector<QRect> extent(mask->values.size());
        const char *pixel = mask->index.constData();
        for (int y = 0; y < mask->height; ++y) {
            for (int x = 0; x < mask->width; ++x, ++pixel) {
                QRect &r = extent[uchar(*pixel)];
                if (r.isNull())
                    r = QRect(x, y, 1, 1);
                else if (x < r.left() || x > r.right() || y > r.bottom())
                    r = r.united(QRect(x, y, 1, 1));
            }
        }
        for (int n = 0; n < mask->values.size(); ++n) {
            const QRect r = extent.at(n);
            QByteArray part(qsizetype(r.width()) * r.height(), 0);
            for (int y = 0; y < r.height(); ++y) {
                const char *from = mask->index.constData() + qsizetype(r.top() + y) * mask->width + r.left();
                char *to = part.data() + qsizetype(y) * r.width();
                for (int x = 0; x < r.width(); ++x)
                    to[x] = uchar(from[x]) == n ? 1 : 0;
            }
            Region region;
            region.value = mask->values.at(n);
            region.color = mask->colors.at(n);
            region.rings = MaskPolygons::ringsWithHoles(part, r.width(), r.height(), kSmallest, &item.dropped);
            for (QVector<QPointF> &ring : region.rings) {
                for (QPointF &p : ring)
                    p += QPointF(r.topLeft());
            }
            item.regions.append(region);
        }
    }, options->progress);
    if (!finished) {
        report.fail(QStringLiteral("Cancelled."));
        return report;
    }

    // ---- values to classes ----------------------------------------------------
    const Legend legend = legendFor(scan, folders, suffix);
    QMap<int, QRgb> values;
    QSet<QRgb> colors;
    for (const Item &item : std::as_const(items)) {
        for (const Region &region : item.regions) {
            if (region.value >= 0)
                values.insert(region.value, region.color);
            else
                colors.insert(region.color);
        }
    }
    // Black and white pictures: white is the one thing they show.
    const bool binary = !legend.known && colors.isEmpty()
                        && std::all_of(values.keyBegin(), values.keyEnd(), [](int v) { return v == 0 || v == 255; });
    const QSet<QRgb> blackWhite{qRgb(0, 0, 0), qRgb(255, 255, 255)};
    const bool binaryColors = !legend.known && values.isEmpty() && (colors - blackWhite).isEmpty();
    const auto className = [&](const Region &region) -> QString {
        if (legend.known) {
            const auto byColor = legend.byColor.constFind(region.color);
            // A legend with colours describes the pixel's colour; grey pictures
            // that do not use those colours hold the row numbers.
            if (byColor != legend.byColor.constEnd())
                return Legend::isBackground(*byColor) ? QString() : *byColor;
            if (region.value < 0)
                return QString();
            const QString name = legend.byValue.value(region.value);
            return Legend::isBackground(name) ? QString() : name;
        }
        if (binary || binaryColors)
            return (region.color & 0xffffff) != 0 || region.value > 0 ? QStringLiteral("object") : QString();
        if (each)
            return region.value > 0 ? QStringLiteral("object") : QString();
        if (region.value == 0 || region.value == 255 || (region.value < 0 && (region.color & 0xffffff) == 0))
            return QString();   // background, and the usual number for "do not care"
        return region.value >= 0 ? QStringLiteral("class_%1").arg(region.value)
                                 : QColor(region.color).name();
    };
    if (legend.known) {
        // Every class the dataset has, in its order.
        QList<int> rows = legend.byValue.keys();
        std::sort(rows.begin(), rows.end());
        for (int row : std::as_const(rows)) {
            if (!Legend::isBackground(legend.byValue.value(row)))
                out->schema.ensureClass(legend.byValue.value(row));
        }
    }

    DatasetAssembler assembler(*options, out, &report);
    assembler.setLabelFolders(folders);
    assembler.alsoTakeUnlabelledImages();
    int unreadable = 0;
    int dropped = 0;
    for (const Item &item : std::as_const(items)) {
        if (!item.read) {
            ++unreadable;
            continue;
        }
        dropped += item.dropped;
        DatasetAssembler::Image &image =
            assembler.add(item.image, DatasetPath::join(DatasetPath::folderOf(item.path), QString()));
        image.declaredSize = item.size;
        for (const Region &region : item.regions) {
            const QString name = className(region);
            if (name.isEmpty())
                continue;
            const int labelId = out->schema.ensureClass(name);
            for (const QVector<QPointF> &ring : region.rings) {
                AnnoShape shape = AnnoShape::makePolygon(ring, labelId);
                if (each && region.rings.size() > 1)    // one object in several pieces
                    shape.setAttribute(QLatin1String(ShapeAttribute::kObjectGroup), QString::number(region.value));
                image.content.addShape(shape);
            }
        }
    }
    if (assembler.count() == 0) {
        report.fail(QStringLiteral("None of the masks could be read."));
        return report;
    }
    if (!assembler.finish())
        return report;
    if (each) {
        report.note(QStringLiteral("The values in the masks count 1, 2, 3 on each image, so each is taken for one object, all of one class. "
                                   "If they are classes, choose the other way of reading these masks when you open the folder."));
    } else {
        report.warn(QStringLiteral("Every separate region of the masks is a polygon of its own. Objects of "
                                   "one class that touch are one region, as masks do not tell them apart."));
    }
    if (!each && !legend.known && !binary && !binaryColors) {
        report.warn(QStringLiteral("The dataset does not say what the values in the masks mean, so the "
                                   "classes are named after them. Rename them in the Labels panel."));
    }
    if (dropped > 0)
        report.warn(QStringLiteral("%1 speck(s) under %2 pixels were left out.").arg(dropped).arg(int(kSmallest)));
    if (unreadable > 0)
        report.warn(QStringLiteral("%1 mask(s) could not be read.").arg(unreadable));
    return report;
}

QStringList MaskFormat::filesReplacedByExport(const Project &project, const ExportOptions &options) const
{
    QStringList masks;
    QStringList images;
    for (const char *part : {"train", "val", "test"}) {
        masks << QStringLiteral("masks/") + QLatin1String(part);
        images << QStringLiteral("images/") + QLatin1String(part);
    }
    QStringList files = ExportLoop::leftovers(project, options.outputDir, masks, {QStringLiteral("*.png")});
    if (options.copyImages)
        files += ExportLoop::leftovers(project, options.outputDir, images, ImageFolderSource::supportedNameFilters());
    return files;
}

IoReport MaskFormat::exportDataset(const Project &project, const ExportOptions &options) const
{
    IoReport report;
    if (!ExportLoop::ready(project, options, &report))
        return report;
    const QList<int> frames = FrameExporter::framesToExport(project, options);
    if (frames.isEmpty()) {
        report.fail(QStringLiteral("Nothing to export: no annotated frames."));
        return report;
    }
    // Value 0 is the background and 255 "do not care"; the classes are between.
    const LabelSchema &schema = project.labelSchema();
    if (schema.exportClassCount() > 254) {
        report.fail(QStringLiteral("Mask images hold at most 254 classes; this project has %1.")
                        .arg(schema.exportClassCount()));
        return report;
    }
    if (!mayHoldLabels(project, options, {QStringLiteral("masks/train"), QStringLiteral("masks/val"), QStringLiteral("masks/test")}, &report))
        return report;
    if (options.replacePreviousExport) {
        for (const QString &path : filesReplacedByExport(project, options))
            QFile::remove(path);
    }

    QVector<QRgb> table = vocColors();   // background black, and a colour for unused values
    table[255] = qRgb(224, 224, 192);
    QString legend = QStringLiteral("# label:color_rgb:parts:actions\nbackground:0,0,0::\n");
    QString names = QStringLiteral("background\n");
    const QStringList exportNames = schema.exportClassNames();
    for (int i = 0; i < exportNames.size(); ++i) {
        const LabelClass *label = schema.findClassByName(exportNames.at(i));
        QRgb color = label ? label->color.rgb() : table.at(i + 1);
        // Two classes of one colour could not be told apart by colour.
        while (table.mid(0, i + 1).contains(color) || color == table.at(255))
            color = qRgb(qRed(color), qGreen(color), (qBlue(color) + 1) % 256);
        table[i + 1] = color;
        legend += QStringLiteral("%1:%2,%3,%4::\n").arg(exportNames.at(i)).arg(qRed(color)).arg(qGreen(color)).arg(qBlue(color));
        names += exportNames.at(i) + QLatin1Char('\n');
    }

    const QDir root(options.outputDir);
    int boxes = 0;
    const auto write = [&](const ExportLoop::Frame &frame) {
        QImage mask(frame.size, QImage::Format_Indexed8);
        mask.setColorTable(table);
        mask.fill(0);
        // Painted by hand into the numbers: QPainter does not draw on indexed
        // pictures. Large shapes first, so that a car stays on top of its road.
        struct Fill
        {
            QVector<QPointF> ring;
            uchar value;
            double area;
            int order;      // what somebody put in front stays in front
        };
        QVector<Fill> fills;
        for (const AnnoShape &shape : frame.shapes) {
            const int value = schema.exportIndex(shape.labelId()) + 1;
            if (value <= 0)
                continue;
            if (shape.type() == ShapeType::Polygon && shape.points().size() >= 3) {
                fills.append({shape.points(), uchar(value), IoGeometry::polygonArea(shape.points()), shape.order()});
                ++report.shapes;
            } else if (shape.type() == ShapeType::Rect) {
                // Somewhere in the box is the object, and its outline is not
                // known: training skips these pixels.
                fills.append({shape.rotatedRectCorners(), 255, 1e12, INT_MIN});
                ++boxes;
            }
        }
        std::stable_sort(fills.begin(), fills.end(), [](const Fill &a, const Fill &b) {
            return a.order != b.order ? a.order < b.order : a.area > b.area;
        });
        for (const Fill &fill : std::as_const(fills)) {
            const QRect area = QPolygonF(fill.ring).boundingRect().toAlignedRect() & mask.rect();
            if (area.isEmpty())
                continue;
            QImage stencil(area.size(), QImage::Format_Grayscale8);
            stencil.fill(0);
            QPainter painter(&stencil);
            painter.setPen(Qt::NoPen);
            painter.setBrush(Qt::white);
            painter.translate(-area.topLeft());
            painter.drawPolygon(QPolygonF(fill.ring), Qt::OddEvenFill);
            painter.end();
            for (int y = 0; y < area.height(); ++y) {
                const uchar *from = stencil.constScanLine(y);
                uchar *to = mask.scanLine(area.top() + y) + area.left();
                for (int x = 0; x < area.width(); ++x) {
                    if (from[x])
                        to[x] = fill.value;
                }
            }
        }
        const QString path = root.filePath(QStringLiteral("masks/%1/%2.png").arg(FrameExporter::splitName(frame.part), frame.stem));
        FileIO::makePath(QFileInfo(path).absolutePath());
        if (!mask.save(path)) {
            report.fail(QStringLiteral("Could not write ") + path);
            return false;
        }
        return true;
    };
    const auto imageFolder = [](const ExportLoop::Frame &frame) {
        return QStringLiteral("images/") + FrameExporter::splitName(frame.part);
    };
    if (!ExportLoop::run(project, options, frames, &report, imageFolder, write))
        return report;
    if (!ExportLoop::writeFile(root.filePath(QStringLiteral("labelmap.txt")), legend.toUtf8(), &report)
        || !ExportLoop::writeFile(root.filePath(QStringLiteral("classes.txt")), names.toUtf8(), &report)) {
        return report;
    }
    report.outputs << QStringLiteral("masks/ (pixel value = line in classes.txt, from 0)")
                   << QStringLiteral("labelmap.txt (the same with colours)");
    if (options.copyImages)
        report.outputs << QStringLiteral("images/");
    if (boxes > 0) {
        report.warn(QStringLiteral("%1 object(s) have only a box, no outline. Their boxes are marked 255, "
                                   "which training code skips.").arg(boxes));
    }
    report.ok = true;
    return report;
}
