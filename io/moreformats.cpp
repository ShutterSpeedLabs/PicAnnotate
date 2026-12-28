#include "moreformats.h"
#include "takenout.h"

#include "cocorle.h"
#include "datasetassembler.h"
#include "exportloop.h"
#include "folderscan.h"
#include "frameexporter.h"
#include "imageobjects.h"
#include "iogeometry.h"
#include "maskformat.h"
#include "maskpolygons.h"
#include "motformat.h"
#include "splitplanner.h"

#include "../core/project.h"
#include "../core/fileio.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPolygonF>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>
#include <QtEndian>
#include <QtMath>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <utility>

namespace {

using Frame = ExportLoop::Frame;
using Parts = SimpleFormat::Parts;

// ---- what all of them need -----------------------------------------------------------------

// "train/images", or just "images" without parts.
QString inPart(const ExportOptions &options, DatasetPart part, const QString &folder)
{
    if (!options.hasSplits())
        return folder;
    return folder.isEmpty() ? FrameExporter::splitName(part) : FrameExporter::splitName(part) + QLatin1Char('/') + folder;
}

QString attributeOf(const AnnoShape &shape, const char *name)
{
    return shape.attributes().value(QLatin1String(name)).toString();
}

bool isSet(const AnnoShape &shape, const char *name)
{
    const QVariant value = shape.attributes().value(QLatin1String(name));
    return value.toBool() || value.toInt() > 0;
}

// The usual way of an export: `perFrame` for each image, then `finish` for the files that
// hold everything.
enum ExportWay
{
    Usual = 0,
    OwnImages = 1,     // `perFrame` writes the image, too
    WithClasses = 2    // images with only a class of their own belong to it
};
IoReport exportAll(const Project &project, const ExportOptions &options, const std::function<QString(DatasetPart)> &imageFolder,
                   const std::function<bool(const Frame &, IoReport *)> &perFrame, const std::function<bool(IoReport *)> &finish = {},
                   int way = Usual)
{
    IoReport report;
    if (!ExportLoop::ready(project, options, &report))
        return report;
    const QList<int> frames = way & WithClasses ? framesToExportAnd(project, options, hasImageClasses) : FrameExporter::framesToExport(project, options);
    if (frames.isEmpty()) {
        report.fail(QStringLiteral("Nothing to export: no annotated frames."));
        return report;
    }
    ExportOptions loop = options;
    loop.copyImages = options.copyImages && !(way & OwnImages);
    if (!ExportLoop::run(project, loop, frames, &report, [&](const Frame &frame) { return imageFolder(frame.part); },
                         [&](const Frame &frame) { return perFrame(frame, &report); }))
        return report;
    if (finish && !finish(&report))
        return report;
    report.ok = true;
    return report;
}

// Masks need outlines. Without any, the files would hold nothing at all.
bool hasOutlines(const Project &project, const ExportOptions &options, IoReport *report)
{
    bool shapes = false;
    for (int frame : FrameExporter::framesToExport(project, options)) {
        for (const AnnoShape &shape : project.plainShapes(frame)) {
            if (shape.type() == ShapeType::Polygon)
                return true;
            shapes = true;
        }
    }
    if (shapes)
        report->fail(QStringLiteral("There are no outlines to export. AI > Boxes to Outlines makes them from boxes."));
    return !shapes;
}

// Rows of one file for each part, or one file without parts.
struct PerPart
{
    QMap<int, QByteArray> text;
    QMap<int, QJsonArray> list;
};

struct Region
{
    const LabelClass *label = nullptr;
    const AnnoShape *shape = nullptr;   // the first of its pieces
    int pieces = 1;
    QRectF box;                         // upright, inside of the image, around all pieces
    QVector<QPointF> outline;           // of a single turned box or outline; empty for a box
};

// The boxes and outlines on an image; what is none is counted. An object in several pieces is
// one region, or one for each piece without `joined`. Given `crowds`, places with a crowd are
// left out and counted there: for formats that would make a single large object of them.
QVector<Region> regionsOf(const Project &project, const Frame &frame, IoReport *report, int *crowds = nullptr, bool joined = true)
{
    QVector<Region> out;
    for (const ImageObject &object : ImageObject::of(frame.shapes, joined)) {
        const AnnoShape &shape = object.first();
        Region one;
        one.label = project.labelSchema().findClass(shape.labelId());
        one.shape = &shape;
        one.pieces = int(object.pieces.size());
        if (!one.label)
            continue;
        // An object with key points has a box, too.
        if (shape.type() != ShapeType::Rect && shape.type() != ShapeType::Polygon && shape.type() != ShapeType::Skeleton) {
            ++report->skipped;
            continue;
        }
        if (crowds && object.isCrowd()) {
            ++*crowds;
            continue;
        }
        one.box = IoGeometry::clampRectToImage(object.box(frame.size), frame.size);
        if (!IoGeometry::isExportableRect(one.box))
            continue;
        if (one.pieces == 1 && shape.type() == ShapeType::Polygon)
            one.outline = IoGeometry::clampPointsToImage(shape.points(), frame.size);
        else if (one.pieces == 1 && shape.isRotated())
            one.outline = shape.rotatedRectCorners();
        out.append(one);
    }
    return out;
}

// Label files, one or few, that `isIt` knows by their beginning; those of the parts of one
// dataset are one source.
QVector<DatasetSource> findFiles(const FolderScan &scan, const QString &format, const QStringList &extensions, int confidence,
                                 const std::function<bool(const QByteArray &head, const QString &path)> &isIt)
{
    QMap<QString, QStringList> sets;
    for (const QString &extension : extensions) {
        const QMap<QString, QStringList> byFolder = scan.files(extension);
        for (auto it = byFolder.constBegin(); it != byFolder.constEnd(); ++it) {
            if (it->size() > 50)
                continue;
            for (const QString &name : it.value()) {
                const QString path = DatasetPath::join(it.key(), name);
                if (isIt(scan.head(path, 6000), path))
                    sets[DatasetPath::withoutPart(path)].append(path);
            }
        }
    }
    QVector<DatasetSource> found;
    for (auto it = sets.constBegin(); it != sets.constEnd(); ++it) {
        DatasetSource source;
        source.formatId = format;
        source.name = DatasetPath::describe(it.key());
        source.files = it.value();
        source.labelFileCount = int(it->size());
        source.confidence = confidence;
        found.append(source);
    }
    return found;
}

// One label file for each image.
QVector<DatasetSource> findFolders(const FolderScan &scan, const QString &format, const QString &extension, int confidence,
                                   const std::function<std::optional<bool>(const QByteArray &head, const QString &path)> &isIt)
{
    QVector<DatasetSource> found;
    for (const FolderScan::LabelSet &set : scan.labelSets(extension, [&](const QString &file) { return isIt(scan.head(file), file); })) {
        DatasetSource source;
        source.formatId = format;
        source.name = set.name;
        source.files = set.folders;
        source.labelFileCount = set.files;
        source.confidence = confidence;
        found.append(source);
    }
    return found;
}

// Reads a format of one or a few files; `read` puts what is in one into the assembler.
// `silentAboutEmpty`: the format has no line for an image without objects.
IoReport readFiles(const ImportOptions &options, ImportedDataset *out,
                   const std::function<bool(QFile *, const QString &relative, DatasetAssembler *, IoReport *)> &read, bool silentAboutEmpty = false)
{
    IoReport report;
    DatasetAssembler assembler(options, out, &report);
    if (silentAboutEmpty)
        assembler.alsoTakeUnlabelledImages();
    const DatasetReading::SingleFiles files = DatasetReading::singleFiles(options, assembler.scan());
    if (files.absolute.isEmpty()) {
        report.fail(QStringLiteral("There are no such label files."));
        return report;
    }
    for (int i = 0; i < files.absolute.size(); ++i) {
        if (!options.keepGoing(i, int(files.absolute.size()))) {
            report.fail(QStringLiteral("Cancelled."));
            return report;
        }
        QFile file(files.absolute.at(i));
        if (!file.open(QIODevice::ReadOnly)) {
            report.fail(QStringLiteral("Could not read %1: %2").arg(files.absolute.at(i), file.errorString()));
            return report;
        }
        if (!read(&file, files.relative.at(i), &assembler, &report))
            return report;
    }
    assembler.finish(true);
    return report;
}

// Reads a format with one file for each image.
IoReport readFolders(const ImportOptions &given, ImportedDataset *out, const IDatasetFormat &format, const QString &extension,
                     const std::function<QString(const DatasetReading::LabelFile &)> &imageName,
                     const std::function<void(const DatasetReading::LabelFile &, DatasetAssembler::Image *, int *broken)> &read)
{
    IoReport report;
    const std::optional<ImportOptions> options = DatasetReading::withDetectedSource(given, format, &report);
    if (!options)
        return report;
    const auto files = DatasetReading::readAll(*options, options->source.files, extension, &report);
    if (!files)
        return report;
    DatasetAssembler assembler(*options, out, &report);
    assembler.alsoTakeUnlabelledImages();
    int broken = 0;
    for (const DatasetReading::LabelFile &file : *files) {
        const QString name = imageName(file);
        if (!file.read || name.isEmpty() || options->scan->findImages(name, file.place()).isEmpty())
            continue;
        read(file, &assembler.add(name, file.place()), &broken);
    }
    if (assembler.finish() && broken > 0)
        report.warn(QStringLiteral("%1 line(s) could not be read.").arg(broken));
    return report;
}

QStringList csvCells(const QByteArray &line)
{
    QStringList cells;
    QByteArray cell;
    bool quoted = false;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const char c = line.at(i);
        if (quoted) {
            if (c == '"' && i + 1 < line.size() && line.at(i + 1) == '"') {
                cell += '"';
                ++i;
            } else if (c == '"') {
                quoted = false;
            } else {
                cell += c;
            }
        } else if (c == '"') {
            quoted = true;
        } else if (c == ',') {
            cells << QString::fromUtf8(cell);
            cell.clear();
        } else if (c != '\r' && c != '\n') {
            cell += c;
        }
    }
    cells << QString::fromUtf8(cell);
    return cells;
}

QByteArray csvCell(const QString &text)
{
    QByteArray bytes = text.toUtf8();
    if (!bytes.contains(',') && !bytes.contains('"') && !bytes.contains('\n'))
        return bytes;
    return '"' + bytes.replace("\"", "\"\"") + '"';
}

QString oneWord(const QString &name)
{
    return name.simplified().replace(QLatin1Char(' '), QLatin1Char('_'));
}

QByteArray decimals(double value, int digits = 2)
{
    return QByteArray::number(value, 'f', digits);
}

// The pixels of a shape, one byte for each, as large as the image.
QByteArray maskOf(const AnnoShape &shape, const QSize &size)
{
    QImage image(size, QImage::Format_Grayscale8);
    image.fill(0);
    QPainter painter(&image);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    painter.drawPolygon(QPolygonF(shape.outline()), Qt::OddEvenFill);
    painter.end();
    QByteArray mask(qsizetype(size.width()) * size.height(), 0);
    for (int y = 0; y < size.height(); ++y) {
        const uchar *row = image.constScanLine(y);
        for (int x = 0; x < size.width(); ++x)
            mask[qsizetype(y) * size.width() + x] = row[x] ? 1 : 0;
    }
    return mask;
}

// The objects of an image as numbers per pixel, small ones in front. Parts of one object
// share a number. `numberOf` gives each its number.
struct Numbered
{
    QVector<int> pixels;             // -1 where nothing is
    QVector<const AnnoShape *> of;   // the first shape of each object
};

Numbered numbered(const Frame &frame, int *boxes)
{
    Numbered out;
    out.pixels.fill(-1, frame.size.width() * frame.size.height());
    struct Object
    {
        QVector<const AnnoShape *> parts;
        double area = 0.0;
        int order = 0;
    };
    QVector<Object> objects;
    QHash<QString, int> groups;
    for (const AnnoShape &shape : frame.shapes) {
        if (shape.type() == ShapeType::Rect) {
            ++*boxes;
            continue;
        }
        if (shape.type() != ShapeType::Polygon || shape.points().size() < 3)
            continue;
        const QString group = attributeOf(shape, ShapeAttribute::kObjectGroup);
        const QString key = QStringLiteral("%1 %2").arg(shape.labelId()).arg(group);
        int at = group.isEmpty() ? -1 : groups.value(key, -1);
        if (at < 0) {
            at = int(objects.size());
            objects.append(Object());
            objects[at].order = shape.order();
            if (!group.isEmpty())
                groups.insert(key, at);
        }
        objects[at].parts.append(&shape);
        objects[at].area += IoGeometry::polygonArea(shape.points());
    }
    std::stable_sort(objects.begin(), objects.end(), [](const Object &a, const Object &b) { return a.order != b.order ? a.order < b.order : a.area > b.area; });
    for (const Object &object : std::as_const(objects)) {
        const int number = int(out.of.size());
        out.of.append(object.parts.first());
        for (const AnnoShape *part : object.parts) {
            const QByteArray mask = maskOf(*part, frame.size);
            for (qsizetype i = 0; i < mask.size(); ++i) {
                if (mask.at(i))
                    out.pixels[i] = number;
            }
        }
    }
    return out;
}

// Outlines of a mask, tied together when there are several.
void addMask(FrameAnnotations *frame, const QByteArray &mask, int width, int height, int labelId, const QString &object, const QVariantMap &attributes = {}, int track = -1)
{
    const QVector<QVector<QPointF>> rings = MaskPolygons::ringsWithHoles(mask, width, height, 4.0);
    for (const QVector<QPointF> &ring : rings) {
        AnnoShape shape = AnnoShape::makePolygon(ring, labelId);
        QVariantMap all = attributes;
        if (rings.size() > 1)
            all.insert(QLatin1String(ShapeAttribute::kObjectGroup), object);
        if (!all.isEmpty())
            shape.setAttributes(all);
        shape.setTrackId(track);
        frame->addShape(shape);
    }
}

// ---- KITTI ---------------------------------------------------------------------------------------

// type truncated occluded alpha x1 y1 x2 y2 h w l x y z ry [score]
bool kittiLine(const QByteArray &line, QList<QByteArray> *cells)
{
    *cells = line.simplified().split(' ');
    if (cells->size() < 15 || cells->size() > 18)
        return false;
    bool word = false;
    cells->first().toDouble(&word);
    if (word)
        return false;
    for (int i = 1; i < 15; ++i) {
        bool ok = false;
        cells->at(i).toDouble(&ok);
        if (!ok)
            return false;
    }
    return true;
}

