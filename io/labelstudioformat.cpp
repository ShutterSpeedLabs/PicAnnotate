#include "labelstudioformat.h"

#include "datasetassembler.h"
#include "exportloop.h"
#include "frameexporter.h"
#include "imageobjects.h"
#include "../core/imagefoldersource.h"
#include "../core/project.h"
#include "maskpolygons.h"

#include <QUrl>
#include <QSet>
#include <QMap>
#include <QHash>
#include <QFileInfo>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrlQuery>

#include <algorithm>

namespace {

// Label Studio packs a brush stroke's RGBA pixels as runs in a stream of bits:
// the number of values, the bits per value, four run-length widths, then for each
// run a flag (one value repeated, or that many values), which width its length
// has, the length, and the values.
class BitStream
{
public:
    explicit BitStream(const QByteArray &bytes) : m_bytes(bytes) {}
    quint32 take(int bits)
    {
        quint32 value = 0;
        for (int i = 0; i < bits; ++i) {
            const qsizetype byte = m_at >> 3;
            const int bit = byte < m_bytes.size() ? (uchar(m_bytes.at(byte)) >> (7 - (m_at & 7))) & 1 : 0;
            value = (value << 1) | quint32(bit);
            ++m_at;
        }
        return value;
    }
    bool atEnd() const { return (m_at >> 3) >= m_bytes.size(); }

private:
    QByteArray m_bytes;
    qint64 m_at = 0;
};

QByteArray brushMask(const QJsonArray &rle, int width, int height)
{
    QByteArray bytes;
    bytes.reserve(rle.size());
    for (const QJsonValue &v : rle)
        bytes.append(char(v.toInt()));
    BitStream in(bytes);
    const qint64 count = in.take(32);
    const int wordSize = int(in.take(5)) + 1;
    int widths[4];
    for (int &w : widths)
        w = int(in.take(4)) + 1;
    if (count != qint64(width) * height * 4)
        return {};
    QByteArray mask(qsizetype(width) * height, 0);
    qint64 i = 0;
    while (i < count && !in.atEnd()) {
        const bool repeated = in.take(1) != 0;
        const qint64 end = std::min(count, i + 1 + in.take(widths[in.take(2)]));
        quint32 value = repeated ? in.take(wordSize) : 0;
        for (; i < end; ++i) {
            if (!repeated)
                value = in.take(wordSize);
            if (i % 4 == 3 && value > 0)   // the alpha channel says what was painted
                mask[i / 4] = 1;
        }
    }
    return mask;
}

class TaskReader
{
public:
    TaskReader(DatasetAssembler *assembler, ImportedDataset *out, const QString &labelFile)
        : m_assembler(assembler), m_out(out), m_labelFile(labelFile)
    {
    }

    int skipped = 0;

