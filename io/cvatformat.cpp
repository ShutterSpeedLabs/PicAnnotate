#include "cvatformat.h"

#include "datasetassembler.h"
#include "exportloop.h"
#include "frameexporter.h"
#include "../core/imagefoldersource.h"
#include "../core/project.h"
#include "maskpolygons.h"

#include <cmath>
#include <QXmlStreamWriter>
#include <QSet>
#include <QMap>
#include <QHash>
#include <QFileInfo>
#include <QDir>
#include <QFile>
#include <QXmlStreamReader>
#include <QtMath>

namespace {

QVector<QPointF> parsePoints(const QString &text)
{
    QVector<QPointF> points;
    for (const QString &pair : text.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        const QStringList xy = pair.split(QLatin1Char(','));
        if (xy.size() == 2)
            points.append(QPointF(xy.at(0).toDouble(), xy.at(1).toDouble()));
    }
    return points;
}

class CvatReader
{
public:
    CvatReader(DatasetAssembler *assembler, ImportedDataset *out, IoReport *report)
        : m_assembler(assembler), m_out(out), m_report(report)
    {
    }

    bool read(const QString &path, const QString &relative)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            m_report->fail(QStringLiteral("Could not read ") + path);
            return false;
        }
        m_relative = relative;
        m_video.clear();
        QXmlStreamReader xml(&file);
        if (!xml.readNextStartElement() || xml.name() != QLatin1String("annotations")) {
            m_report->fail(QStringLiteral("%1 is not a CVAT file.").arg(relative));
            return false;
        }
        while (xml.readNextStartElement()) {
            if (xml.name() == QLatin1String("meta"))
                readMeta(&xml);
            else if (xml.name() == QLatin1String("image"))
                readImage(&xml);
            else if (xml.name() == QLatin1String("track"))
                readTrack(&xml);
            else
                xml.skipCurrentElement();
        }
        if (xml.hasError())
            m_report->warn(QStringLiteral("%1 ends early: %2").arg(relative, xml.errorString()));

        for (auto it = m_video.constBegin(); it != m_video.constEnd(); ++it) {
            DatasetAssembler::Image &image = m_assembler->add(
                QStringLiteral("frame_%1").arg(it.key(), 6, 10, QLatin1Char('0')), relative);
            image.declaredSize = m_videoSize.width() > 0 && m_videoSize.height() > 0 ? m_videoSize : QSize();
            for (const AnnoShape &shape : it->shapes)
                image.content.addShape(shape);
            image.tracksLeave = it->leaving;
        }
        if (!m_video.isEmpty())
            m_assembler->alsoTakeAllFrames();   // CVAT lists only frames with something on them
        return true;
    }

    int skipped() const { return m_skipped; }

