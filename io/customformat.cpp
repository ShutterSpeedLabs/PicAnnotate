#include "customformat.h"

#include "customparts.h"
#include "takenout.h"

#include "cocorle.h"
#include "datasetassembler.h"
#include "maskpolygons.h"
#include "parquetfile.h"

#include "../core/fileio.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

using Meaning = CustomFormat::Meaning;
using Path = QStringList;

static QString tr(const char *text) { return QCoreApplication::translate("CustomFormats", text); }

namespace CustomParts {

bool isEach(const QString &step) { return step == kEach || step == kEachKey || step == kTogether; }

// The way as far as its last "each of".
Path containerOf(const Path &path)
{
    for (qsizetype i = path.size(); i > 0; --i) {
        if (isEach(path.at(i - 1)))
            return path.mid(0, i);
    }
    return {};
}

int levelsOf(const Path &path) { return int(std::count_if(path.cbegin(), path.cend(), isEach)); }

bool leadsTo(const Path &container, const Path &deeper) { return container.size() <= deeper.size() && deeper.mid(0, container.size()) == container; }

// The first value that stands at this way.
QJsonValue firstAt(const QJsonValue &value, const Path &path, qsizetype step)
{
    if (step >= path.size())
        return value;
    if (path.at(step) == kTogether)
        return firstAt(value[path.value(step + 1)].toArray().first(), path, step + 2);
    if (path.at(step) != kEach)
        return firstAt(value[path.at(step)], path, step + 1);
    for (const QJsonValue &one : value.toArray()) {
        const QJsonValue found = firstAt(one, path, step + 1);
        if (!found.isUndefined() && !found.isNull())
            return found;
    }
    return QJsonValue::Undefined;
}

// ---- values ------------------------------------------------------------------------------

std::optional<double> numberOf(const QJsonValue &value)
{
    if (value.isDouble())
        return value.toDouble();
    if (value.isString()) {
        bool ok = false;
        const double number = value.toString().trimmed().toDouble(&ok);
        if (ok && std::isfinite(number))
            return number;
    }
    return std::nullopt;
}

QString wordsOf(const QJsonValue &value)
{
    if (value.isString())
        return value.toString().trimmed();
    if (value.isBool())
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (value.isDouble()) {
        const double number = value.toDouble();
        return number == std::floor(number) && std::abs(number) < 1e15 ? QString::number(qint64(number)) : QString::number(number, 'g', 10);
    }
    if (value.isArray() && !value.toArray().isEmpty() && value.toArray().first().isString())
        return wordsOf(value.toArray().first());    // "labels": ["car"]
    return {};
}

// All numbers in it, however they are put: [1, 2], [[1, 2], [3, 4]], "1 2 3 4", {"x": 1, "y": 2}.
// False when there is anything else in it.
bool numbersIn(const QJsonValue &value, QVector<double> *out, int depth = 0)
{
    if (depth > 6)
        return false;
    if (value.isDouble()) {
        out->append(value.toDouble());
        return true;
    }
    if (value.isArray()) {
        const QJsonArray list = value.toArray();
        for (const QJsonValue &one : list) {
            if (!numbersIn(one, out, depth + 1))
                return false;
        }
        return true;
    }
    if (value.isString()) {
        static const QRegularExpression between(QStringLiteral("[\\s,;\\[\\]()]+"));
        const QStringList parts = value.toString().split(between, Qt::SkipEmptyParts);
        if (parts.isEmpty())
            return false;
        for (const QString &part : parts) {
            bool ok = false;
            out->append(part.toDouble(&ok));
            if (!ok)
                return false;
        }
        return true;
    }
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        // A point and nothing more: with a width or a class it is an object of its own.
        static const QSet<QString> ofPoint{"x", "y", "z", "X", "Y", "@x", "@y", "v", "visible", "visibility"};
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if (!ofPoint.contains(it.key()))
                return false;
        }
        for (const char *x : {"x", "X", "@x"}) {
            const auto across = numberOf(object[QLatin1String(x)]);
            const auto down = numberOf(object[QString(QLatin1String(x)).replace('x', 'y').replace('X', 'Y')]);
            if (across && down) {
                out->append(*across);
                out->append(*down);
                for (const char *v : {"v", "visible", "visibility"}) {
                    if (const auto seen = numberOf(object[QLatin1String(v)]))
                        out->append(*seen);
                }
                return true;
            }
        }
    }
    return false;
}

QVector<double> numbersOf(const QJsonValue &value)
{
    QVector<double> out;
    if (!numbersIn(value, &out))
        out.clear();
    return out;
}

bool isRle(const QJsonValue &value) { return value.isObject() && value[QLatin1String("counts")] != QJsonValue::Undefined && value[QLatin1String("size")].isArray(); }

// A skeleton by the names of its points: {"nose": [1, 2], "left_eye": [3, 4], ...}
bool isPointMap(const QJsonValue &value)
{
    const QJsonObject object = value.toObject();
    if (object.size() < 3 || isRle(value))
        return false;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.value().isDouble() || it.value().isString())
            return false;
        const QVector<double> numbers = numbersOf(it.value());
        if (numbers.size() < 2 || numbers.size() > 3)
            return false;
    }
    return true;
}

// The rings of an outline: one of flat numbers or of points, or a list of such.
QVector<QVector<QPointF>> ringsOf(const QJsonValue &value)
{
    QVector<QVector<QPointF>> rings;
    const auto ring = [&rings](const QVector<double> &numbers) {
        if (numbers.size() < 6)
            return;
        QVector<QPointF> points;
        for (qsizetype i = 0; i + 1 < numbers.size(); i += 2)
            points.append(QPointF(numbers.at(i), numbers.at(i + 1)));
        rings.append(points);
    };
    if (!value.isArray()) {
        ring(numbersOf(value));
        return rings;
    }
    const QJsonArray list = value.toArray();
    // [[x, y, x, y ...], ...] or [[[x, y], ...], ...] are several; [[x, y], [x, y] ...] is one.
    const bool several = !list.isEmpty() && std::all_of(list.begin(), list.end(), [](const QJsonValue &one) { return one.isArray() && numbersOf(one).size() >= 6; });
    if (several) {
        for (const QJsonValue &one : list)
            ring(numbersOf(one));
    } else {
        ring(numbersOf(value));
    }
    return rings;
}

QJsonValue under(QJsonValue value, const Path &rest)
{
    for (const QString &key : rest) {
        if (value.isArray() && value.toArray().size() == 1)
            value = value.toArray().first();
        if (key.endsWith(kRest)) {
            const QJsonObject row = value.toObject();
            QJsonArray numbers;
            for (int i = key.chopped(1).toInt(); row.contains(QString::number(i)); ++i)
                numbers.append(row[QString::number(i)]);
            return numbers;
        }
        const QJsonObject object = value.toObject();
        const auto it = object.constFind(key);
        if (it == object.constEnd())
            return QJsonValue::Undefined;
        value = it.value();
    }
    return value;
}