    // The full export: one task with its annotations, each a list of results.
    void readTask(const QJsonObject &task)
    {
        const QJsonObject data = task["data"].toObject();
        QString image = task["file_upload"].toString();
        for (const char *key : {"image", "img", "image_url", "url"}) {
            if (data.contains(QLatin1String(key))) {
                image = data[QLatin1String(key)].toString();
                break;
            }
        }
        // The last one not cancelled is the one in force. Predictions are the
        // model's own and only count when nobody has annotated.
        QJsonArray annotations = task["annotations"].toArray();
        if (annotations.isEmpty())
            annotations = task["completions"].toArray();
        QJsonArray results;
        for (const QJsonValue &annotation : std::as_const(annotations)) {
            if (!annotation[QLatin1String("was_cancelled")].toBool())
                results = annotation[QLatin1String("result")].toArray();
        }
        const bool predicted = annotations.isEmpty();
        if (predicted)
            results = task["predictions"][0][QLatin1String("result")].toArray();

        // A region can come in several results with one id: its place, its class, the words in
        // it, what was chosen for it. Without a place, a result is about the whole image.
        QSet<QString> placed;
        for (const QJsonValue &value : std::as_const(results)) {
            if (hasPlace(value[QLatin1String("value")].toObject()))
                placed.insert(value[QLatin1String("id")].toString());
        }
        placed.remove(QString());
        DatasetAssembler::Image &target = add(image);
        QVector<int> classes;
        QVector<Region> regions;
        QHash<QString, qsizetype> known;
        for (const QJsonValue &value : std::as_const(results)) {
            const QJsonObject result = value.toObject();
            const QJsonObject said = result["value"].toObject();
            const QString type = result["type"].toString(), id = result["id"].toString();
            const bool choice = type == QLatin1String("choices") || type == QLatin1String("taxonomy");
            if (!placed.contains(id) && choice) {
                takeChoices(said["choices"], &classes);
                continue;
            }
            if (!placed.contains(id) && type == QLatin1String("textarea")) {
                takeCaption(said["text"], &target, predicted);
                continue;
            }
            const auto before = id.isEmpty() ? known.constEnd() : known.constFind(id);
            const qsizetype at = before == known.constEnd() ? regions.size() : before.value();
            if (at == regions.size()) {
                regions.append(Region());
                known.insert(id, at);
            }
            Region &region = regions[at];
            if (choice)
                region.chosen[result["from_name"].toString()] += choicesIn(said["choices"]);
            else if (type == QLatin1String("textarea"))
                region.words += textsIn(said["text"]);
            for (auto it = said.constBegin(); it != said.constEnd(); ++it)
                region.value.insert(it.key(), it.value());
            if (type == QLatin1String("keypoint") && !region.value.contains("keypointlabels"))
                region.value["keypointlabels"] = QJsonArray();   // a point, whose class comes apart
            for (const char *key : {"original_width", "original_height"}) {
                if (result.contains(QLatin1String(key)))
                    region.value[QLatin1String(key)] = result[QLatin1String(key)];
            }
        }
        for (const Region &region : std::as_const(regions))
            takeRegion(region, &target, predicted);
        target.content.setImageClasses(classes);
    }

    // JSON-MIN: one flat object, each control's results under the name it has in
    // the labelling setup.
    void readMin(const QJsonObject &task)
    {
        static const QSet<QString> kOwn{"id", "annotator", "annotation_id", "created_at", "updated_at",
                                        "lead_time", "image", "img"};
        DatasetAssembler::Image &target = add(task[task.contains("image") ? "image" : "img"].toString());
        QVector<int> classes;
        // Without ids; the same place in the results of two controls is one region.
        QVector<Region> regions;
        QHash<QByteArray, qsizetype> known;
        for (auto it = task.constBegin(); it != task.constEnd(); ++it) {
            if (kOwn.contains(it.key()))
                continue;
            if (it->isArray() && it->toArray().first().isObject()) {
                for (const QJsonValue &one : it->toArray()) {
                    const QJsonObject said = one.toObject();
                    QJsonObject place;
                    for (const char *key : kPlace)
                        place[QLatin1String(key)] = said[QLatin1String(key)];
                    const QByteArray key = QJsonDocument(place).toJson(QJsonDocument::Compact);
                    if (!hasPlace(said) || !known.contains(key)) {
                        known.insert(key, regions.size());
                        regions.append(Region());
                    }
                    QJsonObject &value = regions[known.value(key)].value;
                    for (auto part = said.constBegin(); part != said.constEnd(); ++part)
                        value.insert(part.key(), part.value());
                }
            } else if (it->isObject()) {
                takeChoices((*it)[QLatin1String("choices")], &classes);
            } else if (it->isString() && !it->toString().contains(QLatin1Char('/'))) {
                takeChoices(*it, &classes);
            }
        }
        for (const Region &region : std::as_const(regions))
            takeRegion(region, &target, false);
        target.content.setImageClasses(classes);
    }

private:
    struct Region
    {
        QJsonObject value;                    // place and class
        QStringList words;                    // written in it
        QMap<QString, QStringList> chosen;    // by the name of the control
    };
    static constexpr const char *kPlace[] = {"x", "y", "width", "height", "radiusX", "radiusY", "rotation", "points", "rle"};

    static bool hasPlace(const QJsonObject &value)
    {
        return value.contains("x") || value.contains("points") || value.contains("rle");
    }

    static QStringList choicesIn(const QJsonValue &value)
    {
        QStringList names;
        const QJsonArray choices = value.isArray() ? value.toArray() : QJsonArray{value};
        for (const QJsonValue &choice : choices)
            names << (choice.isArray() ? choice.toArray().last().toString() : choice.toString());
        names.removeAll(QString());
        return names;
    }

