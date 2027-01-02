#include "nuimagesformat.h"

#include "cocorle.h"
#include "datasetassembler.h"
#include "exportloop.h"
#include "folderscan.h"
#include "frameexporter.h"
#include "imageobjects.h"
#include "iogeometry.h"
#include "maskpolygons.h"
#include "parallelfor.h"

#include "../core/fileio.h"
#include "../core/imagefoldersource.h"
#include "../core/project.h"
#include "../remote/remotedisk.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>

namespace {

const QString kCameras = QStringLiteral("cameras");
const QString kClasses = QStringLiteral("classes");
const QString kMore = QStringLiteral("more");
const QString kOfficial = QStringLiteral("official");
const QString kBetween = QStringLiteral("frames_between");

// What is known of an image, as fields of it.
const QString kCamera = QStringLiteral("camera");
const QString kPlace = QStringLiteral("place");
const QString kRecorded = QStringLiteral("recorded");
const QString kHour = QStringLiteral("hour");
const QString kCar = QStringLiteral("car");
const QString kSpeed = QStringLiteral("speed (m/s)");

const QStringList &channels()
{
    static const QStringList kAll{"CAM_FRONT", "CAM_FRONT_LEFT", "CAM_FRONT_RIGHT", "CAM_BACK", "CAM_BACK_LEFT", "CAM_BACK_RIGHT"};
    return kAll;
}

// "CAM_FRONT_LEFT" -> "front left"
QString cameraName(const QString &channel)
{
    QString name = channel;
    if (name.startsWith(QLatin1String("CAM_")))
        name.remove(0, 4);
    return name.toLower().replace(QLatin1Char('_'), QLatin1Char(' '));
}

// The colours of the devkit.
QColor officialColour(const QString &name)
{
    static const QHash<QString, QColor> kColours{
        {"animal", QColor(70, 130, 180)}, {"human.pedestrian.adult", QColor(0, 0, 230)}, {"human.pedestrian.child", QColor(135, 206, 235)},
        {"human.pedestrian.construction_worker", QColor(100, 149, 237)}, {"human.pedestrian.personal_mobility", QColor(219, 112, 147)},
        {"human.pedestrian.police_officer", QColor(0, 0, 128)}, {"human.pedestrian.stroller", QColor(240, 128, 128)},
        {"human.pedestrian.wheelchair", QColor(138, 43, 226)}, {"movable_object.barrier", QColor(112, 128, 144)},
        {"movable_object.debris", QColor(210, 105, 30)}, {"movable_object.pushable_pullable", QColor(105, 105, 105)},
        {"movable_object.trafficcone", QColor(47, 79, 79)}, {"static_object.bicycle_rack", QColor(188, 143, 143)},
        {"vehicle.bicycle", QColor(220, 20, 60)}, {"vehicle.bus.bendy", QColor(255, 127, 80)}, {"vehicle.bus.rigid", QColor(255, 69, 0)},
        {"vehicle.car", QColor(255, 158, 0)}, {"vehicle.construction", QColor(233, 150, 70)}, {"vehicle.emergency.ambulance", QColor(255, 83, 0)},
        {"vehicle.emergency.police", QColor(255, 215, 0)}, {"vehicle.motorcycle", QColor(255, 61, 99)}, {"vehicle.trailer", QColor(255, 140, 0)},
        {"vehicle.truck", QColor(255, 99, 71)}, {"flat.driveable_surface", QColor(0, 207, 191)}, {"vehicle.ego", QColor(255, 240, 245)},
        // The ten of the scores, each like the commonest class in it.
        {"car", QColor(255, 158, 0)}, {"truck", QColor(255, 99, 71)}, {"bus", QColor(255, 69, 0)}, {"trailer", QColor(255, 140, 0)},
        {"construction_vehicle", QColor(233, 150, 70)}, {"pedestrian", QColor(0, 0, 230)}, {"motorcycle", QColor(255, 61, 99)},
        {"bicycle", QColor(220, 20, 60)}, {"traffic_cone", QColor(47, 79, 79)}, {"barrier", QColor(112, 128, 144)}};
    return kColours.value(name);
}

bool isTables(const QDir &folder)
{
    return folder.exists(QStringLiteral("object_ann.json")) && folder.exists(QStringLiteral("sample_data.json")) && folder.exists(QStringLiteral("sample.json"));
}

// "v1.0-val" -> "val"
QString versionName(const QString &folder)
{
    static const QRegularExpression kNumber(QStringLiteral("^v\\d+(\\.\\d+)*[-_]"));
    QString name = folder.section(QLatin1Char('/'), -1);
    name.remove(kNumber);
    return name.isEmpty() ? folder : name;
}

// ---- reading a table row by row ----------------------------------------------------------------

// Hands over the objects of a list, as text, a few thousand at a time. What is in them may be as
// deep as it likes.
class Rows
{
public:
    explicit Rows(const QString &path) : m_file(path) {}

    bool open() { return m_file.open(QIODevice::ReadOnly); }
    qint64 size() const { return m_file.size(); }
    qint64 read() const { return m_read; }
    bool isBroken() const { return m_broken; }

    // Empty at the end.
    QVector<QByteArray> next()
    {
        QVector<QByteArray> rows;
        while (rows.size() < kTogether && !m_ended) {
            if (m_at >= m_piece.size()) {
                if (m_depth == 2)
                    m_row += m_piece.mid(m_from);
                m_from = 0;
                m_at = 0;
                m_piece = m_file.read(kPiece);
                m_read += m_piece.size();
                if (m_piece.isEmpty()) {
                    m_ended = true;
                    m_broken = true;     // the list has not come to its end
                    break;
                }
            }
            take(&rows);
        }
        return rows;
    }

private:
    static constexpr int kTogether = 4000;
    static constexpr qint64 kPiece = 4 << 20;