// ---- walking through a file ------------------------------------------------------------------

struct Place
{
    QJsonValue root;
    QVector<QJsonValue> values;    // at each "each of" on the way
    QStringList keys;              // what it is called there: its number or its key
    // Tells one place from the others, seen from `levels` of them.
    QString id(int levels) const { return keys.mid(0, levels).join(QChar(1)); }

    QJsonValue at(const Path &path) const
    {
        const Path container = containerOf(path);
        const int levels = levelsOf(container);
        if (levels > values.size())
            return QJsonValue::Undefined;
        Path rest = path.mid(container.size());
        if (rest == Path{kKey})
            return levels ? QJsonValue(keys.at(levels - 1)) : QJsonValue(QJsonValue::Undefined);
        return under(levels ? values.at(levels - 1) : root, rest);
    }
};

// Goes to every place of the container. `visit` returns false to stop.
bool each(const QJsonValue &value, const Path &container, qsizetype at, Place *place, const std::function<bool(const Place &)> &visit)
{
    qsizetype step = at;
    while (step < container.size() && !isEach(container.at(step)))
        ++step;
    const QJsonValue here = under(value, container.mid(at, step - at));
    if (here.isUndefined() || here.isNull())
        return true;
    if (step == container.size())
        return visit(*place);
    const auto inside = [&](const QJsonValue &one, const QString &key) {
        place->values.append(one);
        place->keys.append(key);
        const bool go = each(one, container, step + 1, place, visit);
        place->values.removeLast();
        place->keys.removeLast();
        return go;
    };
    if (container.at(step) == kEach) {
        if (!here.isArray())
            return inside(here, QStringLiteral("0"));    // a list of one, as XML writes it
        const QJsonArray list = here.toArray();
        for (qsizetype i = 0; i < list.size(); ++i) {
            if (!inside(list.at(i), QString::number(i)))
                return false;
        }
        return true;
    }
    const QJsonObject object = here.toObject();
    if (container.at(step) == kEachKey) {
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if (!inside(it.value(), it.key()))
                return false;
        }
        return true;
    }
    QVector<QPair<QString, QJsonArray>> lists;
    qsizetype most = 0;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.value().isArray()) {
            lists.append({it.key(), it.value().toArray()});
            most = std::max(most, lists.last().second.size());
        }
    }
    for (qsizetype i = 0; i < most; ++i) {
        QJsonObject one;
        for (const auto &[key, list] : std::as_const(lists)) {
            if (i < list.size())
                one.insert(key, list.at(i));
        }
        if (!inside(one, QString::number(i)))
            return false;
    }
    return true;
}

void each(const QJsonValue &root, const Path &container, const std::function<bool(const Place &)> &visit)
{
    Place place;
    place.root = root;
    each(root, container, 0, &place, visit);
}

// ---- meanings --------------------------------------------------------------------------------

struct MeaningName
{
    Meaning meaning;
    const char *name;
};
constexpr MeaningName kMeanings[] = {
    {Meaning::None, "none"}, {Meaning::Image, "image"}, {Meaning::ImageWidth, "image_width"}, {Meaning::ImageHeight, "image_height"}, {Meaning::Part, "part"},
    {Meaning::ImageClass, "image_class"}, {Meaning::Caption, "caption"}, {Meaning::Question, "question"}, {Meaning::Answer, "answer"}, {Meaning::ImageText, "image_text"},
    {Meaning::ImageId, "image_id"}, {Meaning::ImageRef, "image_of_object"}, {Meaning::Class, "class"}, {Meaning::Box, "box"}, {Meaning::Left, "left"}, {Meaning::Top, "top"},
    {Meaning::Right, "right"}, {Meaning::Bottom, "bottom"}, {Meaning::Width, "width"}, {Meaning::Height, "height"}, {Meaning::MiddleX, "middle_x"}, {Meaning::MiddleY, "middle_y"},
    {Meaning::Angle, "angle"}, {Meaning::Outline, "outline"}, {Meaning::Mask, "mask_picture"}, {Meaning::Points, "points"}, {Meaning::Track, "track"}, {Meaning::Score, "score"},
    {Meaning::Words, "words"}, {Meaning::Phrase, "phrase"}, {Meaning::Property, "property"}, {Meaning::ClassId, "class_number"}, {Meaning::ClassName, "class_name"}};

const char *const kForms[] = {"left top right bottom", "left top width height", "middle_x middle_y width height", "top left bottom right", "left right top bottom"};
const char *const kUnits[] = {"pixels", "fraction", "percent", "thousandths"};

} // namespace CustomParts

using namespace CustomParts;

QVector<Meaning> CustomFormat::allMeanings()
{
    QVector<Meaning> all;
    for (const MeaningName &one : kMeanings)
        all.append(one.meaning);
    return all;
}

QString CustomFormat::meaningName(Meaning meaning)
{
    for (const MeaningName &one : kMeanings) {
        if (one.meaning == meaning)
            return QLatin1String(one.name);
    }
    return {};
}

std::optional<Meaning> CustomFormat::meaningFromName(const QString &name)
{
    for (const MeaningName &one : kMeanings) {
        if (name == QLatin1String(one.name))
            return one.meaning;
    }
    return std::nullopt;
}

bool CustomFormat::isOfBox(Meaning meaning) { return meaning == Meaning::Box || (meaning >= Meaning::Left && meaning <= Meaning::MiddleY); }
bool CustomFormat::isOfObject(Meaning meaning) { return meaning >= Meaning::Class && meaning <= Meaning::Property; }

bool CustomFormat::operator==(const CustomFormat &other) const
{
    return kind == other.kind && table == other.table && fields == other.fields && boxForm == other.boxForm && units == other.units && radians == other.radians
           && pointParts == other.pointParts;
}

const CustomFormat::Field *CustomFormat::field(Meaning meaning) const
{
    for (const Field &one : fields) {
        if (one.meaning == meaning)
            return &one;
    }
    return nullptr;
}

void CustomFormat::set(const QStringList &path, Meaning meaning)
{
    const bool several = meaning == Meaning::Property || meaning == Meaning::Caption || meaning == Meaning::ImageClass;
    fields.removeIf([&](const Field &one) { return one.path == path || (one.meaning == meaning && !several); });
    if (meaning != Meaning::None)
        fields.append({path, meaning});
}

