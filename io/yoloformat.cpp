#include "yoloformat.h"
#include "frameexporter.h"
#include "iogeometry.h"

#include "../core/imagefoldersource.h"
#include "../core/project.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>

#include "../core/fileio.h"
#include <QMap>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTextStream>

#include <algorithm>

namespace {

// --- data.yaml -------------------------------------------------------------
//
// A full YAML parser is overkill here: Ultralytics dataset files use a handful of
// scalar keys plus a class list in one of three shapes. Anything outside that
// subset is reported rather than silently misread.
struct DataYaml
{
    QString rootPath;
    QString trainEntry;
    QString valEntry;
    QStringList names;
    int keypointCount = 0;
    int keypointDims = 3;
};

// A '#' starts a comment only outside quotes and at the start of the line or
// after whitespace, so a class called "c#" or 'no #1' survives.
QString stripInlineComment(const QString &line)
{
    QChar quote;
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (!quote.isNull()) {
            if (c == quote)
                quote = QChar();
            continue;
        }
        if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
            quote = c;
        } else if (c == QLatin1Char('#') && (i == 0 || line.at(i - 1).isSpace())) {
            return line.left(i);
        }
    }
    return line;
}

// The value of a YAML scalar: quotes removed, '' inside single quotes and
// backslash escapes inside double quotes undone.
QString unquoteYaml(const QString &raw)
{
    const QString text = raw.trimmed();
    if (text.size() >= 2 && text.startsWith(QLatin1Char('\'')) && text.endsWith(QLatin1Char('\'')))
        return text.mid(1, text.size() - 2).replace(QStringLiteral("''"), QStringLiteral("'"));
    if (text.size() >= 2 && text.startsWith(QLatin1Char('"')) && text.endsWith(QLatin1Char('"'))) {
        QString out;
        const QString body = text.mid(1, text.size() - 2);
        for (int i = 0; i < body.size(); ++i) {
            if (body.at(i) == QLatin1Char('\\') && i + 1 < body.size()) {
                const QChar next = body.at(++i);
                out.append(next == QLatin1Char('n') ? QChar(QLatin1Char('\n'))
                           : next == QLatin1Char('t') ? QChar(QLatin1Char('\t'))
                                                      : next);
            } else {
                out.append(body.at(i));
            }
        }
        return out;
    }
    return text;
}

// Single-quoted, so names such as no, on, null, 1e3, "a: b" or "#1" come back
// as the same string instead of a boolean, a number or a truncated comment.
QString quoteYaml(const QString &value)
{
    QString escaped = value;
    escaped.replace(QLatin1Char('\''), QStringLiteral("''"));
    return QLatin1Char('\'') + escaped + QLatin1Char('\'');
}

QStringList parseInlineList(const QString &raw)
{
    QString text = raw.trimmed();
    if (text.startsWith('[') && text.endsWith(']'))
        text = text.mid(1, text.size() - 2);

    // Split on commas outside quotes.
    QStringList parts;
    QString current;
    QChar quote;
    for (const QChar c : text) {
        if (!quote.isNull()) {
            if (c == quote)
                quote = QChar();
        } else if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
            quote = c;
        } else if (c == QLatin1Char(',')) {
            parts.append(current);
            current.clear();
            continue;
        }
        current.append(c);
    }
    parts.append(current);

    QStringList items;
    for (const QString &part : std::as_const(parts)) {
        const QString item = unquoteYaml(part);
        if (!item.isEmpty())
            items.append(item);
    }
    return items;
}

int indentOf(const QString &line)
{
    int indent = 0;
    while (indent < line.size() && line.at(indent) == QLatin1Char(' '))
        ++indent;
    return indent;
}

bool parseDataYaml(const QString &path, DataYaml *out, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (error)
            *error = QStringLiteral("Could not read ") + path;
        return false;
    }

    QStringList rawLines;
    QTextStream stream(&file);
    while (!stream.atEnd())
        rawLines.append(stream.readLine());

    QMap<int, QString> indexedNames;
    QStringList listedNames;

    for (int i = 0; i < rawLines.size(); ++i) {
        const QString line = stripInlineComment(rawLines.at(i));
        if (line.trimmed().isEmpty())
            continue;
        if (indentOf(line) != 0)
            continue;

        const int colon = line.indexOf(':');
        if (colon < 0)
            continue;

        const QString key = line.left(colon).trimmed();
        const QString value = line.mid(colon + 1).trimmed();

        if (key == QStringLiteral("path")) {
            out->rootPath = unquoteYaml(value);
        } else if (key == QStringLiteral("train")) {
            out->trainEntry = unquoteYaml(value);
        } else if (key == QStringLiteral("val")) {
            out->valEntry = unquoteYaml(value);
        } else if (key == QStringLiteral("kpt_shape")) {
            const QStringList dims = parseInlineList(value);
            if (dims.size() >= 1)
                out->keypointCount = dims.at(0).toInt();
            if (dims.size() >= 2)
                out->keypointDims = dims.at(1).toInt();
        } else if (key == QStringLiteral("names")) {
            if (!value.isEmpty()) {
                listedNames = parseInlineList(value);
                continue;
            }

            // Block form: consume the indented lines that follow.
            for (int j = i + 1; j < rawLines.size(); ++j) {
                const QString child = stripInlineComment(rawLines.at(j));
                if (child.trimmed().isEmpty())
                    continue;
                if (indentOf(child) == 0)
                    break;

                const QString trimmed = child.trimmed();
                if (trimmed.startsWith('-')) {
                    listedNames.append(unquoteYaml(trimmed.mid(1)));
                    continue;
                }

                const int childColon = trimmed.indexOf(':');
                if (childColon < 0)
                    continue;

                bool ok = false;
                const int index = unquoteYaml(trimmed.left(childColon)).toInt(&ok);
                const QString item = unquoteYaml(trimmed.mid(childColon + 1));
                if (ok)
                    indexedNames.insert(index, item);
            }
        }
    }

    if (!indexedNames.isEmpty()) {
        // Fill gaps so class indices keep lining up with positions.
        const int highest = indexedNames.lastKey();
        for (int i = 0; i <= highest; ++i)
            out->names.append(indexedNames.value(i, QStringLiteral("class_%1").arg(i)));
    } else {
        out->names = listedNames;
    }

    if (out->names.isEmpty()) {
        if (error)
            *error = QStringLiteral("data.yaml has no usable \"names\" entry.");
        return false;
    }
    return true;
}

