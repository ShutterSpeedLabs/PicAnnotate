#include "labelmeformat.h"

#include "datasetassembler.h"
#include "exportloop.h"
#include "frameexporter.h"
#include "imageobjects.h"
#include "maskpolygons.h"

#include "../core/imagefoldersource.h"
#include "../core/project.h"

#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QtMath>

namespace {

QJsonArray pointsJson(const QVector<QPointF> &points)
{
    QJsonArray array;
    for (const QPointF &p : points)
        array.append(QJsonArray{p.x(), p.y()});
    return array;
}

// Four corners of a box turned by some angle, as X-AnyLabeling's "rotation"
// shapes give them, back to the box and the angle.
AnnoShape turnedBox(const QVector<QPointF> &corners, int labelId)
{
    const QPointF centre = (corners.at(0) + corners.at(2)) / 2.0;
    const QPointF along = corners.at(1) - corners.at(0);
    const QPointF down = corners.at(2) - corners.at(1);
    const double w = std::hypot(along.x(), along.y());
    const double h = std::hypot(down.x(), down.y());
    AnnoShape shape = AnnoShape::makeRect(QRectF(centre.x() - w / 2.0, centre.y() - h / 2.0, w, h), labelId);
    shape.setRotation(qRadiansToDegrees(std::atan2(along.y(), along.x())));
    return shape;
}

} // namespace

QVector<DatasetSource> LabelMeFormat::detect(const FolderScan &scan) const
{
    const QVector<FolderScan::LabelSet> sets =
        scan.labelSets(QStringLiteral("json"), [&scan](const QString &file) -> std::optional<bool> {
            return scan.jsonKind(file) == JsonKind::LabelMe;
        });
    QVector<DatasetSource> found;
    for (const FolderScan::LabelSet &set : sets) {
        DatasetSource source;
        source.formatId = id();
        source.name = set.name;
        source.files = set.folders;
        source.labelFileCount = set.files;
        source.confidence = 85;
        found.append(source);
    }
    return found;
}