QString CustomFormat::shown(const QStringList &path)
{
    QString text;
    for (const QString &step : path) {
        if (step == kEach || step == kTogether)
            text += QStringLiteral("[]");
        else if (step == kEachKey)
            text += text.isEmpty() ? tr("each name") : QStringLiteral(" > ") + tr("each name");
        else if (step == kKey)
            text += QStringLiteral(" > ") + tr("the name itself");
        else
            text += (text.isEmpty() || text == QLatin1String("[]") ? QString() : QStringLiteral(" > ")) + step;
        if (text == QLatin1String("[]"))
            text.clear();    // every row, or every item: that much is clear
    }
    return text.isEmpty() ? tr("the whole text") : text;
}

QString CustomFormat::missing() const
{
    const bool byParts = (field(Meaning::Left) || field(Meaning::MiddleX) || field(Meaning::Right)) && (field(Meaning::Top) || field(Meaning::MiddleY) || field(Meaning::Bottom))
                         && ((field(Meaning::Left) && field(Meaning::Right)) || field(Meaning::Width)) && ((field(Meaning::Top) && field(Meaning::Bottom)) || field(Meaning::Height));
    const bool anyPart = std::any_of(fields.cbegin(), fields.cend(), [](const Field &one) { return isOfBox(one.meaning) && one.meaning != Meaning::Box; });
    if (anyPart && !byParts)
        return tr("The box is not complete: it needs two sides, or a side and a size, in both directions.");
    const bool says = byParts || field(Meaning::Box) || field(Meaning::Outline) || field(Meaning::Mask) || field(Meaning::Points) || field(Meaning::ImageClass) || field(Meaning::Caption)
                      || field(Meaning::ImageText) || (field(Meaning::Question) && field(Meaning::Answer));
    if (!says)
        return tr("No field says what is on the image: a box, an outline, points, a class of the image, or a text.");
    if (field(Meaning::ImageRef) && !field(Meaning::Image))
        return tr("No field gives the image's file.");
    return {};
}

QJsonObject CustomFormat::toJson() const
{
    QJsonArray list;
    for (const Field &one : fields)
        list.append(QJsonObject{{"field", QJsonArray::fromStringList(one.path)}, {"means", meaningName(one.meaning)}});
    QJsonObject json{{"file", PlainTree::kindName(kind)}, {"fields", list}, {"box", QLatin1String(kForms[int(boxForm)])}, {"numbers", QLatin1String(kUnits[int(units)])}};
    if (kind == PlainTree::Kind::Table || kind == PlainTree::Kind::Sheet)
        json.insert("table", QJsonObject{{"separator", QString(table.separator)}, {"first_row_names_columns", table.heads}});
    if (radians)
        json.insert("angle", "radians");
    if (pointParts)
        json.insert("numbers_per_point", pointParts);
    return json;
}

std::optional<CustomFormat> CustomFormat::fromJson(const QJsonObject &json)
{
    CustomFormat format;
    const std::optional<PlainTree::Kind> kind = PlainTree::kindFromName(json["file"].toString());
    if (!kind)
        return std::nullopt;
    format.kind = *kind;
    for (const QJsonValue &one : json["fields"].toArray()) {
        Field field;
        for (const QJsonValue &step : one[QLatin1String("field")].toArray())
            field.path.append(step.toString());
        const std::optional<Meaning> meaning = meaningFromName(one[QLatin1String("means")].toString());
        if (!meaning || field.path.size() > 60 || format.fields.size() > 500)
            return std::nullopt;
        format.fields.append({field.path, *meaning});
    }
    for (int i = 0; i < 5; ++i) {
        if (json["box"].toString() == QLatin1String(kForms[i]))
            format.boxForm = BoxForm(i);
    }
    for (int i = 0; i < 4; ++i) {
        if (json["numbers"].toString() == QLatin1String(kUnits[i]))
            format.units = Units(i);
    }
    const QJsonObject table = json["table"].toObject();
    if (const QString separator = table["separator"].toString(); separator.size() == 1)
        format.table.separator = separator.at(0);
    format.table.heads = table["first_row_names_columns"].toBool();
    format.radians = json["angle"].toString() == QLatin1String("radians");
    format.pointParts = std::clamp(json["numbers_per_point"].toInt(), 0, 3);
    return format;
}

// ---- reading what a file says -------------------------------------------------------------------

