#include "scalabelformat.h"

#include "cocorle.h"
#include "datasetassembler.h"
#include "maskpolygons.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace {

// A polygon's points. BDD100K marks each as "L", a corner, or "C", a control
// point: three in a row are the two handles and the end of a curve.
QVector<QPointF> flattened(const QVector<QPointF> &vertices, const QString &types)
{
    if (!types.contains(QLatin1Char('C')))
        return vertices;
    QVector<QPointF> points;
    for (int i = 0; i < vertices.size(); ++i) {
        const bool curve = types.mid(i, 3) == QLatin1String("CCC") && i + 2 < vertices.size()
                           && !points.isEmpty();
        if (!curve) {
            points.append(vertices.at(i));
            continue;
        }
        const QPointF a = points.last();
        const QPointF b = vertices.at(i);
        const QPointF c = vertices.at(i + 1);
        const QPointF d = vertices.at(i + 2);
        constexpr int kSteps = 8;
        for (int k = 1; k <= kSteps; ++k) {
            const double t = double(k) / kSteps;
            const double u = 1.0 - t;
            points.append(u * u * u * a + 3 * u * u * t * b + 3 * u * t * t * c + t * t * t * d);
        }
        i += 2;
    }
    return points;
}

struct Outline
{
    QVector<QPointF> points;
    bool closed = true;
};

QVector<Outline> outlinesOf(const QJsonArray &poly2d)
{
    QVector<Outline> outlines;
    // Older files give the points straight away, as [x, y, "L"].
    if (!poly2d.isEmpty() && poly2d.first().isArray()) {
        QVector<QPointF> vertices;
        QString types;
        for (const QJsonValue &v : poly2d) {
            vertices.append(QPointF(v[0].toDouble(), v[1].toDouble()));
            types += v[2].toString(QStringLiteral("L")).left(1);
        }
        outlines.append({flattened(vertices, types), true});
        return outlines;
    }
    for (const QJsonValue &part : poly2d) {
        QVector<QPointF> vertices;
        for (const QJsonValue &v : part[QLatin1String("vertices")].toArray())
            vertices.append(QPointF(v[0].toDouble(), v[1].toDouble()));
        outlines.append({flattened(vertices, part[QLatin1String("types")].toString()),
                         part[QLatin1String("closed")].toBool(true)});
    }
    return outlines;
}

} // namespace