private:
    int labelId(const QString &name) { return m_out->schema.ensureClass(name); }

    // The names of the labels in the order the task has them, and which of them
    // are tags, plus the size of a video's frames.
    void readMeta(QXmlStreamReader *xml)
    {
        QStringList path;
        while (!xml->atEnd()) {
            xml->readNext();
            if (xml->isStartElement()) {
                path.append(xml->name().toString());
                const QString tag = path.last();
                if (tag == QLatin1String("name") && path.value(path.size() - 2) == QLatin1String("label")
                    && !path.contains(QLatin1String("sublabels"))) {
                    m_labelName = xml->readElementText();
                    path.removeLast();
                } else if (tag == QLatin1String("type") && path.value(path.size() - 2) == QLatin1String("label")) {
                    m_labelType = xml->readElementText();
                    path.removeLast();
                } else if (path.value(path.size() - 2) == QLatin1String("attribute")) {
                    const QString text = xml->readElementText(QXmlStreamReader::SkipChildElements);
                    path.removeLast();
                    if (tag == QLatin1String("name")) {
                        m_field.name = text.trimmed();
                    } else if (tag == QLatin1String("mutable")) {
                        m_field.mayChange = text.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
                    } else if (tag == QLatin1String("input_type")) {
                        m_field.kind = text == QLatin1String("checkbox") ? ClassField::Kind::YesNo
                                       : text == QLatin1String("number") ? ClassField::Kind::Number
                                       : text == QLatin1String("text")   ? ClassField::Kind::Text
                                                                         : ClassField::Kind::Choice;
                    } else if (tag == QLatin1String("values")) {
                        m_field.choices = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
                    }
                } else if (tag == QLatin1String("original_size")) {
                    while (xml->readNextStartElement()) {
                        const bool width = xml->name() == QLatin1String("width");
                        const int value = xml->readElementText().toInt();
                        width ? m_videoSize.setWidth(value) : m_videoSize.setHeight(value);
                    }
                    path.removeLast();
                }
            } else if (xml->isEndElement()) {
                if (path.isEmpty())
                    return;   // </meta>
                const QString ended = path.takeLast();
                if (ended == QLatin1String("attribute")) {
                    if (m_field.kind != ClassField::Kind::Choice)
                        m_field.choices.clear();   // a number's range, or a default
                    if (ClassField::isGoodName(m_field.name))
                        m_fields.append(m_field);
                    m_field = ClassField();
                } else if (ended == QLatin1String("label") && !m_labelName.isEmpty()) {
                    if (m_labelType == QLatin1String("tag"))
                        DatasetReading::imageClass(m_out, m_labelName);
                    else
                        m_out->schema.setClassFields(labelId(m_labelName), m_fields);
                    m_fields.clear();
                    m_labelName.clear();
                    m_labelType.clear();
                }
            }
        }
    }

    // One shape element, read to its end. Nothing for a kind that has no
    // counterpart here.
    QVector<AnnoShape> readShape(QXmlStreamReader *xml, const QString &trackLabel)
    {
        const QString kind = xml->name().toString();
        const QXmlStreamAttributes a = xml->attributes();
        const auto number = [&a](const char *key) { return a.value(QLatin1String(key)).toDouble(); };
        const QString label = trackLabel.isEmpty() ? a.value(QLatin1String("label")).toString() : trackLabel;
        const int id = labelId(label);
        QVariantMap attributes;
        if (a.value(QLatin1String("occluded")) == QLatin1String("1"))
            attributes.insert(QLatin1String(kOccludedAttribute), 1);
        const QString group = a.value(QLatin1String("group_id")).toString();
        if (!group.isEmpty() && group != QLatin1String("0"))
            attributes.insert(QLatin1String(ShapeAttribute::kObjectGroup), group);
        if (const int order = a.value(QLatin1String("z_order")).toInt(); order != 0)
            attributes.insert(QLatin1String(kOrderAttribute), order);

        QVector<AnnoShape> shapes;
        const QVector<QPointF> points = parsePoints(a.value(QLatin1String("points")).toString());
        QStringList jointNames;
        QVector<QPointF> joints;
        QVector<int> jointFlags;

        if (kind == QLatin1String("box")) {
            AnnoShape box = AnnoShape::makeRect(QRectF(QPointF(number("xtl"), number("ytl")),
                                                       QPointF(number("xbr"), number("ybr"))).normalized(), id);
            box.setRotation(number("rotation"));
            shapes.append(box);
        } else if (kind == QLatin1String("polygon") && points.size() >= 3) {
            shapes.append(AnnoShape::makePolygon(points, id));
        } else if (kind == QLatin1String("polyline") && points.size() >= 2) {
            shapes.append(AnnoShape::makePolyline(points, id));
        } else if (kind == QLatin1String("points")) {
            for (const QPointF &p : points)
                shapes.append(AnnoShape::makeKeypoint(p, id));
        } else if (kind == QLatin1String("ellipse")) {
            const QPointF centre(number("cx"), number("cy"));
            const QPointF radii(number("rx"), number("ry"));
            shapes.append(AnnoShape::makeEllipse(QRectF(centre - radii, centre + radii).normalized(), id, number("rotation")));
        } else if (kind == QLatin1String("mask")) {
            // Runs row by row within the mask's own rectangle, background first.
            const int width = int(number("width"));
            const int height = int(number("height"));
            QByteArray mask;
            bool on = false;
            for (const QString &run : a.value(QLatin1String("rle")).toString().split(QLatin1Char(','))) {
                const int length = std::clamp(run.trimmed().toInt(), 0, width * height - int(mask.size()));
                mask.append(length, on ? 1 : 0);
                on = !on;
            }
            if (width > 0 && height > 0 && mask.size() == qsizetype(width) * height) {
                for (QVector<QPointF> ring : MaskPolygons::ringsWithHoles(mask, width, height, 4.0)) {
                    for (QPointF &p : ring)
                        p += QPointF(number("left"), number("top"));
                    shapes.append(AnnoShape::makePolygon(ring, id));
                }
            }
        }

        while (xml->readNextStartElement()) {
            if (xml->name() == QLatin1String("attribute")) {
                const QString name = xml->attributes().value(QLatin1String("name")).toString();
                attributes.insert(name, xml->readElementText());
            } else if (kind == QLatin1String("skeleton") && xml->name() == QLatin1String("points")) {
                const QXmlStreamAttributes j = xml->attributes();
                const QVector<QPointF> at = parsePoints(j.value(QLatin1String("points")).toString());
                jointNames.append(j.value(QLatin1String("label")).toString());
                joints.append(at.value(0));
                jointFlags.append(j.value(QLatin1String("outside")) == QLatin1String("1") || at.isEmpty() ? 0
                                  : j.value(QLatin1String("occluded")) == QLatin1String("1") ? 1 : 2);
                xml->skipCurrentElement();
            } else {
                xml->skipCurrentElement();
            }
        }
        if (!joints.isEmpty())
            shapes.append(skeleton(label, id, jointNames, joints, jointFlags));
        if (shapes.isEmpty())
            ++m_skipped;
        for (AnnoShape &shape : shapes) {
            // Everything is text in the file; a field knows what it means.
            const LabelClass *known = attributes.isEmpty() ? nullptr : m_out->schema.findClassByName(label);
            for (const ClassField &field : known ? known->fields : QVector<ClassField>()) {
                if (!attributes.contains(field.name))
                    continue;
                const QVariant value = field.accepted(attributes.value(field.name));
                if (value.isValid())
                    attributes.insert(field.name, value);
                else
                    attributes.remove(field.name);
            }
            if (!attributes.isEmpty())
                shape.setAttributes(attributes);
        }
        return shapes;
    }

    // CVAT lists a skeleton's joints in any order; the first skeleton of a class
    // sets the order for the rest.
    AnnoShape skeleton(const QString &label, int id, const QStringList &names,
                       const QVector<QPointF> &joints, const QVector<int> &flags)
    {
        QStringList &order = m_joints[label];
        if (order.isEmpty()) {
            order = names;
            const QString templateId = QStringLiteral("cvat_%1").arg(label);
            m_out->schema.addKeypointTemplate(KeypointTemplate::fromNames(templateId, label, names, {}));
            m_out->schema.setClassKeypointTemplate(id, templateId);
        }
        QVector<QPointF> points(order.size());
        QVector<int> visible(order.size(), 0);
        for (int i = 0; i < names.size(); ++i) {
            const int slot = int(order.indexOf(names.at(i)));
            if (slot >= 0) {
                points[slot] = joints.at(i);
                visible[slot] = flags.at(i);
            }
        }
        return AnnoShape::makeSkeleton(points, id, visible);
    }

    void readImage(QXmlStreamReader *xml)
    {
        const QXmlStreamAttributes a = xml->attributes();
        DatasetAssembler::Image &image = m_assembler->add(a.value(QLatin1String("name")).toString(), m_relative);
        image.declaredSize = QSize(a.value(QLatin1String("width")).toInt(), a.value(QLatin1String("height")).toInt());
        image.part = DatasetPath::partOf(a.value(QLatin1String("subset")).toString());
        QVector<int> classes;
        while (xml->readNextStartElement()) {
            if (xml->name() == QLatin1String("tag")) {
                classes.append(DatasetReading::imageClass(m_out, xml->attributes().value(QLatin1String("label")).toString()));
                xml->skipCurrentElement();
                continue;
            }
            for (const AnnoShape &shape : readShape(xml, QString()))
                image.content.addShape(shape);
        }
        image.content.setImageClasses(classes);
    }

    void readTrack(QXmlStreamReader *xml)
    {
        const QString label = xml->attributes().value(QLatin1String("label")).toString();
        const int trackId = m_nextTrack++;
        bool present = false;
        while (xml->readNextStartElement()) {
            const int frame = xml->attributes().value(QLatin1String("frame")).toInt();
            const bool outside = xml->attributes().value(QLatin1String("outside")) == QLatin1String("1");
            const QVector<AnnoShape> shapes = readShape(xml, label);
            VideoFrame &at = m_video[frame];
            if (outside) {
                if (present)
                    at.leaving.append(trackId);
                present = false;
                continue;
            }
            for (AnnoShape shape : shapes) {
                shape.setTrackId(shapes.size() == 1 ? trackId : -1);
                at.shapes.append(shape);
            }
            present = true;
        }
    }

    DatasetAssembler *m_assembler;
    ImportedDataset *m_out;
    IoReport *m_report;
    QString m_relative;
    QString m_labelName;
    QString m_labelType;
    ClassField m_field;             // the attribute being read
    QVector<ClassField> m_fields;   // those of the label being read
    QSize m_videoSize;
    QHash<QString, QStringList> m_joints;
    // Tracks are listed one after another, each over all of its frames; the
    // frames have to come out in order.
    struct VideoFrame
    {
        QVector<AnnoShape> shapes;
        QVector<int> leaving;
    };
    QMap<int, VideoFrame> m_video;
    int m_nextTrack = 0;
    int m_skipped = 0;
};

} // namespace

