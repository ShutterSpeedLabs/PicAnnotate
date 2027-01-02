#include "vocformat.h"

#include "datasetassembler.h"
#include "exportloop.h"
#include "frameexporter.h"
#include "imageobjects.h"
#include "iogeometry.h"

#include "../core/imagefoldersource.h"
#include "../core/project.h"

#include <QDir>
#include <QFile>
#include <QSet>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <QtMath>

namespace {

struct VocObject
{
    QString name;
    QHash<QString, double> box;        // xmin, ymin, xmax, ymax, or cx, cy, w, h, angle
    QMap<int, QPointF> polygon;        // x1, y1, x2, y2 ...
    QVariantMap attributes;
};

struct VocFile
{
    QString filename;
    QSize size;
    int depth = 0;
    QVector<VocObject> objects;
    QString error;
};

VocObject readObject(QXmlStreamReader *xml)
{
    static const QSet<QString> kFlags{"difficult", "truncated", "occluded", "crowd"};
    VocObject object;
    while (xml->readNextStartElement()) {
        const QString tag = xml->name().toString();
        if (tag == QLatin1String("name")) {
            object.name = xml->readElementText().trimmed();
        } else if (tag == QLatin1String("bndbox") || tag == QLatin1String("robndbox")) {
            while (xml->readNextStartElement()) {
                const QString key = xml->name().toString();
                object.box.insert(key, xml->readElementText().toDouble());
            }
        } else if (tag == QLatin1String("polygon")) {
            while (xml->readNextStartElement()) {
                const QString key = xml->name().toString();
                const double value = xml->readElementText(QXmlStreamReader::SkipChildElements).toDouble();
                const int index = key.mid(1).toInt();
                if (key.startsWith(QLatin1Char('x')))
                    object.polygon[index].setX(value);
                else if (key.startsWith(QLatin1Char('y')))
                    object.polygon[index].setY(value);
            }
        } else if (kFlags.contains(tag)) {
            const QString value = xml->readElementText().trimmed();
            if (value == QLatin1String("1") || value.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0)
                object.attributes.insert(tag == QLatin1String("crowd")
                                             ? QLatin1String(ShapeAttribute::kCrowd) : tag, 1);
        } else {
            // Among them <part>, a head or a hand with a name and box of its own.
            xml->skipCurrentElement();
        }
    }
    return object;
}

VocFile readVoc(const QByteArray &text)
{
    VocFile voc;
    QXmlStreamReader xml(text);
    if (!xml.readNextStartElement() || xml.name() != QLatin1String("annotation")) {
        voc.error = QStringLiteral("is not a Pascal VOC file");
        return voc;
    }
    while (xml.readNextStartElement()) {
        const QString tag = xml.name().toString();
        if (tag == QLatin1String("filename")) {
            voc.filename = xml.readElementText().trimmed();
        } else if (tag == QLatin1String("size")) {
            while (xml.readNextStartElement()) {
                const QString key = xml.name().toString();
                const int value = int(xml.readElementText().toDouble());
                if (key == QLatin1String("width"))
                    voc.size.setWidth(value);
                else if (key == QLatin1String("height"))
                    voc.size.setHeight(value);
                else if (key == QLatin1String("depth"))
                    voc.depth = value;
            }
        } else if (tag == QLatin1String("object")) {
            voc.objects.append(readObject(&xml));
        } else {
            xml.skipCurrentElement();
        }
    }
    if (xml.hasError())
        voc.error = xml.errorString();
    if (voc.size.width() <= 0 || voc.size.height() <= 0)
        voc.size = QSize();
    return voc;
}

// ImageSets/Main/train.txt and the like: the images of each part, one per line.
// The files per class in the same folder ("cat_train.txt") say nothing new.
QHash<QString, DatasetPart> listedParts(const FolderScan &scan)
{
    QHash<QString, DatasetPart> parts;
    const QMap<QString, QStringList> texts = scan.files(QStringLiteral("txt"));
    for (auto it = texts.constBegin(); it != texts.constEnd(); ++it) {
        if (!it.key().contains(QLatin1String("ImageSets"), Qt::CaseInsensitive))
            continue;
        for (const QString &name : it.value()) {
            const QString stem = DatasetPath::stemOf(name);
            const std::optional<DatasetPart> part = DatasetPath::partOf(stem);
            if (!part || !DatasetPath::withoutPart(stem).isEmpty())
                continue;
            QFile file(scan.absolute(DatasetPath::join(it.key(), name)));
            if (!file.open(QIODevice::ReadOnly))
                continue;
            for (const QByteArray &line : file.readAll().split('\n')) {
                const QString image = QString::fromUtf8(line).simplified().section(QLatin1Char(' '), 0, 0);
                if (!image.isEmpty())
                    parts.insert(image.toLower(), *part);
            }
        }
    }
    return parts;
}

} // namespace

