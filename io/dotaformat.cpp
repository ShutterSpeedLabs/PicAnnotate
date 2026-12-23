#include "dotaformat.h"

#include "datasetassembler.h"
#include "exportloop.h"
#include "frameexporter.h"
#include "iogeometry.h"

#include "../core/imagefoldersource.h"
#include "../core/project.h"

#include <QDir>
#include <QFile>

#include <opencv2/imgproc.hpp>

namespace {

struct Line
{
    QVector<QPointF> corners;
    QString name;
    bool difficult = false;
};

// The first version of DOTA begins its files with where the image is from.
bool isHeader(const QByteArray &line)
{
    return line.startsWith("imagesource") || line.startsWith("gsd");
}

bool readLine(const QByteArray &text, Line *line)
{
    const QList<QByteArray> parts = text.simplified().split(' ');
    if (parts.size() < 9 || parts.size() > 10)
        return false;
    line->corners.clear();
    double values[8];
    for (int i = 0; i < 8; ++i) {
        bool ok = false;
        values[i] = parts.at(i).toDouble(&ok);
        if (!ok)
            return false;
    }
    for (int i = 0; i < 8; i += 2)
        line->corners.append(QPointF(values[i], values[i + 1]));
    line->name = QString::fromUtf8(parts.at(8));
    // YOLO's turned boxes are nine numbers, the class first.
    bool isNumber = false;
    line->name.toDouble(&isNumber);
    line->difficult = parts.size() == 10 && parts.at(9).toInt() > 0;
    return !isNumber && !line->name.isEmpty();
}

// The four corners as a box with an angle. Corners set by hand are not quite square:
// then it is the smallest box around them.
AnnoShape turnedBox(const QVector<QPointF> &corners, int labelId)
{
    // The first side says which way it points: a box turned by 90 degrees is not another
    // box that stands upright.
    const QPointF top = corners.at(1) - corners.at(0);
    if (top.x() > 0.0 && std::abs(top.y()) < 0.1) {
        if (const std::optional<QRectF> upright = AnnoShape::rectFromCorners(corners, 0.05))
            return AnnoShape::makeRect(*upright, labelId);
    }
    std::vector<cv::Point2f> points;
    for (const QPointF &p : corners)
        points.emplace_back(float(p.x()), float(p.y()));
    const cv::RotatedRect box = cv::minAreaRect(points);
    double width = box.size.width, height = box.size.height, angle = box.angle;
    // The way round that the corners were set in.
    const double wanted = qRadiansToDegrees(std::atan2(top.y(), top.x()));
    double turn = std::remainder(angle - wanted, 180.0);
    if (std::abs(turn) > 45.0) {
        std::swap(width, height);
        angle += 90.0;
    }
    angle = std::remainder(angle, 360.0);
    if (std::abs(std::remainder(angle - wanted, 360.0)) > 90.0)
        angle = std::remainder(angle + 180.0, 360.0);
    AnnoShape shape = AnnoShape::makeRect(QRectF(box.center.x - width / 2.0, box.center.y - height / 2.0, width, height), labelId);
    shape.setRotation(angle);
    return shape;
}

QString folderFor(const ExportOptions &options, DatasetPart part, const char *folder)
{
    return options.hasSplits() ? FrameExporter::splitName(part) + QLatin1Char('/') + QLatin1String(folder) : QLatin1String(folder);
}

} // namespace

QVector<DatasetSource> DotaFormat::detect(const FolderScan &scan) const
{
    const QVector<FolderScan::LabelSet> sets =
        scan.labelSets(QStringLiteral("txt"), [&scan](const QString &file) -> std::optional<bool> {
            if (scan.findImages(DatasetPath::stemOf(file), file).isEmpty())
                return std::nullopt;
            for (const QByteArray &text : scan.head(file).split('\n')) {
                if (text.trimmed().isEmpty() || isHeader(text))
                    continue;
                Line line;
                return readLine(text, &line);
            }
            return std::nullopt;   // an image without objects
        });
    QVector<DatasetSource> found;
    for (const FolderScan::LabelSet &set : sets) {
        DatasetSource source;
        source.formatId = id();
        source.name = set.name;
        source.files = set.folders;
        source.labelFileCount = set.files;
        source.confidence = 86;
        found.append(source);
    }
    return found;
}

