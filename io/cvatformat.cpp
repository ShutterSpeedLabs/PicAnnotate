#include "cvatformat.h"

#include "datasetassembler.h"
#include "maskpolygons.h"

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
            m_assembler->alsoTakeUnlabelledImages();   // CVAT lists only frames with something on them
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
            const double turn = qDegreesToRadians(number("rotation"));
            QVector<QPointF> ring;
            for (int k = 0; k < 32; ++k) {
                const QPointF p(number("rx") * qCos(k * M_PI / 16.0), number("ry") * qSin(k * M_PI / 16.0));
                ring.append(centre + QPointF(p.x() * qCos(turn) - p.y() * qSin(turn),
                                             p.x() * qSin(turn) + p.y() * qCos(turn)));
            }
            shapes.append(AnnoShape::makePolygon(ring, id));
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