    void take(QVector<QByteArray> *rows)
    {
        const char *data = m_piece.constData();
        const qsizetype size = m_piece.size();
        for (; m_at < size; ++m_at) {
            const char c = data[m_at];
            if (m_inText) {
                if (m_escaped)
                    m_escaped = false;
                else if (c == '\\')
                    m_escaped = true;
                else if (c == '"')
                    m_inText = false;
                continue;
            }
            if (c == '"') {
                m_inText = true;
            } else if (c == '{' || c == '[') {
                // Depth 1 is the list, 2 is in a row; deeper levels are counted apart.
                if (m_depth == 0 && c != '[') {
                    m_ended = m_broken = true;
                    return;
                }
                if (m_depth == 2) {
                    ++m_deeper;
                } else if (++m_depth == 2) {
                    m_from = m_at;
                    m_row.clear();
                }
            } else if (c == '}' || c == ']') {
                if (m_depth == 2 && m_deeper > 0) {
                    --m_deeper;
                } else if (m_depth == 2) {
                    m_depth = 1;
                    rows->append(m_row + m_piece.mid(m_from, m_at + 1 - m_from));
                    m_row.clear();
                    if (rows->size() >= kTogether) {
                        ++m_at;
                        return;
                    }
                } else if (m_depth <= 1) {
                    m_ended = true;
                    return;
                }
            }
        }
    }

    QFile m_file;
    QByteArray m_piece;
    QByteArray m_row;        // the beginning of a row that goes on in the next piece
    qsizetype m_at = 0;
    qsizetype m_from = 0;
    qint64 m_read = 0;
    int m_depth = 0;
    int m_deeper = 0;
    bool m_inText = false;
    bool m_escaped = false;
    bool m_ended = false;
    bool m_broken = false;
};

// Where the reading of all tables stands, in megabytes.
struct Reading
{
    const ImportOptions &options;
    IoReport *report;
    qint64 all = 0;
    qint64 before = 0;

    bool goesOn(qint64 here) const { return options.keepGoing(int((before + here) >> 20), std::max(1, int(all >> 20))); }