namespace CustomParts {

QVector<CustomImage> readTree(const CustomFormat &format, const QJsonValue &root, int most, bool strict)
{
    QVector<CustomImage> images;
    const auto path = [&format](Meaning meaning) { const CustomFormat::Field *field = format.field(meaning); return field ? std::optional<Path>(field->path) : std::nullopt; };
    const auto wordsAt = [](const Place &place, const std::optional<Path> &where) { return where ? wordsOf(place.at(*where)) : QString(); };
    const auto numberAt = [](const Place &place, const std::optional<Path> &where) { return where ? numberOf(place.at(*where)) : std::nullopt; };

    // ---- the images
    const std::optional<Path> image = path(Meaning::Image), imageId = path(Meaning::ImageId), imageRef = path(Meaning::ImageRef);
    const Path imagePlace = image ? containerOf(*image) : Path();
    const int imageLevels = levelsOf(imagePlace);
    QHash<QString, int> byPlace, byId, byName;
    const std::optional<Path> width = path(Meaning::ImageWidth), height = path(Meaning::ImageHeight), part = path(Meaning::Part);
    const auto describe = [&](const Place &place, CustomImage *one) {
        const auto w = numberAt(place, width), h = numberAt(place, height);
        if (w && h && *w >= 1 && *h >= 1 && *w < 1e6 && *h < 1e6)
            one->size = QSize(int(std::lround(*w)), int(std::lround(*h)));
        if (one->part.isEmpty())
            one->part = wordsAt(place, part);
    };
    if (image) {
        each(root, imagePlace, [&](const Place &place) {
            const QString name = wordsAt(place, image);
            if (name.isEmpty())
                return true;
            int at = byName.value(name, -1);
            if (at < 0) {
                if (most >= 0 && !imageRef && images.size() >= most)
                    return false;
                at = int(images.size());
                images.append(CustomImage());
                images.last().name = name;
                byName.insert(name, at);
            }
            describe(place, &images[at]);
            byPlace.insert(place.id(imageLevels), at);
            if (const QString id = wordsAt(place, imageId); !id.isEmpty())
                byId.insert(id, at);
            return true;
        });
    } else {
        images.append(CustomImage());
        Place place;
        place.root = root;
        describe(place, &images[0]);
        byPlace.insert(QString(), 0);
    }
    // The image that something at this place belongs to.
    const auto imageOf = [&](const Place &place, const Path &container) -> CustomImage * {
        int at = -1;
        if (leadsTo(imagePlace, container)) {
            at = byPlace.value(place.id(imageLevels), -1);
        } else if (imageRef && leadsTo(containerOf(*imageRef), container)) {
            const QString ref = wordsOf(place.at(*imageRef));
            at = byId.value(ref, byName.value(ref, -1));
        }
        return at < 0 ? nullptr : &images[at];
    };

    // ---- the classes, where they are listed apart
    QHash<QString, QString> classNames;
    if (const std::optional<Path> name = path(Meaning::ClassName)) {
        const std::optional<Path> id = path(Meaning::ClassId);
        int number = 0;
        each(root, containerOf(*name), [&](const Place &place) {
            const QString text = wordsAt(place, name);
            const QString key = id ? wordsAt(place, id) : QString::number(number);
            ++number;
            if (!text.isEmpty() && !key.isEmpty())
                classNames.insert(key, text);
            return true;
        });
    }

    // ---- the objects
    Path objects;
    bool any = false;
    bool placed = false;    // whether objects have a place at all
    for (const CustomFormat::Field &one : format.fields) {
        if (!CustomFormat::isOfObject(one.meaning))
            continue;
        any = true;
        placed = placed || CustomFormat::isOfBox(one.meaning) || one.meaning == Meaning::Outline || one.meaning == Meaning::Points || one.meaning == Meaning::Mask;
        const Path container = containerOf(one.path);
        if (levelsOf(container) > levelsOf(objects) || (objects.isEmpty() && !container.isEmpty()))
            objects = container;
    }
    const double divide = format.units == CustomFormat::Units::Percent ? 100.0 : format.units == CustomFormat::Units::Thousand ? 1000.0 : 1.0;
    if (any && placed) {
        const std::optional<Path> className = path(Meaning::Class), box = path(Meaning::Box), left = path(Meaning::Left), top = path(Meaning::Top), right = path(Meaning::Right),
                                  bottom = path(Meaning::Bottom), w = path(Meaning::Width), h = path(Meaning::Height), middleX = path(Meaning::MiddleX), middleY = path(Meaning::MiddleY),
                                  angle = path(Meaning::Angle), outline = path(Meaning::Outline), mask = path(Meaning::Mask), points = path(Meaning::Points), track = path(Meaning::Track),
                                  score = path(Meaning::Score), said = path(Meaning::Words), phrase = path(Meaning::Phrase);
        const bool byParts = left || right || middleX;
        int seen = 0;
        int group = 0;
        each(root, objects, [&](const Place &place) {
            CustomImage *on = imageOf(place, objects);
            if (!on)
                return most < 0 || seen < most * 20;    // an image that was not taken into the sample
            CustomImage::Object object;
            object.className = wordsAt(place, className);
            if (const auto known = classNames.constFind(object.className); known != classNames.constEnd())
                object.className = known.value();
            QVector<AnnoShape> shapes;
            bool wanted = false;    // a field for its place says something

            if (points && shapes.isEmpty()) {
                const QJsonValue value = place.at(*points);
                QVector<double> numbers;
                QStringList names;
                if (isPointMap(value)) {
                    const QJsonObject map = value.toObject();
                    int parts = 3;
                    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
                        parts = std::min(parts, int(numbersOf(it.value()).size()));
                    for (auto it = map.constBegin(); it != map.constEnd(); ++it) {
                        names << it.key();
                        numbers += numbersOf(it.value()).mid(0, parts);
                    }
                    if (parts == 2)
                        numbers.append(-1.0);    // a mark for the count below; taken off again
                } else {
                    numbers = numbersOf(value);
                }
                const bool pairs = !names.isEmpty() && numbers.size() == names.size() * 2 + 1;
                if (pairs)
                    numbers.removeLast();
                wanted = wanted || !numbers.isEmpty();
                int parts = !names.isEmpty() ? int(numbers.size() / names.size()) : format.pointParts;
                if (parts == 0) {
                    const auto isFlag = [](double v) { return v == 0.0 || v == 1.0 || v == 2.0; };
                    bool flags = numbers.size() % 3 == 0;
                    for (qsizetype i = 2; i < numbers.size() && flags; i += 3)
                        flags = isFlag(numbers.at(i));
                    parts = flags || numbers.size() % 2 ? 3 : 2;
                }
                if (numbers.size() >= parts && numbers.size() % parts == 0) {
                    QVector<QPointF> at;
                    QVector<int> flags;
                    for (qsizetype i = 0; i < numbers.size(); i += parts) {
                        at.append(QPointF(numbers.at(i), numbers.at(i + 1)) / divide);
                        const double v = parts == 3 ? numbers.at(i + 2) : numbers.at(i) < 0 || (numbers.at(i) == 0.0 && numbers.at(i + 1) == 0.0) ? 0.0 : 2.0;
                        // A third number that is no flag says how sure a model was.
                        flags.append(v == std::floor(v) ? std::clamp(int(v), 0, 2) : v > 0.3 ? 2 : 0);
                    }
                    if (at.size() == 1) {
                        shapes.append(AnnoShape::makeKeypoint(at.first(), -1));
                    } else if (std::any_of(flags.cbegin(), flags.cend(), [](int f) { return f > 0; })) {
                        // Those that are not marked are often written as 0, 0.
                        for (qsizetype i = 0; i < at.size(); ++i) {
                            if (flags.at(i) == 0)
                                at[i] = at.value(std::distance(flags.cbegin(), std::find_if(flags.cbegin(), flags.cend(), [](int f) { return f > 0; })));
                        }
                        AnnoShape shape = AnnoShape::makeSkeleton(at, -1, flags);
                        shape.setAttribute(QStringLiteral("point_names"), names);
                        shapes.append(shape);
                    }
                }
            }
            if (outline && shapes.isEmpty()) {
                const QJsonValue value = place.at(*outline);
                if (isRle(value)) {
                    wanted = true;
                    const QJsonArray size = value[QLatin1String("size")].toArray();
                    const int rows = size.at(0).toInt(), columns = size.at(1).toInt();
                    bool ok = false;
                    const QVector<quint32> runs = CocoRle::decodeCounts(value[QLatin1String("counts")], &ok);
                    if (ok && rows > 0 && columns > 0 && qint64(rows) * columns < (1ll << 30)) {
                        const QByteArray filled = CocoRle::toMask(runs, columns, rows, &ok);
                        if (ok) {
                            const double sx = format.units == CustomFormat::Units::Pixels ? 1.0 : 1.0 / columns, sy = format.units == CustomFormat::Units::Pixels ? 1.0 : 1.0 / rows;
                            for (QVector<QPointF> ring : MaskPolygons::ringsWithHoles(filled, columns, rows, 4.0)) {
                                for (QPointF &p : ring)
                                    p = QPointF(p.x() * sx, p.y() * sy);
                                shapes.append(AnnoShape::makePolygon(ring, -1));
                            }
                        }
                    }
                } else {
                    wanted = wanted || (value.isArray() && !value.toArray().isEmpty()) || value.isString();
                    for (QVector<QPointF> ring : ringsOf(value)) {
                        for (QPointF &p : ring)
                            p /= divide;
                        if (ring.size() > 3 && ring.first() == ring.last())
                            ring.removeLast();
                        const double tolerance = format.units == CustomFormat::Units::Pixels ? 0.5 : 0.0005;
                        if (const std::optional<QRectF> corners = AnnoShape::rectFromCorners(ring, tolerance))
                            shapes.append(AnnoShape::makeRect(*corners, -1));
                        else
                            shapes.append(AnnoShape::makePolygon(ring, -1));
                    }
                }
            }
            if (mask && shapes.isEmpty()) {
                object.maskFile = wordsAt(place, mask);
                if (!object.maskFile.isEmpty())
                    shapes.append(AnnoShape::makePolygon({}, -1));
            }
            if ((box || byParts) && shapes.isEmpty()) {
                QRectF rect;
                double turned = numberAt(place, angle).value_or(0.0);
                bool ok = false;
                QVector<QPointF> corners;
                if (box) {
                    const QVector<double> n = numbersOf(place.at(*box));
                    wanted = wanted || !n.isEmpty() || !place.at(*box).isUndefined();
                    if (n.size() == 8) {
                        for (int i = 0; i < 8; i += 2)
                            corners.append(QPointF(n.at(i), n.at(i + 1)) / divide);
                    } else if (n.size() == 4 || n.size() == 5) {
                        ok = true;
                        bool order = true;
                        const auto between = [&](double x1, double y1, double x2, double y2) {
                            order = x2 > x1 && y2 > y1;
                            return QRectF(QPointF(x1, y1), QPointF(x2, y2)).normalized();
                        };
                        switch (format.boxForm) {
                        case CustomFormat::BoxForm::Corners: rect = between(n[0], n[1], n[2], n[3]); break;
                        case CustomFormat::BoxForm::CornersYX: rect = between(n[1], n[0], n[3], n[2]); break;
                        case CustomFormat::BoxForm::Sides: rect = between(n[0], n[2], n[1], n[3]); break;
                        case CustomFormat::BoxForm::CornerSize: rect = QRectF(n[0], n[1], n[2], n[3]); break;
                        case CustomFormat::BoxForm::MiddleSize: rect = QRectF(n[0] - n[2] / 2, n[1] - n[3] / 2, n[2], n[3]); break;
                        }
                        ok = order || !strict;
                        if (n.size() == 5)
                            turned = n.at(4);
                    }
                } else {
                    const auto side = [&](const std::optional<Path> &from, const std::optional<Path> &to, const std::optional<Path> &middle, const std::optional<Path> &size, double *low, double *high) {
                        const auto a = numberAt(place, from), b = numberAt(place, to), m = numberAt(place, middle), s = numberAt(place, size);
                        wanted = wanted || a || b || m;
                        if (a && b) {
                            *low = strict ? *a : std::min(*a, *b);
                            *high = strict ? *b : std::max(*a, *b);
                        } else if (a && s) {
                            *low = *a;
                            *high = *a + *s;
                        } else if (m && s) {
                            *low = *m - *s / 2;
                            *high = *m + *s / 2;
                        } else if (b && s) {
                            *low = *b - *s;
                            *high = *b;
                        } else {
                            return false;
                        }
                        return *high > *low;
                    };
                    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
                    ok = side(left, right, middleX, w, &x1, &x2);
                    ok = side(top, bottom, middleY, h, &y1, &y2) && ok;
                    rect = QRectF(QPointF(x1, y1), QPointF(x2, y2));
                }
                if (corners.size() == 4) {
                    const double tolerance = format.units == CustomFormat::Units::Pixels ? 0.5 : 0.0005;
                    if (const std::optional<QRectF> upright = AnnoShape::rectFromCorners(corners, tolerance))
                        shapes.append(AnnoShape::makeRect(*upright, -1));
                    else
                        shapes.append(AnnoShape::makePolygon(corners, -1));
                } else if (ok && rect.width() > 0 && rect.height() > 0) {
                    AnnoShape shape = AnnoShape::makeRect(QRectF(rect.topLeft() / divide, rect.size() / divide), -1);
                    if (turned != 0.0)
                        shape.setRotation(format.radians ? turned * 180.0 / M_PI : turned);
                    shapes.append(shape);
                }
            }

            if (shapes.isEmpty()) {
                on->unusable += wanted ? 1 : 0;
                return true;
            }
            QVariantMap attributes;
            if (const auto sure = numberAt(place, score))
                attributes.insert(QLatin1String(kConfidenceAttribute), *sure > 1.0 && *sure <= 100.0 ? *sure / 100.0 : *sure);
            for (const CustomFormat::Field &one : format.fields) {
                if (one.meaning != Meaning::Property)
                    continue;
                const QJsonValue value = place.at(one.path);
                if (value.isString() || value.isBool() || value.isDouble())
                    attributes.insert(one.path.last(), value.toVariant());
            }
            if (shapes.size() > 1)
                attributes.insert(QLatin1String(ShapeAttribute::kObjectGroup), ++group);
            object.track = wordsAt(place, track);
            for (AnnoShape &shape : shapes) {
                QVariantMap all = shape.attributes();
                all.insert(attributes);
                shape.setAttributes(all);
                if (attributes.contains(QLatin1String(kConfidenceAttribute)))
                    shape.setSource(ShapeSource::Predicted);
                if (const QString text = wordsAt(place, said); !text.isEmpty())
                    shape.setText({ShapeText::Kind::Words, text, QStringLiteral("en"), {}});
                else if (const QString text = wordsAt(place, phrase); !text.isEmpty())
                    shape.setText({ShapeText::Kind::Description, text, QStringLiteral("en"), {}});
                object.shape = shape;
                on->objects.append(object);
            }
            return most < 0 || ++seen < most * 20;
        });
    }

    // ---- what is said about whole images
    for (const CustomFormat::Field &one : format.fields) {
        if (one.meaning != Meaning::Caption && one.meaning != Meaning::ImageText && one.meaning != Meaning::ImageClass && one.meaning != Meaning::Question)
            continue;
        const Path container = containerOf(one.path);
        const std::optional<Path> answer = path(Meaning::Answer);
        each(root, container, [&](const Place &place) {
            CustomImage *on = imageOf(place, container);
            if (!on)
                return true;
            QString text = wordsOf(place.at(one.path));
            if (text.isEmpty())
                return true;
            if (one.meaning == Meaning::ImageClass) {
                text = classNames.value(text, text);
                if (!on->classes.contains(text))
                    on->classes.append(text);
                return true;
            }
            ImageText said;
            said.kind = one.meaning == Meaning::Question ? ImageText::Kind::Question : one.meaning == Meaning::ImageText ? ImageText::Kind::Ocr : ImageText::Kind::Caption;
            said.text = text;
            if (one.meaning == Meaning::Question)
                said.answer = wordsAt(place, answer);
            if (!said.isEmpty() && !on->texts.contains(said))
                on->texts.append(said);
            return true;
        });
    }
    return images;
}

bool isNumber(const QString &text)
{
    bool ok = false;
    text.toLongLong(&ok);
    return ok;
}

QString ByPart::find(const QString &part, const QString &labelFile)
{
    if (!m_ready) {
        m_ready = true;
        static const QRegularExpression last(QStringLiteral("(\\d+)\\D*$")), between(QStringLiteral("[-_. ]+"));
        for (auto it = m_scan.images().constBegin(); it != m_scan.images().constEnd(); ++it) {
            for (const QString &name : it.value()) {
                const QString path = DatasetPath::join(it.key(), name), stem = DatasetPath::stemOf(name);
                const QRegularExpressionMatch match = last.match(stem);
                if (match.hasMatch())
                    m_byNumber[match.captured(1).toLongLong()].append(path);
                for (const QString &word : stem.split(between, Qt::SkipEmptyParts)) {
                    if (word.size() < 6 || word == stem)
                        continue;
                    const auto known = m_byWord.constFind(word);
                    m_byWord.insert(word, known == m_byWord.constEnd() || known.value() == path ? path : QString());
                }
            }
        }
    }
    if (!isNumber(part))
        return m_byWord.value(part);
    const QStringList found = m_byNumber.value(part.toLongLong());
    if (found.size() == 1)
        return found.first();
    // Of several videos, the one that the label file lies with.
    const QString folder = DatasetPath::folderOf(labelFile);
    QString near;
    for (const QString &one : found) {
        if (one.startsWith(folder + QLatin1Char('/')) || folder.isEmpty()) {
            if (!near.isEmpty())
                return {};
            near = one;
        }
    }
    return near;
}

// ---- the files --------------------------------------------------------------------------------

QString endingOf(const QString &file) { return file.section(QLatin1Char('.'), -1).toLower(); }

// What lies beside labels and is none.
bool isNoLabelFile(const QString &file)
{
    const QString name = file.section(QLatin1Char('/'), -1).toLower();
    const QString stem = name.section(QLatin1Char('.'), 0, -2);
    static const QRegularExpression other(QStringLiteral("^(readme.*|licen[cs]e.*|copying|requirements.*|classes|labels?|names|label_?map|obj|data|dataset|config.*|package.*|setup|citation|changelog|about|info|notes?|train|val|valid|test)$"));
    const QString ending = endingOf(name);
    if (name.endsWith(QLatin1String(".dataset.json")))
        return true;
    return (ending == QLatin1String("txt") || ending == QLatin1String("yaml") || ending == QLatin1String("yml")) && other.match(stem).hasMatch()
           && !(ending != QLatin1String("txt") && (stem == QLatin1String("labels") || stem == QLatin1String("label") || stem == QLatin1String("train") || stem == QLatin1String("val") || stem == QLatin1String("valid") || stem == QLatin1String("test")));
}

// Folders of the source with the files in each, or the files themselves.
QStringList filesOf(const FolderScan &scan, const DatasetSource &source)
{
    QStringList files;
    static const QStringList endings{"json", "jsonl", "ndjson", "yaml", "yml", "xml", "csv", "tsv", "txt", "xlsx", "parquet"};
    for (const QString &one : source.files) {
        const std::optional<PlainTree::Kind> kind = PlainTree::kindOf(one);
        bool isFolder = false;
        for (const QString &ending : endings) {
            const QMap<QString, QStringList> byFolder = scan.files(ending);
            const auto in = byFolder.constFind(one);
            if (in == byFolder.constEnd())
                continue;
            if (source.custom) {
                const std::optional<PlainTree::Kind> own = PlainTree::kindOf(QStringLiteral("x.") + ending);
                const PlainTree::Kind wanted = source.custom->kind;
                if (own != wanted && !(own == PlainTree::Kind::Table && wanted == PlainTree::Kind::Text))
                    continue;
            }
            isFolder = true;
            for (const QString &name : in.value()) {
                const QString path = DatasetPath::join(one, name);
                if (!isNoLabelFile(path))
                    files.append(path);
            }
        }
        if (!isFolder && kind)
            files.append(one);
    }
    return files;
}

QByteArray bytesOf(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = file.errorString();
        return {};
    }
    return file.readAll();
}

