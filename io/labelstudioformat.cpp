#include "labelstudioformat.h"

#include "datasetassembler.h"
#include "maskpolygons.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrlQuery>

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

        DatasetAssembler::Image &target = add(image);
        QVector<int> classes;
        for (const QJsonValue &value : std::as_const(results)) {
            const QJsonObject result = value.toObject();
            QJsonObject region = result["value"].toObject();
            region["original_width"] = result["original_width"];
            region["original_height"] = result["original_height"];
            const QString type = result["type"].toString();
            if (type == QLatin1String("choices") || type == QLatin1String("taxonomy")) {
                takeChoices(region["choices"], &classes);
            } else if (type == QLatin1String("textarea")) {
                takeCaption(region["text"], &target, predicted);
            } else {
                takeRegion(region, &target, predicted);
            }
        }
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
        for (auto it = task.constBegin(); it != task.constEnd(); ++it) {
            if (kOwn.contains(it.key()))
                continue;
            if (it->isArray() && it->toArray().first().isObject()) {
                for (const QJsonValue &region : it->toArray())
                    takeRegion(region.toObject(), &target, false);
            } else if (it->isObject()) {
                takeChoices((*it)[QLatin1String("choices")], &classes);
            } else if (it->isString() && !it->toString().contains(QLatin1Char('/'))) {
                takeChoices(*it, &classes);
            }
        }
        target.content.setImageClasses(classes);
    }

private:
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
        if (value.isString()) {
            if (!value.toString().isEmpty())
                classes->append(DatasetReading::imageClass(m_out, value.toString()));
            return;
        }
        for (const QJsonValue &choice : value.toArray()) {
            const QString name = choice.isArray() ? choice.toArray().last().toString() : choice.toString();
            if (!name.isEmpty())
                classes->append(DatasetReading::imageClass(m_out, name));
        }
    }

    static void takeCaption(const QJsonValue &value, DatasetAssembler::Image *target, bool predicted)
    {
        QVector<ImageText> texts = target->content.texts();
        const QJsonArray lines = value.isArray() ? value.toArray() : QJsonArray{value};
        for (const QJsonValue &line : lines) {
            ImageText text;
            text.text = line.toString().trimmed();
            if (predicted)
                text.origin = TextOrigin::fromModel(QString());
            if (!text.text.isEmpty())
                texts.append(text);
        }
        target->content.setTexts(texts);
    }

    // A shape. Positions are percent of the image.
    void takeRegion(const QJsonObject &region, DatasetAssembler::Image *target, bool predicted)
    {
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
            QVector<QPointF> ring;
            for (int k = 0; k < 32; ++k)
                ring.append(QPointF(x + rx * std::cos(k * M_PI / 16.0), y + ry * std::sin(k * M_PI / 16.0)));
            shapes.append(AnnoShape::makePolygon(ring, id));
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
        for (AnnoShape &shape : shapes) {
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