    // `work` makes something of a row, several at a time; `take` gets the results in order.
    template<typename Made>
    bool table(const QString &path, const std::function<Made(const QJsonObject &)> &work, const std::function<void(Made &)> &take)
    {
        Rows rows(path);
        if (!rows.open()) {
            report->fail(QStringLiteral("Could not read ") + QDir::toNativeSeparators(path));
            return false;
        }
        int unreadable = 0;
        for (QVector<QByteArray> texts = rows.next(); !texts.isEmpty(); texts = rows.next()) {
            std::vector<Made> made(size_t(texts.size()));
            std::vector<char> good(size_t(texts.size()), 0);
            const QByteArray *text = texts.constData();
            parallelFor(int(texts.size()), [&](int i) {
                const QJsonDocument row = QJsonDocument::fromJson(text[i]);
                if (!row.isObject())
                    return;
                made[size_t(i)] = work(row.object());
                good[size_t(i)] = 1;
            });
            for (size_t i = 0; i < made.size(); ++i) {
                if (good[i])
                    take(made[i]);
                else
                    ++unreadable;
            }
            if (!goesOn(rows.read())) {
                report->fail(QStringLiteral("Cancelled."));
                return false;
            }
        }
        before += rows.size();
        const QString name = DatasetPath::folderOf(path).section(QLatin1Char('/'), -1) + QLatin1Char('/') + path.section(QLatin1Char('/'), -1);
        if (rows.isBroken())
            report->problems.append(QStringLiteral("%1: it ends in the middle or is no list; what could be read was taken").arg(name));
        if (unreadable > 0)
            report->problems.append(QStringLiteral("%1: %2 row(s) could not be read").arg(name).arg(unreadable));
        return true;
    }
};

// A small table, by its tokens.
std::optional<QHash<QString, QJsonObject>> small(Reading *reading, const QString &path, QVector<QJsonObject> *inOrder = nullptr)
{
    QHash<QString, QJsonObject> all;
    const bool ok = reading->table<QJsonObject>(path, [](const QJsonObject &row) { return row; }, [&](QJsonObject &row) {
        all.insert(row.value(QLatin1String("token")).toString(), row);
        if (inOrder)
            inOrder->append(row);
    });
    return ok ? std::optional(all) : std::nullopt;
}

// An image as sample_data.json has it.
struct Picture
{
    QString token;
    QString sample;
    QString sensor;      // the calibrated one
    QString pose;
    QString file;
    QSize size;
    qint64 time = 0;
    bool isKey = false;
};

// An object or a surface, its outline traced.
struct Thing
{
    QString token;
    QString image;
    QString category;
    QStringList properties;
    QRectF box;
    QVector<QVector<QPointF>> rings;
    bool broken = false;      // a mask that cannot be read
};

// The mask is COCO's compressed one, in base64. Only the part around the object is unpacked:
// most are small, and the images are not.
void trace(const QJsonObject &mask, Thing *thing)
{
    const QJsonArray size = mask.value(QLatin1String("size")).toArray();
    const int height = size.at(0).toInt(), width = size.at(1).toInt();
    bool ok = false;
    const QByteArray packed = QByteArray::fromBase64(mask.value(QLatin1String("counts")).toString().toLatin1());
    const QVector<quint32> runs = CocoRle::decodeCounts(QString::fromLatin1(packed), &ok);
    QRect part;
    const QByteArray pixels = ok ? CocoRle::toCrop(runs, width, height, &part, &ok) : QByteArray();
    if (!ok) {
        thing->broken = true;
        return;
    }
    if (part.isEmpty())
        return;
    thing->rings = MaskPolygons::ringsWithHoles(pixels, part.width(), part.height(), 4.0);
    for (QVector<QPointF> &ring : thing->rings) {
        for (QPointF &p : ring)
            p += part.topLeft();
    }
}

Thing thingOf(const QJsonObject &row, const QHash<QString, DatasetAssembler::Image *> &images, const QHash<QString, int> &classes)
{
    Thing thing;
    thing.image = row.value(QLatin1String("sample_data_token")).toString();
    thing.category = row.value(QLatin1String("category_token")).toString();
    // Of a camera or a class that is not wanted.
    if (!images.contains(thing.image) || classes.value(thing.category, 0) < 0)
        return thing;
    thing.token = row.value(QLatin1String("token")).toString();
    for (const QJsonValue &one : row.value(QLatin1String("attribute_tokens")).toArray())
        thing.properties << one.toString();
    const QJsonArray box = row.value(QLatin1String("bbox")).toArray();
    if (box.size() == 4)
        thing.box = QRectF(QPointF(box.at(0).toDouble(), box.at(1).toDouble()), QPointF(box.at(2).toDouble(), box.at(3).toDouble()));
    if (const QJsonObject mask = row.value(QLatin1String("mask")).toObject(); !mask.isEmpty())
        trace(mask, &thing);
    return thing;
}

// "pedestrian.moving" -> "pedestrian", "moving"; "vehicle_light.emergency.flashing" ->
// "vehicle_light.emergency", "flashing"
QPair<QString, QString> propertyOf(const QString &name)
{
    const int dot = int(name.lastIndexOf(QLatin1Char('.')));
    return dot < 0 ? QPair<QString, QString>{name, QStringLiteral("yes")} : QPair<QString, QString>{name.left(dot), name.mid(dot + 1)};
}

// The time where the car was. The names of the recordings end in how far that is from UTC.
QDateTime localTime(qint64 microseconds, const QString &recording)
{
    static const QRegularExpression kZone(QStringLiteral("([+-])(\\d{2})(\\d{2})$"));
    int seconds = 0;
    if (const QRegularExpressionMatch zone = kZone.match(recording); zone.hasMatch())
        seconds = (zone.captured(2).toInt() * 3600 + zone.captured(3).toInt() * 60) * (zone.captured(1) == QLatin1String("-") ? -1 : 1);
    return QDateTime::fromMSecsSinceEpoch(microseconds / 1000, QTimeZone::UTC).addSecs(seconds);
}

struct Counts
{
    int onlyBoxes = 0;      // no outline, or too small for one
    int brokenMasks = 0;
    int withoutPlace = 0;
    int ofOtherClasses = 0;
    int missing = 0;
    int between = 0;
    int wholeBoxes = 0;
};

// What all the versions of a dataset share while they are read.
struct Read
{
    Reading reading;
    DatasetAssembler *assembler;
    ImportedDataset *out;
    const FolderScan &scan;
    QSet<QString> cameras;       // channels; empty: all of them
    bool official = false;
    bool between = false;
    Counts counts;
    QMap<QString, QStringList> choices;             // the values of the properties
    QHash<int, QMap<QString, int>> propertiesOf;    // by class, those that it has
    QStringList places, cars;
};

bool readVersion(Read *read, const QString &folder)
{
    Reading &reading = read->reading;
    IoReport *report = reading.report;
    const QString at = read->scan.absolute(folder) + QLatin1Char('/');
    const QString labelFile = folder + QStringLiteral("/object_ann.json");
    const auto text = [](const QJsonObject &row, const char *key) { return row.value(QLatin1String(key)).toString(); };

    // ---- what the tokens stand for
    QVector<QJsonObject> categoryRows, attributeRows;
    const auto categories = small(&reading, at + QStringLiteral("category.json"), &categoryRows);
    const auto attributes = categories ? small(&reading, at + QStringLiteral("attribute.json"), &attributeRows) : std::nullopt;
    const auto sensors = attributes ? small(&reading, at + QStringLiteral("sensor.json")) : std::nullopt;
    const auto logs = sensors ? small(&reading, at + QStringLiteral("log.json")) : std::nullopt;
    if (!logs)
        return false;
    QHash<QString, QString> channelOf;      // of a calibrated sensor
    if (!reading.table<QPair<QString, QString>>(at + QStringLiteral("calibrated_sensor.json"), [&](const QJsonObject &row) {
            return QPair<QString, QString>{text(row, "token"), text(sensors->value(text(row, "sensor_token")), "channel")};
        }, [&](QPair<QString, QString> &one) { channelOf.insert(one.first, one.second); }))
        return false;

    QHash<QString, int> classOf;            // by token; -1 for one that is not wanted
    for (const QJsonObject &row : std::as_const(categoryRows)) {
        const QString name = text(row, "name");
        const QString as = read->official ? NuImages::officialClass(name) : name;
        int id = -1;
        if (!as.isEmpty()) {
            id = read->out->schema.ensureClass(as, RectShapeFlag | PolygonShapeFlag);
            if (const QColor colour = officialColour(as); colour.isValid())
                read->out->schema.setClassColor(id, colour);
        }
        classOf.insert(text(row, "token"), id);
    }
    QHash<QString, QPair<QString, QString>> property;
    for (const QJsonObject &row : std::as_const(attributeRows)) {
        const QPair<QString, QString> one = propertyOf(text(row, "name"));
        property.insert(text(row, "token"), one);
        if (QStringList &values = read->choices[one.first]; !values.contains(one.second))
            values << one.second;
    }

    // ---- the images
    struct Sample { QString key; QString log; qint64 time = 0; };
    QHash<QString, Sample> samples;
    if (!reading.table<QPair<QString, Sample>>(at + QStringLiteral("sample.json"), [&](const QJsonObject &row) {
            return QPair<QString, Sample>{text(row, "token"), {text(row, "key_camera_token"), text(row, "log_token"), row.value(QLatin1String("timestamp")).toInteger()}};
        }, [&](QPair<QString, Sample> &one) { samples.insert(one.first, one.second); }))
        return false;

    struct Clip { Picture key; QVector<Picture> between; };
    QHash<QString, Clip> clips;             // by sample
    if (!reading.table<Picture>(at + QStringLiteral("sample_data.json"), [&](const QJsonObject &row) {
            Picture one;
            one.sample = text(row, "sample_token");
            one.token = text(row, "token");
            one.isKey = samples.value(one.sample).key == one.token;
            if (!one.isKey && !read->between)
                return one;
            one.sensor = text(row, "calibrated_sensor_token");
            one.pose = one.isKey ? text(row, "ego_pose_token") : QString();
            one.file = DatasetPath::inside(text(row, "filename"));
            one.size = QSize(row.value(QLatin1String("width")).toInt(), row.value(QLatin1String("height")).toInt());
            one.time = row.value(QLatin1String("timestamp")).toInteger();
            return one;
        }, [&](Picture &one) {
            if (one.file.isEmpty())
                return;
            QString channel = channelOf.value(one.sensor);
            if (channel.isEmpty())
                channel = one.file.section(QLatin1Char('/'), -2, -2);
            if (!read->cameras.isEmpty() && !read->cameras.contains(channel))
                return;
            one.sensor = channel;
            if (one.isKey)
                clips[one.sample].key = one;
            else
                clips[one.sample].between.append(one);
        }))
        return false;

    // How fast the car was, for the images that are wanted.
    QHash<QString, double> speedOf;
    if (QFile::exists(at + QStringLiteral("ego_pose.json"))) {
        QSet<QString> wanted;
        for (const Clip &clip : std::as_const(clips))
            wanted.insert(clip.key.pose);
        if (!reading.table<QPair<QString, double>>(at + QStringLiteral("ego_pose.json"), [&](const QJsonObject &row) {
                const QString token = text(row, "token");
                return wanted.contains(token) ? QPair<QString, double>{token, row.value(QLatin1String("speed")).toDouble(-1.0)} : QPair<QString, double>{QString(), -1.0};
            }, [&](QPair<QString, double> &one) {
                if (!one.first.isEmpty() && one.second >= 0.0)
                    speedOf.insert(one.first, one.second);
            }))
            return false;
    }

    // Frames between that are not on the disk: the archives are fetched one by one.
    QHash<QString, QSet<QString>> there;
    if (read->between) {
        QSet<QString> folders;
        for (const Clip &clip : std::as_const(clips)) {
            for (const Picture &one : clip.between)
                folders.insert(DatasetPath::folderOf(one.file));
        }
        for (const QString &one : std::as_const(folders)) {
            if (!reading.goesOn(0)) {
                report->fail(QStringLiteral("Cancelled."));
                return false;
            }
            const QStringList names = QDir(read->scan.absolute(one)).entryList(QDir::Files, QDir::Unsorted);
            there.insert(one, QSet<QString>(names.cbegin(), names.cend()));
        }
    }

    // By recording and time, so that neighbours are neighbours.
    QVector<const Clip *> ordered;
    for (auto it = clips.constBegin(); it != clips.constEnd(); ++it) {
        if (!it->key.token.isEmpty())
            ordered.append(&it.value());
    }
    const auto recordingOf = [&](const Clip *clip) { return text(logs->value(samples.value(clip->key.sample).log), "logfile"); };
    QHash<const Clip *, QString> recording;
    for (const Clip *clip : std::as_const(ordered))
        recording.insert(clip, recordingOf(clip));
    std::sort(ordered.begin(), ordered.end(), [&](const Clip *a, const Clip *b) {
        const QString &one = recording[a], &other = recording[b];
        return one != other ? one < other : a->key.time != b->key.time ? a->key.time < b->key.time : a->key.file < b->key.file;
    });

    const std::optional<DatasetPart> part = DatasetPath::partOf(versionName(folder));
    QHash<QString, DatasetAssembler::Image *> images;
    for (const Clip *clip : std::as_const(ordered)) {
        QVector<const Picture *> row{&clip->key};
        for (const Picture &one : clip->between)
            row.append(&one);
        std::sort(row.begin(), row.end(), [](const Picture *a, const Picture *b) { return a->time < b->time; });
        for (const Picture *one : std::as_const(row)) {
            if (one->isKey ? !read->scan.hasImage(one->file) : !there.value(DatasetPath::folderOf(one->file)).contains(one->file.section(QLatin1Char('/'), -1))) {
                ++read->counts.missing;
                continue;
            }
            DatasetAssembler::Image &image = read->assembler->add(one->file, labelFile);
            image.declaredSize = one->size;
            image.part = part;
            if (!one->isKey) {
                ++read->counts.between;
                continue;
            }
            images.insert(one->token, &image);
            const QJsonObject log = logs->value(samples.value(one->sample).log);
            const QDateTime when = localTime(one->time, recording.value(clip));
            QVariantMap fields{{kCamera, cameraName(one->sensor)}};
            if (one->time > 0) {
                fields.insert(kRecorded, when.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
                fields.insert(kHour, when.time().hour());
            }
            if (const QString place = text(log, "location"); !place.isEmpty()) {
                fields.insert(kPlace, place);
                if (!read->places.contains(place))
                    read->places << place;
            }
            if (const QString car = text(log, "vehicle"); !car.isEmpty()) {
                fields.insert(kCar, car);
                if (!read->cars.contains(car))
                    read->cars << car;
            }
            if (const auto speed = speedOf.constFind(one->pose); speed != speedOf.constEnd())
                fields.insert(kSpeed, std::round(speed.value() * 100.0) / 100.0);
            image.content.setFields(fields);
        }
    }

    // ---- objects and surfaces
    QHash<QStringList, QVariantMap> shared;      // most objects have one of a few sets of properties
    bool anyLabels = false;
    const auto take = [&](Thing &thing) {
        anyLabels = true;
        DatasetAssembler::Image *image = images.value(thing.image);
        if (!image)
            return;
        const int label = classOf.value(thing.category, -1);
        if (label < 0) {
            ++read->counts.ofOtherClasses;
            return;
        }
        read->counts.brokenMasks += thing.broken ? 1 : 0;
        auto known = shared.constFind(thing.properties);
        if (known == shared.constEnd()) {
            QVariantMap values;
            for (const QString &token : std::as_const(thing.properties)) {
                if (const auto one = property.constFind(token); one != property.constEnd())
                    values.insert(one->first, one->second);
            }
            known = shared.insert(thing.properties, values);
        }
        QVariantMap values = known.value();
        for (auto it = values.constBegin(); it != values.constEnd(); ++it)
            ++read->propertiesOf[label][it.key()];
        QVector<AnnoShape> pieces;
        for (const QVector<QPointF> &ring : std::as_const(thing.rings))
            pieces.append(AnnoShape::makePolygon(ring, label));
        if (pieces.isEmpty()) {
            if (!IoGeometry::isExportableRect(thing.box)) {
                ++read->counts.withoutPlace;
                return;
            }
            pieces.append(AnnoShape::makeRect(thing.box, label));
            ++read->counts.onlyBoxes;
        }
        if (pieces.size() > 1)
            values.insert(QLatin1String(ShapeAttribute::kObjectGroup), thing.token);
        for (int k = 0; k < pieces.size(); ++k) {
            AnnoShape &shape = pieces[k];
            shape.setId(k == 0 ? thing.token : QStringLiteral("%1#%2").arg(thing.token).arg(k));
            if (!values.isEmpty())
                shape.setAttributes(values);
            if (shape.type() == ShapeType::Polygon && !thing.box.isEmpty())
                SkeletonBox::keep(&shape, thing.box, image->declaredSize);
            image->content.addShape(shape);
        }
        read->counts.wholeBoxes += !thing.box.isEmpty() && !thing.rings.isEmpty() ? 1 : 0;
    };
    const auto work = [&](const QJsonObject &row) { return thingOf(row, images, classOf); };
    // Surfaces first: they lie under the objects. The official classes have none of them.
    if (!read->official && QFile::exists(at + QStringLiteral("surface_ann.json")) && !reading.table<Thing>(at + QStringLiteral("surface_ann.json"), work, take))
        return false;
    if (!reading.table<Thing>(at + QStringLiteral("object_ann.json"), work, take))
        return false;
    // Each of these images was looked at by people, so one without objects has none. The labels
    // of the test images are kept back by the makers.
    if (anyLabels) {
        for (DatasetAssembler::Image *image : std::as_const(images))
            image->content.setBoxesComplete(true);
    }
    return true;
}

} // namespace

namespace NuImages {

QStringList unlabelledFolders(const QString &root)
{
    const QDir folder(root);
    if (!folder.exists(QStringLiteral("sweeps")) || !folder.exists(QStringLiteral("samples")))
        return {};
    for (const QString &name : folder.entryList({QStringLiteral("v*")}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (isTables(QDir(folder.filePath(name))))
            return {QStringLiteral("sweeps")};
    }
    return {};
}

QString datasetOf(const QString &tables)
{
    QDir folder(tables);
    if (!isTables(folder) || !folder.cdUp() || !folder.exists(QStringLiteral("samples")))
        return QString();
    return folder.absolutePath();
}

QString officialClass(const QString &name)
{
    static const QHash<QString, QString> kOf{
        {"movable_object.barrier", "barrier"}, {"vehicle.bicycle", "bicycle"}, {"vehicle.bus.bendy", "bus"}, {"vehicle.bus.rigid", "bus"},
        {"vehicle.car", "car"}, {"vehicle.construction", "construction_vehicle"}, {"vehicle.motorcycle", "motorcycle"},
        {"human.pedestrian.adult", "pedestrian"}, {"human.pedestrian.child", "pedestrian"}, {"human.pedestrian.construction_worker", "pedestrian"},
        {"human.pedestrian.police_officer", "pedestrian"}, {"movable_object.trafficcone", "traffic_cone"}, {"vehicle.trailer", "trailer"},
        {"vehicle.truck", "truck"}};
    return kOf.value(name);
}

} // namespace NuImages

QVector<DatasetSource> NuImagesFormat::detect(const FolderScan &scan) const
{
    const QMap<QString, QStringList> files = scan.files(QStringLiteral("json"));
    QStringList folders;
    for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
        if (!it.key().isEmpty() && it->contains(QStringLiteral("object_ann.json")) && it->contains(QStringLiteral("sample_data.json")) && it->contains(QStringLiteral("sample.json")))
            folders << it.key();
    }
    if (folders.isEmpty())
        return {};
    // The smallest first: it is read as soon as the folder is opened.
    QHash<QString, qint64> size;
    for (const QString &folder : std::as_const(folders))
        size.insert(folder, QFileInfo(scan.absolute(folder + QStringLiteral("/object_ann.json"))).size() + QFileInfo(scan.absolute(folder + QStringLiteral("/sample_data.json"))).size());
    // Without labels it comes last.
    const auto weight = [&](const QString &folder) { return size.value(folder) + (QFileInfo(scan.absolute(folder + QStringLiteral("/object_ann.json"))).size() < 10 ? qint64(1) << 50 : 0); };
    std::stable_sort(folders.begin(), folders.end(), [&](const QString &a, const QString &b) { return weight(a) < weight(b); });