IoReport LabelMeFormat::importDataset(const ImportOptions &given, ImportedDataset *out) const
{
    IoReport report;
    const std::optional<ImportOptions> options = DatasetReading::withDetectedSource(given, *this, &report);
    if (!options)
        return report;
    const auto files = DatasetReading::readAll(*options, options->source.files, QStringLiteral("json"), &report);
    if (!files)
        return report;

    DatasetAssembler assembler(*options, out, &report);
    assembler.alsoTakeUnlabelledImages();
    QHash<QString, int> unknown;
    for (const DatasetReading::LabelFile &file : *files) {
        const QJsonObject root = QJsonDocument::fromJson(file.text).object();
        if (!root["shapes"].isArray()) {
            ++report.skipped;
            continue;
        }
        const QString stem = DatasetPath::stemOf(file.name);
        const QString named = root["imagePath"].toString();
        const bool byStem = named.isEmpty() || options->scan->findImages(named, file.place()).isEmpty();
        DatasetAssembler::Image &image = assembler.add(byStem ? stem : named, file.place());
        image.declaredSize = QSize(root["imageWidth"].toInt(), root["imageHeight"].toInt());
        if (image.declaredSize.width() <= 0 || image.declaredSize.height() <= 0)
            image.declaredSize = QSize();

        QVector<int> classes;
        const QJsonObject flags = root["flags"].toObject();
        for (auto it = flags.constBegin(); it != flags.constEnd(); ++it) {
            const int classId = DatasetReading::imageClass(out, it.key());
            if (it->toBool())
                classes.append(classId);
        }
        image.content.setImageClasses(classes);

        for (const QJsonValue &value : root["shapes"].toArray()) {
            const QJsonObject obj = value.toObject();
            const int labelId = out->schema.ensureClass(obj["label"].toString(QStringLiteral("object")));
            const QString type = obj["shape_type"].toString(QStringLiteral("polygon"));
            QVector<QPointF> points;
            for (const QJsonValue &p : obj["points"].toArray())
                points.append(QPointF(p[0].toDouble(), p[1].toDouble()));

            QVector<AnnoShape> shapes;
            const QRectF spanned = points.size() >= 2
                                       ? QRectF(points.at(0), points.at(1)).normalized() : QRectF();
            if (type == QLatin1String("rectangle") && points.size() == 2) {
                shapes.append(AnnoShape::makeRect(spanned, labelId));
            } else if (type == QLatin1String("rectangle") && points.size() >= 4) {
                if (const std::optional<QRectF> box = AnnoShape::rectFromCorners(points))
                    shapes.append(AnnoShape::makeRect(*box, labelId));
                else
                    shapes.append(turnedBox(points, labelId));
            } else if (type == QLatin1String("rotation") && points.size() == 4) {
                shapes.append(turnedBox(points, labelId));
            } else if (type == QLatin1String("polygon") && points.size() == 4
                       && obj["attributes"][QLatin1String(kShapeTypeAttribute)].toString() == shapeTypeToString(ShapeType::Rect)) {
                shapes.append(turnedBox(points, labelId));   // LabelMe has no word for it
            } else if (type == QLatin1String("polygon") && points.size() >= 3) {
                shapes.append(AnnoShape::makePolygon(points, labelId));
            } else if ((type == QLatin1String("linestrip") || type == QLatin1String("line"))
                       && points.size() >= 2) {
                shapes.append(AnnoShape::makePolyline(points, labelId));
            } else if (type == QLatin1String("point") && !points.isEmpty()) {
                shapes.append(AnnoShape::makeKeypoint(points.first(), labelId));
            } else if (type == QLatin1String("circle") && points.size() >= 2) {
                const double r = std::hypot(points.at(1).x() - points.at(0).x(),
                                            points.at(1).y() - points.at(0).y());
                shapes.append(AnnoShape::makeEllipse(QRectF(points.at(0) - QPointF(r, r), points.at(0) + QPointF(r, r)), labelId));
            } else if (type == QLatin1String("mask") && points.size() >= 2) {
                const QImage mask = QImage::fromData(QByteArray::fromBase64(obj["mask"].toString().toLatin1()))
                                        .convertToFormat(QImage::Format_Grayscale8);
                QByteArray pixels(qsizetype(mask.width()) * mask.height(), 0);
                for (int y = 0; y < mask.height(); ++y) {
                    const uchar *line = mask.constScanLine(y);
                    for (int x = 0; x < mask.width(); ++x)
                        pixels[qsizetype(y) * mask.width() + x] = line[x] > 0 ? 1 : 0;
                }
                if (!mask.isNull()) {
                    for (QVector<QPointF> ring : MaskPolygons::ringsWithHoles(pixels, mask.width(), mask.height(), 4.0)) {
                        for (QPointF &p : ring)
                            p += spanned.topLeft();
                        shapes.append(AnnoShape::makePolygon(ring, labelId));
                    }
                }
            }
            if (shapes.isEmpty()) {
                ++unknown[type];
                ++report.skipped;
                continue;
            }

            QVariantMap attributes = obj["attributes"].toObject().toVariantMap();
            attributes.remove(QLatin1String(kShapeTypeAttribute));
            const QJsonObject own = obj["flags"].toObject();
            for (auto it = own.constBegin(); it != own.constEnd(); ++it) {
                if (it->toBool())
                    attributes.insert(it.key(), 1);
            }
            if (obj["difficult"].toBool())
                attributes.insert(QStringLiteral("difficult"), 1);
            // Shapes that share a group are parts of one object.
            if (!obj["group_id"].isNull() && !obj["group_id"].isUndefined())
                attributes.insert(QLatin1String(ShapeAttribute::kObjectGroup), obj["group_id"].toVariant().toString());
            ShapeText text;
            text.text = obj["description"].toString().trimmed();
            for (AnnoShape &shape : shapes) {
                if (!attributes.isEmpty())
                    shape.setAttributes(attributes);
                if (!text.isEmpty())
                    shape.setText(text);
                image.content.addShape(shape);
            }
        }
    }
    if (!assembler.finish())
        return report;
    for (auto it = unknown.constBegin(); it != unknown.constEnd(); ++it)
        report.warn(QStringLiteral("%1 \"%2\" shape(s) were skipped.").arg(it.value()).arg(it.key()));
    return report;
}

QStringList LabelMeFormat::filesReplacedByExport(const Project &project, const ExportOptions &options) const
{
    QStringList filters{QStringLiteral("*.json")};
    if (options.copyImages)
        filters += ImageFolderSource::supportedNameFilters();
    return ExportLoop::leftovers(project, options.outputDir,
                                 {QString(), QStringLiteral("train"), QStringLiteral("val"), QStringLiteral("test")},
                                 filters);
}

