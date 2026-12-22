#include "cocoformat.h"
#include "cocorle.h"
#include "frameexporter.h"
#include "iogeometry.h"

#include "../core/fileio.h"
#include "../core/project.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <QSet>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

namespace {

// Shape attributes that carry COCO structure through a round trip. A COCO
// annotation can have several polygon parts (an object split by an
// occluder); each becomes its own polygon here, tied together by the group,
// and export writes them back as one annotation.
constexpr const char *kShapeIdAttribute = "picannotate_id";
constexpr const char *kGroupAttribute = "coco_group";
constexpr const char *kCrowdAttribute = "iscrowd";
// Ids of every part of a multi-part annotation, in ring order.
constexpr const char *kPartIdsAttribute = "picannotate_part_ids";


struct SplitWriter
{
    QJsonArray images;
    QJsonArray annotations;
    int frames = 0;
};

QJsonArray rectToBbox(const QRectF &rect)
{
    return QJsonArray{rect.x(), rect.y(), rect.width(), rect.height()};
}

QJsonArray pointsToRing(const QVector<QPointF> &points)
{
    QJsonArray ring;
    for (const QPointF &p : points) {
        ring.append(p.x());
        ring.append(p.y());
    }
    return ring;
}

// COCO wraps polygon rings in an outer array. Built by append() rather than
// QJsonArray{ring}: a braced init list holding a single QJsonArray selects the
// copy constructor, which would emit one flat array instead of a nested one.
QJsonArray ringsToSegmentation(const QJsonArray &ring)
{
    QJsonArray segmentation;
    segmentation.append(ring);
    return segmentation;
}

// Base file name for the JSON of a given task/split.
QString annotationFileName(DatasetTask task, FrameExporter::Split split, bool hasSplits)
{
    const QString stem = task == DatasetTask::Keypoints
        ? QStringLiteral("person_keypoints")
        : QStringLiteral("instances");

    if (!hasSplits)
        return stem + QStringLiteral(".json");
    return QStringLiteral("%1_%2.json").arg(stem, FrameExporter::splitName(split));
}

QRectF bboxToRect(const QJsonArray &bbox)
{
    return QRectF(bbox.at(0).toDouble(), bbox.at(1).toDouble(), bbox.at(2).toDouble(),
                  bbox.at(3).toDouble());
}

// Outer contours of a 0/1 mask as polygon rings in image pixels. Holes cannot
// be represented by a polygon and are filled.
QVector<QVector<QPointF>> maskToRings(const QByteArray &mask, int width, int height)
{
    // Outlines along pixel edges, not through pixel centres: a contour through
    // the centres of the boundary pixels sits half a pixel inside the region on
    // every side, so a 10x10 block came back as a 9x9 polygon. Traced on the
    // mask at twice the size, a boundary point at even u is the left (or top)
    // half of pixel u/2, so its edge is at u/2; at odd u it is the right half,
    // with its edge at (u+1)/2. Doubling keeps a one-pixel gap between two
    // regions open, where marking pixel corners would close it.
    const cv::Mat image(height, width, CV_8U, const_cast<char *>(mask.constData()));
    cv::Mat doubled;
    cv::resize(image, doubled, cv::Size(width * 2, height * 2), 0, 0, cv::INTER_NEAREST);
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(doubled, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);

    QVector<QVector<QPointF>> rings;
    for (const std::vector<cv::Point> &contour : contours) {
        std::vector<cv::Point2f> edges;
        edges.reserve(contour.size());
        for (const cv::Point &p : contour) {
            const cv::Point2f edge(float((p.x + 1) / 2), float((p.y + 1) / 2));
            if (edges.empty() || edges.back() != edge)
                edges.push_back(edge);
        }
        if (edges.size() > 1 && edges.front() == edges.back())
            edges.pop_back();
        if (edges.size() < 3)
            continue;

        std::vector<cv::Point2f> simplified;
        cv::approxPolyDP(edges, simplified, 0.75, true);
        if (simplified.size() < 3)
            continue;
        QVector<QPointF> ring;
        ring.reserve(int(simplified.size()));
        for (const cv::Point2f &p : simplified)
            ring.append(QPointF(p.x, p.y));
        rings.append(ring);
    }
    return rings;
}

// Folds one more part of an object into the annotation already written for
// it: its ring for segmentation, its box for detection, and its shape id.
void mergePart(QJsonObject *annotation, const AnnoShape &shape, const QVector<QPointF> &ring,
               const QRectF &bounds)
{
    if (!ring.isEmpty()) {
        QJsonArray segmentation = (*annotation)["segmentation"].toArray();
        segmentation.append(pointsToRing(ring));
        (*annotation)["segmentation"] = segmentation;
        (*annotation)["area"] = (*annotation)["area"].toDouble() + IoGeometry::polygonArea(ring);
        (*annotation)["bbox"] = rectToBbox(bboxToRect((*annotation)["bbox"].toArray()).united(bounds));
    } else {
        const QRectF box = bboxToRect((*annotation)["bbox"].toArray()).united(bounds);
        (*annotation)["bbox"] = rectToBbox(box);
        (*annotation)["area"] = box.width() * box.height();
    }

    QJsonObject attributes = (*annotation)["attributes"].toObject();
    QJsonArray partIds = attributes[QLatin1String(kPartIdsAttribute)].toArray();
    if (partIds.isEmpty())
        partIds.append(attributes[QLatin1String(kShapeIdAttribute)]);
    partIds.append(shape.id());
    attributes[QLatin1String(kPartIdsAttribute)] = partIds;
    (*annotation)["attributes"] = attributes;
}

// Directories a COCO json's images might live in, most specific first. COCO
// layouts vary (annotations/ + images/, or everything in one folder), so try the
// common shapes rather than demanding one.
QStringList candidateImageRoots(const QString &annotationPath)
{
    const QDir jsonDir = QFileInfo(annotationPath).absoluteDir();

    QStringList roots;
    roots << jsonDir.absolutePath();
    roots << jsonDir.absoluteFilePath(QStringLiteral("images"));

    QDir parent = jsonDir;
    if (parent.cdUp()) {
        roots << parent.absolutePath();
        roots << parent.absoluteFilePath(QStringLiteral("images"));

        QDir grandParent = parent;
        if (grandParent.cdUp()) {
            roots << grandParent.absolutePath();
            roots << grandParent.absoluteFilePath(QStringLiteral("images"));
        }
    }
    return roots;
}

QString resolveImagePath(const QStringList &roots, const QString &relativeName)
{
    for (const QString &root : roots) {
        const QString candidate = QDir(root).absoluteFilePath(relativeName);
        if (QFileInfo::exists(candidate))
            return candidate;
    }
    return QString();
}

// True when `segmentation` is a list of flat coordinate rings (polygon form)
// rather than an RLE object.
bool isPolygonSegmentation(const QJsonValue &value)
{
    if (!value.isArray())
        return false;
    const QJsonArray outer = value.toArray();
    return !outer.isEmpty() && outer.first().isArray();
}

QVector<QPointF> ringToPoints(const QJsonArray &ring)
{
    QVector<QPointF> points;
    points.reserve(ring.size() / 2);
    for (int i = 0; i + 1 < ring.size(); i += 2)
        points.append(QPointF(ring.at(i).toDouble(), ring.at(i + 1).toDouble()));
    return points;
}

struct CocoCategory
{
    QString name;
    QStringList keypointNames;
    QVector<QPair<int, int>> skeletonEdges;   // 0-based
    int labelId = -1;
    QString templateId;
};

} // namespace