QString pictureEnding(const QByteArray &bytes)
{
    if (bytes.startsWith("\xff\xd8\xff"))
        return QStringLiteral("jpg");
    if (bytes.startsWith("\x89PNG"))
        return QStringLiteral("png");
    if (bytes.startsWith("RIFF") && bytes.mid(8, 4) == "WEBP")
        return QStringLiteral("webp");
    if (bytes.startsWith("BM"))
        return QStringLiteral("bmp");
    if (bytes.startsWith("GIF8"))
        return QStringLiteral("gif");
    if (bytes.startsWith("II*") || bytes.startsWith("MM"))
        return QStringLiteral("tif");
    return {};
}

// One Parquet file as a list of rows; its images go into `folder`.
QJsonValue readParquet(const QString &path, const QString &folder, qint64 most, QSet<QString> *taken, int *images, const std::function<bool(int, int)> &goOn, QString *error)
{
    ParquetFile file;
    if (!file.open(path, error))
        return QJsonValue::Undefined;
    QJsonArray rows;
    const QString stem = QFileInfo(path).completeBaseName();
    QString trouble;
    const auto keep = [&](const QByteArray &bytes, qint64 row, const QString &column, const QString &path) {
        const QString ending = pictureEnding(bytes);
        if (ending.isEmpty() || !trouble.isEmpty())
            return QString();
        // Several pictures of one row are told apart by their column.
        const QString first = column.section(QLatin1Char('/'), 0, 0);
        QString name = QStringLiteral("%1_%2%3.%4").arg(stem).arg(row, 7, 10, QLatin1Char('0')).arg(first == QLatin1String("image") ? QString() : QLatin1Char('_') + first).arg(ending);
        // By its own name, if it has one that no other image has.
        static const QRegularExpression odd(QStringLiteral("[<>:\"|?*\\x00-\\x1f]"));
        const QString own = QString(path).replace(QLatin1Char('\\'), QLatin1Char('/')).section(QLatin1Char('/'), -1).replace(odd, QStringLiteral("_"));
        if (DatasetPath::stemOf(own).size() > 0 && own.contains(QLatin1Char('.')) && !own.startsWith(QLatin1Char('.')) && own.size() < 200
            && !taken->contains(DatasetPath::stemOf(own).toLower()))
            name = own;
        taken->insert(DatasetPath::stemOf(name).toLower());
        const QString target = folder + QLatin1Char('/') + name;
        QFile there(target);
        if (there.size() != bytes.size() || !there.open(QIODevice::ReadOnly) || there.readAll() != bytes) {
            there.close();
            QFile out(target);
            if (!FileIO::makePath(folder) || !out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size()) {
                trouble = tr("Could not write %1. Is the disk full?").arg(QDir::toNativeSeparators(target));
                return QString();
            }
        }
        ++*images;
        return name;
    };
    for (int group = 0; group < file.groupCount() && (most < 0 || rows.size() < most); ++group) {
        if (goOn && !goOn(group, file.groupCount())) {
            *error = tr("Cancelled.");
            return QJsonValue::Undefined;
        }
        if (!file.readGroup(group, keep, &rows, error, most < 0 ? -1 : most - rows.size()))
            return QJsonValue::Undefined;
        if (!trouble.isEmpty()) {
            *error = trouble;
            return QJsonValue::Undefined;
        }
    }
    return rows;
}

} // namespace CustomParts