Parts kitti()
{
    Parts f;
    f.id = QStringLiteral("kitti");
    f.name = QStringLiteral("KITTI");
    f.description = QStringLiteral("One text file per image: class, whether it is cut off or hidden, and the box. For NVIDIA TAO and many driving datasets.");
    f.tasks = {DatasetTask::Detection};
    f.detect = [](const FolderScan &scan) {
        return findFolders(scan, QStringLiteral("kitti"), QStringLiteral("txt"), 87, [](const QByteArray &head, const QString &) -> std::optional<bool> {
            for (const QByteArray &line : head.split('\n')) {
                QList<QByteArray> cells;
                if (!line.trimmed().isEmpty())
                    return kittiLine(line, &cells);
            }
            return std::nullopt;
        });
    };
    f.made = {{QStringLiteral("label_2"), {QStringLiteral("*.txt")}}, {QStringLiteral("image_2"), {}}};
    f.write = [](const Project &project, const ExportOptions &options) {
        const QDir root(options.outputDir);
        return exportAll(project, options, [&](DatasetPart part) { return inPart(options, part, QStringLiteral("image_2")); },
                         [&](const Frame &frame, IoReport *report) {
            QByteArray rows;
            for (const Region &one : regionsOf(project, frame, report)) {
                const bool crowd = isSet(*one.shape, ShapeAttribute::kCrowd);
                // KITTI's own word for places that count neither way.
                rows += (crowd ? QByteArray("DontCare") : oneWord(one.label->name).toUtf8()) + (isSet(*one.shape, kTruncatedAttribute) ? " 0.50 " : " 0.00 ")
                        + (isSet(*one.shape, kOccludedAttribute) ? "1" : "0") + " -10 " + decimals(one.box.left()) + ' ' + decimals(one.box.top()) + ' '
                        + decimals(one.box.right()) + ' ' + decimals(one.box.bottom()) + " -1 -1 -1 -1000 -1000 -1000 -10\n";
                ++report->shapes;
            }
            return ExportLoop::writeFile(root.filePath(inPart(options, frame.part, QStringLiteral("label_2/")) + frame.stem + QStringLiteral(".txt")), rows, report);
        });
    };
    return f;
}

IoReport readKitti(const ImportOptions &options, ImportedDataset *out, const IDatasetFormat &format)
{
    return readFolders(options, out, format, QStringLiteral("txt"), [](const DatasetReading::LabelFile &file) { return DatasetPath::stemOf(file.name); },
                       [out](const DatasetReading::LabelFile &file, DatasetAssembler::Image *image, int *broken) {
        for (const QByteArray &line : file.text.split('\n')) {
            if (line.trimmed().isEmpty())
                continue;
            QList<QByteArray> cells;
            if (!kittiLine(line, &cells)) {
                ++*broken;
                continue;
            }
            const QRectF box(QPointF(cells.at(4).toDouble(), cells.at(5).toDouble()), QPointF(cells.at(6).toDouble(), cells.at(7).toDouble()));
            const bool crowd = cells.first() == "DontCare";
            AnnoShape shape = AnnoShape::makeRect(box.normalized(), out->schema.ensureClass(crowd ? QStringLiteral("DontCare") : QString::fromUtf8(cells.first())));
            if (crowd)
                shape.setAttribute(QLatin1String(ShapeAttribute::kCrowd), 1);
            if (cells.at(1).toDouble() > 0.0)
                shape.setAttribute(QLatin1String(kTruncatedAttribute), true);
            if (cells.at(2).toInt() == 1 || cells.at(2).toInt() == 2)
                shape.setAttribute(QLatin1String(kOccludedAttribute), 1);
            image->content.addShape(shape);
        }
    });
}

// ---- Open Images --------------------------------------------------------------------------------------

Parts openImages()
{
    Parts f;
    f.id = QStringLiteral("openimages");
    f.name = QStringLiteral("Open Images (CSV)");
    f.description = QStringLiteral("One table with a line for each box, in parts of the image, and one with the names of the classes.");
    f.tasks = {DatasetTask::Detection};
    f.fileFilter = QStringLiteral("Open Images boxes (*.csv)");
    f.detect = [](const FolderScan &scan) {
        return findFiles(scan, QStringLiteral("openimages"), {QStringLiteral("csv")}, 90, [](const QByteArray &head, const QString &) {
            return head.startsWith("ImageID,") && head.contains("LabelName") && head.contains("XMin") && head.contains("YMax");
        });
    };
    f.read = [](const ImportOptions &options, ImportedDataset *out) {
        return readFiles(options, out, [out](QFile *file, const QString &relative, DatasetAssembler *assembler, IoReport *report) {
            // "/m/0k4j" is called "Car" in a table beside it.
            QHash<QString, QString> names;
            QDir folder = QFileInfo(*file).absoluteDir();
            for (int level = 0; level < 2 && names.isEmpty(); ++level) {
                for (const QFileInfo &table : folder.entryInfoList({QStringLiteral("*class*description*.csv")}, QDir::Files)) {
                    QFile list(table.filePath());
                    if (!list.open(QIODevice::ReadOnly))
                        continue;
                    while (!list.atEnd()) {
                        const QStringList cells = csvCells(list.readLine());
                        if (cells.size() >= 2)
                            names.insert(cells.at(0).trimmed(), cells.at(1).trimmed());
                    }
                }
                folder.cdUp();
            }
            const QStringList heads = csvCells(file->readLine());
            const auto column = [&heads](const char *name) { return int(heads.indexOf(QLatin1String(name))); };
            const int image = column("ImageID"), label = column("LabelName"), x1 = column("XMin"), x2 = column("XMax"), y1 = column("YMin"), y2 = column("YMax");
            const int occluded = column("IsOccluded"), truncated = column("IsTruncated"), group = column("IsGroupOf");
            QHash<QString, DatasetAssembler::Image *> images;
            QHash<QString, QSize> sizes;
            int unknown = 0;
            while (!file->atEnd()) {
                const QByteArray line = file->readLine();
                if (line.trimmed().isEmpty())
                    continue;
                const QStringList cells = csvCells(line);
                const QString id = cells.value(image);
                DatasetAssembler::Image *&at = images[id];
                if (!at) {
                    at = &assembler->add(id, relative);
                    const QVector<FolderScan::Match> match = assembler->scan().findImages(id, relative);
                    sizes.insert(id, match.isEmpty() ? QSize() : FileIO::imageSize(assembler->scan().absolute(match.first().path)));
                }
                const QSize size = sizes.value(id);
                if (size.isEmpty()) {
                    ++unknown;
                    continue;
                }
                const QRectF box(QPointF(cells.value(x1).toDouble() * size.width(), cells.value(y1).toDouble() * size.height()),
                                 QPointF(cells.value(x2).toDouble() * size.width(), cells.value(y2).toDouble() * size.height()));
                const QString name = cells.value(label);
                AnnoShape shape = AnnoShape::makeRect(box.normalized(), out->schema.ensureClass(names.value(name, name)));
                if (cells.value(occluded) == QLatin1String("1"))
                    shape.setAttribute(QLatin1String(kOccludedAttribute), 1);
                if (cells.value(truncated) == QLatin1String("1"))
                    shape.setAttribute(QLatin1String(kTruncatedAttribute), true);
                if (cells.value(group) == QLatin1String("1"))
                    shape.setAttribute(QLatin1String(ShapeAttribute::kCrowd), 1);
                at->content.addShape(shape);
            }
            if (unknown > 0)
                report->warn(QStringLiteral("%1 box(es) are on images that are not here.").arg(unknown));
            return true;
        }, true);
    };
    f.made = {{QString(), {QStringLiteral("*annotations-bbox.csv"), QStringLiteral("class-descriptions.csv")}}, {QStringLiteral("images"), {}}};
    f.write = [](const Project &project, const ExportOptions &options) {
        const QDir root(options.outputDir);
        PerPart rows;
        return exportAll(project, options, [&](DatasetPart part) { return QStringLiteral("images") + (options.hasSplits() ? QLatin1Char('/') + FrameExporter::splitName(part) : QString()); },
                         [&](const Frame &frame, IoReport *report) {
            QByteArray &text = rows.text[int(frame.part)];
            if (text.isEmpty())
                text = "ImageID,Source,LabelName,Confidence,XMin,XMax,YMin,YMax,IsOccluded,IsTruncated,IsGroupOf,IsDepiction,IsInside\n";
            const double w = frame.size.width(), h = frame.size.height();
            for (const Region &one : regionsOf(project, frame, report)) {
                text += csvCell(frame.stem) + ",picannotate," + csvCell(one.label->name) + ",1," + decimals(one.box.left() / w, 6) + ',' + decimals(one.box.right() / w, 6) + ','
                        + decimals(one.box.top() / h, 6) + ',' + decimals(one.box.bottom() / h, 6) + ',' + (isSet(*one.shape, kOccludedAttribute) ? '1' : '0') + ','
                        + (isSet(*one.shape, kTruncatedAttribute) ? '1' : '0') + ',' + (isSet(*one.shape, ShapeAttribute::kCrowd) ? '1' : '0') + ",0,0\n";
                ++report->shapes;
            }
            return true;
        }, [&](IoReport *report) {
            for (auto it = rows.text.constBegin(); it != rows.text.constEnd(); ++it) {
                // Open Images writes the word out.
                const QString part = DatasetPart(it.key()) == DatasetPart::Val ? QStringLiteral("validation") : FrameExporter::splitName(DatasetPart(it.key()));
                if (!ExportLoop::writeFile(root.filePath(part + QStringLiteral("-annotations-bbox.csv")), it.value(), report))
                    return false;
            }
            QByteArray names;
            for (const LabelClass &label : project.labelSchema().classes())
                names += csvCell(label.name) + ',' + csvCell(label.name) + '\n';
            report->outputs << QStringLiteral("*-annotations-bbox.csv") << QStringLiteral("class-descriptions.csv");
            return ExportLoop::writeFile(root.filePath(QStringLiteral("class-descriptions.csv")), names, report);
        });
    };
    return f;
}

// ---- CreateML -----------------------------------------------------------------------------------------------

Parts createMl()
{
    Parts f;
    f.id = QStringLiteral("createml");
    f.name = QStringLiteral("Create ML (Apple)");
    f.description = QStringLiteral("One JSON file beside the images with the middle and size of each box, for Apple's Create ML.");
    f.tasks = {DatasetTask::Detection};
    f.fileFilter = QStringLiteral("Create ML labels (*.json)");
    f.detect = [](const FolderScan &scan) {
        return findFiles(scan, QStringLiteral("createml"), {QStringLiteral("json")}, 90, [](const QByteArray &head, const QString &) {
            // With many boxes on the first image, its name comes later than this.
            return head.trimmed().startsWith('[') && head.contains("\"coordinates\"") && head.contains("\"annotation") && (head.contains("\"image") || head.size() >= 6000);
        });
    };
    f.read = [](const ImportOptions &options, ImportedDataset *out) {
        return readFiles(options, out, [out](QFile *file, const QString &relative, DatasetAssembler *assembler, IoReport *report) {
            const QJsonArray list = QJsonDocument::fromJson(file->readAll()).array();
            if (list.isEmpty()) {
                report->fail(QStringLiteral("%1 holds no Create ML labels.").arg(relative));
                return false;
            }
            for (const QJsonValue &one : list) {
                DatasetAssembler::Image &image = assembler->add(one[QLatin1String(one[QLatin1String("image")].isString() ? "image" : "imagefilename")].toString(), relative);
                const QJsonArray annotations = one[QLatin1String(one[QLatin1String("annotations")].isArray() ? "annotations" : "annotation")].toArray();
                for (const QJsonValue &annotation : annotations) {
                    const QJsonObject c = annotation[QLatin1String("coordinates")].toObject();
                    const double w = c["width"].toDouble(), h = c["height"].toDouble();
                    if (w > 0 && h > 0)
                        image.content.addShape(AnnoShape::makeRect(QRectF(c["x"].toDouble() - w / 2, c["y"].toDouble() - h / 2, w, h),
                                                                   out->schema.ensureClass(annotation[QLatin1String("label")].toString(QStringLiteral("object")))));
                }
            }
            return true;
        });
    };
    f.made = {{QString(), {QStringLiteral("_annotations.createml.json")}}};
    f.write = [](const Project &project, const ExportOptions &options) {
        const QDir root(options.outputDir);
        PerPart rows;
        int crowds = 0;
        return exportAll(project, options, [&](DatasetPart part) { return inPart(options, part, QString()); }, [&](const Frame &frame, IoReport *report) {
            QJsonArray list;
            for (const Region &one : regionsOf(project, frame, report, &crowds)) {
                list.append(QJsonObject{{"label", one.label->name}, {"coordinates", QJsonObject{{"x", one.box.center().x()}, {"y", one.box.center().y()},
                                                                                              {"width", one.box.width()}, {"height", one.box.height()}}}});
                ++report->shapes;
            }
            rows.list[int(frame.part)].append(QJsonObject{{"image", frame.fileName}, {"annotations", list}});
            return true;
        }, [&](IoReport *report) {
            if (crowds > 0)
                report->note(ImageObject::crowdNote(crowds));
            for (auto it = rows.list.constBegin(); it != rows.list.constEnd(); ++it) {
                const QString path = inPart(options, DatasetPart(it.key()), QStringLiteral("_annotations.createml.json"));
                if (!ExportLoop::writeFile(root.filePath(path), QJsonDocument(it.value()).toJson(), report))
                    return false;
                report->outputs << path;
            }
            return true;
        });
    };
    return f;
}

// ---- VGG Image Annotator ----------------------------------------------------------------------------------------