IoReport DotaFormat::importDataset(const ImportOptions &given, ImportedDataset *out) const
{
    IoReport report;
    const std::optional<ImportOptions> options = DatasetReading::withDetectedSource(given, *this, &report);
    if (!options)
        return report;
    const auto files = DatasetReading::readAll(*options, options->source.files, QStringLiteral("txt"), &report);
    if (!files)
        return report;
    DatasetAssembler assembler(*options, out, &report);
    assembler.alsoTakeUnlabelledImages();
    int broken = 0;
    for (const DatasetReading::LabelFile &file : *files) {
        const QString stem = DatasetPath::stemOf(file.name);
        if (!file.read || options->scan->findImages(stem, file.place()).isEmpty())
            continue;   // a readme, or a list of images
        DatasetAssembler::Image &image = assembler.add(stem, file.place());
        for (const QByteArray &text : file.text.split('\n')) {
            if (text.trimmed().isEmpty() || isHeader(text))
                continue;
            Line line;
            if (!readLine(text, &line)) {
                ++broken;
                continue;
            }
            AnnoShape shape = turnedBox(line.corners, out->schema.ensureClass(line.name));
            if (shape.rect().width() <= 0.0 || shape.rect().height() <= 0.0) {
                ++broken;
                continue;
            }
            if (line.difficult)
                shape.setAttribute(QStringLiteral("difficult"), 1);
            image.content.addShape(shape);
        }
    }
    if (!assembler.finish())
        return report;
    if (broken > 0)
        report.warn(QStringLiteral("%1 line(s) could not be read.").arg(broken));
    return report;
}

QStringList DotaFormat::filesReplacedByExport(const Project &project, const ExportOptions &options) const
{
    QStringList files;
    for (const char *part : {"", "train/", "val/", "test/"}) {
        files += ExportLoop::leftovers(project, options.outputDir, {QLatin1String(part) + QStringLiteral("labelTxt")},
                                       {QStringLiteral("*.txt")});
        if (options.copyImages) {
            files += ExportLoop::leftovers(project, options.outputDir, {QLatin1String(part) + QStringLiteral("images")},
                                           ImageFolderSource::supportedNameFilters());
        }
    }
    return files;
}

IoReport DotaFormat::exportDataset(const Project &project, const ExportOptions &options) const
{
    IoReport report;
    if (!ExportLoop::ready(project, options, &report))
        return report;
    const QList<int> frames = FrameExporter::framesToExport(project, options);
    if (frames.isEmpty()) {
        report.fail(QStringLiteral("Nothing to export: no annotated frames."));
        return report;
    }
    if (options.replacePreviousExport) {
        for (const QString &path : filesReplacedByExport(project, options))
            QFile::remove(path);
    }
    const QDir root(options.outputDir);
    int around = 0, points = 0;
    QSet<QString> renamed;
    const auto write = [&](const ExportLoop::Frame &frame) {
        QByteArray rows;
        for (const AnnoShape &shape : frame.shapes) {
            const LabelClass *label = project.labelSchema().findClass(shape.labelId());
            if (!label)
                continue;
            QVector<QPointF> corners;
            if (shape.type() == ShapeType::Rect) {
                corners = shape.rotatedRectCorners();
            } else if (shape.points().size() >= 3) {
                // The smallest turned box around an outline.
                std::vector<cv::Point2f> outline;
                for (const QPointF &p : shape.points())
                    outline.emplace_back(float(p.x()), float(p.y()));
                cv::Point2f around4[4];
                cv::minAreaRect(outline).points(around4);
                for (int i : {1, 2, 3, 0})   // clockwise from the top left, as far as there is one
                    corners.append(QPointF(around4[i].x, around4[i].y));
                ++around;
            } else {
                ++points;
                continue;
            }
            corners = IoGeometry::clampPointsToImage(corners, frame.size);
            if (IoGeometry::polygonArea(corners) < 1.0) {
                ++report.skipped;
                continue;
            }
            // Its lines are cut at the spaces.
            QString name = label->name.simplified();
            if (name.contains(QLatin1Char(' '))) {
                name.replace(QLatin1Char(' '), QLatin1Char('-'));
                renamed.insert(name);
            }
            QStringList parts;
            for (const QPointF &p : std::as_const(corners))
                parts << QString::number(p.x(), 'f', 1) << QString::number(p.y(), 'f', 1);
            const bool difficult = shape.attributes().value(QStringLiteral("difficult")).toInt() > 0
                                   || shape.attributes().value(QStringLiteral("difficult")).toBool();
            rows += (parts.join(QLatin1Char(' ')) + QLatin1Char(' ') + name).toUtf8() + (difficult ? " 1\n" : " 0\n");
            ++report.shapes;
        }
        return ExportLoop::writeFile(root.filePath(folderFor(options, frame.part, "labelTxt") + QLatin1Char('/') + frame.stem
                                                   + QStringLiteral(".txt")), rows, &report);
    };
    if (!ExportLoop::run(project, options, frames, &report,
                         [&](const ExportLoop::Frame &frame) { return folderFor(options, frame.part, "images"); }, write)) {
        return report;
    }
    report.outputs << QStringLiteral("labelTxt/ (%1 files)").arg(report.frames);
    if (options.copyImages)
        report.outputs << QStringLiteral("images/");
    if (around > 0)
        report.note(QStringLiteral("%1 outline(s) were written as the smallest turned box around them.").arg(around));
    if (points > 0)
        report.warn(QStringLiteral("%1 point(s) and line(s) were left out.").arg(points));
    if (!renamed.isEmpty()) {
        QStringList names(renamed.begin(), renamed.end());
        names.sort();
        report.note(QStringLiteral("DOTA has no spaces in names of classes: written as %1.").arg(names.join(QStringLiteral(", "))));
    }
    report.ok = true;
    return report;
}