QString locateDataYaml(const QString &path)
{
    const QFileInfo info(path);
    if (info.isFile())
        return info.absoluteFilePath();

    const QDir dir(path);
    for (const QString &candidate : {QStringLiteral("data.yaml"), QStringLiteral("data.yml"),
                                     QStringLiteral("dataset.yaml"), QStringLiteral("dataset.yml")}) {
        if (dir.exists(candidate))
            return dir.absoluteFilePath(candidate);
    }
    return QString();
}

// Maps labels/train/x.txt -> images/train/x.<ext>, falling back to an image
// sitting next to the label file.
QString findImageForLabel(const QString &labelPath, const QDir &root)
{
    const QFileInfo labelInfo(labelPath);
    const QString stem = labelInfo.completeBaseName();

    QStringList candidateDirs;
    QString relativeDir = root.relativeFilePath(labelInfo.absolutePath());
    if (!relativeDir.startsWith(QStringLiteral(".."))) {
        QStringList parts = relativeDir.split('/', Qt::SkipEmptyParts);
        for (QString &part : parts) {
            if (part.compare(QStringLiteral("labels"), Qt::CaseInsensitive) == 0) {
                part = QStringLiteral("images");
                break;
            }
        }
        candidateDirs << root.absoluteFilePath(parts.join('/'));
    }
    candidateDirs << labelInfo.absolutePath();

    for (const QString &dirPath : candidateDirs) {
        const QDir dir(dirPath);
        for (const QString &filter : ImageFolderSource::supportedNameFilters()) {
            const QString extension = filter.mid(1); // "*.png" -> ".png"
            const QString candidate = dir.absoluteFilePath(stem + extension);
            if (QFileInfo::exists(candidate))
                return candidate;
        }
    }
    return QString();
}

QString normalizedPair(double x, double y)
{
    return IoGeometry::formatNormalized(IoGeometry::clamp01(x)) + QLatin1Char(' ')
         + IoGeometry::formatNormalized(IoGeometry::clamp01(y));
}

const QStringList &exportSplitNames()
{
    static const QStringList names{QStringLiteral("train"), QStringLiteral("val"),
                                   QStringLiteral("test")};
    return names;
}

// Swaps the first left/right marker in a point name, keeping its case and
// separators: "left_eye" -> "right_eye", "L_Hand" -> "R_Hand", "wingL" ->
// "wingR". Empty when the name has no marker.
QString mirroredPointName(const QString &name)
{
    struct Pattern
    {
        QRegularExpression regex;
        QString left;
        QString right;
    };
    // Whole words first, then single-letter markers bounded by separators or a
    // case change, so "leg" or "flat" are never read as containing an "l".
    static const QVector<Pattern> patterns{
        {QRegularExpression(QStringLiteral("left"), QRegularExpression::CaseInsensitiveOption),
         QStringLiteral("left"), QStringLiteral("right")},
        {QRegularExpression(QStringLiteral("right"), QRegularExpression::CaseInsensitiveOption),
         QStringLiteral("right"), QStringLiteral("left")},
        {QRegularExpression(QStringLiteral("(?<![A-Za-z])[lL](?=[_\\-. ]|[A-Z]|$)")),
         QStringLiteral("l"), QStringLiteral("r")},
        {QRegularExpression(QStringLiteral("(?<![A-Za-z])[rR](?=[_\\-. ]|[A-Z]|$)")),
         QStringLiteral("r"), QStringLiteral("l")},
        {QRegularExpression(QStringLiteral("(?<=[a-z_\\-. ])[L](?=[_\\-. ]|$)")),
         QStringLiteral("l"), QStringLiteral("r")},
        {QRegularExpression(QStringLiteral("(?<=[a-z_\\-. ])[R](?=[_\\-. ]|$)")),
         QStringLiteral("r"), QStringLiteral("l")},
    };

    for (const Pattern &pattern : patterns) {
        const QRegularExpressionMatch match = pattern.regex.match(name);
        if (!match.hasMatch())
            continue;
        const QString found = match.captured(0);
        QString replacement = pattern.right;
        if (found.at(0).isUpper())
            replacement[0] = replacement.at(0).toUpper();
        if (found.size() > 1 && found == found.toUpper())
            replacement = replacement.toUpper();
        QString mirrored = name;
        mirrored.replace(match.capturedStart(0), match.capturedLength(0), replacement);
        return mirrored;
    }
    return QString();
}

} // namespace