    ImportChoice classes{kClasses, QStringLiteral("Classes:"), QStringLiteral("The official scores put the fine classes together and leave out animals, debris, strollers, emergency vehicles and a few others, and the surfaces."),
                         {QStringLiteral("all"), kOfficial}, {QStringLiteral("All, with road and own car"), QStringLiteral("The 10 of the official scores")}, false, {QStringLiteral("all")}};
    ImportChoice cameras{kCameras, QStringLiteral("Cameras:"), QStringLiteral("The cameras on the car whose images are loaded"), channels(), {}, true, channels()};
    for (const QString &channel : channels())
        cameras.shown << cameraName(channel);
    ImportChoice more{kMore, QStringLiteral("More images:"), QStringLiteral("Up to 12 images before and after each labelled one, half a second apart. They have no labels, and there are twelve times as many of them."),
                      {kBetween}, {QStringLiteral("The unlabelled frames around each image")}, true, {}};

    QVector<DatasetSource> found;
    const auto offer = [&](const QStringList &of, const QString &name) {
        DatasetSource source;
        source.formatId = id();
        source.name = name;
        source.files = of;
        source.labelFileCount = int(of.size()) * 2;
        source.confidence = std::max(91, 99 - int(found.size()));
        source.choices = {classes, cameras, more};
        found.append(source);
    };
    for (const QString &folder : std::as_const(folders))
        offer({folder}, versionName(folder));
    // The parts of the one dataset together. The mini version repeats images of them.
    QMap<DatasetPart, QString> parts;
    for (const QString &folder : std::as_const(folders)) {
        if (const std::optional<DatasetPart> part = DatasetPath::partOf(versionName(folder)); part && !parts.contains(*part))
            parts.insert(*part, folder);
    }
    if (parts.contains(DatasetPart::Train) && parts.contains(DatasetPart::Val)) {
        offer({parts.value(DatasetPart::Train), parts.value(DatasetPart::Val)}, QStringLiteral("train and val"));
        if (parts.contains(DatasetPart::Test))
            offer({parts.value(DatasetPart::Train), parts.value(DatasetPart::Val), parts.value(DatasetPart::Test)}, QStringLiteral("train, val and test"));
    }
    return found;
}

IoReport NuImagesFormat::importDataset(const ImportOptions &given, ImportedDataset *out) const
{
    IoReport report;
    if (!out) {
        report.fail(QStringLiteral("Internal error: no destination for imported data."));
        return report;
    }
    ImportOptions options = given;
    if (!options.scan) {
        if (const QString whole = NuImages::datasetOf(options.path); !whole.isEmpty()) {
            // One of the folders with tables.
            const QString name = QDir(options.path).dirName();
            options.path = whole;
            options.scan = FolderScan::read(whole, options.progress);
            const QVector<DatasetSource> all = options.scan ? detect(*options.scan) : QVector<DatasetSource>();
            for (const DatasetSource &one : all) {
                if (one.files == QStringList{name})
                    options.source = one;
            }
        } else {
            const std::optional<ImportOptions> made = DatasetReading::withDetectedSource(options, *this, &report);
            if (!made)
                return report;
            options = *made;
        }
        if (!options.scan) {
            report.fail(QStringLiteral("Cancelled."));
            return report;
        }
    }

    DatasetAssembler assembler(options, out, &report);
    assembler.namesArePaths();
    Read read{{options, &report}, &assembler, out, *options.scan, {}, false, false, {}, {}, {}, {}, {}};
    if (const ImportChoice *classes = options.source.choice(kClasses))
        read.official = classes->has(kOfficial);
    if (const ImportChoice *cameras = options.source.choice(kCameras); cameras && cameras->chosen.size() < cameras->values.size()) {
        read.cameras = QSet<QString>(cameras->chosen.cbegin(), cameras->chosen.cend());
        if (read.cameras.isEmpty()) {
            report.fail(QStringLiteral("No camera is chosen."));
            return report;
        }
    }
    if (const ImportChoice *more = options.source.choice(kMore))
        read.between = more->has(kBetween);
    for (const QString &folder : std::as_const(options.source.files)) {
        for (const char *name : {"category", "attribute", "sensor", "log", "calibrated_sensor", "sample", "sample_data", "ego_pose", "surface_ann", "object_ann"})
            read.reading.all += read.official && qstrcmp(name, "surface_ann") == 0 ? 0 : QFileInfo(options.scan->absolute(folder + QStringLiteral("/%1.json").arg(QLatin1String(name)))).size();
    }
    for (const QString &folder : std::as_const(options.source.files)) {
        if (!readVersion(&read, folder))
            return report;
    }

    out->ownColours = true;
    // The properties as fields of the classes that have them.
    for (auto it = read.propertiesOf.constBegin(); it != read.propertiesOf.constEnd(); ++it) {
        QVector<ClassField> fields;
        for (auto one = it->constBegin(); one != it->constEnd(); ++one)
            fields.append({one.key(), ClassField::Kind::Choice, read.choices.value(one.key()), true, QString()});
        out->schema.setClassFields(it.key(), fields);
    }
    QStringList cameraNames;
    for (const QString &channel : channels())
        cameraNames << cameraName(channel);
    std::sort(read.places.begin(), read.places.end());
    std::sort(read.cars.begin(), read.cars.end());
    out->imageClasses.fields = {{kCamera, ClassField::Kind::Choice, cameraNames, false, QString()},
                                {kPlace, ClassField::Kind::Choice, read.places, false, QString()},
                                {kRecorded, ClassField::Kind::Text, {}, false, QString()},
                                {kHour, ClassField::Kind::Number, {}, false, QString()},
                                {kCar, ClassField::Kind::Choice, read.cars, false, QString()},
                                {kSpeed, ClassField::Kind::Number, {}, false, QString()}};

    const Counts &counts = read.counts;
    if (assembler.count() == 0) {
        report.fail(counts.missing > 0 ? QStringLiteral("None of the %1 images that the tables name are in %2. The images of nuImages are an archive of their own, \"samples\".")
                                             .arg(counts.missing).arg(QDir::toNativeSeparators(options.scan->root()))
                                       : QStringLiteral("The tables name no images."));
        return report;
    }
    out->missingImages += counts.missing;
    if (!assembler.finish())
        return report;
    if (counts.wholeBoxes > 0) {
        report.note(QStringLiteral("An outline shows what is visible of an object. The box of the dataset goes around all of it, with its hidden part; it is kept as well, and used where boxes are exported or trained."));
    }
    if (counts.onlyBoxes > 0)
        report.warn(QStringLiteral("%1 object(s) have no outline and came in as boxes.").arg(counts.onlyBoxes));
    if (counts.brokenMasks > 0)
        report.warn(QStringLiteral("%1 mask(s) could not be read; where there is a box, it was taken.").arg(counts.brokenMasks));
    if (counts.withoutPlace > 0)
        report.warn(QStringLiteral("%1 object(s) or surface(s) have neither box nor outline and were left out.").arg(counts.withoutPlace));
    if (counts.ofOtherClasses > 0)
        report.warn(QStringLiteral("%1 object(s) of classes that do not count in the official scores were left out, and the surfaces. They are still to be seen on the images.").arg(counts.ofOtherClasses));
    if (counts.between > 0)
        report.note(QStringLiteral("%1 of the images are frames around a labelled one and have no labels.").arg(counts.between));
    return report;
}

// ---- writing ---------------------------------------------------------------------------------------

namespace {

// Always the same one for the same thing, so that exports can be compared.
QString tokenFor(const QString &what)
{
    return QString::fromLatin1(QCryptographicHash::hash(what.toUtf8(), QCryptographicHash::Md5).toHex());
}

bool isToken(const QString &text)
{
    static const QRegularExpression kHex(QStringLiteral("^[0-9a-f]{32}$"));
    return kHex.match(text).hasMatch();
}

// The pixels whose centre lies in one of the outlines.
QByteArray pixelsOf(const QVector<const AnnoShape *> &pieces, const QSize &size, bool *any)
{
    QByteArray mask(qsizetype(size.width()) * size.height(), 0);
    *any = false;
    for (const AnnoShape *piece : pieces) {
        const QVector<QPointF> ring = piece->type() == ShapeType::Rect ? piece->rotatedRectCorners() : piece->outline();
        if (ring.size() < 3)
            continue;
        const QRectF around = IoGeometry::boundsOfPoints(ring);
        QVector<double> crossings;
        for (int y = std::max(0, int(std::floor(around.top()))); y < std::min(size.height(), int(std::ceil(around.bottom()))); ++y) {
            const double middle = y + 0.5;
            crossings.clear();
            for (int i = 0; i < ring.size(); ++i) {
                const QPointF &a = ring.at(i), &b = ring.at((i + 1) % ring.size());
                if ((a.y() <= middle) != (b.y() <= middle))
                    crossings.append(a.x() + (middle - a.y()) / (b.y() - a.y()) * (b.x() - a.x()));
            }
            std::sort(crossings.begin(), crossings.end());
            for (int i = 0; i + 1 < crossings.size(); i += 2) {
                const int from = std::max(0, int(std::ceil(crossings.at(i) - 0.5)));
                const int to = std::min(size.width(), int(std::ceil(crossings.at(i + 1) - 0.5)));
                for (int x = from; x < to; ++x) {
                    mask[qsizetype(y) * size.width() + x] = 1;
                    *any = true;
                }
            }
        }
    }
    return mask;
}

QString channelFor(const QVariantMap &fields)
{
    const QString camera = fields.value(kCamera).toString();
    for (const QString &channel : channels()) {
        if (cameraName(channel) == camera || channel == camera)
            return channel;
    }
    return channels().first();
}

QString versionFolder(DatasetPart part)
{
    return QStringLiteral("v1.0-") + FrameExporter::splitName(part);
}

const QStringList &tableNames()
{
    static const QStringList kAll{"attribute", "calibrated_sensor", "category", "ego_pose", "log", "object_ann", "sample", "sample_data", "sensor", "surface_ann"};
    return kAll;
}

// The ten tables of a version, written as they come.
class Tables
{
public:
    Tables(const QString &folder, IoReport *report)
    {
        FileIO::makePath(folder);
        for (const QString &name : tableNames()) {
            auto file = std::make_unique<SaveFile>(folder + QLatin1Char('/') + name + QStringLiteral(".json"));
            if (!file->open(QIODevice::WriteOnly) || file->write("[\n") != 2)
                report->fail(QStringLiteral("Could not write ") + file->fileName());
            m_files[name] = {std::move(file), false};
        }
    }