QVector<DatasetSource> VocFormat::detect(const FolderScan &scan) const
{
    const QVector<FolderScan::LabelSet> sets =
        scan.labelSets(QStringLiteral("xml"), [&scan](const QString &file) -> std::optional<bool> {
            const QByteArray head = scan.head(file);
            // The first LabelMe, on the web, wrote outlines under the same names.
            if (head.contains("<polygon>") && !head.contains("<bndbox"))
                return false;
            QXmlStreamReader xml(head);
            return xml.readNextStartElement() && xml.name() == QLatin1String("annotation");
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

IoReport VocFormat::importDataset(const ImportOptions &given, ImportedDataset *out) const
{
    IoReport report;
    const std::optional<ImportOptions> options = DatasetReading::withDetectedSource(given, *this, &report);
    if (!options)
        return report;
    const auto files = DatasetReading::readAll(*options, options->source.files, QStringLiteral("xml"), &report);
    if (!files)
        return report;

    const FolderScan &scan = *options->scan;
    const QHash<QString, DatasetPart> parts = listedParts(scan);
    DatasetAssembler assembler(*options, out, &report);
    assembler.alsoTakeUnlabelledImages();
    int unusable = 0;
    for (const DatasetReading::LabelFile &file : *files) {
        if (!file.read)
            continue;
        const VocFile voc = readVoc(file.text);
        if (!voc.error.isEmpty()) {
            report.warn(QStringLiteral("%1 %2.").arg(file.name, voc.error));
            ++report.skipped;
            continue;
        }
        // The image of x.xml is x.jpg. Its <filename> often still names what the
        // image was called before it was renamed.
        const QString stem = DatasetPath::stemOf(file.name);
        const bool byStem = DatasetPath::stemOf(voc.filename).compare(stem, Qt::CaseInsensitive) != 0
                            && !scan.findImages(stem, file.place()).isEmpty();
        DatasetAssembler::Image &image =
            assembler.add(byStem || voc.filename.isEmpty() ? stem : voc.filename, file.place());
        image.declaredSize = voc.size;
        image.channels = voc.depth;
        image.saysNothing = voc.objects.isEmpty();
        const auto part = parts.constFind(stem.toLower());
        if (part != parts.constEnd())
            image.part = part.value();

        for (const VocObject &object : voc.objects) {
            const int labelId = out->schema.ensureClass(object.name.isEmpty() ? QStringLiteral("object")
                                                                              : object.name);
            if (object.polygon.size() >= 3) {
                DatasetReading::addOutline(&image.content, object.polygon.values().toVector(), labelId,
                                           nullptr, object.attributes);
                continue;
            }
            AnnoShape shape;
            if (object.box.contains(QStringLiteral("cx"))) {
                // roLabelImg's rotated box, its angle in radians.
                const double w = object.box.value(QStringLiteral("w"));
                const double h = object.box.value(QStringLiteral("h"));
                shape = AnnoShape::makeRect(QRectF(object.box.value(QStringLiteral("cx")) - w / 2.0,
                                                   object.box.value(QStringLiteral("cy")) - h / 2.0, w, h),
                                            labelId);
                shape.setRotation(qRadiansToDegrees(object.box.value(QStringLiteral("angle"))));
            } else {
                shape = AnnoShape::makeRect(
                    QRectF(QPointF(object.box.value(QStringLiteral("xmin")), object.box.value(QStringLiteral("ymin"))),
                           QPointF(object.box.value(QStringLiteral("xmax")), object.box.value(QStringLiteral("ymax")))),
                    labelId);
            }
            if (shape.rect().width() <= 0.0 || shape.rect().height() <= 0.0) {
                ++unusable;
                continue;
            }
            if (!object.attributes.isEmpty())
                shape.setAttributes(object.attributes);
            image.content.addShape(shape);
        }
    }
    if (!assembler.finish())
        return report;
    if (unusable > 0)
        report.warn(QStringLiteral("%1 object(s) without a usable box were skipped.").arg(unusable));
    return report;
}

QStringList VocFormat::filesReplacedByExport(const Project &project, const ExportOptions &options) const
{
    QStringList files = ExportLoop::leftovers(project, options.outputDir, {QStringLiteral("Annotations")},
                                              {QStringLiteral("*.xml")});
    files += ExportLoop::leftovers(project, options.outputDir, {QStringLiteral("ImageSets/Main")},
                                   {QStringLiteral("*.txt")});
    if (options.copyImages) {
        files += ExportLoop::leftovers(project, options.outputDir, {QStringLiteral("JPEGImages")},
                                       ImageFolderSource::supportedNameFilters());
    }
    return files;
}

IoReport VocFormat::exportDataset(const Project &project, const ExportOptions &options) const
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
    QMap<DatasetPart, QByteArray> lists;
    int points = 0;
    int bounds = 0;
    const auto write = [&](const ExportLoop::Frame &frame) {
        QByteArray content;
        QXmlStreamWriter xml(&content);
        xml.setAutoFormatting(true);
        xml.writeStartElement(QStringLiteral("annotation"));
        xml.writeTextElement(QStringLiteral("folder"), QStringLiteral("JPEGImages"));
        xml.writeTextElement(QStringLiteral("filename"), frame.fileName);
        xml.writeStartElement(QStringLiteral("size"));
        xml.writeTextElement(QStringLiteral("width"), QString::number(frame.size.width()));
        xml.writeTextElement(QStringLiteral("height"), QString::number(frame.size.height()));
        xml.writeTextElement(QStringLiteral("depth"), QStringLiteral("3"));
        xml.writeEndElement();
        xml.writeTextElement(QStringLiteral("segmented"), QStringLiteral("0"));
        QSet<QString> groups;
        for (const AnnoShape &shape : frame.shapes) {
            const LabelClass *label = project.labelSchema().findClass(shape.labelId());
            if (!label)
                continue;
            if (shape.type() == ShapeType::Keypoint) {
                ++points;
                continue;
            }
            // Parts of one object are one box around them all.
            QRectF box = SkeletonBox::of(shape, frame.size);
            const QString group = shape.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString();
            if (!group.isEmpty()) {
                const QString key = QStringLiteral("%1/%2").arg(shape.labelId()).arg(group);
                if (groups.contains(key))
                    continue;
                groups.insert(key);
                for (const AnnoShape &other : frame.shapes) {
                    if (other.labelId() == shape.labelId()
                        && other.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString() == group)
                        box = box.united(SkeletonBox::of(other, frame.size));
                }
            }
            box = IoGeometry::clampRectToImage(box, frame.size);
            if (!IoGeometry::isExportableRect(box)) {
                ++report.skipped;
                continue;
            }
            bounds += shape.type() != ShapeType::Rect || shape.isRotated() ? 1 : 0;
            const auto flag = [&shape](const char *name) {
                return shape.attributes().value(QLatin1String(name)).toInt() != 0
                               || shape.attributes().value(QLatin1String(name)).toBool()
                           ? QStringLiteral("1") : QStringLiteral("0");
            };
            xml.writeStartElement(QStringLiteral("object"));
            xml.writeTextElement(QStringLiteral("name"), label->name);
            xml.writeTextElement(QStringLiteral("pose"), QStringLiteral("Unspecified"));
            xml.writeTextElement(QStringLiteral("truncated"), flag("truncated"));
            xml.writeTextElement(QStringLiteral("occluded"), flag("occluded"));
            // A crowd counts neither way, which is what VOC calls difficult.
            const bool crowd = flag(ShapeAttribute::kCrowd) == QLatin1String("1");
            xml.writeTextElement(QStringLiteral("difficult"), crowd ? QStringLiteral("1") : flag("difficult"));
            if (crowd)
                xml.writeTextElement(QStringLiteral("crowd"), QStringLiteral("1"));
            xml.writeStartElement(QStringLiteral("bndbox"));
            // Whole pixels: many readers of this format parse them as integers.
            xml.writeTextElement(QStringLiteral("xmin"), QString::number(qRound(box.left())));
            xml.writeTextElement(QStringLiteral("ymin"), QString::number(qRound(box.top())));
            xml.writeTextElement(QStringLiteral("xmax"), QString::number(qRound(box.right())));
            xml.writeTextElement(QStringLiteral("ymax"), QString::number(qRound(box.bottom())));
            xml.writeEndElement();
            xml.writeEndElement();
            ++report.shapes;
        }
        xml.writeEndElement();
        lists[frame.part] += frame.stem.toUtf8() + '\n';
        return ExportLoop::writeFile(root.filePath(QStringLiteral("Annotations/%1.xml").arg(frame.stem)),
                                     content + '\n', &report);
    };
    if (!ExportLoop::run(project, options, frames, &report,
                         [](const ExportLoop::Frame &) { return QStringLiteral("JPEGImages"); }, write)) {
        return report;
    }
    for (auto it = lists.constBegin(); it != lists.constEnd(); ++it) {
        if (!ExportLoop::writeFile(root.filePath(QStringLiteral("ImageSets/Main/%1.txt")
                                                     .arg(FrameExporter::splitName(it.key()))),
                                   it.value(), &report)) {
            return report;
        }
    }
    report.outputs << QStringLiteral("Annotations/ (%1 files)").arg(report.frames)
                   << QStringLiteral("ImageSets/Main/");
    if (options.copyImages)
        report.outputs << QStringLiteral("JPEGImages/");
    if (bounds > 0) {
        report.warn(QStringLiteral("%1 outline(s) or rotated box(es) were written as the upright box "
                                   "around them: Pascal VOC holds nothing else.").arg(bounds));
    }
    if (points > 0)
        report.warn(QStringLiteral("%1 single point(s) were left out.").arg(points));
    report.ok = true;
    return report;
}