QVector<DatasetSource> CvatFormat::detect(const FolderScan &scan) const
{
    QMap<QString, QStringList> sets;
    const QMap<QString, QStringList> byFolder = scan.files(QStringLiteral("xml"));
    for (auto it = byFolder.constBegin(); it != byFolder.constEnd(); ++it) {
        if (it->size() > 50)
            continue;   // one per image: another format's way
        for (const QString &name : it.value()) {
            const QString path = DatasetPath::join(it.key(), name);
            QXmlStreamReader xml(scan.head(path));
            if (xml.readNextStartElement() && xml.name() == QLatin1String("annotations"))
                sets[DatasetPath::withoutPart(path)].append(path);
        }
    }
    QVector<DatasetSource> found;
    for (auto it = sets.constBegin(); it != sets.constEnd(); ++it) {
        DatasetSource source;
        source.formatId = id();
        source.name = DatasetPath::describe(it.key());
        source.files = it.value();
        source.labelFileCount = int(it->size());
        source.confidence = 88;
        found.append(source);
    }
    return found;
}

IoReport CvatFormat::importDataset(const ImportOptions &options, ImportedDataset *out) const
{
    IoReport report;
    DatasetAssembler assembler(options, out, &report);
    const DatasetReading::SingleFiles files = DatasetReading::singleFiles(options, assembler.scan());
    CvatReader reader(&assembler, out, &report);
    for (int i = 0; i < files.absolute.size(); ++i) {
        if (!options.keepGoing(i, int(files.absolute.size()))) {
            report.fail(QStringLiteral("Cancelled."));
            return report;
        }
        if (!reader.read(files.absolute.at(i), files.relative.at(i)))
            return report;
    }
    if (!assembler.finish(true))
        return report;
    if (reader.skipped() > 0) {
        report.warn(QStringLiteral("%1 shape(s) of a kind PicAnnotate does not have, such as cuboids, "
                                   "were skipped.").arg(reader.skipped()));
    }
    return report;
}