IoReport LabelMeFormat::exportDataset(const Project &project, const ExportOptions &options) const
{
    IoReport report;
    if (!ExportLoop::ready(project, options, &report))
        return report;
    ExportOptions choice = options;
    choice.includeTextFrames = true;   // image classes and captions too, not only shapes
    const QList<int> frames = FrameExporter::framesToExport(project, choice);
    if (frames.isEmpty()) {
        report.fail(QStringLiteral("Nothing to export: no annotated frames."));
        return report;
    }
    if (options.replacePreviousExport) {
        for (const QString &path : filesReplacedByExport(project, options))
            QFile::remove(path);
    }

    const QDir root(options.outputDir);
    const LabelSchema &imageSchema = project.imageClasses().schema;
    int texts = 0;
    const auto folderOf = [&options](const ExportLoop::Frame &frame) {
        return options.hasSplits() ? FrameExporter::splitName(frame.part) : QString();
    };
    const auto write = [&](const ExportLoop::Frame &frame) {
        QJsonArray shapes;
        int nextGroup = 1;
        QHash<QString, int> groups;
        const auto add = [&](const AnnoShape &shape, const QString &label, const QString &type,
                             const QVector<QPointF> &points, int group) {
            // LabelMe shows flags; it keeps the attributes, though it has no use for them.
            QJsonObject flags, attributes;
            const QVariantMap known = shape.attributes();
            for (auto it = known.constBegin(); it != known.constEnd(); ++it) {
                static const QSet<QString> kFlags{QStringLiteral("difficult"), QLatin1String(kOccludedAttribute), QLatin1String(kTruncatedAttribute), QLatin1String(ShapeAttribute::kCrowd)};
                if (kFlags.contains(it.key()))
                    flags[it.key()] = it->toBool() || it->toInt() > 0;
                else if (it.key() != QLatin1String(ShapeAttribute::kObjectGroup) && !SkeletonBox::isOwnAttribute(it.key()))   // the group_id below
                    attributes[it.key()] = QJsonValue::fromVariant(it.value());
            }
            if (shape.isRotated() && shape.type() == ShapeType::Rect)
                attributes[QLatin1String(kShapeTypeAttribute)] = shapeTypeToString(ShapeType::Rect);
            QJsonObject obj{{"label", label}, {"points", pointsJson(points)}, {"shape_type", type},
                            {"flags", flags}, {"description", shape.text().text}};
            if (!attributes.isEmpty())
                obj["attributes"] = attributes;
            obj["group_id"] = group > 0 ? QJsonValue(group) : QJsonValue(QJsonValue::Null);
            shapes.append(obj);
        };
        for (const AnnoShape &shape : frame.shapes) {
            const LabelClass *label = project.labelSchema().findClass(shape.labelId());
            if (!label)
                continue;
            int group = 0;
            const QString tied = shape.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString();
            if (!tied.isEmpty()) {
                const QString key = QStringLiteral("%1/%2").arg(shape.labelId()).arg(tied);
                if (!groups.contains(key))
                    groups.insert(key, nextGroup++);
                group = groups.value(key);
            }
            switch (shape.type()) {
            case ShapeType::Rect:
                if (shape.isRotated())
                    add(shape, label->name, QStringLiteral("polygon"), shape.rotatedRectCorners(), group);
                else
                    add(shape, label->name, QStringLiteral("rectangle"),
                        {shape.rect().topLeft(), shape.rect().bottomRight()}, group);
                break;
            case ShapeType::Polygon:
                add(shape, label->name, QStringLiteral("polygon"), shape.points(), group);
                break;
            case ShapeType::Ellipse:
                break;   // plainShapes() gives them as polygons
            case ShapeType::Polyline:
                add(shape, label->name, QStringLiteral("linestrip"), shape.points(), group);
                break;
            case ShapeType::Keypoint:
                add(shape, label->name, QStringLiteral("point"), shape.points(), group);
                break;
            case ShapeType::Skeleton: {
                // LabelMe has no skeletons: the points by name, in one group.
                const QStringList names = project.labelSchema().templateForClass(shape.labelId()).pointNames;
                const QVector<QPointF> points = shape.points();
                const int own = nextGroup++;
                for (int i = 0; i < points.size(); ++i) {
                    if (shape.visibilityAt(i) != PointVisibility::NotLabeled)
                        add(shape, names.value(i, QStringLiteral("point%1").arg(i)), QStringLiteral("point"),
                            {points.at(i)}, own);
                }
                break;
            }
            }
            ++report.shapes;
        }
        QJsonObject flags;
        for (const LabelClass &one : imageSchema.classes())
            flags[one.name] = frame.stored->imageClasses().contains(one.id);
        texts += int(frame.stored->texts().size());

        const QJsonObject root_{{"version", "5.4.1"}, {"flags", flags}, {"shapes", shapes},
                                {"imagePath", options.copyImages
                                                  ? frame.fileName
                                                  : QDir(root.filePath(folderOf(frame)))
                                                        .relativeFilePath(project.framePath(frame.index))},
                                {"imageData", QJsonValue(QJsonValue::Null)},
                                {"imageHeight", frame.size.height()}, {"imageWidth", frame.size.width()}};
        return ExportLoop::writeFile(
            root.filePath(DatasetPath::join(folderOf(frame), frame.stem + QStringLiteral(".json"))),
            QJsonDocument(root_).toJson(), &report);
    };
    if (!ExportLoop::run(project, options, frames, &report, folderOf, write))
        return report;
    report.outputs << QStringLiteral("%1 JSON file(s)").arg(report.frames);
    if (texts > 0) {
        report.warn(QStringLiteral("%1 caption(s) and question(s) were left out: LabelMe has no place "
                                   "for them.").arg(texts));
    }
    report.ok = true;
    return report;
}