Parts vgg()
{
    Parts f;
    f.id = QStringLiteral("vgg");
    f.name = QStringLiteral("VGG Image Annotator (VIA)");
    f.description = QStringLiteral("The JSON file of the annotator of Oxford's VGG group: boxes, outlines, circles, ellipses and points.");
    f.tasks = {DatasetTask::Detection, DatasetTask::Segmentation};
    f.fileFilter = QStringLiteral("VIA labels (*.json)");
    f.detect = [](const FolderScan &scan) {
        return findFiles(scan, QStringLiteral("vgg"), {QStringLiteral("json")}, 90, [](const QByteArray &head, const QString &) {
            return head.contains("\"regions\"") && (head.contains("\"shape_attributes\"") || head.contains("_via_") || head.contains("\"file_attributes\""));
        });
    };
    f.read = [](const ImportOptions &options, ImportedDataset *out) {
        return readFiles(options, out, [out](QFile *file, const QString &relative, DatasetAssembler *assembler, IoReport *report) {
            QJsonObject root = QJsonDocument::fromJson(file->readAll()).object();
            if (root.contains("_via_img_metadata"))
                root = root["_via_img_metadata"].toObject();   // a whole project
            if (root.isEmpty()) {
                report->fail(QStringLiteral("%1 holds no VIA labels.").arg(relative));
                return false;
            }
            for (const QJsonValue &entry : std::as_const(root)) {
                DatasetAssembler::Image &image = assembler->add(entry[QLatin1String("filename")].toString(), relative);
                // Its first version had an object of numbered regions here.
                QJsonArray regions = entry[QLatin1String("regions")].toArray();
                for (const QJsonValue &one : entry[QLatin1String("regions")].toObject())
                    regions.append(one);
                QVector<int> classes;
                for (const QJsonValue &value : entry[QLatin1String("file_attributes")].toObject()) {
                    if (value.isString() && !value.toString().isEmpty() && value.toString().size() < 60)
                        classes.append(DatasetReading::imageClass(out, value.toString()));
                }
                image.content.setImageClasses(classes);
                for (const QJsonValue &region : std::as_const(regions)) {
                    const QJsonObject s = region[QLatin1String("shape_attributes")].toObject(), about = region[QLatin1String("region_attributes")].toObject();
                    // Which attribute names the class is up to whoever set it up.
                    QString name;
                    for (const char *key : {"class", "label", "name", "type", "category"}) {
                        if (name.isEmpty() && about[QLatin1String(key)].isString())
                            name = about[QLatin1String(key)].toString();
                    }
                    QVariantMap attributes;
                    for (auto it = about.constBegin(); it != about.constEnd(); ++it) {
                        if (it->isString() && name.isEmpty())
                            name = it->toString();
                        else if (it->isString() && it->toString() != name && !it->toString().isEmpty() && ClassField::isGoodName(it.key()))
                            attributes.insert(it.key(), it->toString());
                    }
                    const int label = out->schema.ensureClass(name.trimmed().isEmpty() ? QStringLiteral("object") : name.trimmed());
                    const QString kind = s["name"].toString();
                    const auto number = [&s](const char *key) { return s[QLatin1String(key)].toDouble(); };
                    QVector<QPointF> points;
                    const QJsonArray xs = s["all_points_x"].toArray(), ys = s["all_points_y"].toArray();
                    for (qsizetype i = 0; i < std::min(xs.size(), ys.size()); ++i)
                        points.append(QPointF(xs.at(i).toDouble(), ys.at(i).toDouble()));
                    std::optional<AnnoShape> shape;
                    if (kind == QLatin1String("rect"))
                        shape = AnnoShape::makeRect(QRectF(number("x"), number("y"), number("width"), number("height")), label);
                    else if (kind == QLatin1String("circle"))
                        shape = AnnoShape::makeEllipse(QRectF(number("cx") - number("r"), number("cy") - number("r"), 2 * number("r"), 2 * number("r")), label);
                    else if (kind == QLatin1String("ellipse"))
                        shape = AnnoShape::makeEllipse(QRectF(number("cx") - number("rx"), number("cy") - number("ry"), 2 * number("rx"), 2 * number("ry")), label,
                                                       qRadiansToDegrees(number("theta")));
                    else if (kind == QLatin1String("polygon") && points.size() >= 3)
                        shape = AnnoShape::makePolygon(points, label);
                    else if (kind == QLatin1String("polyline") && points.size() >= 2)
                        shape = AnnoShape::makePolyline(points, label);
                    else if (kind == QLatin1String("point"))
                        shape = AnnoShape::makeKeypoint(QPointF(number("cx"), number("cy")), label);
                    if (!shape) {
                        ++report->skipped;
                        continue;
                    }
                    if (!attributes.isEmpty())
                        shape->setAttributes(attributes);
                    image.content.addShape(*shape);
                }
            }
            return true;
        });
    };
    f.made = {{QString(), {QStringLiteral("via_region_data.json")}}};
    f.write = [](const Project &project, const ExportOptions &options) {
        const QDir root(options.outputDir);
        QMap<int, QJsonObject> files;
        return exportAll(project, options, [&](DatasetPart part) { return inPart(options, part, QString()); }, [&](const Frame &frame, IoReport *report) {
            const auto whole = [](const QVector<QPointF> &points, bool x) {
                QJsonArray out;
                for (const QPointF &p : points)
                    out.append(std::round((x ? p.x() : p.y()) * 100.0) / 100.0);
                return out;
            };
            QJsonArray regions;
            // Ellipses are something it knows, so the shapes as they are.
            const QVector<AnnoShape> shapesHere = SkeletonBox::asBoxes(project.resolvedShapes(frame.index), frame.size);
            for (const AnnoShape &shape : shapesHere) {
                const LabelClass *label = project.labelSchema().findClass(shape.labelId());
                if (!label)
                    continue;
                QJsonObject s;
                const QRectF rect = shape.rect();
                if (shape.type() == ShapeType::Rect && !shape.isRotated())
                    s = {{"name", "rect"}, {"x", rect.x()}, {"y", rect.y()}, {"width", rect.width()}, {"height", rect.height()}};
                else if (shape.type() == ShapeType::Ellipse)
                    s = {{"name", "ellipse"}, {"cx", rect.center().x()}, {"cy", rect.center().y()}, {"rx", rect.width() / 2}, {"ry", rect.height() / 2},
                         {"theta", qDegreesToRadians(shape.rotation())}};
                else if (shape.type() == ShapeType::Keypoint)
                    s = {{"name", "point"}, {"cx", shape.points().value(0).x()}, {"cy", shape.points().value(0).y()}};
                else if (shape.type() == ShapeType::Rect || shape.type() == ShapeType::Polygon || shape.type() == ShapeType::Polyline)
                    s = {{"name", shape.type() == ShapeType::Polyline ? "polyline" : "polygon"}, {"all_points_x", whole(shape.outline(), true)}, {"all_points_y", whole(shape.outline(), false)}};
                if (s.isEmpty()) {
                    ++report->skipped;
                    continue;
                }
                regions.append(QJsonObject{{"shape_attributes", s}, {"region_attributes", QJsonObject{{"class", label->name}}}});
                ++report->shapes;
            }
            const qint64 bytes = QFileInfo(root.filePath(inPart(options, frame.part, frame.fileName))).size();
            files[int(frame.part)].insert(frame.fileName + QString::number(bytes), QJsonObject{{"filename", frame.fileName}, {"size", bytes}, {"regions", regions},
                                                                                              {"file_attributes", QJsonObject()}});
            return true;
        }, [&](IoReport *report) {
            for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
                const QString path = inPart(options, DatasetPart(it.key()), QStringLiteral("via_region_data.json"));
                if (!ExportLoop::writeFile(root.filePath(path), QJsonDocument(it.value()).toJson(), report))
                    return false;
                report->outputs << path;
            }
            return true;
        });
    };
    return f;
}

// ---- VoTT --------------------------------------------------------------------------------------------------------------

Parts vott()
{
    Parts f;
    f.id = QStringLiteral("vott");
    f.name = QStringLiteral("VoTT (JSON)");
    f.description = QStringLiteral("The JSON export of Microsoft's Visual Object Tagging Tool.");
    f.tasks = {DatasetTask::Detection, DatasetTask::Segmentation};
    f.fileFilter = QStringLiteral("VoTT export (*.json)");
    f.detect = [](const FolderScan &scan) {
        return findFiles(scan, QStringLiteral("vott"), {QStringLiteral("json")}, 90, [](const QByteArray &head, const QString &) {
            // With many or fine outlines the other words come after what is looked at here.
            return head.contains("\"assets\"") && !head.contains("\"categories\"")
                   && (head.contains("\"tags\"") || head.contains("\"videoSettings\"") || (head.size() >= 6000 && head.contains("\"regions\"") && head.contains("\"asset\"")));
        });
    };
    f.read = [](const ImportOptions &options, ImportedDataset *out) {
        return readFiles(options, out, [out](QFile *file, const QString &relative, DatasetAssembler *assembler, IoReport *report) {
            const QJsonObject root = QJsonDocument::fromJson(file->readAll()).object();
            const QJsonObject assets = root["assets"].toObject();
            if (assets.isEmpty()) {
                report->fail(QStringLiteral("%1 holds no VoTT labels.").arg(relative));
                return false;
            }
            for (const QJsonValue &tag : root["tags"].toArray())
                out->schema.ensureClass(tag[QLatin1String("name")].toString());
            for (const QJsonValue &entry : assets) {
                const QJsonObject asset = entry[QLatin1String("asset")].toObject();
                DatasetAssembler::Image &image = assembler->add(QUrl::fromPercentEncoding(asset["name"].toString().toUtf8()), relative);
                image.declaredSize = QSize(asset["size"][QLatin1String("width")].toInt(), asset["size"][QLatin1String("height")].toInt());
                for (const QJsonValue &region : entry[QLatin1String("regions")].toArray()) {
                    const QJsonArray tags = region[QLatin1String("tags")].toArray();
                    const int label = out->schema.ensureClass(tags.isEmpty() ? QStringLiteral("object") : tags.first().toString());
                    QVector<QPointF> points;
                    for (const QJsonValue &p : region[QLatin1String("points")].toArray())
                        points.append(QPointF(p[QLatin1String("x")].toDouble(), p[QLatin1String("y")].toDouble()));
                    const QJsonObject b = region[QLatin1String("boundingBox")].toObject();
                    AnnoShape shape = AnnoShape::makeRect(QRectF(b["left"].toDouble(), b["top"].toDouble(), b["width"].toDouble(), b["height"].toDouble()), label);
                    if (region[QLatin1String("type")].toString() == QLatin1String("POLYGON") && points.size() >= 3)
                        shape = AnnoShape::makePolygon(points, label);
                    // Further tags of the same region have no place of their own here.
                    QStringList more;
                    for (const QJsonValue &tag : tags.toVariantList().mid(1).isEmpty() ? QJsonArray() : QJsonArray::fromVariantList(tags.toVariantList().mid(1)))
                        more << tag.toString();
                    if (!more.isEmpty())
                        shape.setAttribute(QStringLiteral("tags"), more.join(QStringLiteral(", ")));
                    image.content.addShape(shape);
                }
            }
            return true;
        });
    };
    f.made = {{QString(), {QStringLiteral("vott-export.json")}}};
    f.write = [](const Project &project, const ExportOptions &options) {
        const QDir root(options.outputDir);
        QMap<int, QJsonObject> files;
        int crowds = 0;
        return exportAll(project, options, [&](DatasetPart part) { return inPart(options, part, QString()); }, [&](const Frame &frame, IoReport *report) {
            QJsonArray regions;
            // Its regions are outlines, too, so that pieces stay as they are.
            for (const Region &one : regionsOf(project, frame, report, &crowds, false)) {
                const QVector<QPointF> ring = one.outline.isEmpty() ? QVector<QPointF>{one.box.topLeft(), one.box.topRight(), one.box.bottomRight(), one.box.bottomLeft()} : one.outline;
                QJsonArray points;
                for (const QPointF &p : ring)
                    points.append(QJsonObject{{"x", p.x()}, {"y", p.y()}});
                regions.append(QJsonObject{{"id", one.shape->ref()}, {"type", one.outline.isEmpty() ? "RECTANGLE" : "POLYGON"}, {"tags", QJsonArray{one.label->name}}, {"points", points},
                                           {"boundingBox", QJsonObject{{"left", one.box.left()}, {"top", one.box.top()}, {"width", one.box.width()}, {"height", one.box.height()}}}});
                ++report->shapes;
            }
            const QString id = QString::fromLatin1(QCryptographicHash::hash(frame.fileName.toUtf8(), QCryptographicHash::Md5).toHex());
            files[int(frame.part)].insert(id, QJsonObject{{"asset", QJsonObject{{"id", id}, {"name", frame.fileName}, {"path", QStringLiteral("file:") + frame.fileName},
                                                                              {"format", QFileInfo(frame.fileName).suffix()}, {"state", 2}, {"type", 1},
                                                                              {"size", QJsonObject{{"width", frame.size.width()}, {"height", frame.size.height()}}}}},
                                                          {"regions", regions}, {"version", "2.2.0"}});
            return true;
        }, [&](IoReport *report) {
            if (crowds > 0)
                report->note(ImageObject::crowdNote(crowds));
            QJsonArray tags;
            for (const LabelClass &label : project.labelSchema().classes())
                tags.append(QJsonObject{{"name", label.name}, {"color", label.color.name()}});
            for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
                const QString path = inPart(options, DatasetPart(it.key()), QStringLiteral("vott-export.json"));
                if (!ExportLoop::writeFile(root.filePath(path), QJsonDocument(QJsonObject{{"name", "PicAnnotate"}, {"version", "2.2.0"}, {"tags", tags}, {"assets", it.value()}}).toJson(), report))
                    return false;
                report->outputs << path;
            }
            return true;
        });
    };
    return f;
}

// ---- Supervisely -----------------------------------------------------------------------------------------------------------

Parts supervisely()
{
    Parts f;
    f.id = QStringLiteral("supervisely");
    f.name = QStringLiteral("Supervisely");
    f.description = QStringLiteral("A folder with meta.json, and img/ and ann/ for each dataset, as Supervisely exports projects.");
    f.tasks = {DatasetTask::Detection, DatasetTask::Segmentation};
    f.detect = [](const FolderScan &scan) {
        return findFolders(scan, QStringLiteral("supervisely"), QStringLiteral("json"), 92, [](const QByteArray &head, const QString &path) -> std::optional<bool> {
            if (QFileInfo(path).fileName() == QLatin1String("meta.json"))
                return std::nullopt;
            // The size may come after hundreds of points.
            return head.contains("\"objects\"") && (head.contains("\"classTitle\"") || (head.contains("\"size\"") && head.contains("\"description\"")));
        });
    };
    f.made = {{QStringLiteral("img"), {}}, {QStringLiteral("ann"), {QStringLiteral("*.json")}}};
    f.write = [](const Project &project, const ExportOptions &options) {
        const QDir root(options.outputDir);
        const auto place = [&](DatasetPart part, const char *folder) { return (options.hasSplits() ? FrameExporter::splitName(part) : QStringLiteral("dataset")) + QLatin1Char('/') + QLatin1String(folder); };
        QHash<int, QSet<QString>> kinds;
        return exportAll(project, options, [&](DatasetPart part) { return place(part, "img"); }, [&](const Frame &frame, IoReport *report) {
            QJsonArray objects;
            const auto list = [](const QVector<QPointF> &points) {
                QJsonArray out;
                for (const QPointF &p : points)
                    out.append(QJsonArray{std::round(p.x()), std::round(p.y())});
                return out;
            };
            const QVector<AnnoShape> shapesHere = SkeletonBox::asBoxes(frame.shapes, frame.size);
            for (const AnnoShape &shape : shapesHere) {
                const LabelClass *label = project.labelSchema().findClass(shape.labelId());
                if (!label)
                    continue;
                QString kind;
                QVector<QPointF> points = shape.points();
                switch (shape.type()) {
                case ShapeType::Rect:
                    kind = shape.isRotated() ? QStringLiteral("polygon") : QStringLiteral("rectangle");
                    points = shape.isRotated() ? shape.rotatedRectCorners() : QVector<QPointF>{shape.rect().topLeft(), shape.rect().bottomRight()};
                    break;
                case ShapeType::Polygon:  kind = QStringLiteral("polygon"); break;
                case ShapeType::Polyline: kind = QStringLiteral("line"); break;
                case ShapeType::Keypoint: kind = QStringLiteral("point"); break;
                default: break;
                }
                if (kind.isEmpty()) {
                    ++report->skipped;
                    continue;
                }
                kinds[label->id].insert(kind);
                objects.append(QJsonObject{{"id", objects.size() + 1}, {"classTitle", label->name}, {"geometryType", kind}, {"description", ""}, {"tags", QJsonArray()},
                                           {"points", QJsonObject{{"exterior", list(points)}, {"interior", QJsonArray()}}}});
                ++report->shapes;
            }
            QJsonArray tags;
            for (int id : frame.stored->imageClasses()) {
                if (const LabelClass *label = project.imageClasses().schema.findClass(id))
                    tags.append(QJsonObject{{"name", label->name}, {"value", QJsonValue()}});
            }
            const QJsonObject json{{"description", ""}, {"tags", tags}, {"size", QJsonObject{{"height", frame.size.height()}, {"width", frame.size.width()}}}, {"objects", objects}};
            return ExportLoop::writeFile(root.filePath(place(frame.part, "ann") + QLatin1Char('/') + frame.fileName + QStringLiteral(".json")), QJsonDocument(json).toJson(), report);
        }, [&](IoReport *report) {
            QJsonArray classes, tags;
            for (const LabelClass &label : project.labelSchema().classes()) {
                const QSet<QString> used = kinds.value(label.id);
                classes.append(QJsonObject{{"title", label.name}, {"color", label.color.name().toUpper()}, {"geometry_config", QJsonObject()},
                                           {"shape", used.size() == 1 ? *used.constBegin() : QStringLiteral("any")}});
            }
            for (const LabelClass &label : project.imageClasses().schema.classes())
                tags.append(QJsonObject{{"name", label.name}, {"value_type", "none"}, {"color", label.color.name().toUpper()}});
            report->outputs << QStringLiteral("meta.json") << QStringLiteral("*/ann/*.json");
            return ExportLoop::writeFile(root.filePath(QStringLiteral("meta.json")), QJsonDocument(QJsonObject{{"classes", classes}, {"tags", tags}, {"projectType", "images"}}).toJson(), report);
        }, WithClasses);
    };
    return f;
}