    void add(const char *table, const QJsonObject &row)
    {
        auto &[file, begun] = m_files[QLatin1String(table)];
        file->write((begun ? QByteArray(",\n") : QByteArray()) + QJsonDocument(row).toJson(QJsonDocument::Compact));
        begun = true;
    }

    bool finish(IoReport *report)
    {
        for (auto &[name, one] : m_files) {
            one.first->write("\n]\n");
            if (!one.first->commit()) {
                report->fail(QStringLiteral("Could not finish writing %1: %2").arg(one.first->fileName(), one.first->errorString()));
                return false;
            }
        }
        return true;
    }

    QSet<QString> logs;
    QSet<QString> sensors;

private:
    std::map<QString, QPair<std::unique_ptr<SaveFile>, bool>> m_files;
};

bool isSurface(const QString &className, const ImageObject &object)
{
    if (className.startsWith(QLatin1String("flat.")))
        return true;
    // The own car is a surface. A few are marked as objects; those have a box.
    return className == QLatin1String("vehicle.ego") && object.first().type() == ShapeType::Polygon
           && std::none_of(object.pieces.cbegin(), object.pieces.cend(), [](const AnnoShape *piece) { return SkeletonBox::isKept(*piece); });
}

} // namespace

QStringList NuImagesFormat::filesReplacedByExport(const Project &project, const ExportOptions &options) const
{
    QStringList filters;
    for (const QString &name : tableNames())
        filters << name + QStringLiteral(".json");
    QStringList files = ExportLoop::leftovers(project, options.outputDir, {QStringLiteral("v1.0-train"), QStringLiteral("v1.0-val"), QStringLiteral("v1.0-test")}, filters);
    if (options.copyImages) {
        QStringList folders;
        for (const QString &channel : channels())
            folders << QStringLiteral("samples/") + channel;
        files += ExportLoop::leftovers(project, options.outputDir, folders, ImageFolderSource::supportedNameFilters());
    }
    return files;
}

IoReport NuImagesFormat::exportDataset(const Project &project, const ExportOptions &options) const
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