// ---- writing ------------------------------------------------------------------------------

namespace {

QString coordinates(const QVector<QPointF> &points)
{
    QStringList parts;
    for (const QPointF &p : points)
        parts << QStringLiteral("%1,%2").arg(p.x(), 0, 'f', 2).arg(p.y(), 0, 'f', 2);
    return parts.join(QLatin1Char(';'));
}

QString partFile(const ExportOptions &options, DatasetPart part)
{
    return options.hasSplits() ? FrameExporter::splitName(part) + QStringLiteral("/annotations.xml") : QStringLiteral("annotations.xml");
}

} // namespace

QStringList CvatFormat::filesReplacedByExport(const Project &project, const ExportOptions &options) const
{
    QStringList files;
    for (const char *part : {"", "train", "val", "test"}) {
        const QString folder = QLatin1String(part);
        files += ExportLoop::leftovers(project, options.outputDir, {folder}, {QStringLiteral("annotations.xml")});
        if (options.copyImages)
            files += ExportLoop::leftovers(project, options.outputDir, {folder.isEmpty() ? QStringLiteral("images") : folder + QStringLiteral("/images")},
                                           ImageFolderSource::supportedNameFilters());
    }
    return files;
}

// "CVAT for images 1.1": create a task with the images, then upload this file as its
// annotations.
IoReport CvatFormat::exportDataset(const Project &project, const ExportOptions &options) const
{
    IoReport report;
    if (!ExportLoop::ready(project, options, &report))
        return report;
    const QList<int> frames = framesToExportAnd(project, options, hasImageClasses);
    if (frames.isEmpty()) {
        report.fail(QStringLiteral("Nothing to export: no annotated frames."));
        return report;
    }
    if (options.replacePreviousExport) {
        for (const QString &path : filesReplacedByExport(project, options))
            QFile::remove(path);
    }
    struct Part
    {
        QByteArray images;
        int count = 0;
    };
    QMap<int, Part> parts;
    const LabelSchema &schema = project.labelSchema();
    const auto write = [&](const ExportLoop::Frame &frame) {
        Part &part = parts[int(frame.part)];
        QByteArray text;
        QXmlStreamWriter xml(&text);
        xml.setAutoFormatting(true);
        xml.writeStartElement(QStringLiteral("image"));
        xml.writeAttribute(QStringLiteral("id"), QString::number(part.count++));
        xml.writeAttribute(QStringLiteral("name"), frame.fileName);
        xml.writeAttribute(QStringLiteral("width"), QString::number(frame.size.width()));
        xml.writeAttribute(QStringLiteral("height"), QString::number(frame.size.height()));
        for (int id : frame.stored->imageClasses()) {
            if (const LabelClass *label = project.imageClasses().schema.findClass(id)) {
                xml.writeStartElement(QStringLiteral("tag"));
                xml.writeAttribute(QStringLiteral("label"), label->name);
                xml.writeAttribute(QStringLiteral("source"), QStringLiteral("manual"));
                xml.writeEndElement();
            }
        }
        int group = 0;
        QHash<QString, int> groups;
        // CVAT has ellipses of its own, so the shapes are taken as they are.
        for (const AnnoShape &shape : project.resolvedShapes(frame.index)) {
            const LabelClass *label = schema.findClass(shape.labelId());
            if (!label)
                continue;
            const char *kind = nullptr;
            switch (shape.type()) {
            case ShapeType::Rect:     kind = "box"; break;
            case ShapeType::Ellipse:  kind = "ellipse"; break;
            case ShapeType::Polygon:  kind = "polygon"; break;
            case ShapeType::Polyline: kind = "polyline"; break;
            case ShapeType::Keypoint: kind = "points"; break;
            case ShapeType::Skeleton: kind = "skeleton"; break;
            default: break;
            }
            if (!kind)
                continue;
            xml.writeStartElement(QLatin1String(kind));
            xml.writeAttribute(QStringLiteral("label"), label->name);
            xml.writeAttribute(QStringLiteral("source"), shape.source() == ShapeSource::Predicted ? QStringLiteral("auto") : QStringLiteral("manual"));
            const QVariantMap &attributes = shape.attributes();
            xml.writeAttribute(QStringLiteral("occluded"), attributes.value(QLatin1String(kOccludedAttribute)).toBool() ? QStringLiteral("1") : QStringLiteral("0"));
            const auto number = [&xml](const char *name, double value) { xml.writeAttribute(QLatin1String(name), QString::number(value, 'f', 2)); };
            const QRectF rect = shape.rect();
            if (shape.type() == ShapeType::Rect) {
                number("xtl", rect.left());
                number("ytl", rect.top());
                number("xbr", rect.right());
                number("ybr", rect.bottom());
            } else if (shape.type() == ShapeType::Ellipse) {
                number("cx", rect.center().x());
                number("cy", rect.center().y());
                number("rx", rect.width() / 2);
                number("ry", rect.height() / 2);
            } else if (shape.type() != ShapeType::Skeleton) {
                xml.writeAttribute(QStringLiteral("points"), coordinates(shape.type() == ShapeType::Keypoint ? shape.points() : shape.outline()));
            }
            if (shape.isBoxLike() && std::abs(shape.rotation()) > 0.005)
                number("rotation", std::fmod(shape.rotation() + 360.0, 360.0));
            xml.writeAttribute(QStringLiteral("z_order"), QString::number(shape.order()));
            const QString tied = attributes.value(QLatin1String(ShapeAttribute::kObjectGroup)).toString();
            const QString together = tied.isEmpty() && attributes.contains(QLatin1String(kTogetherAttribute)) ? QStringLiteral("t") + attributes.value(QLatin1String(kTogetherAttribute)).toString() : tied;
            if (!together.isEmpty()) {
                if (!groups.contains(together))
                    groups.insert(together, ++group);
                xml.writeAttribute(QStringLiteral("group_id"), QString::number(groups.value(together)));
            }
            if (shape.type() == ShapeType::Skeleton) {
                const QStringList names = schema.templateForClass(shape.labelId()).pointNames;
                const QVector<QPointF> points = shape.points();
                for (int i = 0; i < points.size(); ++i) {
                    const PointVisibility seen = shape.visibilityAt(i);
                    xml.writeStartElement(QStringLiteral("points"));
                    xml.writeAttribute(QStringLiteral("label"), names.value(i, QString::number(i + 1)));
                    xml.writeAttribute(QStringLiteral("source"), QStringLiteral("manual"));
                    xml.writeAttribute(QStringLiteral("outside"), seen == PointVisibility::NotLabeled ? QStringLiteral("1") : QStringLiteral("0"));
                    xml.writeAttribute(QStringLiteral("occluded"), seen == PointVisibility::Occluded ? QStringLiteral("1") : QStringLiteral("0"));
                    xml.writeAttribute(QStringLiteral("points"), coordinates({points.at(i)}));
                    xml.writeEndElement();
                }
            }
            for (const ClassField &field : label->fields) {
                const QVariant value = attributes.value(field.name);
                if (!value.isValid())
                    continue;
                xml.writeStartElement(QStringLiteral("attribute"));
                xml.writeAttribute(QStringLiteral("name"), field.name);
                xml.writeCharacters(field.kind == ClassField::Kind::YesNo ? (value.toBool() ? QStringLiteral("true") : QStringLiteral("false")) : value.toString());
                xml.writeEndElement();
            }
            xml.writeEndElement();
            ++report.shapes;
        }
        xml.writeEndElement();
        part.images += text.trimmed() + '\n';
        return true;
    };
    if (!ExportLoop::run(project, options, frames, &report,
                         [&](const ExportLoop::Frame &frame) { return options.hasSplits() ? FrameExporter::splitName(frame.part) + QStringLiteral("/images") : QStringLiteral("images"); }, write))
        return report;

    for (auto it = parts.constBegin(); it != parts.constEnd(); ++it) {
        QByteArray head;
        QXmlStreamWriter xml(&head);
        xml.setAutoFormatting(true);
        xml.writeStartElement(QStringLiteral("meta"));
        xml.writeStartElement(QStringLiteral("task"));
        xml.writeTextElement(QStringLiteral("name"), QStringLiteral("PicAnnotate"));
        xml.writeTextElement(QStringLiteral("size"), QString::number(it->count));
        xml.writeTextElement(QStringLiteral("mode"), QStringLiteral("annotation"));
        xml.writeStartElement(QStringLiteral("labels"));
        const auto writeLabel = [&xml](const LabelClass &label, const QString &type) {
            xml.writeStartElement(QStringLiteral("label"));
            xml.writeTextElement(QStringLiteral("name"), label.name);
            xml.writeTextElement(QStringLiteral("color"), label.color.name());
            xml.writeTextElement(QStringLiteral("type"), type);
            xml.writeStartElement(QStringLiteral("attributes"));
            for (const ClassField &field : label.fields) {
                xml.writeStartElement(QStringLiteral("attribute"));
                xml.writeTextElement(QStringLiteral("name"), field.name);
                xml.writeTextElement(QStringLiteral("mutable"), field.mayChange ? QStringLiteral("True") : QStringLiteral("False"));
                static const char *const kinds[] = {"select", "checkbox", "number", "text"};
                const int kind = field.kind == ClassField::Kind::Choice ? 0 : field.kind == ClassField::Kind::YesNo ? 1 : field.kind == ClassField::Kind::Number ? 2 : 3;
                xml.writeTextElement(QStringLiteral("input_type"), QLatin1String(kinds[kind]));
                xml.writeTextElement(QStringLiteral("default_value"), kind == 0 ? field.choices.value(0) : kind == 1 ? QStringLiteral("false") : kind == 2 ? QStringLiteral("0") : QString());
                xml.writeTextElement(QStringLiteral("values"), kind == 0 ? field.choices.join(QLatin1Char('\n')) : kind == 1 ? QStringLiteral("false") : kind == 2 ? QStringLiteral("0\n1000000\n1") : QString());
                xml.writeEndElement();
            }
            xml.writeEndElement();
            xml.writeEndElement();
        };
        for (const LabelClass &label : schema.classes())
            writeLabel(label, QStringLiteral("any"));
        for (const LabelClass &label : project.imageClasses().schema.classes())
            writeLabel(label, QStringLiteral("tag"));
        xml.writeEndElement();
        xml.writeEndElement();
        xml.writeEndElement();
        const QByteArray all = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<annotations>\n<version>1.1</version>\n" + head.trimmed() + '\n' + it->images + "</annotations>\n";
        const QString name = partFile(options, DatasetPart(it.key()));
        if (!ExportLoop::writeFile(QDir(options.outputDir).filePath(name), all, &report))
            return report;
        report.outputs << name;
    }
    report.note(QStringLiteral("In CVAT, make a task with the images first, then choose Upload annotations, format CVAT 1.1."));
    report.ok = true;
    return report;
}