namespace {

// ---- the format -------------------------------------------------------------------------------

class CustomDataset : public IDatasetFormat
{
public:
    QString id() const override { return CustomFormats::formatId(); }
    QString displayName() const override { return tr("Custom format"); }
    QString description() const override { return tr("Label files of a kind of their own, read by what you say about their fields."); }
    bool supportsExport() const override { return false; }
    bool supportsImport() const override { return true; }
    QSet<DatasetTask> supportedTasks() const override { return {DatasetTask::Detection, DatasetTask::OrientedDetection, DatasetTask::Segmentation, DatasetTask::Keypoints, DatasetTask::Classification}; }
    bool importsDirectory() const override { return true; }

    IoReport importDataset(const ImportOptions &given, ImportedDataset *out) const override
    {
        IoReport report;
        ImportOptions options = given;
        if (!options.scan) {
            const std::shared_ptr<FolderScan> scan = FolderScan::read(options.path, options.progress);
            if (!scan) {
                report.fail(QStringLiteral("Cancelled."));
                return report;
            }
            options.scan = scan;
        }
        if (!options.source.custom) {
            const std::optional<CustomFormats::Suggestion> found = CustomFormats::suggest(*options.scan, options.progress);
            if (!found || !found->isUsable()) {
                report.fail(tr("PicAnnotate could not find out how these label files are to be read."));
                return report;
            }
            options.source = found->source;
        }
        const CustomFormat &format = *options.source.custom;
        if (const QString missing = format.missing(); !missing.isEmpty()) {
            report.fail(missing);
            return report;
        }
        const QStringList files = filesOf(*options.scan, options.source);
        if (files.isEmpty()) {
            report.fail(tr("There are no such label files."));
            return report;
        }

        struct One
        {
            QString file;
            QJsonValue root;
            QByteArray bytes;
            bool read = false;
        };
        QVector<One> all;
        const auto trouble = [&report](const QString &file, const QString &why) { report.problems.append(QStringLiteral("%1: %2").arg(file, why)); };
        int images = 0;
        if (format.kind == PlainTree::Kind::Parquet) {
            QStringList absolute;
            for (const QString &file : files)
                absolute << options.scan->absolute(file);
            QSet<QString> taken;
            const QString folder = TakenOut::folderFor(absolute);
            TakenOut::make(folder, absolute);
            for (int i = 0; i < files.size(); ++i) {
                QString error;
                const QJsonValue root = readParquet(absolute.at(i), folder, -1, &taken, &images, [&](int group, int groups) { return options.keepGoing(i * 1000 + group * 1000 / std::max(1, groups), int(files.size()) * 1000); }, &error);
                if (error == tr("Cancelled.")) {
                    report.fail(QStringLiteral("Cancelled."));
                    return report;
                }
                if (root.isUndefined())
                    trouble(files.at(i), error);
                else
                    all.append({files.at(i), root, {}, true});
            }
            if (images > 0) {
                const std::shared_ptr<FolderScan> taken = FolderScan::read(folder, options.progress);
                if (!taken) {
                    report.fail(QStringLiteral("Cancelled."));
                    return report;
                }
                options.scan = taken;
                report.note(QStringLiteral("The images were taken out of the file into %1.").arg(QDir::toNativeSeparators(folder)));
            }
        } else {
            // Folders of label files are read many at a time.
            QHash<QString, QByteArray> texts;
            QMap<QString, QStringList> foldersByEnding;
            for (const QString &one : options.source.files) {
                if (!files.contains(one)) {
                    for (const char *ending : {"json", "jsonl", "ndjson", "yaml", "yml", "xml", "csv", "tsv", "txt", "xlsx"}) {
                        if (options.scan->files(QLatin1String(ending)).contains(one))
                            foldersByEnding[QLatin1String(ending)].append(one);
                    }
                }
            }
            for (auto it = foldersByEnding.constBegin(); it != foldersByEnding.constEnd(); ++it) {
                if (std::none_of(files.cbegin(), files.cend(), [&](const QString &file) { return endingOf(file) == it.key(); }))
                    continue;
                IoReport reading;
                const auto read = DatasetReading::readAll(options, it.value(), it.key(), &reading);
                if (!read) {
                    report.fail(reading.error);
                    return report;
                }
                for (const DatasetReading::LabelFile &file : *read) {
                    if (file.read)
                        texts.insert(DatasetPath::join(file.folder, file.name), file.text);
                }
            }
            for (const QString &file : files) {
                One one;
                one.file = file;
                const auto known = texts.constFind(file);
                QString error;
                one.bytes = known != texts.constEnd() ? known.value() : bytesOf(options.scan->absolute(file), &error);
                if (!error.isEmpty())
                    trouble(file, error);
                else
                    all.append(one);
            }
        }

        DatasetAssembler assembler(options, out, &report);
        const bool ownNames = format.field(Meaning::Image);
        if (!ownNames)
            assembler.alsoTakeUnlabelledImages();
        ByPart byPart(*options.scan);
        QHash<QString, int> tracks;
        QHash<QString, QByteArray> masks;
        int unusable = 0;
        int noImage = 0;
        // Parquet and JSON know numbers from text: a class that is called "7" there is called so.
        const bool knowsText = format.kind == PlainTree::Kind::Parquet || format.kind == PlainTree::Kind::Json || format.kind == PlainTree::Kind::JsonLines;
        const CustomFormat::Field *classField = format.field(Meaning::Class) ? format.field(Meaning::Class) : format.field(Meaning::ImageClass);
        // Known from the first class that is read, below.
        bool namesAreText = false, isDecided = !knowsText || !classField;
        const auto classFor = [out, &namesAreText](const QString &name, bool skeleton, const QStringList &pointNames, int points) {
            const QString plain = name.isEmpty() ? QStringLiteral("object") : isNumber(name) && !namesAreText ? QStringLiteral("class_") + name : name;
            if (!skeleton)
                return out->schema.ensureClass(plain);
            QStringList names = pointNames;
            for (int i = int(names.size()); i < points; ++i)
                names << QString::number(i + 1);
            const QString id = QStringLiteral("custom_%1_%2").arg(plain).arg(points);
            const bool known = std::any_of(out->schema.keypointTemplates().cbegin(), out->schema.keypointTemplates().cend(), [&](const KeypointTemplate &one) { return one.id == id; });
            if (!known)
                out->schema.addKeypointTemplate(points == 17 && pointNames.isEmpty() ? KeypointTemplate::fromNames(id, plain, KeypointTemplate::coco17().pointNames, KeypointTemplate::coco17().edges)
                                                                                       : KeypointTemplate::fromNames(id, plain, names));
            return out->schema.ensureClass(plain, AllShapeTypes, id);
        };
        for (int i = 0; i < all.size(); ++i) {
            if (i % 50 == 0 && !options.keepGoing(i, int(all.size()))) {
                report.fail(QStringLiteral("Cancelled."));
                return report;
            }
            One &one = all[i];
            const QString stem = DatasetPath::stemOf(one.file);
            QString error;
            if (!one.read)
                one.root = PlainTree::parse(format.kind, one.bytes, format.table, &error);
            const bool empty = !one.read && one.bytes.trimmed().isEmpty();
            one.bytes.clear();
            if (!error.isEmpty() && !empty)
                trouble(one.file, error);
            if (one.root.isUndefined() && !empty)
                continue;
            if (!isDecided) {
                const QJsonValue first = firstAt(one.root, classField->path, 0);
                isDecided = !first.isUndefined() && !first.isNull();
                namesAreText = first.isString();
            }
            int lost = 0;
            for (const CustomImage &image : readTree(format, one.root, -1, false)) {
                QString name = image.name.isEmpty() ? stem : image.name;
                if (image.name.isEmpty() && options.scan->findImages(name, one.file).isEmpty()) {
                    ++noImage;
                    continue;
                }
                if (!image.name.isEmpty() && options.scan->findImages(name, one.file).isEmpty()) {
                    if (const QString found = byPart.find(name, one.file); !found.isEmpty())
                        name = found;
                }
                DatasetAssembler::Image &to = assembler.add(name, one.file);
                to.declaredSize = image.size;
                to.normalised = format.units != CustomFormat::Units::Pixels;
                to.part = image.part.isEmpty() ? std::nullopt : DatasetPath::partOf(image.part);
                to.saysNothing = image.objects.isEmpty() && image.texts.isEmpty() && image.classes.isEmpty() && image.unusable == 0;
                to.doubtful = image.unusable > 0 || !error.isEmpty();
                to.content.setTexts(image.texts);
                QVector<int> classes;
                for (const QString &text : image.classes)
                    classes.append(DatasetReading::imageClass(out, isNumber(text) && !namesAreText ? QStringLiteral("class_") + text : text));
                to.content.setImageClasses(classes);
                lost += image.unusable;
                for (const CustomImage::Object &object : image.objects) {
                    AnnoShape shape = object.shape;
                    QVariantMap attributes = shape.attributes();
                    const QStringList names = attributes.take(QStringLiteral("point_names")).toStringList();
                    shape.setAttributes(attributes);
                    shape.setLabelId(classFor(object.className, shape.type() == ShapeType::Skeleton, names, int(shape.points().size())));
                    if (!object.track.isEmpty()) {
                        if (!tracks.contains(object.track))
                            tracks.insert(object.track, int(tracks.size()) + 1);
                        shape.setTrackId(tracks.value(object.track));
                    }
                    if (object.maskFile.isEmpty()) {
                        to.content.addShape(shape);
                        continue;
                    }
                    const QVector<FolderScan::Match> found = options.scan->findImages(object.maskFile, one.file);
                    const QImage picture = found.isEmpty() ? QImage() : FileIO::readImage(options.scan->absolute(found.first().path)).convertToFormat(QImage::Format_Grayscale8);
                    if (picture.isNull()) {
                        ++lost;
                        to.doubtful = true;
                        continue;
                    }
                    QByteArray filled(qsizetype(picture.width()) * picture.height(), 0);
                    for (int y = 0; y < picture.height(); ++y) {
                        const uchar *line = picture.constScanLine(y);
                        for (int x = 0; x < picture.width(); ++x)
                            filled[qsizetype(y) * picture.width() + x] = line[x] ? 1 : 0;
                    }
                    if (to.declaredSize.isEmpty())
                        to.declaredSize = picture.size();
                    const QVector<QVector<QPointF>> rings = MaskPolygons::ringsWithHoles(filled, picture.width(), picture.height(), 4.0);
                    for (QVector<QPointF> ring : rings) {
                        if (to.normalised) {
                            for (QPointF &p : ring)
                                p = QPointF(p.x() / picture.width(), p.y() / picture.height());
                        }
                        AnnoShape piece = AnnoShape::makePolygon(ring, shape.labelId());
                        piece.setAttributes(shape.attributes());
                        piece.setTrackId(shape.trackId());
                        if (rings.size() > 1)
                            piece.setAttribute(QLatin1String(ShapeAttribute::kObjectGroup), 1000000 + int(to.content.shapes().size()));
                        to.content.addShape(piece);
                    }
                }
            }
            if (lost > 0) {
                unusable += lost;
                trouble(one.file, tr("%1 object(s) without a place that can be read").arg(lost));
            }
            one.root = QJsonValue();
        }
        if (!tracks.isEmpty())
            assembler.alsoTakeAllFrames();
        if (!assembler.finish()) {
            if (!report.problems.isEmpty() && assembler.count() == 0)
                report.error = tr("None of the label files could be read. %1").arg(report.problems.first());
            return report;
        }
        if (!report.problems.isEmpty()) {
            report.warnings.prepend(tr("%1 label file(s) are broken or do not fit the format in part. The rest was read; the images concerned do not count as complete.").arg(report.problems.size()));
        }
        if (noImage > 0)
            report.warn(tr("%1 label file(s) belong to no image in this folder.").arg(noImage));
        report.skipped += unusable;
        return report;
    }
};

} // namespace

namespace CustomFormats {

QString formatId() { return QStringLiteral("custom"); }
std::shared_ptr<IDatasetFormat> format() { return std::make_shared<CustomDataset>(); }
QVector<CustomImage> read(const CustomFormat &format, const QJsonValue &root, int most) { return readTree(format, root, most, false); }

} // namespace CustomFormats