QVector<int> YoloFormat::flipIndices(const QStringList &pointNames)
{
    QHash<QString, int> byName;
    for (int i = 0; i < pointNames.size(); ++i)
        byName.insert(pointNames.at(i).toLower(), i);

    QVector<int> flip(pointNames.size());
    bool anyPair = false;
    for (int i = 0; i < pointNames.size(); ++i) {
        flip[i] = i;
        const QString mirrored = mirroredPointName(pointNames.at(i)).toLower();
        const auto it = byName.constFind(mirrored);
        if (!mirrored.isEmpty() && it != byName.constEnd() && it.value() != i) {
            flip[i] = it.value();
            anyPair = true;
        }
    }
    // The pairing must be symmetric, or flipping twice would scramble points.
    for (int i = 0; i < flip.size(); ++i) {
        if (flip.at(flip.at(i)) != i)
            return {};
    }
    return anyPair ? flip : QVector<int>();
}

QStringList YoloFormat::filesReplacedByExport(const Project &project,
                                              const ExportOptions &options) const
{
    QStringList result;
    const QDir root(options.outputDir);
    if (options.outputDir.isEmpty() || !root.exists())
        return result;

    // The project's own images may live under the output folder; those are
    // never touched.
    QSet<QString> sourceFiles;
    for (int i = 0; i < project.frameCount(); ++i) {
        const QString path = project.framePath(i);
        if (!path.isEmpty())
            sourceFiles.insert(QFileInfo(path).absoluteFilePath().toLower());
    }

    const QDir labelsRoot(root.absoluteFilePath(QStringLiteral("labels")));
    for (const QFileInfo &cache : labelsRoot.entryInfoList({QStringLiteral("*.cache")}, QDir::Files))
        result.append(cache.absoluteFilePath());

    for (const QString &split : exportSplitNames()) {
        const QDir labels(labelsRoot.absoluteFilePath(split));
        for (const QFileInfo &file : labels.entryInfoList({QStringLiteral("*.txt")}, QDir::Files))
            result.append(file.absoluteFilePath());

        if (!options.copyImages)
            continue;   // the user put these images there; leave them be
        const QDir images(root.absoluteFilePath(QStringLiteral("images/") + split));
        for (const QFileInfo &file :
             images.entryInfoList(ImageFolderSource::supportedNameFilters(), QDir::Files)) {
            if (!sourceFiles.contains(file.absoluteFilePath().toLower()))
                result.append(file.absoluteFilePath());
        }
    }
    return result;
}