    const LabelSchema &schema = project.labelSchema();
    QHash<int, QString> names;
    QStringList categories;
    for (const LabelClass &label : schema.classes()) {
        names.insert(label.id, label.name);
        if (!categories.contains(label.name))
            categories << label.name;
    }
    // The devkit counts on these two.
    for (const char *needed : {"flat.driveable_surface", "vehicle.ego"}) {
        if (!categories.contains(QLatin1String(needed)))
            categories << QLatin1String(needed);
    }
    QSet<QString> properties;
    for (const LabelClass &label : schema.classes()) {
        for (const ClassField &field : label.fields) {
            for (const QString &value : field.choices)
                properties.insert(field.name + QLatin1Char('.') + value);
        }
    }

    std::map<DatasetPart, std::unique_ptr<Tables>> parts;
    const auto tablesOf = [&](DatasetPart part) -> Tables & {
        std::unique_ptr<Tables> &tables = parts[part];
        if (!tables) {
            tables = std::make_unique<Tables>(QDir(options.outputDir).filePath(versionFolder(part)), &report);
            for (const QString &name : std::as_const(categories))
                tables->add("category", {{"token", tokenFor("category " + name)}, {"name", name}, {"description", QString()}});
            QStringList all(properties.cbegin(), properties.cend());
            std::sort(all.begin(), all.end());
            for (const QString &name : std::as_const(all))
                tables->add("attribute", {{"token", tokenFor("attribute " + name)}, {"name", name}, {"description", QString()}});
        }
        return *tables;
    };