IoReport readSupervisely(const ImportOptions &options, ImportedDataset *out, const IDatasetFormat &format)
{
    // "a.jpg.json" belongs to "a.jpg"; the oldest exports left the ".jpg" out.
    return readFolders(options, out, format, QStringLiteral("json"), [](const DatasetReading::LabelFile &file) {
        return file.name == QLatin1String("meta.json") ? QString() : file.name.chopped(5);
    }, [out](const DatasetReading::LabelFile &file, DatasetAssembler::Image *image, int *broken) {
        const QJsonObject root = QJsonDocument::fromJson(file.text).object();
        if (root.isEmpty()) {
            ++*broken;
            return;
        }
        image->declaredSize = QSize(root["size"][QLatin1String("width")].toInt(), root["size"][QLatin1String("height")].toInt());
        QVector<int> classes;
        for (const QJsonValue &tag : root["tags"].toArray())
            classes.append(DatasetReading::imageClass(out, tag.isString() ? tag.toString() : tag[QLatin1String("name")].toString()));
        image->content.setImageClasses(classes);
        int number = 0;
        for (const QJsonValue &object : root["objects"].toArray()) {
            ++number;
            const int label = out->schema.ensureClass(object[QLatin1String("classTitle")].toString(QStringLiteral("object")));
            QString kind = object[QLatin1String("geometryType")].toString();
            const QJsonObject bitmap = object[QLatin1String("bitmap")].toObject();
            QVector<QPointF> points;
            for (const QJsonValue &p : object[QLatin1String("points")][QLatin1String("exterior")].toArray())
                points.append(QPointF(p[0].toDouble(), p[1].toDouble()));
            if (kind.isEmpty())
                kind = !bitmap.isEmpty() ? QStringLiteral("bitmap") : points.size() == 2 ? QStringLiteral("rectangle") : QStringLiteral("polygon");
            if (kind == QLatin1String("bitmap") && !bitmap.isEmpty()) {
                // A PNG, packed once more; qUncompress wants the size in front.
                const QByteArray packed = QByteArray::fromBase64(bitmap["data"].toString().toLatin1());
                const QImage picture = QImage::fromData(qUncompress(QByteArray::fromHex("00400000") + packed));
                if (picture.isNull()) {
                    ++*broken;
                    continue;
                }
                const QImage rgba = picture.convertToFormat(QImage::Format_RGBA8888);
                const bool alpha = picture.hasAlphaChannel();
                QByteArray mask(qsizetype(rgba.width()) * rgba.height(), 0);
                for (int y = 0; y < rgba.height(); ++y) {
                    const uchar *row = rgba.constScanLine(y);
                    for (int x = 0; x < rgba.width(); ++x)
                        mask[qsizetype(y) * rgba.width() + x] = (alpha ? row[4 * x + 3] : row[4 * x]) > 0 ? 1 : 0;
                }
                FrameAnnotations one;
                addMask(&one, mask, rgba.width(), rgba.height(), label, QString::number(number));
                const QPointF origin(bitmap["origin"][0].toDouble(), bitmap["origin"][1].toDouble());
                for (AnnoShape shape : one.shapes()) {
                    QVector<QPointF> moved = shape.points();
                    for (QPointF &p : moved)
                        p += origin;
                    shape.setPoints(moved);
                    image->content.addShape(shape);
                }
            } else if (kind == QLatin1String("rectangle") && points.size() >= 2) {
                image->content.addShape(AnnoShape::makeRect(QRectF(points.at(0), points.at(1)).normalized(), label));
            } else if (kind == QLatin1String("polygon") && points.size() >= 3) {
                image->content.addShape(AnnoShape::makePolygon(points, label));
            } else if (kind == QLatin1String("line") && points.size() >= 2) {
                image->content.addShape(AnnoShape::makePolyline(points, label));
            } else if (kind == QLatin1String("point") && !points.isEmpty()) {
                image->content.addShape(AnnoShape::makeKeypoint(points.first(), label));
            } else {
                ++*broken;
            }
        }
    });
}

// ---- Labelbox -------------------------------------------------------------------------------------------------------------------

Parts labelbox()
{
    Parts f;
    f.id = QStringLiteral("labelbox");
    f.name = QStringLiteral("Labelbox (NDJSON)");
    f.description = QStringLiteral("One line of JSON for each label, as Labelbox takes them in; its own exports can be opened too.");
    f.tasks = {DatasetTask::Detection, DatasetTask::Segmentation};
    f.fileFilter = QStringLiteral("Labelbox labels (*.ndjson *.json)");
    f.detect = [](const FolderScan &scan) {
        return findFiles(scan, QStringLiteral("labelbox"), {QStringLiteral("ndjson"), QStringLiteral("json")}, 90, [](const QByteArray &head, const QString &) {
            return (head.contains("\"data_row\"") && head.contains("\"projects\"")) || (head.contains("\"dataRow\"") && (head.contains("\"globalKey\"") || head.contains("\"bbox\"")));
        });
    };
    f.read = [](const ImportOptions &options, ImportedDataset *out) {
        return readFiles(options, out, [out](QFile *file, const QString &relative, DatasetAssembler *assembler, IoReport *report) {
            QHash<QString, DatasetAssembler::Image *> images;
            const auto take = [&](const QJsonObject &object, DatasetAssembler::Image *image, const QSize &size) {
                const QString name = object["name"].toString(object["title"].toString(QStringLiteral("object")));
                const QJsonObject b = object["bounding_box"].toObject(object["bbox"].toObject());
                const auto points = [&object](const char *key) {
                    QVector<QPointF> list;
                    for (const QJsonValue &p : object[QLatin1String(key)].toArray())
                        list.append(QPointF(p[QLatin1String("x")].toDouble(), p[QLatin1String("y")].toDouble()));
                    return list;
                };
                Q_UNUSED(size);
                const int label = out->schema.ensureClass(name);
                if (!b.isEmpty())
                    image->content.addShape(AnnoShape::makeRect(QRectF(b["left"].toDouble(), b["top"].toDouble(), b["width"].toDouble(), b["height"].toDouble()), label));
                else if (const QVector<QPointF> ring = points("polygon"); ring.size() >= 3)
                    image->content.addShape(AnnoShape::makePolygon(ring, label));
                else if (const QVector<QPointF> line = points("line"); line.size() >= 2)
                    image->content.addShape(AnnoShape::makePolyline(line, label));
                else if (object["point"].isObject())
                    image->content.addShape(AnnoShape::makeKeypoint(QPointF(object["point"][QLatin1String("x")].toDouble(), object["point"][QLatin1String("y")].toDouble()), label));
                else
                    ++report->skipped;   // masks lie on Labelbox's servers
            };
            const auto readRow = [&](const QJsonObject &row) {
                if (row.contains("dataRow")) {
                    const QString key = row["dataRow"][QLatin1String("globalKey")].toString(row["dataRow"][QLatin1String("id")].toString());
                    DatasetAssembler::Image *&image = images[key];
                    if (!image)
                        image = &assembler->add(key, relative);
                    const QJsonValue answer = row["answer"];
                    if (!answer.isUndefined()) {
                        QVector<int> classes = image->content.imageClasses();
                        for (const QJsonValue &one : answer.isArray() ? answer.toArray() : QJsonArray{answer})
                            classes.append(DatasetReading::imageClass(out, one.isObject() ? one[QLatin1String("name")].toString() : one.toString()));
                        image->content.setImageClasses(classes);
                    } else {
                        take(row, image, QSize());
                    }
                    return;
                }
                const QJsonObject data = row["data_row"].toObject();
                QString name = data["external_id"].toString();
                if (name.isEmpty())
                    name = data["global_key"].toString(QUrl(data["row_data"].toString()).fileName());
                DatasetAssembler::Image &image = assembler->add(name, relative);
                image.declaredSize = QSize(row["media_attributes"][QLatin1String("width")].toInt(), row["media_attributes"][QLatin1String("height")].toInt());
                QVector<int> classes;
                for (const QJsonValue &project : row["projects"].toObject()) {
                    // The last one that somebody made is the one that counts.
                    const QJsonArray labels = project[QLatin1String("labels")].toArray();
                    const QJsonValue annotations = labels.isEmpty() ? QJsonValue() : labels.last()[QLatin1String("annotations")];
                    for (const QJsonValue &object : annotations[QLatin1String("objects")].toArray())
                        take(object.toObject(), &image, image.declaredSize);
                    for (const QJsonValue &one : annotations[QLatin1String("classifications")].toArray()) {
                        if (one[QLatin1String("radio_answer")].isObject())
                            classes.append(DatasetReading::imageClass(out, one[QLatin1String("radio_answer")][QLatin1String("name")].toString()));
                        for (const QJsonValue &answer : one[QLatin1String("checklist_answers")].toArray())
                            classes.append(DatasetReading::imageClass(out, answer[QLatin1String("name")].toString()));
                    }
                }
                image.content.setImageClasses(classes);
            };
            const QByteArray first = file->peek(200).trimmed();
            if (first.startsWith('[')) {
                for (const QJsonValue &row : QJsonDocument::fromJson(file->readAll()).array())
                    readRow(row.toObject());
                return true;
            }
            while (!file->atEnd()) {
                const QByteArray line = file->readLine().trimmed();
                if (!line.isEmpty())
                    readRow(QJsonDocument::fromJson(line).object());
            }
            return true;
        }, true);
    };
    f.made = {{QString(), {QStringLiteral("labels.ndjson")}}};
    f.write = [](const Project &project, const ExportOptions &options) {
        const QDir root(options.outputDir);
        PerPart rows;
        return exportAll(project, options, [&](DatasetPart part) { return inPart(options, part, QStringLiteral("images")); }, [&](const Frame &frame, IoReport *report) {
            QByteArray &text = rows.text[int(frame.part)];
            const QJsonObject row{{"globalKey", frame.fileName}};
            const QVector<AnnoShape> shapesHere = SkeletonBox::asBoxes(frame.shapes, frame.size);
            for (const AnnoShape &shape : shapesHere) {
                const LabelClass *label = project.labelSchema().findClass(shape.labelId());
                if (!label)
                    continue;
                QJsonObject line{{"name", label->name}, {"dataRow", row}};
                const auto list = [](const QVector<QPointF> &points) {
                    QJsonArray out;
                    for (const QPointF &p : points)
                        out.append(QJsonObject{{"x", p.x()}, {"y", p.y()}});
                    return out;
                };
                if (shape.type() == ShapeType::Rect && !shape.isRotated())
                    line["bbox"] = QJsonObject{{"top", shape.rect().top()}, {"left", shape.rect().left()}, {"height", shape.rect().height()}, {"width", shape.rect().width()}};
                else if (shape.type() == ShapeType::Rect || shape.type() == ShapeType::Polygon)
                    line["polygon"] = list(shape.outline());
                else if (shape.type() == ShapeType::Polyline)
                    line["line"] = list(shape.points());
                else if (shape.type() == ShapeType::Keypoint)
                    line["point"] = list(shape.points()).first();
                else {
                    ++report->skipped;
                    continue;
                }
                text += QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n';
                ++report->shapes;
            }
            for (int id : frame.stored->imageClasses()) {
                if (const LabelClass *label = project.imageClasses().schema.findClass(id))
                    text += QJsonDocument(QJsonObject{{"name", "image class"}, {"answer", QJsonObject{{"name", label->name}}}, {"dataRow", row}}).toJson(QJsonDocument::Compact) + '\n';
            }
            return true;
        }, [&](IoReport *report) {
            for (auto it = rows.text.constBegin(); it != rows.text.constEnd(); ++it) {
                const QString path = inPart(options, DatasetPart(it.key()), QStringLiteral("labels.ndjson"));
                if (!ExportLoop::writeFile(root.filePath(path), it.value(), report))
                    return false;
                report->outputs << path;
            }
            report->note(QStringLiteral("Upload the images with their file names as global keys first, then the labels."));
            return true;
        }, WithClasses);
    };
    return f;
}

// ---- WIDER Face ---------------------------------------------------------------------------------------------------------------------

// What it says about a face besides the box: the column, the attribute and the words for 1 and
// 2; 0 is the usual and is not kept.
struct FaceMark
{
    int column;
    const char *attribute;
    const char *one;
    const char *two;
};
constexpr FaceMark kFaceMarks[] = {{4, "blur", "some", "heavy"},
                                   {5, "expression", "exaggerated", nullptr},
                                   {6, "illumination", "extreme", nullptr},
                                   {9, "pose", "atypical", nullptr}};
constexpr const char *kFaceOcclusion = "occlusion";   // "heavy", when it is more than partly hidden

QByteArray faceRow(const Region &one)
{
    const QVariantMap attributes = one.shape->attributes();
    QList<QByteArray> row{QByteArray::number(int(std::lround(one.box.x()))), QByteArray::number(int(std::lround(one.box.y()))),
                          QByteArray::number(int(std::lround(one.box.width()))), QByteArray::number(int(std::lround(one.box.height()))),
                          "0", "0", "0", "0", "0", "0"};
    for (const FaceMark &mark : kFaceMarks) {
        const QString said = attributes.value(QLatin1String(mark.attribute)).toString();
        if (said == QLatin1String(mark.one))
            row[mark.column] = "1";
        else if (mark.two && said == QLatin1String(mark.two))
            row[mark.column] = "2";
    }
    if (isSet(*one.shape, ShapeAttribute::kCrowd))
        row[7] = "1";
    if (isSet(*one.shape, kOccludedAttribute))
        row[8] = attributes.value(QLatin1String(kFaceOcclusion)).toString() == QLatin1String("heavy") ? "2" : "1";
    return row.join(' ') + '\n';
}