IoReport CocoFormat::exportDataset(const Project &project, const ExportOptions &options) const
{
    IoReport report;

    if (!project.hasSource()) {
        report.fail(QStringLiteral("Open a source before exporting."));
        return report;
    }
    if (options.outputDir.isEmpty()) {
        report.fail(QStringLiteral("No output directory selected."));
        return report;
    }

    const QList<int> frameIndices = FrameExporter::framesToExport(project, options);
    if (frameIndices.isEmpty()) {
        report.fail(QStringLiteral("Nothing to export: no annotated frames."));
        return report;
    }

    QDir outputRoot(options.outputDir);
    if (!outputRoot.mkpath(QStringLiteral("."))) {
        report.fail(QStringLiteral("Could not create output directory: ") + options.outputDir);
        return report;
    }

    const bool split = options.hasSplits();
    if (!outputRoot.mkpath(QStringLiteral("annotations"))) {
        report.fail(QStringLiteral("Could not create annotations directory."));
        return report;
    }

    const LabelSchema &schema = project.labelSchema();

    // Category ids are each class's stable export index + 1, so removing or
    // reordering classes does not change the ids earlier exports used.
    QJsonArray categories;
    QHash<int, int> labelToCategory;
    const QVector<LabelClass> &classes = schema.classes();
    for (int i = 0; i < classes.size(); ++i) {
        const LabelClass &label = classes.at(i);
        const int categoryId = label.exportIndex + 1;
        labelToCategory.insert(label.id, categoryId);

        QJsonObject category;
        category["id"] = categoryId;
        category["name"] = label.name;
        category["supercategory"] = QString();

        if (options.task == DatasetTask::Keypoints) {
            const KeypointTemplate tmpl = schema.templateForClass(label.id);
            QJsonArray names;
            for (const QString &pointName : tmpl.pointNames)
                names.append(pointName);

            QJsonArray skeleton;
            for (const auto &edge : tmpl.oneBasedEdges())
                skeleton.append(QJsonArray{edge.first, edge.second});

            category["keypoints"] = names;
            category["skeleton"] = skeleton;
        }
        categories.append(category);
    }

    if (options.copyImages && !outputRoot.mkpath(QStringLiteral("images"))) {
        report.fail(QStringLiteral("Could not create images directory."));
        return report;
    }

    QMap<FrameExporter::Split, SplitWriter> writers;
    const QVector<FrameExporter::Split> splits =
        FrameExporter::assignSplits(project, frameIndices, options);
    FrameExporter::NameAllocator names;
    QSet<QString> bareNames;
    int ambiguousNames = 0;
    int keypointsOutside = 0;
    int nextAnnotationId = 1;

    for (int ordinal = 0; ordinal < frameIndices.size(); ++ordinal) {
        if (!options.keepGoing(ordinal, frameIndices.size())) {
            report.error = QStringLiteral("Export cancelled. Files already written to the output "
                                          "folder were left there.");
            return report;
        }
        const int frameIndex = frameIndices.at(ordinal);
        const QSize imageSize = project.frameSize(frameIndex);
        if (!imageSize.isValid() || imageSize.isEmpty()) {
            report.warn(QStringLiteral("Frame %1 skipped: image size unknown.").arg(frameIndex));
            ++report.skipped;
            continue;
        }

        const FrameExporter::Split splitKind = splits.at(ordinal);
        SplitWriter &target = writers[splitKind];

        const QString sourceName = FrameExporter::imageFileName(project, frameIndex);
        const int imageId = frameIndex + 1;

        QString fileName = sourceName;
        QString imageRelativePath = fileName;
        if (options.copyImages) {
            QString subdir = QStringLiteral("images");
            if (split) {
                subdir += QLatin1Char('/') + FrameExporter::splitName(splitKind);
                if (!outputRoot.mkpath(subdir)) {
                    report.fail(QStringLiteral("Could not create directory: ") + subdir);
                    return report;
                }
            }

            // Two frames called a.jpg (from different folders) would overwrite
            // each other's image and share one file_name.
            fileName = names.claim(subdir, sourceName);
            const QString destPath = outputRoot.absoluteFilePath(subdir + QLatin1Char('/') + fileName);
            QString copyError;
            if (!FrameExporter::writeFrameImage(project, frameIndex, destPath, &copyError)) {
                report.warn(copyError);
                ++report.skipped;
                continue;
            }
            imageRelativePath = subdir + QLatin1Char('/') + fileName;
        } else if (bareNames.contains(sourceName.toLower())) {
            ++ambiguousNames;
        }
        bareNames.insert(sourceName.toLower());

        QJsonObject image;
        image["id"] = imageId;
        image["file_name"] = imageRelativePath;
        image["width"] = imageSize.width();
        image["height"] = imageSize.height();
        if (project.isVideoSource())
            image["frame_index"] = frameIndex;
        target.images.append(image);
        ++target.frames;

        // Annotation (index into target.annotations) already written for each
        // group of polygon parts on this frame.
        QHash<QString, int> groupAnnotations;

        // The resolved view, so interpolated track frames export as real
        // annotations rather than being silently dropped.
        for (const AnnoShape &shape : project.resolvedShapes(frameIndex)) {
            const auto categoryIt = labelToCategory.constFind(shape.labelId());
            if (categoryIt == labelToCategory.constEnd()) {
                report.warn(QStringLiteral("Shape with no label skipped on frame %1.").arg(frameIndex));
                ++report.skipped;
                continue;
            }

            QJsonObject annotation;
            annotation["id"] = nextAnnotationId;
            annotation["image_id"] = imageId;
            annotation["category_id"] = categoryIt.value();
            annotation["iscrowd"] = shape.attributes().value(QLatin1String(kCrowdAttribute)).toInt() == 1 ? 1 : 0;

            bool emitted = false;

            if (options.task == DatasetTask::Detection) {
                // A polyline has a perfectly usable bounding box, so it exports
                // as one. A lone point genuinely has no extent -- it belongs in
                // the keypoints task instead of being written as a zero-area box.
                if (shape.type() == ShapeType::Keypoint) {
                    report.warn(QStringLiteral("Keypoint shapes have no extent and were skipped for "
                                               "detection export; export the Keypoints task to keep them."));
                    ++report.skipped;
                    continue;
                }

                const QRectF box = IoGeometry::clampRectToImage(shape.boundingRect(), imageSize);
                if (!IoGeometry::isExportableRect(box)) {
                    report.warn(QStringLiteral("Degenerate box skipped on frame %1.").arg(frameIndex));
                    ++report.skipped;
                    continue;
                }
                if (shape.isRotated()) {
                    report.warn(QStringLiteral("Rotated boxes were written as their axis-aligned bounds; "
                                               "COCO has no rotation field."));
                }

                // Parts of one object are one box.
                const QString group =
                    shape.attributes().value(QLatin1String(kGroupAttribute)).toString();
                const QString groupKey = group.isEmpty()
                    ? QString()
                    : QStringLiteral("%1/%2").arg(shape.labelId()).arg(group);
                const auto existing = groupKey.isEmpty() ? groupAnnotations.constEnd()
                                                         : groupAnnotations.constFind(groupKey);
                if (existing != groupAnnotations.constEnd()) {
                    QJsonObject merged = target.annotations.at(existing.value()).toObject();
                    mergePart(&merged, shape, {}, box);
                    target.annotations.replace(existing.value(), merged);
                    ++report.shapes;
                    continue;
                }
                if (!groupKey.isEmpty())
                    groupAnnotations.insert(groupKey, int(target.annotations.size()));

                annotation["bbox"] = rectToBbox(box);
                annotation["area"] = box.width() * box.height();
                emitted = true;

            } else if (options.task == DatasetTask::Segmentation) {
                QVector<QPointF> ring;
                if (shape.type() == ShapeType::Polygon) {
                    ring = IoGeometry::clampPointsToImage(shape.points(), imageSize);
                } else if (shape.type() == ShapeType::Rect) {
                    // A box is a perfectly good 4-point mask, and exporting it
                    // keeps mixed projects usable for segmentation training.
                    ring = IoGeometry::clampPointsToImage(shape.rotatedRectCorners(), imageSize);
                } else if (shape.type() == ShapeType::Polyline) {
                    // COCO has no open-path primitive, so the path is closed into
                    // a ring. That changes what the annotation means, so say so
                    // rather than doing it silently. The shape type is recorded in
                    // attributes below, which makes the round trip back lossless.
                    ring = IoGeometry::clampPointsToImage(shape.points(), imageSize);
                    report.warn(QStringLiteral("Polyline shapes were closed into segmentation rings; "
                                               "COCO has no open-path geometry."));
                } else {
                    report.warn(QStringLiteral("%1 shapes were skipped for segmentation export.")
                                    .arg(shapeTypeToString(shape.type())));
                    ++report.skipped;
                    continue;
                }

                if (ring.size() < 3) {
                    report.warn(QStringLiteral("Polygon with fewer than 3 points skipped on frame %1.")
                                    .arg(frameIndex));
                    ++report.skipped;
                    continue;
                }

                const QRectF bounds = IoGeometry::boundsOfPoints(ring);

                // Another part of an object already written on this frame:
                // add the ring to that annotation instead of a new object.
                const QString group =
                    shape.attributes().value(QLatin1String(kGroupAttribute)).toString();
                const QString groupKey = group.isEmpty()
                    ? QString()
                    : QStringLiteral("%1/%2").arg(shape.labelId()).arg(group);
                const auto existing = groupKey.isEmpty() ? groupAnnotations.constEnd()
                                                         : groupAnnotations.constFind(groupKey);
                if (existing != groupAnnotations.constEnd()) {
                    QJsonObject merged = target.annotations.at(existing.value()).toObject();
                    mergePart(&merged, shape, ring, bounds);
                    target.annotations.replace(existing.value(), merged);
                    ++report.shapes;
                    continue;
                }
                if (!groupKey.isEmpty())
                    groupAnnotations.insert(groupKey, int(target.annotations.size()));

                annotation["segmentation"] = ringsToSegmentation(pointsToRing(ring));
                annotation["area"] = IoGeometry::polygonArea(ring);
                annotation["bbox"] = rectToBbox(bounds);
                emitted = true;

            } else if (options.task == DatasetTask::Keypoints) {
                // A Keypoint is a one-point skeleton. The slot loop below is sized
                // from the class template and pads missing points as unlabeled, so
                // it already handles a shape with fewer points than the template.
                if (shape.type() != ShapeType::Skeleton && shape.type() != ShapeType::Keypoint) {
                    report.warn(QStringLiteral("%1 shapes were skipped for keypoint export.")
                                    .arg(shapeTypeToString(shape.type())));
                    ++report.skipped;
                    continue;
                }

                const KeypointTemplate tmpl = schema.templateForClass(shape.labelId());
                const int expected = tmpl.pointCount();
                const QVector<QPointF> points = shape.points();
                if (points.size() != expected) {
                    report.warn(QStringLiteral("Skeleton on frame %1 has %2 points but its template "
                                               "defines %3; missing points written as unlabeled.")
                                    .arg(frameIndex).arg(points.size()).arg(expected));
                }

                QJsonArray keypoints;
                int labeled = 0;
                for (int i = 0; i < expected; ++i) {
                    const PointVisibility visibility =
                        i < points.size() ? shape.visibilityAt(i) : PointVisibility::NotLabeled;

                    if (i >= points.size() || visibility == PointVisibility::NotLabeled) {
                        keypoints.append(0);
                        keypoints.append(0);
                        keypoints.append(0);
                        continue;
                    }

                    const QPointF p = points.at(i);
                    // Off the image: clamping it to the edge and keeping its
                    // visibility would record a position the point is not at.
                    if (p.x() < -1.0 || p.y() < -1.0 || p.x() > imageSize.width() + 1.0
                        || p.y() > imageSize.height() + 1.0) {
                        keypoints.append(0);
                        keypoints.append(0);
                        keypoints.append(0);
                        ++keypointsOutside;
                        continue;
                    }
                    keypoints.append(qBound(0.0, p.x(), static_cast<double>(imageSize.width())));
                    keypoints.append(qBound(0.0, p.y(), static_cast<double>(imageSize.height())));
                    keypoints.append(static_cast<int>(visibility));
                    ++labeled;
                }

                if (labeled == 0) {
                    report.warn(QStringLiteral("Skeleton with no labeled points skipped on frame %1.")
                                    .arg(frameIndex));
                    ++report.skipped;
                    continue;
                }

                const QRectF box = IoGeometry::clampRectToImage(shape.boundingRect(), imageSize);
                annotation["keypoints"] = keypoints;
                annotation["num_keypoints"] = labeled;
                annotation["bbox"] = rectToBbox(box);
                annotation["area"] = box.width() * box.height();
                emitted = true;
            }

            if (!emitted)
                continue;

            if (shape.trackId() >= 0) {
                // Not part of the COCO spec, but every video-capable consumer
                // looks for one of these two spellings.
                annotation["track_id"] = shape.trackId();
                annotation["attributes"] = QJsonObject{{"track_id", shape.trackId()}};
            }
            {
                QJsonObject attributes = annotation["attributes"].toObject();
                const QVariantMap extra = shape.attributes();
                for (auto it = extra.constBegin(); it != extra.constEnd(); ++it) {
                    // iscrowd is a top-level COCO field, written above.
                    if (it.key() != QLatin1String(kCrowdAttribute))
                        attributes.insert(it.key(), QJsonValue::fromVariant(it.value()));
                }
                // So a re-import into this project updates these shapes rather
                // than adding a second copy of each.
                attributes.insert(QLatin1String(kShapeIdAttribute), shape.id());
                annotation["attributes"] = attributes;
            }

            // Geometries COCO has no primitive for are written as the nearest
            // thing it does have, with the original kind recorded so a PicAnnotate
            // re-import restores it rather than settling for the approximation.
            if (shape.type() == ShapeType::Polyline || shape.type() == ShapeType::Keypoint) {
                QJsonObject attributes = annotation["attributes"].toObject();
                attributes.insert(QLatin1String(kShapeTypeAttribute),
                                  shapeTypeToString(shape.type()));
                annotation["attributes"] = attributes;
            }

            target.annotations.append(annotation);
            ++nextAnnotationId;
            ++report.shapes;
        }
    }

    QJsonObject info;
    info["description"] = QStringLiteral("Exported by PicAnnotate");
    info["task"] = datasetTaskToString(options.task);
    info["version"] = QStringLiteral("1.0");

    const auto writeSplit = [&](const SplitWriter &writer, FrameExporter::Split splitKind) -> bool {
        if (writer.images.isEmpty())
            return true;

        QJsonObject root;
        root["info"] = info;
        root["licenses"] = QJsonArray();
        root["images"] = writer.images;
        root["annotations"] = writer.annotations;
        root["categories"] = categories;

        const QString relativePath =
            QStringLiteral("annotations/") + annotationFileName(options.task, splitKind, split);
        const QString path = outputRoot.absoluteFilePath(relativePath);

        // QSaveFile: a partial write must fail the export rather than leave a
        // truncated annotation file that looks complete.
        const QByteArray json = QJsonDocument(root).toJson();

        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly)) {
            report.fail(QStringLiteral("Could not write ") + path);
            return false;
        }
        if (file.write(json) != json.size()) {
            report.fail(QStringLiteral("Could not write all of ") + path
                        + QStringLiteral(": ") + file.errorString());
            file.cancelWriting();
            return false;
        }
        if (!file.commit()) {
            report.fail(QStringLiteral("Could not finish writing ") + path
                        + QStringLiteral(": ") + file.errorString());
            return false;
        }

        report.outputs.append(relativePath);
        report.frames += writer.frames;
        return true;
    };

    for (auto it = writers.constBegin(); it != writers.constEnd(); ++it) {
        if (!writeSplit(it.value(), it.key()))
            return report;
    }

    if (names.renamedCount() > 0) {
        report.warn(QStringLiteral("%1 image(s) shared a file name with another frame and were "
                                   "exported with a _N suffix.")
                        .arg(names.renamedCount()));
    }
    if (ambiguousNames > 0) {
        report.warn(QStringLiteral("%1 frame(s) share a file name with another frame. Without "
                                   "copied images their file_name values are ambiguous.")
                        .arg(ambiguousNames));
    }
    if (keypointsOutside > 0) {
        report.warn(QStringLiteral("%1 keypoint(s) lay outside their image and were written as "
                                   "not labeled.")
                        .arg(keypointsOutside));
    }

    if (!options.copyImages)
        report.warn(QStringLiteral("Images were not copied; file_name values are bare names "
                                   "relative to wherever you place the images."));

    report.ok = true;
    return report;
}