    static QStringList textsIn(const QJsonValue &value)
    {
        QStringList texts;
        const QJsonArray lines = value.isArray() ? value.toArray() : QJsonArray{value};
        for (const QJsonValue &line : lines)
            texts << line.toString().trimmed();
        texts.removeAll(QString());
        return texts;
    }

    // What was chosen for a region is a field of its class here.
    void addField(int labelId, const QString &name, const QStringList &choices)
    {
        const LabelClass *label = m_out->schema.findClass(labelId);
        if (!label)
            return;
        QVector<ClassField> fields = label->fields;
        auto field = std::find_if(fields.begin(), fields.end(), [&name](const ClassField &one) { return one.name == name; });
        if (field == fields.end()) {
            fields.append(ClassField{name, ClassField::Kind::Choice, {}, false, {}});
            field = fields.end() - 1;
        }
        for (const QString &choice : choices) {
            if (!field->choices.contains(choice))
                field->choices.append(choice);
        }
        m_out->schema.setClassFields(labelId, fields);
    }

    DatasetAssembler::Image &add(QString name)
    {
        // "/data/local-files/?d=photos/a.jpg", and uploads, whose names get eight
        // characters in front: "/data/upload/1/0f3a9c1e-a.jpg".
        const int query = int(name.indexOf(QLatin1String("?d=")));
        if (query >= 0)
            name = QUrl::fromPercentEncoding(name.mid(query + 3).toUtf8());
        static const QRegularExpression uploaded(QStringLiteral("^[0-9a-f]{8}-"));
        const QString file = name.section(QLatin1Char('/'), -1);
        if (m_assembler->scan().findImages(name, m_labelFile).isEmpty() && uploaded.match(file).hasMatch())
            name = file.mid(9);
        return m_assembler->add(name, m_labelFile);
    }

    void takeChoices(const QJsonValue &value, QVector<int> *classes)
    {
        for (const QString &name : choicesIn(value))
            classes->append(DatasetReading::imageClass(m_out, name));
    }

    static void takeCaption(const QJsonValue &value, DatasetAssembler::Image *target, bool predicted)
    {
        QVector<ImageText> texts = target->content.texts();
        for (const QString &line : textsIn(value)) {
            ImageText text;
            text.text = line;
            if (predicted)
                text.origin = TextOrigin::fromModel(QString());
            texts.append(text);
        }
        target->content.setTexts(texts);
    }