IoReport YoloFormat::exportDataset(const Project &project, const ExportOptions &options) const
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

    const LabelSchema &schema = project.labelSchema();
    if (schema.classes().isEmpty()) {
        report.fail(QStringLiteral("The project has no label classes to export."));
        return report;
    }

    if (!options.copyImages && project.isVideoSource()) {
        report.fail(QStringLiteral("A video source has no image files to point at. "
                                   "Enable \"copy images\" to export frames."));
        return report;
    }

    QDir outputRoot(options.outputDir);
    if (!outputRoot.mkpath(QStringLiteral("."))) {
        report.fail(QStringLiteral("Could not create output directory: ") + options.outputDir);
        return report;
    }

    // Pose datasets declare one kpt_shape for every class, so settle on K up
    // front by looking at the skeletons that are actually going to be written.
    int keypointCount = 0;
    if (options.task == DatasetTask::Keypoints) {
        QSet<int> distinctCounts;
        for (int frameIndex : frameIndices) {
            for (const AnnoShape &shape : project.resolvedShapes(frameIndex)) {
                if (shape.type() != ShapeType::Skeleton)
                    continue;
                const int count = schema.templateForClass(shape.labelId()).pointCount();
                distinctCounts.insert(count);
                keypointCount = qMax(keypointCount, count);
            }
        }

        if (keypointCount == 0) {
            report.fail(QStringLiteral("Pose export needs skeleton shapes, and none were found."));
            return report;
        }
        if (distinctCounts.size() > 1) {
            report.warn(QStringLiteral("Classes use keypoint templates of different lengths; "
                                       "kpt_shape is [%1, 3] and shorter skeletons are padded "
                                       "with unlabeled points.").arg(keypointCount));
        }
    }

    // One template shared by every skeleton class gives a flip_idx; mixed
    // templates cannot share one, and Ultralytics then disables flipping.
    QVector<int> flipIdx;
    if (options.task == DatasetTask::Keypoints) {
        QSet<QString> templateIds;
        KeypointTemplate shared;
        for (const LabelClass &label : schema.classes()) {
            if (!label.allows(ShapeType::Skeleton))
                continue;
            const KeypointTemplate tmpl = schema.templateForClass(label.id);
            templateIds.insert(tmpl.id);
            shared = tmpl;
        }
        if (templateIds.size() == 1 && shared.pointCount() == keypointCount)
            flipIdx = flipIndices(shared.pointNames);
        if (flipIdx.isEmpty()) {
            report.warn(QStringLiteral("No left/right point pairs were found in the keypoint "
                                       "names, so data.yaml has no flip_idx and Ultralytics "
                                       "will train without horizontal flips."));
        }
    }

    if (options.replacePreviousExport) {
        int removed = 0;
        QStringList failed;
        for (const QString &path : filesReplacedByExport(project, options)) {
            if (QFile::remove(path))
                ++removed;
            else
                failed.append(QFileInfo(path).fileName());
        }
        if (removed > 0) {
            report.warn(QStringLiteral("Removed %1 file(s) left by an earlier export.")
                            .arg(removed));
        }
        if (!failed.isEmpty()) {
            report.warn(QStringLiteral("Could not remove %1 old file(s), e.g. %2; they will "
                                       "be mixed into this dataset.")
                            .arg(failed.size())
                            .arg(failed.first()));
        }
    } else {
        const int leftovers = filesReplacedByExport(project, options).size();
        if (leftovers > 0) {
            report.warn(QStringLiteral("The output folder already holds %1 label/image file(s) "
                                       "from an earlier export, which Ultralytics will train on "
                                       "too.")
                            .arg(leftovers));
        }
    }

    const QVector<FrameExporter::Split> splits =
        FrameExporter::assignSplits(project, frameIndices, options);
    FrameExporter::NameAllocator names;
    QSet<QString> createdDirs;
    const auto ensureDir = [&](const QString &relative) -> bool {
        if (createdDirs.contains(relative))
            return true;
        if (!outputRoot.mkpath(relative)) {
            report.fail(QStringLiteral("Could not create directory: ") + relative);
            return false;
        }
        createdDirs.insert(relative);
        return true;
    };

    QMap<FrameExporter::Split, int> splitCounts;
    int sameNameSkipped = 0;
    int keypointsOutside = 0;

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

        const double width = imageSize.width();
        const double height = imageSize.height();
        const FrameExporter::Split splitKind = splits.at(ordinal);
        const QString splitDir = FrameExporter::splitName(splitKind);

        QStringList rows;
        // The resolved view, so interpolated track frames get labels too.
        for (const AnnoShape &shape : project.resolvedShapes(frameIndex)) {
            const int classIndex = schema.exportIndex(shape.labelId());
            if (classIndex < 0) {
                report.warn(QStringLiteral("Shape with no label skipped on frame %1.").arg(frameIndex));
                ++report.skipped;
                continue;
            }

            if (options.task == DatasetTask::Detection) {
                // A polyline has a usable bounding box; a lone point does not and
                // belongs in the pose task rather than a zero-area row.
                if (shape.type() == ShapeType::Keypoint) {
                    report.warn(QStringLiteral("Keypoint shapes have no extent and were skipped for "
                                               "detect export; export the Keypoints task to keep them."));
                    ++report.skipped;
                    continue;
                }

                const QRectF box = IoGeometry::clampRectToImage(shape.boundingRect(), imageSize);
                if (!IoGeometry::isExportableRect(box)) {
                    ++report.skipped;
                    continue;
                }
                if (shape.isRotated()) {
                    report.warn(QStringLiteral("Rotated boxes were written as their axis-aligned "
                                               "bounds. Export the \"Oriented detection\" task to "
                                               "keep the angle."));
                }

                rows.append(QStringLiteral("%1 %2 %3 %4 %5")
                                .arg(classIndex)
                                .arg(IoGeometry::formatNormalized(IoGeometry::clamp01(box.center().x() / width)))
                                .arg(IoGeometry::formatNormalized(IoGeometry::clamp01(box.center().y() / height)))
                                .arg(IoGeometry::formatNormalized(IoGeometry::clamp01(box.width() / width)))
                                .arg(IoGeometry::formatNormalized(IoGeometry::clamp01(box.height() / height))));
                ++report.shapes;

            } else if (options.task == DatasetTask::OrientedDetection) {
                if (shape.type() != ShapeType::Rect) {
                    report.warn(QStringLiteral("%1 shapes were skipped for OBB export; only "
                                               "boxes carry an angle.")
                                    .arg(shapeTypeToString(shape.type())));
                    ++report.skipped;
                    continue;
                }

                if (!IoGeometry::isExportableRect(shape.rect())) {
                    ++report.skipped;
                    continue;
                }

                // Four corners, clockwise from the box's own top-left. Clamped
                // individually: a rotated box can poke past an edge at one corner
                // while the others stay inside.
                const QVector<QPointF> corners =
                    IoGeometry::clampPointsToImage(shape.rotatedRectCorners(), imageSize);
                if (corners.size() != 4) {
                    ++report.skipped;
                    continue;
                }

                QStringList parts{QString::number(classIndex)};
                for (const QPointF &p : corners)
                    parts.append(normalizedPair(p.x() / width, p.y() / height));
                rows.append(parts.join(' '));
                ++report.shapes;

            } else if (options.task == DatasetTask::Segmentation) {
                QVector<QPointF> ring;
                if (shape.type() == ShapeType::Polygon)
                    ring = IoGeometry::clampPointsToImage(shape.points(), imageSize);
                else if (shape.type() == ShapeType::Rect)
                    ring = IoGeometry::clampPointsToImage(shape.rotatedRectCorners(), imageSize);
                else if (shape.type() == ShapeType::Polyline) {
                    // Closed into a ring, because a YOLO segment row is a polygon.
                    // Unlike COCO there is no attribute channel to record the
                    // original kind in, so this direction is one-way.
                    ring = IoGeometry::clampPointsToImage(shape.points(), imageSize);
                    report.warn(QStringLiteral("Polyline shapes were closed into segment polygons; "
                                               "YOLO has no open-path geometry and cannot restore them "
                                               "on re-import."));
                } else {
                    report.warn(QStringLiteral("%1 shapes were skipped for segment export.")
                                    .arg(shapeTypeToString(shape.type())));
                    ++report.skipped;
                    continue;
                }

                if (ring.size() < 3) {
                    ++report.skipped;
                    continue;
                }

                QStringList parts{QString::number(classIndex)};
                for (const QPointF &p : ring)
                    parts.append(normalizedPair(p.x() / width, p.y() / height));
                rows.append(parts.join(' '));
                ++report.shapes;

            } else if (options.task == DatasetTask::Keypoints) {
                // A Keypoint is a one-point skeleton; the slot loop below pads to
                // the dataset-wide kpt_shape and already handles short shapes.
                if (shape.type() != ShapeType::Skeleton && shape.type() != ShapeType::Keypoint) {
                    report.warn(QStringLiteral("%1 shapes were skipped for pose export.")
                                    .arg(shapeTypeToString(shape.type())));
                    ++report.skipped;
                    continue;
                }

                const QRectF box = IoGeometry::clampRectToImage(shape.boundingRect(), imageSize);
                if (!IoGeometry::isExportableRect(box)) {
                    // A pose row is an instance box plus its points, so a shape
                    // with no extent has nothing to anchor. COCO keypoints can
                    // hold one; YOLO pose structurally cannot.
                    if (shape.type() == ShapeType::Keypoint) {
                        report.warn(QStringLiteral("Keypoint shapes have no instance box and were "
                                                   "skipped for pose export; export COCO Keypoints "
                                                   "to keep them."));
                    } else {
                        report.warn(QStringLiteral("Degenerate box skipped for pose export on frame %1.")
                                        .arg(frameIndex));
                    }
                    ++report.skipped;
                    continue;
                }

                QStringList parts{QString::number(classIndex)};
                parts.append(IoGeometry::formatNormalized(IoGeometry::clamp01(box.center().x() / width)));
                parts.append(IoGeometry::formatNormalized(IoGeometry::clamp01(box.center().y() / height)));
                parts.append(IoGeometry::formatNormalized(IoGeometry::clamp01(box.width() / width)));
                parts.append(IoGeometry::formatNormalized(IoGeometry::clamp01(box.height() / height)));

                const QVector<QPointF> points = shape.points();
                for (int i = 0; i < keypointCount; ++i) {
                    const PointVisibility visibility =
                        i < points.size() ? shape.visibilityAt(i) : PointVisibility::NotLabeled;

                    if (i >= points.size() || visibility == PointVisibility::NotLabeled) {
                        parts.append(QStringLiteral("0 0 0"));
                        continue;
                    }
                    const QPointF p = points.at(i);
                    // Off the image: clamping it to the edge and keeping its
                    // visibility would teach a position the point is not at.
                    if (p.x() < -1.0 || p.y() < -1.0 || p.x() > width + 1.0 || p.y() > height + 1.0) {
                        parts.append(QStringLiteral("0 0 0"));
                        ++keypointsOutside;
                        continue;
                    }
                    parts.append(normalizedPair(p.x() / width, p.y() / height));
                    parts.append(QString::number(static_cast<int>(visibility)));
                }
                rows.append(parts.join(' '));
                ++report.shapes;
            }
        }

        if (rows.isEmpty() && !options.includesEmptyFrames())
            continue;

        const QString imagesRelative = QStringLiteral("images/") + splitDir;
        const QString labelsRelative = QStringLiteral("labels/") + splitDir;
        if (!ensureDir(imagesRelative) || !ensureDir(labelsRelative))
            return report;

        const QString sourceName = FrameExporter::imageFileName(project, frameIndex);
        // a.jpg and a.png would both write labels/a.txt; the second gets a_1.
        const QString fileName = names.claim(splitDir, sourceName);
        if (fileName != sourceName && !options.copyImages) {
            // Without copying, the image keeps its name and the label must too.
            ++sameNameSkipped;
            ++report.skipped;
            continue;
        }
        if (options.copyImages) {
            const QString destPath =
                outputRoot.absoluteFilePath(imagesRelative + QLatin1Char('/') + fileName);
            QString copyError;
            if (!FrameExporter::writeFrameImage(project, frameIndex, destPath, &copyError)) {
                report.warn(copyError);
                ++report.skipped;
                continue;
            }
        }

        const QString labelPath = outputRoot.absoluteFilePath(
            labelsRelative + QLatin1Char('/') + QFileInfo(fileName).completeBaseName()
            + QStringLiteral(".txt"));

        QSaveFile labelFile(labelPath);
        if (!labelFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
            report.fail(QStringLiteral("Could not write ") + labelPath);
            return report;
        }
        {
            QTextStream out(&labelFile);
            for (const QString &row : rows)
                out << row << '\n';
            // The stream buffers, so its own status is the only thing that
            // reports a write failure before commit() is asked to rename.
            out.flush();
            if (out.status() != QTextStream::Ok) {
                report.fail(QStringLiteral("Could not write all of ") + labelPath);
                labelFile.cancelWriting();
                return report;
            }
        }
        if (!labelFile.commit()) {
            report.fail(QStringLiteral("Could not finish writing ") + labelPath
                        + QStringLiteral(": ") + labelFile.errorString());
            return report;
        }

        ++report.frames;
        ++splitCounts[splitKind];
    }

    if (names.renamedCount() > 0) {
        report.warn(QStringLiteral("%1 image(s) shared a file name stem with another frame and "
                                   "were exported with a _N suffix.")
                        .arg(names.renamedCount()));
    }
    if (sameNameSkipped > 0) {
        report.warn(QStringLiteral("%1 frame(s) were skipped: their file name stem is taken by "
                                   "another frame (a.jpg / a.png share a.txt). Enable \"copy "
                                   "images\" to export them renamed.")
                        .arg(sameNameSkipped));
    }
    if (keypointsOutside > 0) {
        report.warn(QStringLiteral("%1 keypoint(s) lay outside their image and were written as "
                                   "not labeled.")
                        .arg(keypointsOutside));
    }

    if (report.frames == 0) {
        report.fail(QStringLiteral("Nothing was written — every frame was skipped."));
        return report;
    }

    // --- data.yaml -----------------------------------------------------------
    QStringList yaml;
    yaml << QStringLiteral("# Generated by PicAnnotate (%1)").arg(datasetTaskToString(options.task));
    yaml << QStringLiteral("path: %1").arg(quoteYaml(QDir::toNativeSeparators(outputRoot.absolutePath())));
    yaml << QStringLiteral("train: images/train");

    const int trainCount = splitCounts.value(FrameExporter::Split::Train);
    const int valCount = splitCounts.value(FrameExporter::Split::Val);
    const int testCount = splitCounts.value(FrameExporter::Split::Test);
    if (valCount > 0) {
        yaml << QStringLiteral("val: images/val");
    } else {
        // Ultralytics requires a val key; pointing it at train is the usual
        // stand-in, but the user should know it is not a real holdout.
        yaml << QStringLiteral("val: images/train");
        report.warn(QStringLiteral("No validation split was produced, so data.yaml points "
                                   "\"val\" at the training images."));
    }

    if (testCount > 0)
        yaml << QStringLiteral("test: images/test");

    // Indices are each class's stable export index, so a removed class leaves a
    // placeholder rather than shifting every later class down by one.
    const QStringList classNames = schema.exportClassNames();
    yaml << QStringLiteral("nc: %1").arg(classNames.size());
    if (options.task == DatasetTask::Keypoints) {
        yaml << QStringLiteral("kpt_shape: [%1, 3]").arg(keypointCount);
        if (!flipIdx.isEmpty()) {
            QStringList values;
            for (int index : std::as_const(flipIdx))
                values.append(QString::number(index));
            yaml << QStringLiteral("flip_idx: [%1]").arg(values.join(QStringLiteral(", ")));
        }
    }

    yaml << QStringLiteral("names:");
    for (int i = 0; i < classNames.size(); ++i)
        yaml << QStringLiteral("  %1: %2").arg(i).arg(quoteYaml(classNames.at(i)));
    const int placeholders = int(classNames.size() - schema.classes().size());
    if (placeholders > 0) {
        report.warn(QStringLiteral("%1 class id(s) belong to removed classes and are listed as "
                                   "unused_N, so the ids of earlier exports keep their meaning.")
                        .arg(placeholders));
    }

    const QString yamlPath = outputRoot.absoluteFilePath(QStringLiteral("data.yaml"));
    QSaveFile yamlFile(yamlPath);
    if (!yamlFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
        report.fail(QStringLiteral("Could not write ") + yamlPath);
        return report;
    }
    {
        QTextStream yamlStream(&yamlFile);
        for (const QString &line : yaml)
            yamlStream << line << '\n';
        yamlStream.flush();
        if (yamlStream.status() != QTextStream::Ok) {
            report.fail(QStringLiteral("Could not write all of ") + yamlPath);
            yamlFile.cancelWriting();
            return report;
        }
    }
    if (!yamlFile.commit()) {
        report.fail(QStringLiteral("Could not finish writing ") + yamlPath
                    + QStringLiteral(": ") + yamlFile.errorString());
        return report;
    }

    report.outputs << QStringLiteral("data.yaml")
                   << QStringLiteral("labels/train (%1 files)").arg(trainCount);
    if (valCount > 0)
        report.outputs << QStringLiteral("labels/val (%1 files)").arg(valCount);
    if (testCount > 0)
        report.outputs << QStringLiteral("labels/test (%1 files)").arg(testCount);
    if (options.copyImages)
        report.outputs << QStringLiteral("images/");
    else
        report.warn(QStringLiteral("Images were not copied; place them under images/ yourself "
                                   "before training."));

    report.ok = true;
    return report;
}