    int others = 0, unknownCameras = 0;
    const auto channelOf = [&](const ExportLoop::Frame &frame) { return channelFor(frame.stored->fields()); };
    const auto write = [&](const ExportLoop::Frame &frame) {
        Tables &tables = tablesOf(frame.part);
        if (!report.error.isEmpty())
            return false;
        const QVariantMap &fields = frame.stored->fields();
        const QString channel = channelOf(frame);
        unknownCameras += fields.value(kCamera).toString().isEmpty() ? 1 : 0;
        const QString file = QStringLiteral("samples/%1/%2").arg(channel, frame.fileName);

        // When it was taken, in millionths of a second: the last number of nuImages' own names.
        static const QRegularExpression kTime(QStringLiteral("__(\\d{16})$"));
        const QRegularExpressionMatch named = kTime.match(frame.stem);
        const qint64 time = named.hasMatch() ? named.captured(1).toLongLong() : 1500000000000000 + qint64(frame.index) * 500000;
        const QString recorded = fields.value(kRecorded).toString();
        const QString date = recorded.isEmpty() ? QDateTime::fromMSecsSinceEpoch(time / 1000, QTimeZone::UTC).toString(QStringLiteral("yyyy-MM-dd")) : recorded.left(10);
        const QString place = fields.value(kPlace, QStringLiteral("unknown")).toString(), car = fields.value(kCar, QStringLiteral("unknown")).toString();
        const QString recording = frame.stem.contains(QLatin1String("__")) ? frame.stem.section(QStringLiteral("__"), 0, 0) : QStringLiteral("picannotate");
        const QString log = tokenFor(QStringLiteral("log %1 %2 %3 %4").arg(recording, car, place, date));
        if (!tables.logs.contains(log)) {
            tables.logs.insert(log);
            tables.add("log", {{"token", log}, {"logfile", recording}, {"vehicle", car}, {"date_captured", date}, {"location", place}});
        }
        const double w = frame.size.width(), h = frame.size.height();
        const QString sensor = tokenFor("sensor " + channel);
        const QString calibrated = tokenFor(QStringLiteral("calibrated %1 %2 %3").arg(channel).arg(frame.size.width()).arg(frame.size.height()));
        if (!tables.sensors.contains(sensor)) {
            tables.sensors.insert(sensor);
            tables.add("sensor", {{"token", sensor}, {"channel", channel}, {"modality", "camera"}});
        }
        if (!tables.sensors.contains(calibrated)) {
            tables.sensors.insert(calibrated);
            QJsonArray distortion{0.0, 0.0, 0.0, 0.0, 0.0};
            if (channel == QLatin1String("CAM_BACK"))
                distortion.append(0.0);
            tables.add("calibrated_sensor", {{"token", calibrated}, {"sensor_token", sensor}, {"translation", QJsonArray{0.0, 0.0, 0.0}}, {"rotation", QJsonArray{1.0, 0.0, 0.0, 0.0}},
                                             {"camera_intrinsic", QJsonArray{QJsonArray{w, 0.0, w / 2}, QJsonArray{0.0, w, h / 2}, QJsonArray{0.0, 0.0, 1.0}}}, {"camera_distortion", distortion}});
        }
        const QString image = tokenFor("image " + file), sample = tokenFor("sample " + file), pose = tokenFor("pose " + file);
        tables.add("ego_pose", {{"token", pose}, {"translation", QJsonArray{0.0, 0.0, 0.0}}, {"rotation", QJsonArray{1.0, 0.0, 0.0, 0.0}}, {"timestamp", time},
                                {"rotation_rate", QJsonArray{0.0, 0.0, 0.0}}, {"acceleration", QJsonArray{0.0, 0.0, 9.81}}, {"speed", fields.value(kSpeed, 0.0).toDouble()}});
        tables.add("sample", {{"token", sample}, {"timestamp", time}, {"log_token", log}, {"key_camera_token", image}});
        tables.add("sample_data", {{"token", image}, {"sample_token", sample}, {"ego_pose_token", pose}, {"calibrated_sensor_token", calibrated}, {"filename", file},
                                   {"fileformat", QFileInfo(frame.fileName).suffix().toLower()}, {"width", frame.size.width()}, {"height", frame.size.height()},
                                   {"timestamp", time}, {"is_key_frame", true}, {"next", QString()}, {"prev", QString()}});

        int number = 0;
        for (const ImageObject &object : ImageObject::of(frame.shapes)) {
            const AnnoShape &first = object.first();
            const QString name = names.value(first.labelId());
            if (name.isEmpty() || (first.type() != ShapeType::Rect && first.type() != ShapeType::Polygon && first.type() != ShapeType::Ellipse)) {
                ++others;
                ++report.skipped;
                continue;
            }
            const bool outlined = first.type() != ShapeType::Rect || first.isRotated();
            QJsonValue mask;      // null: only a box
            bool any = false;
            if (outlined) {
                const QByteArray pixels = pixelsOf(object.pieces, frame.size, &any);
                if (any) {
                    const QString packed = CocoRle::encodeCompressed(CocoRle::fromMask(pixels, frame.size.width(), frame.size.height()));
                    mask = QJsonObject{{"size", QJsonArray{frame.size.height(), frame.size.width()}}, {"counts", QString::fromLatin1(packed.toLatin1().toBase64())}};
                }
            }
            QJsonObject row{{"token", isToken(first.id()) ? first.id() : tokenFor(QStringLiteral("object %1 %2 %3").arg(file, first.id()).arg(number))},
                            {"sample_data_token", image}, {"category_token", tokenFor("category " + name)}, {"mask", mask}};
            ++number;
            if (isSurface(name, object)) {
                if (!any) {
                    ++others;
                    ++report.skipped;
                    continue;
                }
                tables.add("surface_ann", row);
                ++report.shapes;
                continue;
            }
            const QRectF box = IoGeometry::clampRectToImage(object.box(frame.size), frame.size);
            if (!IoGeometry::isExportableRect(box)) {
                ++report.skipped;
                continue;
            }
            QJsonArray tokens;
            const QVariantMap values = first.attributes();
            for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
                if (const QString one = it.key() + QLatin1Char('.') + it.value().toString(); properties.contains(one))
                    tokens.append(tokenFor("attribute " + one));
            }
            row.insert(QStringLiteral("attribute_tokens"), tokens);
            row.insert(QStringLiteral("bbox"), QJsonArray{qRound(box.left()), qRound(box.top()), qRound(box.right()), qRound(box.bottom())});
            tables.add("object_ann", row);
            ++report.shapes;
        }
        return true;
    };
    if (!ExportLoop::run(project, options, frames, &report, [&](const ExportLoop::Frame &frame) { return QStringLiteral("samples/") + channelOf(frame); }, write))
        return report;
    for (auto &[part, tables] : parts) {
        if (!tables->finish(&report))
            return report;
        report.outputs << versionFolder(part) + QLatin1Char('/');
    }
    if (options.copyImages)
        report.outputs << QStringLiteral("samples/");
    else
        report.warn(QStringLiteral("The images were not copied. The tables expect them in folders such as samples/CAM_FRONT, where nuImages has its own."));
    if (unknownCameras > 0) {
        report.warn(QStringLiteral("%1 image(s) do not say which camera took them and were put to the front camera. A field of the image called \"camera\" says it, such as \"back left\".").arg(unknownCameras));
    }
    if (others > 0)
        report.warn(QStringLiteral("%1 point(s), line(s), skeleton(s) or shape(s) without a class were left out: nuImages has boxes and outlines.").arg(others));
    const QStringList unknown = [&] {
        QStringList list;
        for (const QString &name : std::as_const(categories)) {
            if (!name.contains(QLatin1Char('.')) && name != QLatin1String("animal"))
                list << name;
        }
        return list;
    }();
    if (!unknown.isEmpty())
        report.note(QStringLiteral("The devkit reads classes of any name, but draws only those of nuImages: it has no colour for %1.").arg(unknown.mid(0, 5).join(QStringLiteral(", "))));
    report.note(QStringLiteral("Where the cameras were and how they saw is not known here; the tables have neutral values for it."));
    report.ok = true;
    return report;
}