    // A shape. Positions are percent of the image.
    void takeRegion(const Region &whole, DatasetAssembler::Image *target, bool predicted)
    {
        const QJsonObject &region = whole.value;
        const QSize size(region["original_width"].toInt(), region["original_height"].toInt());
        QString name;
        for (const char *key : {"rectanglelabels", "polygonlabels", "keypointlabels", "brushlabels",
                                "ellipselabels", "vectorlabels", "labels"}) {
            const QJsonArray labels = region[QLatin1String(key)].toArray();
            if (!labels.isEmpty())
                name = labels.first().toString();
        }
        if (size.width() <= 0 || size.height() <= 0) {
            ++skipped;
            return;
        }
        target->declaredSize = size;
        const int id = m_out->schema.ensureClass(name.isEmpty() ? QStringLiteral("object") : name);
        const double sx = size.width() / 100.0;
        const double sy = size.height() / 100.0;
        const double x = region["x"].toDouble() * sx;
        const double y = region["y"].toDouble() * sy;

        QVector<AnnoShape> shapes;
        if (region["points"].isArray()) {
            QVector<QPointF> points;
            for (const QJsonValue &p : region["points"].toArray())
                points.append(QPointF(p[0].toDouble() * sx, p[1].toDouble() * sy));
            if (points.size() >= 3)
                shapes.append(AnnoShape::makePolygon(points, id));
        } else if (region["rle"].isArray()) {
            const QByteArray mask = brushMask(region["rle"].toArray(), size.width(), size.height());
            if (!mask.isEmpty()) {
                for (const QVector<QPointF> &ring : MaskPolygons::ringsWithHoles(mask, size.width(), size.height(), 4.0))
                    shapes.append(AnnoShape::makePolygon(ring, id));
            }
        } else if (region.contains("radiusX")) {
            const double rx = region["radiusX"].toDouble() * sx;
            const double ry = region["radiusY"].toDouble() * sy;
            shapes.append(AnnoShape::makeEllipse(QRectF(x - rx, y - ry, 2 * rx, 2 * ry), id, region["rotation"].toDouble()));
        } else if (region.contains("keypointlabels")) {
            shapes.append(AnnoShape::makeKeypoint(QPointF(x, y), id));
        } else if (region.contains("width") && region.contains("height")) {
            const double w = region["width"].toDouble() * sx;
            const double h = region["height"].toDouble() * sy;
            const double degrees = region["rotation"].toDouble();
            QRectF box(x, y, w, h);
            if (degrees != 0.0) {
                // Turned about its top left corner there, about its middle here.
                const double r = degrees * M_PI / 180.0;
                box.moveCenter(QPointF(x + w / 2.0 * std::cos(r) - h / 2.0 * std::sin(r),
                                       y + w / 2.0 * std::sin(r) + h / 2.0 * std::cos(r)));
            }
            AnnoShape shape = AnnoShape::makeRect(box, id);
            shape.setRotation(degrees);
            shapes.append(shape);
        }
        if (shapes.isEmpty())
            ++skipped;
        const QString group = shapes.size() > 1 ? QString::number(++m_nextGroup) : QString();
        QVariantMap chosen;
        for (auto it = whole.chosen.constBegin(); it != whole.chosen.constEnd() && !shapes.isEmpty(); ++it) {
            const QString value = it->join(QStringLiteral(", "));
            if (value.isEmpty() || !ClassField::isGoodName(it.key()))
                continue;
            chosen.insert(it.key(), value);
            addField(id, it.key(), {value});
        }
        for (AnnoShape &shape : shapes) {
            if (!chosen.isEmpty())
                shape.setAttributes(chosen);
            if (!whole.words.isEmpty()) {
                ShapeText said;
                said.kind = ShapeText::Kind::Words;
                said.text = whole.words.join(QLatin1Char('\n'));
                shape.setText(said);
            }
            if (!group.isEmpty())
                shape.setAttribute(QLatin1String(ShapeAttribute::kObjectGroup), group);
            if (predicted)
                shape.setSource(ShapeSource::Predicted);
            target->content.addShape(shape);
        }
    }

    DatasetAssembler *m_assembler;
    ImportedDataset *m_out;
    QString m_labelFile;
    int m_nextGroup = 0;
};

} // namespace