Parts widerFace()
{
    Parts f;
    f.id = QStringLiteral("widerface");
    f.name = QStringLiteral("WIDER Face");
    f.description = QStringLiteral("A text file with each image, the number of faces and their boxes. All boxes are written as faces.");
    f.tasks = {DatasetTask::Detection};
    f.fileFilter = QStringLiteral("WIDER Face boxes (*.txt)");
    f.detect = [](const FolderScan &scan) {
        return findFiles(scan, QStringLiteral("widerface"), {QStringLiteral("txt")}, 90, [](const QByteArray &head, const QString &) {
            const QList<QByteArray> lines = head.split('\n');
            bool number = false;
            lines.value(1).trimmed().toInt(&number);
            const QByteArray first = lines.value(0).trimmed().toLower();
            return number && (first.endsWith(".jpg") || first.endsWith(".png") || first.endsWith(".jpeg"))
                   && lines.value(2).simplified().split(' ').size() >= 4;
        });
    };
    f.read = [](const ImportOptions &options, ImportedDataset *out) {
        return readFiles(options, out, [out](QFile *file, const QString &relative, DatasetAssembler *assembler, IoReport *) {
            const int face = out->schema.ensureClass(QStringLiteral("face"));
            while (!file->atEnd()) {
                const QString name = QString::fromUtf8(file->readLine()).trimmed();
                if (name.isEmpty())
                    continue;
                DatasetAssembler::Image &image = assembler->add(name, relative);
                const int count = file->readLine().trimmed().toInt();
                // An image without faces has a line of zeros all the same.
                for (int i = 0; i < std::max(1, count) && !file->atEnd(); ++i) {
                    const QList<QByteArray> n = file->readLine().simplified().split(' ');
                    const QRectF box(n.value(0).toDouble(), n.value(1).toDouble(), n.value(2).toDouble(), n.value(3).toDouble());
                    if (box.width() <= 0 || box.height() <= 0)
                        continue;
                    AnnoShape shape = AnnoShape::makeRect(box, face);
                    if (n.value(7).toInt() == 1)
                        shape.setAttribute(QLatin1String(ShapeAttribute::kCrowd), 1);   // "invalid": counts neither way
                    if (n.value(8).toInt() > 0)
                        shape.setAttribute(QLatin1String(kOccludedAttribute), 1);
                    if (n.value(8).toInt() == 2)
                        shape.setAttribute(QLatin1String(kFaceOcclusion), QStringLiteral("heavy"));
                    for (const FaceMark &mark : kFaceMarks) {
                        const int value = n.value(mark.column).toInt();
                        if (value > 0)
                            shape.setAttribute(QLatin1String(mark.attribute), QLatin1String(value == 2 && mark.two ? mark.two : mark.one));
                    }
                    image.content.addShape(shape);
                }
            }
            return true;
        });
    };
    f.made = {{QStringLiteral("wider_face_split"), {QStringLiteral("wider_face_*_bbx_gt.txt")}},
              {QStringLiteral("WIDER_train/images"), {}}, {QStringLiteral("WIDER_val/images"), {}}, {QStringLiteral("WIDER_test/images"), {}}};
    f.write = [](const Project &project, const ExportOptions &options) {
        const QDir root(options.outputDir);
        PerPart rows;
        const auto folder = [](DatasetPart part) { return QStringLiteral("WIDER_%1/images").arg(FrameExporter::splitName(part)); };
        return exportAll(project, options, folder, [&](const Frame &frame, IoReport *report) {
            const QVector<Region> regions = regionsOf(project, frame, report);
            QByteArray &text = rows.text[int(frame.part)];
            text += frame.fileName.toUtf8() + '\n' + QByteArray::number(regions.size()) + '\n';
            for (const Region &one : regions) {
                text += faceRow(one);
                ++report->shapes;
            }
            if (regions.isEmpty())
                text += "0 0 0 0 0 0 0 0 0 0\n";
            return true;
        }, [&](IoReport *report) {
            for (auto it = rows.text.constBegin(); it != rows.text.constEnd(); ++it) {
                const QString name = QStringLiteral("wider_face_%1_bbx_gt.txt").arg(FrameExporter::splitName(DatasetPart(it.key())));
                if (!ExportLoop::writeFile(root.filePath(QStringLiteral("wider_face_split/") + name), it.value(), report))
                    return false;
                report->outputs << name;
            }
            return true;
        });
    };
    return f;
}

// ---- ICDAR: text in images ---------------------------------------------------------------------------------------------------------------

// The four corners and the words; nothing when the line is another thing.
bool icdarLine(QByteArray line, QVector<QPointF> *corners, QString *words, QString *language)
{
    if (line.startsWith("\xEF\xBB\xBF"))
        line = line.mid(3);
    // The first sets for finding text have spaces: 38 43 920 215 "Tiredness"
    static const QRegularExpression spaced(QStringLiteral("^(\\d+) (\\d+) (\\d+) (\\d+) (\".*\")$"));
    QString row = QString::fromUtf8(line.trimmed());
    if (const QRegularExpressionMatch match = spaced.match(row); match.hasMatch())
        row = match.capturedTexts().mid(1).join(QLatin1Char(','));
    const QStringList cells = row.split(QLatin1Char(','));
    corners->clear();
    int numbers = 0;
    while (numbers < cells.size() && numbers < 8) {
        bool ok = false;
        cells.at(numbers).trimmed().toDouble(&ok);
        if (!ok)
            break;
        ++numbers;
    }
    if (numbers != 8 && numbers != 4)
        return false;
    const auto n = [&cells](int i) { return cells.at(i).trimmed().toDouble(); };
    if (numbers == 4)
        *corners = {{n(0), n(1)}, {n(2), n(1)}, {n(2), n(3)}, {n(0), n(3)}};
    else
        *corners = {{n(0), n(1)}, {n(2), n(3)}, {n(4), n(5)}, {n(6), n(7)}};
    QStringList rest = cells.mid(numbers);
    // The one with many languages has the script before the words.
    static const QStringList scripts{"Arabic", "Latin", "Chinese", "Japanese", "Korean", "Bangla", "Hindi", "Symbols", "Mixed", "None"};
    language->clear();
    if (rest.size() >= 2 && scripts.contains(rest.first().trimmed()))
        *language = rest.takeFirst().trimmed();
    *words = rest.join(QLatin1Char(',')).trimmed();
    if (words->size() >= 2 && words->startsWith(QLatin1Char('"')) && words->endsWith(QLatin1Char('"')))
        *words = words->mid(1, words->size() - 2);
    return numbers == 8 || !rest.isEmpty();
}

Parts icdar()
{
    Parts f;
    f.id = QStringLiteral("icdar");
    f.name = QStringLiteral("ICDAR (text in images)");
    f.description = QStringLiteral("One text file per image: the four corners of each piece of text and its words. For training text readers.");
    f.tasks = {DatasetTask::Detection, DatasetTask::OrientedDetection};
    f.detect = [](const FolderScan &scan) {
        return findFolders(scan, QStringLiteral("icdar"), QStringLiteral("txt"), 85, [](const QByteArray &head, const QString &) -> std::optional<bool> {
            for (const QByteArray &line : head.split('\n')) {
                QVector<QPointF> corners;
                QString words, language;
                if (!line.trimmed().isEmpty())
                    return icdarLine(line, &corners, &words, &language);
            }
            return std::nullopt;
        });
    };
    f.made = {{QStringLiteral("gt"), {QStringLiteral("gt_*.txt")}}, {QStringLiteral("images"), {}}};
    f.write = [](const Project &project, const ExportOptions &options) {
        const QDir root(options.outputDir);
        return exportAll(project, options, [&](DatasetPart part) { return inPart(options, part, QStringLiteral("images")); }, [&](const Frame &frame, IoReport *report) {
            QByteArray rows;
            for (const Region &one : regionsOf(project, frame, report)) {
                QVector<QPointF> corners = one.pieces == 1 && one.shape->type() == ShapeType::Rect ? one.shape->rotatedRectCorners() : one.outline;
                if (corners.size() != 4) {
                    const QRectF &b = one.box;
                    corners = {b.topLeft(), b.topRight(), b.bottomRight(), b.bottomLeft()};
                }
                for (const QPointF &p : std::as_const(corners))
                    rows += QByteArray::number(int(std::lround(p.x()))) + ',' + QByteArray::number(int(std::lround(p.y()))) + ',';
                // "###" is what nobody can read; it counts neither way.
                const bool written = !isSet(*one.shape, ShapeAttribute::kCrowd) && one.shape->text().kind == ShapeText::Kind::Words && !one.shape->text().isEmpty();
                rows += (written ? one.shape->text().text.simplified() : QStringLiteral("###")).toUtf8() + '\n';
                ++report->shapes;
            }
            return ExportLoop::writeFile(root.filePath(inPart(options, frame.part, QStringLiteral("gt/gt_")) + frame.stem + QStringLiteral(".txt")), rows, report);
        });
    };
    return f;
}

IoReport readIcdar(const ImportOptions &options, ImportedDataset *out, const IDatasetFormat &format)
{
    return readFolders(options, out, format, QStringLiteral("txt"), [](const DatasetReading::LabelFile &file) {
        const QString stem = DatasetPath::stemOf(file.name);
        return stem.startsWith(QLatin1String("gt_")) ? stem.mid(3) : stem;
    }, [out](const DatasetReading::LabelFile &file, DatasetAssembler::Image *image, int *broken) {
        const int text = out->schema.ensureClass(QStringLiteral("text"));
        for (const QByteArray &line : file.text.split('\n')) {
            if (line.trimmed().isEmpty())
                continue;
            QVector<QPointF> corners;
            QString words, language;
            if (!icdarLine(line, &corners, &words, &language)) {
                ++*broken;
                continue;
            }
            const std::optional<QRectF> upright = AnnoShape::rectFromCorners(corners);
            AnnoShape shape = upright ? AnnoShape::makeRect(*upright, text) : AnnoShape::makePolygon(corners, text);
            if (words == QLatin1String("###") || words == QLatin1String("*")) {
                shape.setAttribute(QLatin1String(ShapeAttribute::kCrowd), 1);
            } else if (!words.isEmpty()) {
                ShapeText said;
                said.kind = ShapeText::Kind::Words;
                said.text = words;
                if (language == QLatin1String("Hindi"))
                    said.language = QStringLiteral("hi");
                shape.setText(said);
            }
            image->content.addShape(shape);
        }
    });
}

// ---- masks that number the objects, and MOTS ------------------------------------------------------------------------------------------------

// The pictures of a folder that number the objects. Cityscapes has them among others, by the
// end of their names.
QStringList instancePictures(const FolderScan &scan, const QString &folder)
{
    const QStringList all = scan.images().value(folder);
    const QStringList named = all.filter(QStringLiteral("_instanceIds."));
    return named.isEmpty() ? all : named;
}

// KITTI's folder "instance" lies beside "semantic", or its images are numbered as 000000_10.
// It counts class × 256 + object, others class × 1000 + object.
bool isKittiInstance(const FolderScan &scan, const QString &folder)
{
    static const QRegularExpression numbered(QStringLiteral("^\\d{6}_1\\d$"));
    return folder.section(QLatin1Char('/'), -1).compare(QLatin1String("instance"), Qt::CaseInsensitive) == 0
           && (scan.images().contains(DatasetPath::join(DatasetPath::folderOf(folder), QStringLiteral("semantic")))
               || numbered.match(DatasetPath::stemOf(scan.images().value(folder).value(0))).hasMatch());
}