IoReport YoloFormat::importDataset(const ImportOptions &options, ImportedDataset *out) const
{
    IoReport report;
    if (!out) {
        report.fail(QStringLiteral("Internal error: no destination for imported data."));
        return report;
    }

    const QString yamlPath = locateDataYaml(options.path);
    if (yamlPath.isEmpty()) {
        report.fail(QStringLiteral("No data.yaml found in %1. Select the dataset root or its "
                                   "data.yaml directly.").arg(options.path));
        return report;
    }

    DataYaml yaml;
    QString yamlError;
    if (!parseDataYaml(yamlPath, &yaml, &yamlError)) {
        report.fail(yamlError);
        return report;
    }

    // The dataset root is data.yaml's own directory; a `path:` key is usually an
    // absolute path from whichever machine exported it and is often stale.
    const QDir root = QFileInfo(yamlPath).absoluteDir();

    QVector<int> classIdByIndex;
    classIdByIndex.reserve(yaml.names.size());
    QString templateId;
    if (yaml.keypointCount > 0) {
        QStringList pointNames;
        pointNames.reserve(yaml.keypointCount);
        // COCO-17 is by far the most common pose layout, so borrow its names and
        // edges when the count matches; otherwise fall back to positional names.
        const KeypointTemplate coco = KeypointTemplate::coco17();
        if (yaml.keypointCount == coco.pointCount()) {
            pointNames = coco.pointNames;
        } else {
            for (int i = 0; i < yaml.keypointCount; ++i)
                pointNames.append(QStringLiteral("point_%1").arg(i));
        }

        templateId = QStringLiteral("yolo_pose_%1").arg(yaml.keypointCount);
        out->schema.addKeypointTemplate(
            KeypointTemplate::fromNames(templateId, QStringLiteral("YOLO pose (%1)").arg(yaml.keypointCount),
                                        pointNames, yaml.keypointCount == coco.pointCount()
                                                        ? coco.edges
                                                        : QVector<QPair<int, int>>()));
    }

    for (const QString &name : yaml.names) {
        ShapeTypeFlags allowed = RectShapeFlag | PolygonShapeFlag;
        if (yaml.keypointCount > 0)
            allowed |= SkeletonShapeFlag;
        classIdByIndex.append(out->schema.ensureClass(name, allowed, templateId));
    }

    // --- collect label files -------------------------------------------------
    QStringList labelFiles;
    const QString labelsRoot = root.absoluteFilePath(QStringLiteral("labels"));
    if (QFileInfo(labelsRoot).isDir()) {
        QDirIterator it(labelsRoot, {QStringLiteral("*.txt")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext())
            labelFiles.append(it.next());
    } else {
        QDirIterator it(root.absolutePath(), {QStringLiteral("*.txt")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString candidate = it.next();
            if (QFileInfo(candidate).fileName().compare(QStringLiteral("classes.txt"),
                                                        Qt::CaseInsensitive) != 0) {
                labelFiles.append(candidate);
            }
        }
    }

    if (labelFiles.isEmpty()) {
        report.fail(QStringLiteral("No .txt label files found under ") + root.absolutePath());
        return report;
    }
    std::sort(labelFiles.begin(), labelFiles.end());

    QHash<QString, int> directoryVotes;
    int boxPolygons = 0;
    struct PendingFrame
    {
        QString imagePath;
        FrameAnnotations annotations;
    };
    QList<PendingFrame> pending;

    for (const QString &labelPath : labelFiles) {
        const QString imagePath = findImageForLabel(labelPath, root);
        if (imagePath.isEmpty()) {
            report.warn(QStringLiteral("No image found for %1.")
                            .arg(root.relativeFilePath(labelPath)));
            ++report.skipped;
            continue;
        }

        const QSize imageSize = FileIO::imageSize(imagePath);
        if (!imageSize.isValid() || imageSize.isEmpty()) {
            report.warn(QStringLiteral("Could not read the size of %1.")
                            .arg(QFileInfo(imagePath).fileName()));
            ++report.skipped;
            continue;
        }

        QFile file(labelPath);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            report.warn(QStringLiteral("Could not read ") + labelPath);
            ++report.skipped;
            continue;
        }

        PendingFrame frame;
        frame.imagePath = imagePath;
        frame.annotations.setImageSize(imageSize);

        QTextStream stream(&file);
        int lineNumber = 0;
        while (!stream.atEnd()) {
            ++lineNumber;
            const QString line = stream.readLine().trimmed();
            if (line.isEmpty())
                continue;

            const QStringList tokens = line.split(QRegularExpression(QStringLiteral("\\s+")),
                                                  Qt::SkipEmptyParts);
            if (tokens.size() < 5) {
                report.warn(QStringLiteral("%1:%2 has too few values.")
                                .arg(QFileInfo(labelPath).fileName()).arg(lineNumber));
                ++report.skipped;
                continue;
            }

            bool classOk = false;
            const int classIndex = tokens.first().toInt(&classOk);
            if (!classOk || classIndex < 0 || classIndex >= classIdByIndex.size()) {
                report.warn(QStringLiteral("%1:%2 references class index %3, which data.yaml "
                                           "does not define.")
                                .arg(QFileInfo(labelPath).fileName())
                                .arg(lineNumber)
                                .arg(tokens.first()));
                ++report.skipped;
                continue;
            }
            const int labelId = classIdByIndex.at(classIndex);

            QVector<double> values;
            values.reserve(tokens.size() - 1);
            bool numbersOk = true;
            for (int i = 1; i < tokens.size(); ++i) {
                bool ok = false;
                values.append(tokens.at(i).toDouble(&ok));
                numbersOk = numbersOk && ok;
            }
            if (!numbersOk) {
                report.warn(QStringLiteral("%1:%2 contains non-numeric values.")
                                .arg(QFileInfo(labelPath).fileName()).arg(lineNumber));
                ++report.skipped;
                continue;
            }

            const int count = values.size();
            const bool poseShape = yaml.keypointCount > 0
                && count == 4 + yaml.keypointCount * yaml.keypointDims;

            if (poseShape) {
                QVector<QPointF> points;
                QVector<int> flags;
                for (int i = 0; i < yaml.keypointCount; ++i) {
                    const int base = 4 + i * yaml.keypointDims;
                    const double x = values.at(base) * imageSize.width();
                    const double y = values.at(base + 1) * imageSize.height();
                    const int visibility = yaml.keypointDims >= 3
                        ? static_cast<int>(values.at(base + 2))
                        : static_cast<int>(PointVisibility::Visible);
                    points.append(QPointF(x, y));
                    flags.append(visibility);
                }
                frame.annotations.addShape(AnnoShape::makeSkeleton(points, labelId, flags));
                ++report.shapes;

            } else if (count == 4) {
                const double cx = values.at(0) * imageSize.width();
                const double cy = values.at(1) * imageSize.height();
                const double w = values.at(2) * imageSize.width();
                const double h = values.at(3) * imageSize.height();
                const QRectF rect(cx - w / 2.0, cy - h / 2.0, w, h);
                frame.annotations.addShape(
                    AnnoShape::makeRect(IoGeometry::clampRectToImage(rect, imageSize), labelId));
                ++report.shapes;

            } else if (count >= 6 && count % 2 == 0) {
                const QVector<QPointF> points = IoGeometry::denormalizePoints(values, imageSize);
                if (points.size() < 3) {
                    ++report.skipped;
                    continue;
                }
                const QVector<QPointF> clamped = IoGeometry::clampPointsToImage(points, imageSize);
                // A box written as its four corners, in any order, is a box.
                if (const std::optional<QRectF> box = AnnoShape::rectFromCorners(clamped)) {
                    frame.annotations.addShape(AnnoShape::makeRect(*box, labelId));
                    ++boxPolygons;
                } else {
                    frame.annotations.addShape(AnnoShape::makePolygon(clamped, labelId));
                }
                ++report.shapes;

            } else {
                report.warn(QStringLiteral("%1:%2 has %3 values, which matches no YOLO row "
                                           "shape for this dataset.")
                                .arg(QFileInfo(labelPath).fileName()).arg(lineNumber).arg(count));
                ++report.skipped;
                continue;
            }
        }

        directoryVotes[QFileInfo(imagePath).absolutePath()] += 1;
        pending.append(frame);
    }

    if (pending.isEmpty()) {
        report.fail(QStringLiteral("No label file could be paired with an image."));
        return report;
    }

    // A project has one image folder, so pick the split that contributed most
    // and tell the user what was left behind.
    QString chosenDirectory;
    int bestVotes = 0;
    for (auto it = directoryVotes.constBegin(); it != directoryVotes.constEnd(); ++it) {
        if (it.value() > bestVotes) {
            bestVotes = it.value();
            chosenDirectory = it.key();
        }
    }
    if (boxPolygons > 0) {
        report.warn(QStringLiteral("%1 polygon row(s) were just a box's four corners and were "
                                   "imported as boxes.")
                        .arg(boxPolygons));
    }
    if (directoryVotes.size() > 1) {
        report.warn(QStringLiteral("Images span %1 directories (train/val). Importing the largest "
                                   "group (%2 images) from %3.")
                        .arg(directoryVotes.size()).arg(bestVotes).arg(chosenDirectory));
    }

    out->imageDirectory = chosenDirectory;
    for (const PendingFrame &frame : pending) {
        if (QFileInfo(frame.imagePath).absolutePath() != chosenDirectory)
            continue;

        const QString baseName = QFileInfo(frame.imagePath).fileName();
        out->byFileName.insert(baseName, frame.annotations);
        out->imageFileNames.append(baseName);
    }

    report.frames = out->byFileName.size();
    if (report.frames == 0) {
        report.fail(QStringLiteral("No frames survived import."));
        return report;
    }

    report.ok = true;
    return report;
}