QVector<DatasetSource> LabelStudioFormat::detect(const FolderScan &scan) const
{
    QMap<QString, QStringList> sets;
    const QMap<QString, QStringList> byFolder = scan.files(QStringLiteral("json"));
    for (auto it = byFolder.constBegin(); it != byFolder.constEnd(); ++it) {
        if (it->size() > 50)
            continue;
        for (const QString &name : it.value()) {
            const QString path = DatasetPath::join(it.key(), name);
            const JsonKind kind = scan.jsonKind(path);
            if (kind == JsonKind::LabelStudio || kind == JsonKind::LabelStudioMin)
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

IoReport LabelStudioFormat::importDataset(const ImportOptions &options, ImportedDataset *out) const
{
    IoReport report;
    DatasetAssembler assembler(options, out, &report);
    const DatasetReading::SingleFiles files = DatasetReading::singleFiles(options, assembler.scan());
    int skipped = 0;
    for (int f = 0; f < files.absolute.size(); ++f) {
        if (!options.keepGoing(f, int(files.absolute.size()))) {
            report.fail(QStringLiteral("Cancelled."));
            return report;
        }
        QFile file(files.absolute.at(f));
        const QJsonArray tasks = file.open(QIODevice::ReadOnly)
                                     ? QJsonDocument::fromJson(file.readAll()).array() : QJsonArray();
        if (tasks.isEmpty()) {
            report.fail(QStringLiteral("%1 holds no Label Studio tasks.").arg(files.relative.at(f)));
            return report;
        }
        TaskReader reader(&assembler, out, files.relative.at(f));
        for (const QJsonValue &task : tasks) {
            if (task[QLatin1String("data")].isObject())
                reader.readTask(task.toObject());
            else
                reader.readMin(task.toObject());
        }
        skipped += reader.skipped;
    }
    if (!assembler.finish(true))
        return report;
    if (skipped > 0)
        report.warn(QStringLiteral("%1 region(s) of a kind PicAnnotate does not have were skipped.").arg(skipped));
    return report;
}

// ---- writing ------------------------------------------------------------------------------

QStringList LabelStudioFormat::filesReplacedByExport(const Project &project, const ExportOptions &options) const
{
    QStringList files = ExportLoop::leftovers(project, options.outputDir, {QString()}, {QStringLiteral("tasks*.json"), QStringLiteral("labeling_config.xml")});
    if (options.copyImages)
        files += ExportLoop::leftovers(project, options.outputDir, {QStringLiteral("images")}, ImageFolderSource::supportedNameFilters());
    return files;
}

IoReport LabelStudioFormat::exportDataset(const Project &project, const ExportOptions &options) const
{
    IoReport report;
    if (!ExportLoop::ready(project, options, &report))
        return report;
    const auto isCaption = [](const ImageText &text) { return text.kind == ImageText::Kind::Caption && !text.isEmpty() && !text.origin.isDraft(); };
    const QList<int> frames = framesToExportAnd(project, options, [&](const FrameAnnotations &frame) {
        const QVector<ImageText> texts = frame.texts();
        return hasImageClasses(frame) || std::any_of(texts.cbegin(), texts.cend(), isCaption);
    });
    if (frames.isEmpty()) {
        report.fail(QStringLiteral("Nothing to export: no annotated frames."));
        return report;
    }
    if (options.replacePreviousExport) {
        for (const QString &path : filesReplacedByExport(project, options))
            QFile::remove(path);
    }
    QMap<int, QJsonArray> tasks;
    const LabelSchema &schema = project.labelSchema();
    QSet<ShapeType> used;
    bool captions = false;
    const auto write = [&](const ExportLoop::Frame &frame) {
        QJsonArray results;
        const double w = frame.size.width(), h = frame.size.height();
        int number = 0;
        const auto add = [&](const char *from, const char *type, QJsonObject value) {
            results.append(QJsonObject{{"id", QStringLiteral("r%1").arg(++number)}, {"from_name", QLatin1String(from)}, {"to_name", "image"}, {"type", QLatin1String(type)},
                                       {"original_width", frame.size.width()}, {"original_height", frame.size.height()}, {"image_rotation", 0}, {"value", value}});
        };
        // Positions are percent of the image.
        const auto percent = [&](const QVector<QPointF> &points) {
            QJsonArray out;
            for (const QPointF &p : points)
                out.append(QJsonArray{100.0 * p.x() / w, 100.0 * p.y() / h});
            return out;
        };
        const QVector<AnnoShape> shapesHere = SkeletonBox::asBoxes(project.resolvedShapes(frame.index), frame.size);
        for (const AnnoShape &shape : shapesHere) {
            const LabelClass *label = schema.findClass(shape.labelId());
            if (!label)
                continue;
            const QJsonArray name{label->name};
            const QRectF rect = shape.rect();
            switch (shape.type()) {
            case ShapeType::Rect: {
                // Turned about its top left corner there, about its middle here.
                const QPointF corner = shape.rotatedRectCorners().value(0, rect.topLeft());
                add("box", "rectanglelabels", {{"x", 100.0 * corner.x() / w}, {"y", 100.0 * corner.y() / h}, {"width", 100.0 * rect.width() / w}, {"height", 100.0 * rect.height() / h},
                                               {"rotation", shape.rotation()}, {"rectanglelabels", name}});
                break;
            }
            case ShapeType::Ellipse:
                add("ellipse", "ellipselabels", {{"x", 100.0 * rect.center().x() / w}, {"y", 100.0 * rect.center().y() / h}, {"radiusX", 50.0 * rect.width() / w},
                                                 {"radiusY", 50.0 * rect.height() / h}, {"rotation", shape.rotation()}, {"ellipselabels", name}});
                break;
            case ShapeType::Polygon:
                add("outline", "polygonlabels", {{"points", percent(shape.outline())}, {"closed", true}, {"polygonlabels", name}});
                break;
            case ShapeType::Keypoint:
                add("point", "keypointlabels", {{"x", 100.0 * shape.points().value(0).x() / w}, {"y", 100.0 * shape.points().value(0).y() / h}, {"width", 0.5}, {"keypointlabels", name}});
                break;
            default:
                ++report.skipped;
                continue;
            }
            used.insert(shape.type());
            ++report.shapes;
        }
        QJsonArray classes;
        for (int id : frame.stored->imageClasses()) {
            if (const LabelClass *label = project.imageClasses().schema.findClass(id))
                classes.append(label->name);
        }
        if (!classes.isEmpty())
            results.append(QJsonObject{{"id", QStringLiteral("r%1").arg(++number)}, {"from_name", "class"}, {"to_name", "image"}, {"type", "choices"}, {"value", QJsonObject{{"choices", classes}}}});
        QJsonArray lines;
        for (const ImageText &text : frame.stored->texts()) {
            if (isCaption(text))
                lines.append(text.text);
        }
        if (!lines.isEmpty()) {
            captions = true;
            results.append(QJsonObject{{"id", QStringLiteral("r%1").arg(++number)}, {"from_name", "caption"}, {"to_name", "image"}, {"type", "textarea"}, {"value", QJsonObject{{"text", lines}}}});
        }
        QJsonObject task{{"data", QJsonObject{{"image", QStringLiteral("/data/local-files/?d=images/") + QString::fromUtf8(QUrl::toPercentEncoding(frame.fileName))}}}};
        task["annotations"] = QJsonArray{QJsonObject{{"result", results}, {"was_cancelled", false}, {"ground_truth", false}}};
        tasks[int(frame.part)].append(task);
        return true;
    };
    if (!ExportLoop::run(project, options, frames, &report, [](const ExportLoop::Frame &) { return QStringLiteral("images"); }, write))
        return report;
    const QDir root(options.outputDir);
    for (auto it = tasks.constBegin(); it != tasks.constEnd(); ++it) {
        const QString name = options.hasSplits() ? QStringLiteral("tasks_%1.json").arg(FrameExporter::splitName(DatasetPart(it.key()))) : QStringLiteral("tasks.json");
        if (!ExportLoop::writeFile(root.filePath(name), QJsonDocument(it.value()).toJson(), &report))
            return report;
        report.outputs << name;
    }
    // The screen that belongs to these labels: Settings > Labeling Interface > Code.
    QString config = QStringLiteral("<View>\n  <Image name=\"image\" value=\"$image\" zoom=\"true\"/>\n");
    const auto control = [&](ShapeType type, const char *tag, const char *name) {
        if (!used.contains(type))
            return;
        config += QStringLiteral("  <%1 name=\"%2\" toName=\"image\">\n").arg(QLatin1String(tag), QLatin1String(name));
        for (const LabelClass &label : schema.classes())
            config += QStringLiteral("    <Label value=\"%1\" background=\"%2\"/>\n").arg(label.name.toHtmlEscaped(), label.color.name());
        config += QStringLiteral("  </%1>\n").arg(QLatin1String(tag));
    };
    control(ShapeType::Rect, "RectangleLabels", "box");
    control(ShapeType::Polygon, "PolygonLabels", "outline");
    control(ShapeType::Ellipse, "EllipseLabels", "ellipse");
    control(ShapeType::Keypoint, "KeyPointLabels", "point");
    if (!project.imageClasses().schema.classes().isEmpty()) {
        config += QStringLiteral("  <Choices name=\"class\" toName=\"image\" choice=\"%1\">\n").arg(project.imageClasses().onlyOne ? QStringLiteral("single") : QStringLiteral("multiple"));
        for (const LabelClass &label : project.imageClasses().schema.classes())
            config += QStringLiteral("    <Choice value=\"%1\"/>\n").arg(label.name.toHtmlEscaped());
        config += QStringLiteral("  </Choices>\n");
    }
    if (captions)
        config += QStringLiteral("  <TextArea name=\"caption\" toName=\"image\" editable=\"true\"/>\n");
    config += QStringLiteral("</View>\n");
    if (!ExportLoop::writeFile(root.filePath(QStringLiteral("labeling_config.xml")), config.toUtf8(), &report))
        return report;
    report.outputs << QStringLiteral("labeling_config.xml");
    report.note(QStringLiteral("In Label Studio, paste labeling_config.xml into the labeling interface, serve this folder as local files, then import the tasks."));
    if (report.skipped > 0)
        report.warn(QStringLiteral("%1 line(s) and skeleton(s) were left out: Label Studio has no such regions.").arg(report.skipped));
    report.ok = true;
    return report;
}