IoReport CocoFormat::importDataset(const ImportOptions &options, ImportedDataset *out) const
{
    IoReport report;
    if (!out) {
        report.fail(QStringLiteral("Internal error: no destination for imported data."));
        return report;
    }

    QFile file(options.path);
    if (!file.open(QIODevice::ReadOnly)) {
        report.fail(QStringLiteral("Could not read ") + options.path);
        return report;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (doc.isNull() || !doc.isObject()) {
        report.fail(QStringLiteral("Not valid COCO JSON: ") + parseError.errorString());
        return report;
    }

    const QJsonObject root = doc.object();
    if (!root.contains("images") || !root.contains("annotations")) {
        report.fail(QStringLiteral("File has no \"images\"/\"annotations\" arrays — "
                                   "this does not look like a COCO dataset."));
        return report;
    }

    // --- categories -> schema classes (+ keypoint templates) ------------------
    QHash<int, CocoCategory> categories;
    const QJsonArray categoriesArray = root["categories"].toArray();
    for (const QJsonValue &value : categoriesArray) {
        const QJsonObject obj = value.toObject();

        CocoCategory category;
        category.name = obj["name"].toString();
        if (category.name.isEmpty())
            category.name = QStringLiteral("category_%1").arg(obj["id"].toInt());

        const QJsonArray keypointsArray = obj["keypoints"].toArray();
        for (const QJsonValue &kp : keypointsArray)
            category.keypointNames.append(kp.toString());

        const QJsonArray skeletonArray = obj["skeleton"].toArray();
        for (const QJsonValue &edgeValue : skeletonArray) {
            const QJsonArray pair = edgeValue.toArray();
            if (pair.size() == 2) {
                // COCO skeleton indices are 1-based.
                category.skeletonEdges.append({pair.at(0).toInt() - 1, pair.at(1).toInt() - 1});
            }
        }

        ShapeTypeFlags allowed = RectShapeFlag | PolygonShapeFlag;
        if (!category.keypointNames.isEmpty()) {
            allowed |= SkeletonShapeFlag;
            category.templateId = QStringLiteral("coco_%1").arg(category.name);
            out->schema.addKeypointTemplate(KeypointTemplate::fromNames(
                category.templateId, category.name, category.keypointNames, category.skeletonEdges));
        }

        category.labelId = out->schema.ensureClass(category.name, allowed, category.templateId);
        categories.insert(obj["id"].toInt(), category);
    }

    // --- images --------------------------------------------------------------
    struct CocoImage
    {
        QString relativeName;
        QSize size;
    };
    QHash<int, CocoImage> images;
    QList<int> imageOrder;

    const QJsonArray imagesArray = root["images"].toArray();
    for (const QJsonValue &value : imagesArray) {
        const QJsonObject obj = value.toObject();
        const int imageId = obj["id"].toInt(-1);
        const QString name = obj["file_name"].toString();
        if (imageId < 0 || name.isEmpty()) {
            report.warn(QStringLiteral("Image entry without id/file_name skipped."));
            continue;
        }

        CocoImage image;
        image.relativeName = name;
        image.size = QSize(obj["width"].toInt(0), obj["height"].toInt(0));
        images.insert(imageId, image);
        imageOrder.append(imageId);
    }

    if (images.isEmpty()) {
        report.fail(QStringLiteral("Dataset lists no usable images."));
        return report;
    }

    // --- locate the images on disk ------------------------------------------
    const QStringList roots = candidateImageRoots(options.path);
    QHash<QString, int> directoryVotes;
    QHash<int, QString> resolvedPaths;
    for (int imageId : imageOrder) {
        const QString absolute = resolveImagePath(roots, images.value(imageId).relativeName);
        if (absolute.isEmpty())
            continue;
        resolvedPaths.insert(imageId, absolute);
        directoryVotes[QFileInfo(absolute).absolutePath()] += 1;
    }

    QString chosenDirectory;
    int bestVotes = 0;
    for (auto it = directoryVotes.constBegin(); it != directoryVotes.constEnd(); ++it) {
        if (it.value() > bestVotes) {
            bestVotes = it.value();
            chosenDirectory = it.key();
        }
    }

    if (chosenDirectory.isEmpty()) {
        report.warn(QStringLiteral("Could not find the dataset's image files; annotations will be "
                                   "matched by file name against the source you already have open."));
    } else if (directoryVotes.size() > 1) {
        report.warn(QStringLiteral("Images span %1 directories (e.g. train/val). Importing the "
                                   "largest group (%2 images) from %3.")
                        .arg(directoryVotes.size()).arg(bestVotes).arg(chosenDirectory));
    }
    out->imageDirectory = chosenDirectory;

    // --- image sizes ---------------------------------------------------------
    // The JSON's width/height can be stale (images resized after annotating)
    // or describe the stored pixels of a photo that displays rotated. The file
    // on disk wins; coordinates are rescaled when it is a plain resize.
    QHash<int, QPointF> scaleByImage;
    int resizedImages = 0;
    int rotatedImages = 0;
    int mismatchedImages = 0;
    for (int imageId : imageOrder) {
        CocoImage &image = images[imageId];
        const QString resolved = resolvedPaths.value(imageId);
        if (resolved.isEmpty())
            continue;
        const QSize actual = FileIO::imageSize(resolved);
        if (!actual.isValid() || actual.isEmpty())
            continue;
        const QSize declared = image.size;
        if (declared.isValid() && !declared.isEmpty() && declared != actual) {
            const double sx = double(actual.width()) / declared.width();
            const double sy = double(actual.height()) / declared.height();
            if (std::abs(sx - sy) <= 0.01 * std::max(sx, sy)) {
                scaleByImage.insert(imageId, QPointF(sx, sy));
                ++resizedImages;
            } else if (declared.transposed() == actual) {
                ++rotatedImages;
            } else {
                ++mismatchedImages;
            }
        }
        image.size = actual;
    }
    if (resizedImages > 0) {
        report.warn(QStringLiteral("%1 image(s) are a different size than the JSON says; their "
                                   "annotations were scaled to the actual image.")
                        .arg(resizedImages));
    }
    if (rotatedImages > 0) {
        report.warn(QStringLiteral("%1 image(s) are rotated 90 degrees relative to the JSON's "
                                   "width/height (often an EXIF orientation tag). Their "
                                   "annotations were imported unchanged and may be misplaced.")
                        .arg(rotatedImages));
    }
    if (mismatchedImages > 0) {
        report.warn(QStringLiteral("%1 image(s) differ in size and shape from what the JSON says; "
                                   "their annotations may be misplaced.")
                        .arg(mismatchedImages));
    }

    // Frames are matched by base name, so two different files with one name
    // (cam1/0001.jpg, cam2/0001.jpg) would merge into one frame. The first
    // keeps the name; the others are left out and reported.
    QHash<QString, QString> pathByBaseName;
    QSet<int> clashingImages;
    for (int imageId : imageOrder) {
        if (!chosenDirectory.isEmpty()) {
            const auto resolved = resolvedPaths.constFind(imageId);
            if (resolved == resolvedPaths.constEnd()
                || QFileInfo(resolved.value()).absolutePath() != chosenDirectory) {
                continue;
            }
        }
        const QString relative = QDir::cleanPath(images.value(imageId).relativeName).toLower();
        const QString base = QFileInfo(relative).fileName();
        const auto it = pathByBaseName.constFind(base);
        if (it == pathByBaseName.constEnd())
            pathByBaseName.insert(base, relative);
        else if (it.value() != relative)
            clashingImages.insert(imageId);
    }
    if (!clashingImages.isEmpty()) {
        report.warn(QStringLiteral("%1 image(s) share a file name with another image in a "
                                   "different folder and were skipped.")
                        .arg(clashingImages.size()));
    }

    // --- annotations ---------------------------------------------------------
    QSet<QString> acceptedNames;
    int multiPartAnnotations = 0;
    int rleAnnotations = 0;
    int boxPolygons = 0;
    const QJsonArray annotationsArray = root["annotations"].toArray();
    for (const QJsonValue &value : annotationsArray) {
        const QJsonObject obj = value.toObject();
        const int imageId = obj["image_id"].toInt(-1);

        const auto imageIt = images.constFind(imageId);
        if (imageIt == images.constEnd()) {
            report.warn(QStringLiteral("Annotation referencing unknown image_id %1 skipped.").arg(imageId));
            ++report.skipped;
            continue;
        }
        if (clashingImages.contains(imageId)) {
            ++report.skipped;
            continue;
        }

        // Only take annotations belonging to the directory group we settled on.
        if (!chosenDirectory.isEmpty()) {
            const auto resolved = resolvedPaths.constFind(imageId);
            if (resolved == resolvedPaths.constEnd()
                || QFileInfo(resolved.value()).absolutePath() != chosenDirectory) {
                ++report.skipped;
                continue;
            }
        }

        const CocoCategory category = categories.value(obj["category_id"].toInt(-1));
        if (category.labelId < 0) {
            report.warn(QStringLiteral("Annotation with unknown category_id skipped."));
            ++report.skipped;
            continue;
        }

        const QString baseName = QFileInfo(imageIt.value().relativeName).fileName();
        QSize imageSize = imageIt.value().size;
        if (!imageSize.isValid() || imageSize.isEmpty())
            imageSize = QSize();

        // One annotation can be several parts of one object.
        QVector<AnnoShape> parts;

        const QJsonArray keypoints = obj["keypoints"].toArray();
        if (!keypoints.isEmpty() && !category.keypointNames.isEmpty()) {
            QVector<QPointF> points;
            QVector<int> flags;
            for (int i = 0; i + 2 < keypoints.size(); i += 3) {
                points.append(QPointF(keypoints.at(i).toDouble(), keypoints.at(i + 1).toDouble()));
                flags.append(keypoints.at(i + 2).toInt());
            }
            if (!points.isEmpty())
                parts.append(AnnoShape::makeSkeleton(points, category.labelId, flags));
        }

        if (parts.isEmpty() && obj.contains("segmentation")) {
            const QJsonValue segmentation = obj["segmentation"];
            if (isPolygonSegmentation(segmentation)) {
                for (const QJsonValue &ringValue : segmentation.toArray()) {
                    const QVector<QPointF> points = ringToPoints(ringValue.toArray());
                    if (points.size() < 3)
                        continue;
                    // A box stored as its four corners (detection datasets do
                    // this, sometimes in crossed order) is a box, not a polygon.
                    if (const std::optional<QRectF> box = AnnoShape::rectFromCorners(points)) {
                        parts.append(AnnoShape::makeRect(*box, category.labelId));
                        ++boxPolygons;
                        continue;
                    }
                    parts.append(AnnoShape::makePolygon(points, category.labelId));
                }
            } else if (segmentation.isObject()) {
                // A run-length mask, as crowd regions and mask-first datasets
                // (SA-1B, most model outputs) store them: traced into polygons.
                const QJsonObject rle = segmentation.toObject();
                const QJsonArray size = rle["size"].toArray();
                const int height = size.at(0).toInt();
                const int width = size.at(1).toInt();
                bool ok = false;
                const QVector<quint32> runs = CocoRle::decodeCounts(rle["counts"], &ok);
                const QByteArray mask = ok ? CocoRle::toMask(runs, width, height, &ok) : QByteArray();
                if (ok) {
                    for (const QVector<QPointF> &ring : maskToRings(mask, width, height))
                        parts.append(AnnoShape::makePolygon(ring, category.labelId));
                    ++rleAnnotations;
                } else {
                    report.warn(QStringLiteral("An RLE mask did not decode and its annotation "
                                               "was imported as a box."));
                }
            }
        }

        if (parts.isEmpty()) {
            const QJsonArray bbox = obj["bbox"].toArray();
            if (bbox.size() == 4) {
                const QRectF rect = bboxToRect(bbox);
                if (IoGeometry::isExportableRect(rect))
                    parts.append(AnnoShape::makeRect(rect, category.labelId));
            }
        }

        if (parts.isEmpty()) {
            report.warn(QStringLiteral("Annotation with no usable geometry skipped."));
            ++report.skipped;
            continue;
        }

        const QJsonObject attributes = obj["attributes"].toObject();

        // Restore a geometry that had to be approximated on the way out. Only
        // narrowing conversions are honoured -- a closed ring back to an open
        // path, a one-point skeleton back to a point -- so a hand-edited or
        // foreign attribute cannot invent geometry that is not there.
        const QString recordedType =
            attributes.value(QLatin1String(kShapeTypeAttribute)).toString().toLower();
        if (parts.size() == 1) {
            AnnoShape &shape = parts.first();
            if (recordedType == QLatin1String("polyline") && shape.type() == ShapeType::Polygon) {
                shape = AnnoShape::makePolyline(shape.points(), category.labelId);
            } else if (recordedType == QLatin1String("keypoint")
                       && shape.type() == ShapeType::Skeleton) {
                // The padding slots are written as unlabeled, so the real point
                // is the only labeled one left.
                const QVector<QPointF> points = shape.points();
                int labeledIndex = -1;
                for (int i = 0; i < points.size(); ++i) {
                    if (shape.visibilityAt(i) != PointVisibility::NotLabeled) {
                        labeledIndex = i;
                        break;
                    }
                }
                if (labeledIndex >= 0)
                    shape = AnnoShape::makeKeypoint(points.at(labeledIndex), category.labelId);
            }
        }

        int trackId = obj["track_id"].toInt(-1);
        if (trackId < 0)
            trackId = attributes["track_id"].toInt(-1);

        QVariantMap extra = attributes.toVariantMap();
        extra.remove(QStringLiteral("track_id"));
        // Consumed here; they describe the encoding, not the annotation.
        extra.remove(QLatin1String(kShapeTypeAttribute));
        extra.remove(QLatin1String(kShapeIdAttribute));
        extra.remove(QLatin1String(kPartIdsAttribute));
        extra.remove(QLatin1String(kGroupAttribute));
        if (obj["iscrowd"].toInt() == 1)
            extra.insert(QLatin1String(kCrowdAttribute), 1);
        if (parts.size() > 1) {
            // Ties the parts together so export writes them back as one object.
            extra.insert(QLatin1String(kGroupAttribute),
                         QString::number(obj["id"].toVariant().toLongLong()));
            ++multiPartAnnotations;
        }

        // Shape ids from a PicAnnotate export, so a re-import into the same
        // project updates those shapes instead of duplicating them.
        const QString shapeId = attributes.value(QLatin1String(kShapeIdAttribute)).toString();
        const QJsonArray partIds = attributes.value(QLatin1String(kPartIdsAttribute)).toArray();

        const QPointF scale = scaleByImage.value(imageId, QPointF(1.0, 1.0));
        FrameAnnotations &frame = out->byFileName[baseName];
        if (imageSize.isValid() && !imageSize.isEmpty())
            frame.setImageSize(imageSize);

        for (int k = 0; k < parts.size(); ++k) {
            AnnoShape &shape = parts[k];
            if (scale != QPointF(1.0, 1.0)) {
                QVector<QPointF> points = shape.points();
                for (QPointF &point : points)
                    point = QPointF(point.x() * scale.x(), point.y() * scale.y());
                shape.setPoints(points);
            }
            if (trackId >= 0)
                shape.setTrackId(trackId);
            if (!extra.isEmpty())
                shape.setAttributes(extra);

            QString id = partIds.at(k).toString();
            if (id.isEmpty() && !shapeId.isEmpty())
                id = k == 0 ? shapeId : QStringLiteral("%1#%2").arg(shapeId).arg(k);
            if (!id.isEmpty())
                shape.setId(id);

            frame.addShape(shape);
            ++report.shapes;
        }

        if (!acceptedNames.contains(baseName)) {
            acceptedNames.insert(baseName);
            out->imageFileNames.append(baseName);
        }
    }

    if (multiPartAnnotations > 0) {
        report.warn(QStringLiteral("%1 annotation(s) have several polygon parts; each part is a "
                                   "polygon of its own, and COCO export joins them again.")
                        .arg(multiPartAnnotations));
    }
    if (rleAnnotations > 0) {
        report.warn(QStringLiteral("%1 RLE mask(s) were traced into polygons (holes are filled).")
                        .arg(rleAnnotations));
    }
    if (boxPolygons > 0) {
        report.warn(QStringLiteral("%1 segmentation(s) were just a box's four corners and were "
                                   "imported as boxes.")
                        .arg(boxPolygons));
    }

    // Frames listed by the dataset but carrying no annotations are still part of
    // it (negative samples), so keep them in the frame order.
    for (int imageId : imageOrder) {
        if (clashingImages.contains(imageId))
            continue;
        const QString baseName = QFileInfo(images.value(imageId).relativeName).fileName();
        if (acceptedNames.contains(baseName))
            continue;
        if (!chosenDirectory.isEmpty()) {
            const auto resolved = resolvedPaths.constFind(imageId);
            if (resolved == resolvedPaths.constEnd()
                || QFileInfo(resolved.value()).absolutePath() != chosenDirectory) {
                continue;
            }
        }
        acceptedNames.insert(baseName);
        out->imageFileNames.append(baseName);
    }

    report.frames = out->byFileName.size();
    if (report.shapes == 0) {
        report.fail(QStringLiteral("No annotations could be imported. Check that the file's "
                                   "categories and image entries are populated."));
        return report;
    }

    report.ok = true;
    return report;
}