Parts instanceMasks()
{
    Parts f;
    f.id = QStringLiteral("instancemasks");
    f.name = QStringLiteral("Masks that number the objects");
    f.description = QStringLiteral("One 16-bit PNG per image: class × 1000 + number of the object, as Cityscapes and MOTS have it. classes.txt names the classes from 1. KITTI, which counts class × 256, can be opened, too.");
    f.tasks = {DatasetTask::Segmentation};
    f.detect = [](const FolderScan &scan) {
        // The pictures of labels lie in a folder that is called so, or are called so themselves.
        QVector<DatasetSource> found;
        QSet<QString> roots;
        int cityscapes = 0;
        for (auto it = scan.images().constBegin(); it != scan.images().constEnd(); ++it) {
            const QString last = it.key().section(QLatin1Char('/'), -1), above = it.key().section(QLatin1Char('/'), -2, -2);
            const QString first = instancePictures(scan, it.key()).value(0);
            const bool named = first.contains(QLatin1String("_instanceIds."));
            if (!named && !last.contains(QLatin1String("instance"), Qt::CaseInsensitive) && !above.contains(QLatin1String("instance"), Qt::CaseInsensitive))
                continue;
            const QImageReader reader(scan.absolute(DatasetPath::join(it.key(), first)));
            if (reader.imageFormat() != QImage::Format_Grayscale16)
                continue;
            roots.insert(it.key());
            cityscapes += named ? 1 : 0;
        }
        if (!roots.isEmpty()) {
            DatasetSource source;
            source.formatId = QStringLiteral("instancemasks");
            source.files = QStringList(roots.begin(), roots.end());
            source.files.sort();
            for (const QString &folder : std::as_const(source.files))
                source.labelFileCount += int(instancePictures(scan, folder).size());
            // Cityscapes has the same as pictures of classes, which are what it is mostly used for.
            source.confidence = cityscapes == roots.size() ? 58 : 91;
            found.append(source);
        }
        return found;
    };
    f.read = [](const ImportOptions &given, ImportedDataset *out) {
        IoReport report;
        if (!given.scan) {
            report.fail(QStringLiteral("Open the folder with File > Open Folder: the masks are found in it."));
            return report;
        }
        DatasetAssembler assembler(given, out, &report);
        assembler.setLabelFolders(given.source.files);
        assembler.alsoTakeUnlabelledImages();
        const FolderScan &scan = *given.scan;
        QStringList names;
        for (QString folder = given.source.files.value(0); names.isEmpty(); folder = DatasetPath::folderOf(folder)) {
            QFile list(scan.absolute(DatasetPath::join(folder, QStringLiteral("classes.txt"))));
            if (list.open(QIODevice::ReadOnly)) {
                for (const QByteArray &line : list.readAll().split('\n')) {
                    if (!line.trimmed().isEmpty())
                        names << QString::fromUtf8(line.trimmed());
                }
            }
            if (folder.isEmpty())
                break;
        }
        int done = 0, total = 0, unread = 0;
        for (const QString &folder : given.source.files)
            total += int(instancePictures(scan, folder).size());
        for (const QString &folder : given.source.files) {
            const bool kitti = names.isEmpty() && isKittiInstance(scan, folder);
            for (const QString &file : instancePictures(scan, folder)) {
                if (!given.keepGoing(done++, total)) {
                    report.fail(QStringLiteral("Cancelled."));
                    return report;
                }
                const QImage picture = QImage(scan.absolute(DatasetPath::join(folder, file))).convertToFormat(QImage::Format_Grayscale16);
                if (picture.isNull()) {
                    ++unread;
                    continue;
                }
                // Cityscapes writes "x_gtFine_instanceIds.png" for "x_leftImg8bit.png".
                QString stem = DatasetPath::stemOf(file);
                stem.remove(QStringLiteral("_gtFine_instanceIds")).remove(QStringLiteral("_instanceIds"));
                DatasetAssembler::Image *image = nullptr;
                for (const QString &name : {stem, stem + QStringLiteral("_leftImg8bit")}) {
                    for (const FolderScan::Match &match : scan.findImages(name, DatasetPath::join(folder, file))) {
                        // KITTI's "semantic" and "semantic_rgb" hold pictures of labels with the same names.
                        const QString place = DatasetPath::folderOf(match.path);
                        if (!image && !given.source.files.contains(place) && !place.section(QLatin1Char('/'), -1).startsWith(QLatin1String("semantic"), Qt::CaseInsensitive))
                            image = &assembler.add(match.path, DatasetPath::join(folder, QString()));
                    }
                }
                if (!image)
                    image = &assembler.add(stem, DatasetPath::join(folder, QString()));
                image->declaredSize = picture.size();
                QMap<int, QByteArray> objects;
                const qsizetype pixels = qsizetype(picture.width()) * picture.height();
                for (int y = 0; y < picture.height(); ++y) {
                    const auto *row = reinterpret_cast<const quint16 *>(picture.constScanLine(y));
                    for (int x = 0; x < picture.width(); ++x) {
                        if (row[x] == 0 || row[x] == 65535)
                            continue;
                        QByteArray &mask = objects[row[x]];
                        if (mask.isEmpty())
                            mask.fill(0, pixels);
                        mask[qsizetype(y) * picture.width() + x] = 1;
                    }
                }
                const bool cityscapes = names.isEmpty() && (kitti || file.contains(QLatin1String("_instanceIds.")));
                for (auto it = objects.constBegin(); it != objects.constEnd(); ++it) {
                    if (cityscapes) {
                        const bool single = kitti ? it.key() % 256 > 0 : it.key() >= 1000;
                        const int id = kitti ? it.key() / 256 : single ? it.key() / 1000 : it.key();
                        const QString called = id > 33 ? QStringLiteral("class %1").arg(id) : MaskFormat::cityscapesName(id);
                        if (called.isEmpty())
                            continue;
                        // From "person" on they are counted; without a number, many are together.
                        QVariantMap group;
                        if (!single && id >= 24)
                            group.insert(QLatin1String(ShapeAttribute::kCrowd), 1);
                        addMask(&image->content, it.value(), picture.width(), picture.height(), out->schema.ensureClass(called), QString::number(it.key()), group);
                        continue;
                    }
                    // Below 1000 the number is a class without single objects, or, without a
                    // list of classes, simply the object.
                    const int number = it.key() >= 1000 ? it.key() / 1000 : names.isEmpty() ? 0 : it.key();
                    const bool ignored = it.key() == 10000 && names.size() < 10;   // MOTS: neither way
                    const QString name = number == 0 ? QStringLiteral("object") : names.value(number - 1, QStringLiteral("class %1").arg(number));
                    QVariantMap attributes;
                    if (ignored)
                        attributes.insert(QLatin1String(ShapeAttribute::kCrowd), 1);
                    addMask(&image->content, it.value(), picture.width(), picture.height(), out->schema.ensureClass(ignored ? QStringLiteral("ignore") : name),
                            QString::number(it.key()), attributes);
                }
            }
        }
        if (assembler.finish() && unread > 0)
            report.warn(QStringLiteral("%1 mask(s) could not be read.").arg(unread));
        return report;
    };
    f.made = {{QStringLiteral("instances"), {QStringLiteral("*.png")}}, {QStringLiteral("images"), {}}, {QString(), {QStringLiteral("classes.txt")}}};
    f.allowed = [](const Project &project, const ExportOptions &options, IoReport *report) {
        return hasOutlines(project, options, report) && mayHoldLabels(project, options, {QStringLiteral("instances"), QStringLiteral("train/instances"), QStringLiteral("val/instances"), QStringLiteral("test/instances")}, report);
    };
    f.write = [](const Project &project, const ExportOptions &options) {
        const QDir root(options.outputDir);
        int boxes = 0, many = 0;
        const LabelSchema &schema = project.labelSchema();
        if (schema.exportClassCount() > 64) {
            IoReport report;
            report.fail(QStringLiteral("These masks have room for 64 classes; this project has %1.").arg(schema.exportClassCount()));
            return report;
        }
        return exportAll(project, options, [&](DatasetPart part) { return inPart(options, part, QStringLiteral("images")); }, [&](const Frame &frame, IoReport *report) {
            const Numbered all = numbered(frame, &boxes);
            QHash<int, int> counts;
            QVector<quint16> values;
            for (const AnnoShape *shape : all.of) {
                const int label = schema.exportIndex(shape->labelId()) + 1;
                const int number = counts[label]++;
                many += number > 999 ? 1 : 0;
                values.append(quint16(label * 1000 + std::min(number, 999)));
                ++report->shapes;
            }
            QImage mask(frame.size, QImage::Format_Grayscale16);
            mask.fill(0);
            for (int y = 0; y < mask.height(); ++y) {
                auto *row = reinterpret_cast<quint16 *>(mask.scanLine(y));
                for (int x = 0; x < mask.width(); ++x) {
                    const int object = all.pixels.at(qsizetype(y) * mask.width() + x);
                    row[x] = object < 0 ? 0 : values.at(object);
                }
            }
            const QString path = root.filePath(inPart(options, frame.part, QStringLiteral("instances/")) + frame.stem + QStringLiteral(".png"));
            FileIO::makePath(QFileInfo(path).absolutePath());
            if (!mask.save(path)) {
                report->fail(QStringLiteral("Could not write ") + path);
                return false;
            }
            return true;
        }, [&](IoReport *report) {
            if (boxes > 0)
                report->warn(QStringLiteral("%1 object(s) have only a box, no outline, and are not in the masks.").arg(boxes));
            if (many > 0)
                report->warn(QStringLiteral("Some images have more than 1000 objects of a class; the last ones share a number."));
            report->outputs << QStringLiteral("instances/") << QStringLiteral("classes.txt");
            return ExportLoop::writeFile(root.filePath(QStringLiteral("classes.txt")), (schema.exportClassNames().join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8(), report);
        });
    };
    return f;
}

QString motsImage(const Project &project, const ExportOptions &options, int frame, DatasetPart part, int number)
{
    return QDir(options.outputDir).filePath(inPart(options, part, QStringLiteral("img1/")) + SequenceImages::nameOf(project, frame, number));
}

// Where the images of a MOTS export go; nothing, when that would touch the project's own.
std::optional<SequenceImages> motsImages(const Project &project, const ExportOptions &options, IoReport *report)
{
    const QList<int> frames = FrameExporter::framesToExport(project, options);
    const SplitPlan plan = planSplit(project, frames, options);
    QMap<int, int> numbers;
    QHash<int, QString> targets;
    for (int i = 0; i < frames.size(); ++i) {
        if (!project.frameSize(frames.at(i)).isEmpty())
            targets.insert(frames.at(i), motsImage(project, options, frames.at(i), plan.parts.at(i), ++numbers[int(plan.parts.at(i))]));
    }
    SequenceImages images;
    if (!images.plan(project, targets, report))
        return std::nullopt;
    for (auto it = numbers.constBegin(); it != numbers.constEnd(); ++it)
        FileIO::makePath(QDir(options.outputDir).filePath(inPart(options, DatasetPart(it.key()), QStringLiteral("img1"))));
    return images;
}

Parts mots()
{
    Parts f;
    f.id = QStringLiteral("mots");
    f.name = QStringLiteral("MOTS (tracks with masks)");
    f.description = QStringLiteral("gt.txt with the frame, the object, its class and its mask as run lengths, for following objects with outlines.");
    f.tasks = {DatasetTask::Segmentation};
    f.fileFilter = QStringLiteral("MOTS labels (*.txt)");
    f.detect = [](const FolderScan &scan) {
        return findFiles(scan, QStringLiteral("mots"), {QStringLiteral("txt")}, 91, [](const QByteArray &head, const QString &) {
            const QList<QByteArray> cells = head.left(head.indexOf('\n')).simplified().split(' ');
            if (cells.size() != 6)
                return false;
            for (int i = 0; i < 5; ++i) {
                bool ok = false;
                cells.at(i).toInt(&ok);
                if (!ok)
                    return false;
            }
            bool number = false;
            cells.at(5).toDouble(&number);
            return !number;
        });
    };
    f.read = [](const ImportOptions &options, ImportedDataset *out) {
        return readFiles(options, out, [out](QFile *file, const QString &relative, DatasetAssembler *assembler, IoReport *report) {
            QStringList names;
            QFile list(QFileInfo(*file).absoluteDir().filePath(QStringLiteral("labels.txt")));
            if (list.open(QIODevice::ReadOnly)) {
                for (const QByteArray &line : list.readAll().split('\n'))
                    names << QString::fromUtf8(line.trimmed());
                while (!names.isEmpty() && names.last().isEmpty())
                    names.removeLast();
            }
            // Its own challenge has cars and pedestrians.
            if (names.isEmpty())
                names = {QStringLiteral("car"), QStringLiteral("pedestrian")};
            QMap<int, QVector<QList<QByteArray>>> frames;
            while (!file->atEnd()) {
                const QList<QByteArray> cells = file->readLine().simplified().split(' ');
                if (cells.size() == 6)
                    frames[cells.first().toInt()].append(cells);
            }
            int broken = 0;
            QHash<int, DatasetAssembler::Image *> added;
            const auto imageOf = [&](int number, bool wanted) {
                DatasetAssembler::Image *&image = added[number];
                const QString plain = QStringLiteral("%1").arg(number, 6, 10, QLatin1Char('0'));
                for (const QString &name : {plain, QStringLiteral("frame_") + plain}) {
                    if (!image && !assembler->scan().findImages(name, relative).isEmpty())
                        image = &assembler->add(name, relative);
                }
                if (!image && wanted)
                    image = &assembler->add(plain, relative);
                return image;
            };
            // As for MOT: an object without a line is not there, also where no object has one.
            bool everyFrame = false;
            for (auto it = frames.constBegin(); it != frames.constEnd(); ++it)
                everyFrame = everyFrame || frames.contains(it.key() + 1);
            QHash<int, int> last;
            for (auto it = frames.constBegin(); it != frames.constEnd(); ++it) {
                DatasetAssembler::Image *image = imageOf(it.key(), true);
                for (const QList<QByteArray> &cells : it.value()) {
                    const int height = cells.at(3).toInt(), width = cells.at(4).toInt(), object = cells.at(1).toInt(), number = cells.at(2).toInt();
                    bool ok = false;
                    const QVector<quint32> runs = CocoRle::decodeCounts(QString::fromLatin1(cells.at(5)), &ok);
                    const QByteArray mask = ok ? CocoRle::toMask(runs, width, height, &ok) : QByteArray();
                    if (!ok) {
                        ++broken;
                        continue;
                    }
                    image->declaredSize = QSize(width, height);
                    QVariantMap attributes;
                    // Class 10 is what counts neither way, unless there is a tenth class.
                    const bool ignored = object == 10000 || (number == 10 && names.size() < 10);
                    if (ignored)
                        attributes.insert(QLatin1String(ShapeAttribute::kCrowd), 1);
                    addMask(&image->content, mask, width, height, out->schema.ensureClass(ignored ? QStringLiteral("ignore") : names.value(number - 1, QStringLiteral("class %1").arg(number))),
                            QString::number(object), attributes, ignored ? -1 : object);
                    if (ignored)
                        continue;
                    const int before = last.value(object, it.key());
                    if (everyFrame && it.key() > before + 1) {
                        if (DatasetAssembler::Image *away = imageOf(before + 1, false))
                            away->tracksLeave.append(object);
                    }
                    last.insert(object, it.key());
                }
            }
            assembler->alsoTakeAllFrames();
            if (broken > 0)
                report->warn(QStringLiteral("%1 mask(s) could not be read.").arg(broken));
            return true;
        });
    };
    f.made = {{QStringLiteral("gt"), {QStringLiteral("gt.txt"), QStringLiteral("labels.txt")}}, {QStringLiteral("img1"), {}}};
    f.allowed = [](const Project &project, const ExportOptions &options, IoReport *report) {
        return hasOutlines(project, options, report) && (!options.copyImages || motsImages(project, options, report).has_value());
    };
    f.write = [](const Project &project, const ExportOptions &options) {
        const QDir root(options.outputDir);
        SequenceImages images;
        if (options.copyImages) {
            IoReport report;
            const std::optional<SequenceImages> planned = motsImages(project, options, &report);
            if (!planned)
                return report;
            images = *planned;
        }
        PerPart rows;
        QMap<int, int> numbers;
        int boxes = 0;
        const LabelSchema &schema = project.labelSchema();
        return exportAll(project, options, [&](DatasetPart part) { return inPart(options, part, QStringLiteral("img1")); }, [&](const Frame &frame, IoReport *report) {
            const Numbered all = numbered(frame, &boxes);
            // Its frames are numbered from 1, whatever the images are called.
            const int number = numbers.value(int(frame.part)) + 1;
            if (options.copyImages && !images.write(project, frame.index, motsImage(project, options, frame.index, frame.part, number), report)) {
                --report->frames;   // the loop counts this one, but it is not there
                return report->error.isEmpty();
            }
            numbers[int(frame.part)] = number;
            int loose = 0;
            for (int object = 0; object < all.of.size(); ++object) {
                QByteArray mask(all.pixels.size(), 0);
                bool any = false;
                for (qsizetype i = 0; i < all.pixels.size(); ++i) {
                    if (all.pixels.at(i) == object) {
                        mask[i] = 1;
                        any = true;
                    }
                }
                if (!any)
                    continue;
                const AnnoShape &shape = *all.of.at(object);
                const int label = schema.exportIndex(shape.labelId()) + 1;
                const bool crowd = isSet(shape, ShapeAttribute::kCrowd);
                // One without a track is an object of this image alone.
                const int whose = ImageObject::trackOf(shape);
                const int track = label == 10 ? 1 + whose % 999 : whose % 1000;   // 10000 is taken
                const int id = crowd ? 10000 : whose >= 0 ? label * 1000 + track : 900000 + number * 100 + loose++;
                rows.text[int(frame.part)] += QByteArray::number(number) + ' ' + QByteArray::number(id) + ' ' + QByteArray::number(crowd ? 10 : label) + ' '
                                              + QByteArray::number(frame.size.height()) + ' ' + QByteArray::number(frame.size.width()) + ' '
                                              + CocoRle::encodeCompressed(CocoRle::fromMask(mask, frame.size.width(), frame.size.height())).toLatin1() + '\n';
                ++report->shapes;
            }
            return true;
        }, [&](IoReport *report) {
            for (auto it = numbers.constBegin(); it != numbers.constEnd(); ++it) {
                const QString folder = inPart(options, DatasetPart(it.key()), QStringLiteral("gt/"));
                if (!ExportLoop::writeFile(root.filePath(folder + QStringLiteral("gt.txt")), rows.text.value(it.key()), report)
                    || !ExportLoop::writeFile(root.filePath(folder + QStringLiteral("labels.txt")), schema.exportClassNames().join(QLatin1Char('\n')).toUtf8(), report))
                    return false;
                report->outputs << folder + QStringLiteral("gt.txt");
            }
            if (boxes > 0)
                report->warn(QStringLiteral("%1 object(s) have only a box, no outline, and are left out.").arg(boxes));
            return true;
        }, OwnImages);
    };
    return f;
}

// ---- COCO panoptic -------------------------------------------------------------------------------------------------------------------------------

Parts panoptic()
{
    Parts f;
    f.id = QStringLiteral("cocopanoptic");
    f.name = QStringLiteral("COCO panoptic");
    f.description = QStringLiteral("A PNG per image whose colours number every object and every area, and a JSON file that says what each is.");
    f.tasks = {DatasetTask::Segmentation};
    f.fileFilter = QStringLiteral("COCO panoptic labels (*.json)");
    f.detect = [](const FolderScan &scan) {
        return findFiles(scan, QStringLiteral("cocopanoptic"), {QStringLiteral("json")}, 95, [&scan](const QByteArray &head, const QString &path) {
            if (head.contains("\"segments_info\""))
                return true;
            // It may come only after a long list of images.
            if (!path.contains(QLatin1String("panoptic"), Qt::CaseInsensitive))
                return false;
            QFile file(scan.absolute(path));
            return file.open(QIODevice::ReadOnly) && file.size() < 400000000 && file.readAll().contains("\"segments_info\"");
        });
    };
    f.read = [](const ImportOptions &options, ImportedDataset *out) {
        return readFiles(options, out, [out, &options](QFile *file, const QString &relative, DatasetAssembler *assembler, IoReport *report) {
            const QJsonObject root = QJsonDocument::fromJson(file->readAll()).object();
            QHash<QString, QString> names, images;
            for (const QJsonValue &one : root["categories"].toArray())
                names.insert(DatasetPath::idOf(one[QLatin1String("id")]), one[QLatin1String("name")].toString());
            for (const QJsonValue &one : root["images"].toArray())
                images.insert(DatasetPath::idOf(one[QLatin1String("id")]), one[QLatin1String("file_name")].toString());
            // The pictures lie in a folder that is called like the file, or near it.
            const QDir beside = QFileInfo(*file).absoluteDir();
            QStringList places{beside.filePath(QFileInfo(*file).completeBaseName()), beside.absolutePath()};
            for (const QString &folder : beside.entryList({QStringLiteral("*panoptic*")}, QDir::Dirs))
                places << beside.filePath(folder);
            int missing = 0, done = 0;
            const QJsonArray annotations = root["annotations"].toArray();
            for (const QJsonValue &one : annotations) {
                if (!options.keepGoing(done++, int(annotations.size()))) {
                    report->fail(QStringLiteral("Cancelled."));
                    return false;
                }
                const QString pictureName = DatasetPath::inside(one[QLatin1String("file_name")].toString());
                // Picture and image are called alike, for a list that leaves the image out.
                const QString imageName = images.value(DatasetPath::idOf(one[QLatin1String("image_id")]), DatasetPath::stemOf(pictureName));
                if (pictureName.isEmpty() || imageName.isEmpty()) {
                    ++missing;
                    continue;
                }
                DatasetAssembler::Image &image = assembler->add(imageName, relative);
                QImage picture;
                for (const QString &place : std::as_const(places)) {
                    if (picture.isNull())
                        picture = QImage(QDir(place).filePath(pictureName));
                }
                if (picture.isNull()) {
                    ++missing;
                    continue;
                }
                picture = picture.convertToFormat(QImage::Format_RGB888);
                image.declaredSize = picture.size();
                QHash<int, QJsonObject> segments;
                for (const QJsonValue &segment : one[QLatin1String("segments_info")].toArray())
                    segments.insert(segment[QLatin1String("id")].toInt(), segment.toObject());
                QMap<int, QByteArray> masks;
                for (int y = 0; y < picture.height(); ++y) {
                    const uchar *row = picture.constScanLine(y);
                    for (int x = 0; x < picture.width(); ++x) {
                        const int id = row[3 * x] + 256 * row[3 * x + 1] + 65536 * row[3 * x + 2];
                        if (id == 0 || !segments.contains(id))
                            continue;
                        QByteArray &mask = masks[id];
                        if (mask.isEmpty())
                            mask.fill(0, qsizetype(picture.width()) * picture.height());
                        mask[qsizetype(y) * picture.width() + x] = 1;
                    }
                }
                for (auto it = masks.constBegin(); it != masks.constEnd(); ++it) {
                    const QJsonObject segment = segments.value(it.key());
                    const QString category = DatasetPath::idOf(segment["category_id"]);
                    QVariantMap attributes;
                    if (segment["iscrowd"].toInt() == 1)
                        attributes.insert(QLatin1String(ShapeAttribute::kCrowd), 1);
                    addMask(&image.content, it.value(), picture.width(), picture.height(), out->schema.ensureClass(names.value(category, QStringLiteral("class %1").arg(category))),
                            QString::number(it.key()), attributes);
                }
            }
            if (missing > 0)
                report->warn(QStringLiteral("%1 picture(s) of labels are not there.").arg(missing));
            return true;
        });
    };
    f.made = {{QStringLiteral("annotations"), {QStringLiteral("panoptic_*.json")}}, {QStringLiteral("annotations/panoptic_train"), {QStringLiteral("*.png")}},
              {QStringLiteral("annotations/panoptic_val"), {QStringLiteral("*.png")}}, {QStringLiteral("annotations/panoptic_test"), {QStringLiteral("*.png")}},
              {QStringLiteral("images"), {}}};
    f.allowed = [](const Project &project, const ExportOptions &options, IoReport *report) {
        return hasOutlines(project, options, report) && mayHoldLabels(project, options, {QStringLiteral("annotations/panoptic_train"), QStringLiteral("annotations/panoptic_val"), QStringLiteral("annotations/panoptic_test")}, report);
    };
    f.write = [](const Project &project, const ExportOptions &options) {
        const QDir root(options.outputDir);
        const LabelSchema &schema = project.labelSchema();
        QMap<int, QJsonArray> images, annotations;
        int boxes = 0, next = 1;
        return exportAll(project, options, [](DatasetPart part) { return QStringLiteral("images/") + FrameExporter::splitName(part); }, [&](const Frame &frame, IoReport *report) {
            const Numbered all = numbered(frame, &boxes);
            const int w = frame.size.width(), h = frame.size.height();
            // Every number once in the whole dataset, spread so that neighbours differ in colour.
            struct Segment { int id; int area = 0; int left, top, right = -1, bottom = -1; };
            QVector<Segment> segments;
            for (qsizetype i = 0; i < all.of.size(); ++i) {
                Segment one;
                one.id = 1 + int((quint32(next++) * 9973u) % 16777213u);
                one.left = w;
                one.top = h;
                segments.append(one);
            }
            QImage picture(frame.size, QImage::Format_RGB888);
            picture.fill(Qt::black);
            for (int y = 0; y < h; ++y) {
                uchar *row = picture.scanLine(y);
                for (int x = 0; x < w; ++x) {
                    const int object = all.pixels.at(qsizetype(y) * w + x);
                    if (object < 0)
                        continue;
                    Segment &one = segments[object];
                    ++one.area;
                    one.left = std::min(one.left, x);
                    one.right = std::max(one.right, x);
                    one.top = std::min(one.top, y);
                    one.bottom = std::max(one.bottom, y);
                    row[3 * x] = uchar(one.id % 256);
                    row[3 * x + 1] = uchar(one.id / 256 % 256);
                    row[3 * x + 2] = uchar(one.id / 65536);
                }
            }
            QJsonArray info;
            for (int i = 0; i < segments.size(); ++i) {
                const Segment &one = segments.at(i);
                if (one.area == 0)
                    continue;
                info.append(QJsonObject{{"id", one.id}, {"category_id", schema.exportIndex(all.of.at(i)->labelId()) + 1}, {"area", one.area},
                                        {"bbox", QJsonArray{one.left, one.top, one.right - one.left + 1, one.bottom - one.top + 1}}, {"iscrowd", isSet(*all.of.at(i), ShapeAttribute::kCrowd) ? 1 : 0}});
                ++report->shapes;
            }
            const QString part = FrameExporter::splitName(frame.part);
            const QString path = root.filePath(QStringLiteral("annotations/panoptic_%1/%2.png").arg(part, frame.stem));
            FileIO::makePath(QFileInfo(path).absolutePath());
            if (!picture.save(path)) {
                report->fail(QStringLiteral("Could not write ") + path);
                return false;
            }
            QJsonArray &list = images[int(frame.part)];
            const int id = frame.index + 1;
            list.append(QJsonObject{{"id", id}, {"file_name", frame.fileName}, {"width", w}, {"height", h}});
            annotations[int(frame.part)].append(QJsonObject{{"image_id", id}, {"file_name", frame.stem + QStringLiteral(".png")}, {"segments_info", info}});
            return true;
        }, [&](IoReport *report) {
            QJsonArray categories;
            for (const LabelClass &label : schema.classes())
                categories.append(QJsonObject{{"id", schema.exportIndex(label.id) + 1}, {"name", label.name}, {"supercategory", label.name}, {"isthing", 1},
                                              {"color", QJsonArray{label.color.red(), label.color.green(), label.color.blue()}}});
            for (auto it = images.constBegin(); it != images.constEnd(); ++it) {
                const QString path = QStringLiteral("annotations/panoptic_%1.json").arg(FrameExporter::splitName(DatasetPart(it.key())));
                const QJsonObject json{{"info", QJsonObject{{"description", "Written by PicAnnotate"}}}, {"images", it.value()}, {"annotations", annotations.value(it.key())}, {"categories", categories}};
                if (!ExportLoop::writeFile(root.filePath(path), QJsonDocument(json).toJson(QJsonDocument::Compact), report))
                    return false;
                report->outputs << path;
            }
            if (boxes > 0)
                report->warn(QStringLiteral("%1 object(s) have only a box, no outline, and are left out.").arg(boxes));
            return true;
        });
    };
    return f;
}

// ---- TFRecord ------------------------------------------------------------------------------------------------------------------------------------------

quint32 crc32c(const QByteArray &bytes)
{
    static const std::array<quint32, 256> table = [] {
        std::array<quint32, 256> t{};
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k)
                c = c & 1u ? (c >> 1) ^ 0x82F63B78u : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    quint32 crc = 0xFFFFFFFFu;
    for (char byte : bytes)
        crc = (crc >> 8) ^ table[(crc ^ quint8(byte)) & 0xFFu];
    return ~crc;
}

QByteArray varint(quint64 value)
{
    QByteArray out;
    do {
        const char low = char(value & 0x7f);
        value >>= 7;
        out.append(value ? char(low | char(0x80)) : low);
    } while (value);
    return out;
}

QByteArray field(int number, const QByteArray &content)
{
    return varint(quint64(number) << 3 | 2) + varint(quint64(content.size())) + content;
}

// tf.train.Example: a table of features, each a list of bytes, floats or whole numbers.
class Example
{
public:
    void bytes(const char *name, const QList<QByteArray> &values)
    {
        QByteArray list;
        for (const QByteArray &value : values)
            list += field(1, value);
        add(name, field(1, list));
    }
    void numbers(const char *name, const QVector<float> &values)
    {
        QByteArray packed(values.size() * 4, 0);
        for (qsizetype i = 0; i < values.size(); ++i)
            qToLittleEndian(values.at(i), packed.data() + 4 * i);
        add(name, field(2, values.isEmpty() ? QByteArray() : field(1, packed)));
    }
    void whole(const char *name, const QVector<qint64> &values)
    {
        QByteArray packed;
        for (qint64 value : values)
            packed += varint(quint64(value));
        add(name, field(3, values.isEmpty() ? QByteArray() : field(1, packed)));
    }
    QByteArray record() const
    {
        const QByteArray data = field(1, m_features);
        QByteArray length(8, 0), out;
        qToLittleEndian(quint64(data.size()), length.data());
        QByteArray check(4, 0);
        qToLittleEndian(MoreFormats::maskedCrc32c(length), check.data());
        out = length + check + data;
        qToLittleEndian(MoreFormats::maskedCrc32c(data), check.data());
        return out + check;
    }

private:
    void add(const char *name, const QByteArray &feature) { m_features += field(1, field(1, name) + field(2, feature)); }
    QByteArray m_features;
};

struct Feature
{
    QList<QByteArray> bytes;
    QVector<double> numbers;
};

// Reads one message field after the other: number, kind, content.
bool nextField(const QByteArray &data, qsizetype *at, int *number, int *kind, QByteArray *content, quint64 *value)
{
    const auto readVarint = [&](quint64 *out) {
        *out = 0;
        for (int shift = 0; shift < 64 && *at < data.size(); shift += 7) {
            const quint8 byte = quint8(data.at((*at)++));
            *out |= quint64(byte & 0x7f) << shift;
            if (!(byte & 0x80))
                return true;
        }
        return false;
    };
    quint64 tag = 0;
    if (*at >= data.size() || !readVarint(&tag))
        return false;
    *number = int(tag >> 3);
    *kind = int(tag & 7);
    if (*kind == 0)
        return readVarint(value);
    if (*kind == 5 || *kind == 1) {
        const int size = *kind == 5 ? 4 : 8;
        if (*at + size > data.size())
            return false;
        *content = data.mid(*at, size);
        *at += size;
        return true;
    }
    quint64 size = 0;
    if (*kind != 2 || !readVarint(&size) || size > quint64(data.size() - *at))
        return false;
    *content = data.mid(*at, qsizetype(size));
    *at += qsizetype(size);
    return true;
}

QHash<QString, Feature> readExample(const QByteArray &data)
{
    QHash<QString, Feature> out;
    int number = 0, kind = 0;
    quint64 value = 0;
    QByteArray features, entry, part;
    for (qsizetype at = 0; nextField(data, &at, &number, &kind, &features, &value);) {
        if (number != 1 || kind != 2)
            continue;
        for (qsizetype i = 0; nextField(features, &i, &number, &kind, &entry, &value);) {
            QString name;
            QByteArray feature;
            for (qsizetype k = 0; nextField(entry, &k, &number, &kind, &part, &value);) {
                if (number == 1)
                    name = QString::fromUtf8(part);
                else if (number == 2)
                    feature = part;
            }
            Feature read;
            QByteArray list;
            int listKind = 0;
            for (qsizetype k = 0; nextField(feature, &k, &listKind, &kind, &list, &value);) {
                QByteArray content;
                for (qsizetype m = 0; nextField(list, &m, &number, &kind, &content, &value);) {
                    if (listKind == 1) {
                        read.bytes.append(content);
                    } else if (listKind == 2) {
                        for (qsizetype b = 0; b + 4 <= content.size(); b += 4)
                            read.numbers.append(double(qFromLittleEndian<float>(content.constData() + b)));
                    } else if (kind == 0) {
                        read.numbers.append(double(qint64(value)));
                    } else {
                        quint64 one = 0;
                        int shift = 0;
                        for (char byte : std::as_const(content)) {
                            one |= quint64(quint8(byte) & 0x7f) << shift;
                            shift += 7;
                            if (!(quint8(byte) & 0x80)) {
                                read.numbers.append(double(qint64(one)));
                                one = 0;
                                shift = 0;
                            }
                        }
                    }
                }
            }
            out.insert(name, read);
        }
    }
    return out;
}

Parts tfRecord()
{
    Parts f;
    f.id = QStringLiteral("tfrecord");
    f.name = QStringLiteral("TFRecord (TensorFlow)");
    f.description = QStringLiteral("Images and boxes in one file for each part, with label_map.pbtxt, as TensorFlow's object detection reads them.");
    f.tasks = {DatasetTask::Detection};
    f.fileFilter = QStringLiteral("TFRecord files (*.tfrecord *.tfrecords *.record)");
    f.detect = [](const FolderScan &scan) {
        return findFiles(scan, QStringLiteral("tfrecord"), {QStringLiteral("tfrecord"), QStringLiteral("tfrecords"), QStringLiteral("record")}, 90, [](const QByteArray &head, const QString &) {
            if (head.size() < 12)
                return false;
            return qFromLittleEndian<quint32>(head.constData() + 8) == MoreFormats::maskedCrc32c(head.left(8));
        });
    };
    f.read = [](const ImportOptions &options, ImportedDataset *out) {
        IoReport report;
        QStringList files;
        if (options.scan) {
            for (const QString &file : options.source.files)
                files << options.scan->absolute(file);
        } else {
            files << options.path;
        }
        // The images are inside of the file. They are taken out into a folder of the
        // program's own: nothing is written beside the dataset.
        const QString folder = TakenOut::folderFor(files);
        if (!TakenOut::make(folder, files)) {
            report.fail(QStringLiteral("Could not make the folder ") + folder);
            return report;
        }
        out->imageDirectory = folder;
        QHash<int, QString> names;
        int broken = 0;
        qint64 done = 0, total = 0;
        for (const QString &path : std::as_const(files))
            total += QFileInfo(path).size();
        for (const QString &path : std::as_const(files)) {
            QFile map(QFileInfo(path).absoluteDir().filePath(QStringLiteral("label_map.pbtxt")));
            if (map.open(QIODevice::ReadOnly)) {
                static const QRegularExpression item(QStringLiteral("item\\s*\\{([^}]*)\\}")), id(QStringLiteral("\\bid\\s*:\\s*(\\d+)")), name(QStringLiteral("\\bname\\s*:\\s*['\"]([^'\"]*)['\"]"));
                for (auto it = item.globalMatch(QString::fromUtf8(map.readAll())); it.hasNext();) {
                    const QString text = it.next().captured(1);
                    names.insert(id.match(text).captured(1).toInt(), name.match(text).captured(1));
                }
            }
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) {
                report.fail(QStringLiteral("Could not read ") + path);
                return report;
            }
            const std::optional<DatasetPart> part = DatasetPath::partOf(QFileInfo(path).completeBaseName());
            while (!file.atEnd()) {
                if (!options.keepGoing(int((done + file.pos()) / 1000), int(total / 1000) + 1)) {
                    report.fail(QStringLiteral("Cancelled."));
                    return report;
                }
                const QByteArray head = file.read(12);
                const quint64 length = head.size() == 12 ? qFromLittleEndian<quint64>(head.constData()) : 0;
                if (head.size() < 12 || length > quint64(file.size() - file.pos())) {
                    ++broken;
                    break;
                }
                const QHash<QString, Feature> example = readExample(file.read(qint64(length)));
                file.skip(4);
                const QByteArray encoded = example.value(QStringLiteral("image/encoded")).bytes.value(0);
                if (encoded.isEmpty()) {
                    ++broken;
                    continue;
                }
                QString wanted = QFileInfo(QString::fromUtf8(example.value(QStringLiteral("image/filename")).bytes.value(0))).fileName();
                if (wanted.isEmpty())
                    wanted = QStringLiteral("image_%1.%2").arg(out->imageFileNames.size() + 1, 6, 10, QLatin1Char('0')).arg(encoded.startsWith("\x89PNG") ? QStringLiteral("png") : QStringLiteral("jpg"));
                QString nameHere = wanted;
                for (int n = 2; out->byFileName.contains(nameHere); ++n)
                    nameHere = QStringLiteral("%1_%2.%3").arg(QFileInfo(wanted).completeBaseName()).arg(n).arg(QFileInfo(wanted).suffix());
                const QString target = folder + QLatin1Char('/') + nameHere;
                if (QFileInfo(target).size() != encoded.size()) {
                    QFile image(target);
                    if (!image.open(QIODevice::WriteOnly) || image.write(encoded) != encoded.size()) {
                        report.fail(QStringLiteral("Could not write %1. Is the disk full?").arg(target));
                        return report;
                    }
                }
                QBuffer buffer;
                buffer.setData(encoded);
                const QImageReader reader(&buffer);
                const QSize stored = reader.size();
                // A photo of a phone can lie on its side and say how it is to be turned. It is
                // shown upright here. TensorFlow does not look at that, so that the boxes of
                // others are often those of the image as it is stored; its size tells.
                const QImageIOHandler::Transformations turn = reader.transformation();
                const QSize size = turn & QImageIOHandler::TransformationRotate90 ? stored.transposed() : stored;
                const auto side = [&example](const char *name) { return int(example.value(QLatin1String(name)).numbers.value(0)); };
                const bool lying = size != stored && QSize(side("image/width"), side("image/height")) == stored;
                const auto shown = [&](double x, double y) {
                    if (lying) {
                        x = turn & QImageIOHandler::TransformationMirror ? 1.0 - x : x;
                        y = turn & QImageIOHandler::TransformationFlip ? 1.0 - y : y;
                        x = 1.0 - std::exchange(y, x);   // a quarter turn, clockwise
                    }
                    return QPointF(x * size.width(), y * size.height());
                };
                FrameAnnotations content;
                const auto numbers = [&example](const char *name) { return example.value(QLatin1String(name)).numbers; };
                const QVector<double> x1 = numbers("image/object/bbox/xmin"), x2 = numbers("image/object/bbox/xmax"), y1 = numbers("image/object/bbox/ymin"), y2 = numbers("image/object/bbox/ymax"),
                                      labels = numbers("image/object/class/label"), crowd = numbers("image/object/is_crowd");
                const QList<QByteArray> texts = example.value(QStringLiteral("image/object/class/text")).bytes;
                for (qsizetype i = 0; i < std::min({x1.size(), x2.size(), y1.size(), y2.size()}); ++i) {
                    const int number = int(labels.value(i));
                    const QString label = i < texts.size() && !texts.at(i).isEmpty() ? QString::fromUtf8(texts.at(i)) : names.value(number, QStringLiteral("class %1").arg(number));
                    AnnoShape shape = AnnoShape::makeRect(QRectF(shown(x1.at(i), y1.at(i)), shown(x2.at(i), y2.at(i))).normalized(),
                                                          out->schema.ensureClass(label));
                    if (crowd.value(i) > 0)
                        shape.setAttribute(QLatin1String(ShapeAttribute::kCrowd), 1);
                    content.addShape(shape);
                    ++report.shapes;
                }
                out->imageFileNames << nameHere;
                out->byFileName.insert(nameHere, content);
                if (part)
                    out->parts.insert(nameHere, *part);
                ++report.frames;
            }
            done += file.size();
        }
        if (out->imageFileNames.isEmpty()) {
            report.fail(QStringLiteral("There are no images in this file."));
            return report;
        }
        if (broken > 0)
            report.warn(QStringLiteral("%1 record(s) could not be read.").arg(broken));
        report.note(QStringLiteral("The images were taken out of the file into %1.").arg(QDir::toNativeSeparators(folder)));
        report.ok = true;
        return report;
    };
    f.made = {{QString(), {QStringLiteral("train.tfrecord"), QStringLiteral("val.tfrecord"), QStringLiteral("test.tfrecord"), QStringLiteral("label_map.pbtxt")}}};
    f.write = [](const Project &project, const ExportOptions &given) {
        const QDir root(given.outputDir);
        // The images go into the file, by way of a folder that is gone afterwards.
        ExportOptions options = given;
        options.copyImages = true;
        const QString passing = QStringLiteral(".passing-through");
        QMap<int, std::shared_ptr<QFile>> files;
        const LabelSchema &schema = project.labelSchema();
        IoReport result = exportAll(project, options, [&](DatasetPart) { return passing; }, [&](const Frame &frame, IoReport *report) {
            std::shared_ptr<QFile> &file = files[int(frame.part)];
            if (!file) {
                file = std::make_shared<QFile>(root.filePath(FrameExporter::splitName(frame.part) + QStringLiteral(".tfrecord")));
                if (!file->open(QIODevice::WriteOnly)) {
                    report->fail(QStringLiteral("Could not write %1: %2").arg(file->fileName(), file->errorString()));
                    return false;
                }
                report->outputs << QFileInfo(*file).fileName();
            }
            QFile image(root.filePath(passing + QLatin1Char('/') + frame.fileName));
            if (!image.open(QIODevice::ReadOnly)) {
                report->fail(QStringLiteral("Could not read ") + image.fileName());
                return false;
            }
            QByteArray encoded = image.readAll();
            image.close();
            image.remove();
            QByteArray kind = QFileInfo(frame.fileName).suffix().toLower().toLatin1();
            kind = kind == "jpg" ? QByteArray("jpeg") : kind;
            // TensorFlow reads these two, and does not turn a photo that asks for it: the labels
            // are those of the upright picture.
            const bool known = kind == "jpeg" || kind == "png";
            QImage picture;
            {
                QBuffer buffer(&encoded);
                buffer.open(QIODevice::ReadOnly);
                QImageReader reader(&buffer);
                reader.setAutoTransform(true);
                if (!known || reader.transformation() != QImageIOHandler::TransformationNone)
                    picture = reader.read();
            }
            if (!picture.isNull()) {
                QBuffer buffer(&encoded);
                buffer.open(QIODevice::WriteOnly | QIODevice::Truncate);
                picture.save(&buffer, kind == "jpeg" ? "JPG" : "PNG", kind == "jpeg" ? 95 : -1);
                kind = kind == "jpeg" ? kind : QByteArray("png");
            }
            QVector<float> x1, x2, y1, y2;
            QVector<qint64> labels, crowds;
            QList<QByteArray> texts;
            for (const Region &one : regionsOf(project, frame, report)) {
                x1 << float(one.box.left() / frame.size.width());
                x2 << float(one.box.right() / frame.size.width());
                y1 << float(one.box.top() / frame.size.height());
                y2 << float(one.box.bottom() / frame.size.height());
                labels << schema.exportIndex(one.label->id) + 1;
                texts << one.label->name.toUtf8();
                crowds << (isSet(*one.shape, ShapeAttribute::kCrowd) ? 1 : 0);
                ++report->shapes;
            }
            Example example;
            example.whole("image/height", {frame.size.height()});
            example.whole("image/width", {frame.size.width()});
            example.bytes("image/filename", {frame.fileName.toUtf8()});
            example.bytes("image/source_id", {QByteArray::number(frame.index + 1)});
            example.bytes("image/format", {kind});
            example.bytes("image/encoded", {encoded});
            example.numbers("image/object/bbox/xmin", x1);
            example.numbers("image/object/bbox/xmax", x2);
            example.numbers("image/object/bbox/ymin", y1);
            example.numbers("image/object/bbox/ymax", y2);
            example.bytes("image/object/class/text", texts);
            example.whole("image/object/class/label", labels);
            example.whole("image/object/is_crowd", crowds);
            const QByteArray record = example.record();
            if (file->write(record) != record.size()) {
                report->fail(QStringLiteral("Could not write %1: %2").arg(file->fileName(), file->errorString()));
                return false;
            }
            return true;
        }, [&](IoReport *report) {
            QByteArray map;
            for (const LabelClass &label : schema.classes())
                map += "item {\n  id: " + QByteArray::number(schema.exportIndex(label.id) + 1) + "\n  name: '" + QString(label.name).replace(QLatin1Char('\''), QLatin1Char(' ')).toUtf8() + "'\n}\n";
            report->outputs << QStringLiteral("label_map.pbtxt");
            return ExportLoop::writeFile(root.filePath(QStringLiteral("label_map.pbtxt")), map, report);
        });
        QDir(root.filePath(passing)).removeRecursively();
        return result;
    };
    return f;
}

} // namespace