QVector<DatasetSource> ScalabelFormat::detect(const FolderScan &scan) const
{
    QMap<QString, QStringList> sets;
    const QMap<QString, QStringList> byFolder = scan.files(QStringLiteral("json"));
    for (auto it = byFolder.constBegin(); it != byFolder.constEnd(); ++it) {
        if (it->size() > 50 && scan.jsonKind(DatasetPath::join(it.key(), it->first())) != JsonKind::Scalabel)
            continue;
        for (const QString &name : it.value()) {
            const QString path = DatasetPath::join(it.key(), name);
            if (scan.jsonKind(path) == JsonKind::Scalabel)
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
        // The same objects are often there as run lengths too, which would only
        // have to be traced back into polygons.
        source.confidence = it.key().contains(QLatin1String("rle")) ? 70 : 80;
        found.append(source);
    }
    return found;
}

IoReport ScalabelFormat::importDataset(const ImportOptions &options, ImportedDataset *out) const
{
    IoReport report;
    DatasetAssembler assembler(options, out, &report);
    const DatasetReading::SingleFiles files = DatasetReading::singleFiles(options, assembler.scan());
    int runLength = 0;
    int nothingUsable = 0;
    int boxesFromPolygons = 0;
    int nextTrack = 0;
    int nextGroup = 0;
    for (int f = 0; f < files.absolute.size(); ++f) {
        if (!options.keepGoing(f, int(files.absolute.size()))) {
            report.fail(QStringLiteral("Cancelled."));
            return report;
        }
        QFile file(files.absolute.at(f));
        QJsonParseError parseError;
        const QJsonDocument doc = file.open(QIODevice::ReadOnly)
                                      ? QJsonDocument::fromJson(file.readAll(), &parseError)
                                      : QJsonDocument();
        const QJsonArray frames = doc.isArray() ? doc.array() : doc.object()["frames"].toArray();
        if (frames.isEmpty()) {
            report.fail(QStringLiteral("%1 holds no BDD100K labels.").arg(files.relative.at(f)));
            return report;
        }

        // Track ids are strings that count per video.
        QHash<QString, int> tracks;
        for (const QJsonValue &value : frames) {
            const QJsonObject frame = value.toObject();
            DatasetAssembler::Image &image = assembler.add(frame["name"].toString(), files.relative.at(f));
            const QJsonObject size = frame["size"].toObject();
            image.declaredSize = QSize(size["width"].toInt(), size["height"].toInt());
            const QString video = frame["videoName"].toString();

            QVector<int> classes;
            const QJsonObject about = frame["attributes"].toObject();
            for (const QJsonValue &attribute : about) {   // weather, scene, timeofday
                const QString name = attribute.toString();
                if (!name.isEmpty() && name != QLatin1String("undefined"))
                    classes.append(DatasetReading::imageClass(out, name));
            }
            image.content.setImageClasses(classes);

            for (const QJsonValue &labelValue : frame["labels"].toArray()) {
                const QJsonObject label = labelValue.toObject();
                const int labelId = out->schema.ensureClass(label["category"].toString(QStringLiteral("object")));
                QVariantMap attributes;
                const QJsonObject given = label["attributes"].toObject();
                for (auto it = given.constBegin(); it != given.constEnd(); ++it) {
                    // "occluded": false on every box says nothing.
                    if (!it->isNull() && *it != QJsonValue(false) && it->toString() != QLatin1String("none"))
                        attributes.insert(it.key(), it->toVariant());
                }
                if (attributes.take(QStringLiteral("crowd")).toBool())
                    attributes.insert(QLatin1String(ShapeAttribute::kCrowd), 1);

                QVector<AnnoShape> shapes;
                const QJsonObject box = label["box2d"].toObject();
                const QJsonObject rle = label["rle"].toObject();
                const QVector<Outline> outlines = outlinesOf(label["poly2d"].toArray());
                if (!outlines.isEmpty()) {
                    for (const Outline &outline : outlines) {
                        if (!outline.closed && outline.points.size() >= 2) {
                            shapes.append(AnnoShape::makePolyline(outline.points, labelId));
                        } else if (outline.points.size() >= 3) {
                            FrameAnnotations one;
                            DatasetReading::addOutline(&one, outline.points, labelId, &boxesFromPolygons);
                            shapes += one.shapes();
                        }
                    }
                } else if (!rle.isEmpty()) {
                    const QJsonArray dims = rle["size"].toArray();
                    bool ok = false;
                    const QVector<quint32> runs = CocoRle::decodeCounts(rle["counts"], &ok);
                    const int height = dims.at(0).toInt();
                    const int width = dims.at(1).toInt();
                    const QByteArray mask = ok ? CocoRle::toMask(runs, width, height, &ok) : QByteArray();
                    if (ok) {
                        for (const QVector<QPointF> &ring :
                             MaskPolygons::ringsWithHoles(mask, width, height, 4.0))
                            shapes.append(AnnoShape::makePolygon(ring, labelId));
                        ++runLength;
                    }
                } else if (!box.isEmpty()) {
                    shapes.append(AnnoShape::makeRect(
                        QRectF(QPointF(box["x1"].toDouble(), box["y1"].toDouble()),
                               QPointF(box["x2"].toDouble(), box["y2"].toDouble())).normalized(),
                        labelId));
                }
                if (shapes.isEmpty()) {
                    ++nothingUsable;
                    continue;
                }
                if (shapes.size() > 1) {
                    attributes.insert(QLatin1String(ShapeAttribute::kObjectGroup),
                                      QString::number(++nextGroup));
                }
                int track = -1;
                if (!video.isEmpty() && shapes.size() == 1) {
                    const QString key = video + QLatin1Char('/') + label["id"].toVariant().toString();
                    if (!tracks.contains(key))
                        tracks.insert(key, nextTrack++);
                    track = tracks.value(key);
                }
                for (AnnoShape &shape : shapes) {
                    shape.setTrackId(track);
                    if (!attributes.isEmpty())
                        shape.setAttributes(attributes);
                    image.content.addShape(shape);
                }
            }
        }
    }
    if (!assembler.finish(true))
        return report;
    if (runLength > 0)
        report.warn(QStringLiteral("%1 RLE mask(s) were traced into polygons.").arg(runLength));
    if (nothingUsable > 0) {
        report.warn(QStringLiteral("%1 label(s) without a box, outline or mask were skipped.")
                        .arg(nothingUsable));
    }
    return report;
}