quint32 MoreFormats::maskedCrc32c(const QByteArray &bytes)
{
    const quint32 crc = crc32c(bytes);
    return ((crc >> 15) | (crc << 17)) + 0xa282ead8u;
}

// ---- the class around them -----------------------------------------------------------------

QVector<DatasetSource> SimpleFormat::detect(const FolderScan &scan) const
{
    return m_parts.detect ? m_parts.detect(scan) : QVector<DatasetSource>();
}

IoReport SimpleFormat::importDataset(const ImportOptions &options, ImportedDataset *out) const
{
    return m_parts.read(options, out);
}

IoReport SimpleFormat::exportDataset(const Project &project, const ExportOptions &options) const
{
    IoReport refused;
    if (m_parts.allowed && ExportLoop::ready(project, options, &refused) && !m_parts.allowed(project, options, &refused))
        return refused;
    if (options.replacePreviousExport) {
        for (const QString &path : filesReplacedByExport(project, options))
            QFile::remove(path);
    }
    return m_parts.write(project, options);
}

QStringList SimpleFormat::filesReplacedByExport(const Project &project, const ExportOptions &options) const
{
    QStringList files;
    for (const auto &[folder, filters] : m_parts.made) {
        for (const char *part : {"", "train/", "val/", "test/", "dataset/"}) {
            QString place = QLatin1String(part) + folder;
            if (place.endsWith(QLatin1Char('/')))
                place.chop(1);
            // Images only from folders that hold nothing else.
            if (filters.isEmpty() && !options.copyImages)
                continue;
            files += ExportLoop::leftovers(project, options.outputDir, {place}, filters.isEmpty() ? QStringList{"*.jpg", "*.jpeg", "*.png", "*.bmp", "*.webp", "*.tif", "*.tiff"} : filters);
        }
    }
    files.removeDuplicates();
    return files;
}

QVector<std::shared_ptr<IDatasetFormat>> MoreFormats::all()
{
    QVector<std::shared_ptr<IDatasetFormat>> formats;
    for (Parts parts : {kitti(), openImages(), createMl(), vgg(), vott(), supervisely(), labelbox(), widerFace(), icdar(), mots(), instanceMasks(), panoptic(), tfRecord()}) {
        // Those with one file for each image look for the source themselves, for which they
        // need the format that they are part of.
        IoReport (*reader)(const ImportOptions &, ImportedDataset *, const IDatasetFormat &) =
            parts.id == QLatin1String("kitti") ? &readKitti : parts.id == QLatin1String("supervisely") ? &readSupervisely : parts.id == QLatin1String("icdar") ? &readIcdar : nullptr;
        if (reader) {
            const auto finder = std::make_shared<SimpleFormat>(parts);
            parts.read = [reader, finder](const ImportOptions &options, ImportedDataset *out) { return reader(options, out, *finder); };
        }
        formats.append(std::make_shared<SimpleFormat>(parts));
    }
    return formats;
}
