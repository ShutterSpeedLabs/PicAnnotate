// Finds out how label files of an unknown kind are to be read: which fields there are, which of
// them name images that exist, which numbers would be boxes that lie on those images. Rules
// only. The small language model (ai/smalltalker.h) was tried on names of fields and got 15 of 40
// right, so it is not asked; the words of some more languages are listed here instead.
#include "customformat.h"

#include "customparts.h"
#include "takenout.h"

#include "../core/fileio.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

using Meaning = CustomFormat::Meaning;
using Path = QStringList;
using namespace CustomParts;

static QString tr(const char *text) { return QCoreApplication::translate("CustomFormats", text); }

namespace {

constexpr int kSampleFiles = 40;
constexpr int kSampleValues = 3000;
constexpr int kSampleImages = 60;

struct Sample
{
    QString file;
    QJsonValue root;
};

// ---- the fields that there are -------------------------------------------------------------

struct Leaf
{
    enum class Kind { Number, Text, Numbers, Rle, PointMap };
    Path path;
    Kind kind = Kind::Text;
    int count = 0;
    QStringList texts;                   // of single values, as text
    QVector<double> numbers;             // of single values that are numbers
    QVector<QVector<double>> lists;      // Kind::Numbers
    bool nested = false;                 // lists of lists
    QStringList examples;

    int distinct() const { return int(QSet<QString>(texts.cbegin(), texts.cend()).size()); }
    bool allNumbers() const { return kind == Kind::Number; }
    bool allWhole() const { return allNumbers() && std::all_of(numbers.cbegin(), numbers.cend(), [](double v) { return v == std::floor(v); }); }
    // The share of lists that have this many numbers.
    double sharesOf(int size) const
    {
        const auto fitting = std::count_if(lists.cbegin(), lists.cend(), [size](const QVector<double> &one) { return one.size() == size; });
        return lists.isEmpty() ? 0.0 : double(fitting) / double(lists.size());
    }
    const QString &key() const
    {
        static const QString none;
        for (qsizetype i = path.size(); i > 0; --i) {
            const QString &step = path.at(i - 1);
            if (step != kEach && step != kEachKey && step != kTogether)
                return step;
        }
        return none;
    }
};

QVector<QJsonValue> thinned(const QVector<QJsonValue> &all, int most = kSampleValues)
{
    if (all.size() <= most)
        return all;
    QVector<QJsonValue> some;
    for (int i = 0; i < most; ++i)
        some.append(all.at(qsizetype(qint64(i) * all.size() / most)));
    return some;
}

class Fields
{
public:
    Fields(const FolderScan &scan, bool isTable) : m_scan(scan), m_isTable(isTable) {}

    void look(const QVector<QJsonValue> &roots) { visit({}, roots, 0); }
    const QVector<Leaf> &leaves() const { return m_leaves; }

private:
    static QString example(const QJsonValue &value)
    {
        if (value.isArray() || value.isObject()) {
            const QVector<double> numbers = numbersOf(value);
            QStringList some;
            for (int i = 0; i < std::min<int>(6, numbers.size()); ++i)
                some << QString::number(numbers.at(i), 'g', 6);
            return some.isEmpty() ? QStringLiteral("...") : some.join(QStringLiteral(", ")) + (numbers.size() > 6 ? QStringLiteral(", ...") : QString());
        }
        const QString words = wordsOf(value);
        return words.size() > 60 ? words.left(57) + QStringLiteral("...") : words;
    }

    void leaf(const Path &path, Leaf::Kind kind, const QVector<QJsonValue> &values)
    {
        if (m_leaves.size() >= 300)
            return;
        Leaf one;
        one.path = path;
        one.kind = kind;
        one.count = int(values.size());
        for (const QJsonValue &value : values) {
            if (kind == Leaf::Kind::Numbers || kind == Leaf::Kind::PointMap || kind == Leaf::Kind::Rle) {
                if (kind == Leaf::Kind::Numbers) {
                    const QVector<double> numbers = numbersOf(value);
                    if (numbers.isEmpty())
                        continue;    // "none" among boxes
                    one.lists.append(numbers);
                    one.nested = one.nested || (value.isArray() && !value.toArray().isEmpty() && value.toArray().first().isArray());
                }
            } else {
                one.texts.append(wordsOf(value));
                bool ok = false;
                const double number = one.texts.last().toDouble(&ok);
                if (ok)
                    one.numbers.append(number);
            }
            if (one.examples.size() < 4) {
                const QString shown = example(value);
                if (!shown.isEmpty() && !one.examples.contains(shown))
                    one.examples.append(shown);
            }
        }
        if (kind == Leaf::Kind::Text && one.numbers.size() == one.texts.size() && !one.texts.isEmpty())
            one.kind = Leaf::Kind::Number;
        m_leaves.append(one);
    }

    static bool isFlatNumbers(const QJsonValue &value)
    {
        const QJsonArray list = value.toArray();
        return value.isArray() && !list.isEmpty() && !numbersOf(value).isEmpty();
    }

    bool namesImages(const QStringList &names) const
    {
        if (names.isEmpty())
            return false;
        int found = 0, seen = 0;
        for (qsizetype i = 0; i < names.size(); i += std::max<qsizetype>(1, names.size() / 40)) {
            ++seen;
            found += names.at(i).size() > 2 && !m_scan.findImages(names.at(i), QString()).isEmpty();
        }
        return found * 10 >= seen * 6;
    }

    void visit(const Path &path, const QVector<QJsonValue> &given, int depth)
    {
        QVector<QJsonValue> values;
        int arrays = 0, objects = 0;
        for (const QJsonValue &one : given) {
            if (one.isNull() || one.isUndefined() || (one.isArray() && one.toArray().isEmpty()) || (one.isObject() && one.toObject().isEmpty()) || (one.isString() && one.toString().trimmed().isEmpty()))
                continue;
            values.append(one);
            arrays += one.isArray();
            objects += one.isObject();
        }
        if (values.isEmpty() || depth > 24)
            return;
        if (arrays > 0) {
            // Numbers, or points: one value as a whole.
            const bool numbers = std::all_of(values.cbegin(), values.cend(), [](const QJsonValue &one) { return !one.isArray() || isFlatNumbers(one); })
                                 && !std::all_of(values.cbegin(), values.cend(), [](const QJsonValue &one) { return one.isArray() && one.toArray().first().isString(); });
            // Lists that hold a box each are several objects: {"boxes": [[1, 2, 3, 4], [5, 6, 7, 8]]}
            // An outline is a list of pairs, or of rings.
            const bool boxes = numbers && arrays == values.size() && std::all_of(values.cbegin(), values.cend(), [](const QJsonValue &one) {
                                   const QJsonArray list = one.toArray();
                                   return std::all_of(list.begin(), list.end(), [](const QJsonValue &item) { const qsizetype n = item.isArray() ? item.toArray().size() : 0; return n == 4 || n == 5; });
                               });
            if (numbers && !boxes) {
                leaf(path, Leaf::Kind::Numbers, thinned(values));
                return;
            }
            // "labels": ["car"]: a list that has one word in it, nearly always.
            const auto single = std::count_if(values.cbegin(), values.cend(), [](const QJsonValue &one) { return one.isArray() && one.toArray().size() == 1 && one.toArray().first().isString(); });
            if (values.size() > 5 && single * 20 >= values.size() * 19 && !path.isEmpty()) {
                leaf(path, Leaf::Kind::Text, thinned(values));
                return;
            }
            QVector<QJsonValue> items;
            for (const QJsonValue &one : std::as_const(values)) {
                if (one.isArray()) {
                    for (const QJsonValue &item : one.toArray())
                        items.append(item);
                } else {
                    items.append(one);    // a single one, as XML writes a list of one
                }
            }
            visit(path + Path{kEach}, thinned(items), depth + 1);
            return;
        }
        if (objects * 2 > values.size()) {
            if (std::all_of(values.cbegin(), values.cend(), isRle)) {
                leaf(path, Leaf::Kind::Rle, thinned(values, 50));
                return;
            }
            if (std::all_of(values.cbegin(), values.cend(), isPointMap) && !m_isTable) {
                leaf(path, Leaf::Kind::PointMap, thinned(values, 200));
                return;
            }
            visitObjects(path, values, depth);
            return;
        }
        // "[12, 30, 50, 80]" in the cell of a table.
        const auto lists = std::count_if(values.cbegin(), values.cend(), [](const QJsonValue &one) { return one.isString() && numbersOf(one).size() >= 4; });
        leaf(path, lists * 10 >= values.size() * 9 ? Leaf::Kind::Numbers : Leaf::Kind::Text, values);
    }

    void visitObjects(const Path &path, const QVector<QJsonValue> &values, int depth)
    {
        QStringList keys;
        QHash<QString, int> count;
        QHash<QString, int> kinds;    // 1 single values, 2 lists and objects
        qint64 all = 0;
        for (const QJsonValue &one : values) {
            const QJsonObject object = one.toObject();
            all += object.size();
            for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
                if (++count[it.key()] == 1)
                    keys.append(it.key());
                kinds[it.key()] |= it.value().isArray() || it.value().isObject() ? 2 : 1;
            }
            if (keys.size() > 5000)
                break;
        }
        const bool containers = std::all_of(keys.cbegin(), keys.cend(), [&](const QString &key) { return kinds.value(key) == 2; });
        const bool singles = std::all_of(keys.cbegin(), keys.cend(), [&](const QString &key) { return kinds.value(key) == 1; });
        const bool figures = std::all_of(keys.cbegin(), keys.cend(), isNumber);
        const double overlap = double(all) / (double(values.size()) * double(keys.size()));
        const bool rows = m_isTable && !path.isEmpty() && path.size() == 1;
        // Keys that are data: names of files, numbers of classes, or a great many alike.
        const bool isData = !rows && (namesImages(keys) || (figures && keys.size() >= 2 && (containers || singles)) || (keys.size() > 20 && (containers || singles) && (overlap < 0.3 || values.size() == 1)));
        if (isData) {
            QVector<QJsonValue> names, inside;
            for (const QJsonValue &one : values) {
                const QJsonObject object = one.toObject();
                for (auto it = object.constBegin(); it != object.constEnd() && inside.size() < kSampleValues * 2; ++it) {
                    names.append(it.key());
                    inside.append(it.value());
                }
            }
            leaf(path + Path{kEachKey, kKey}, Leaf::Kind::Text, thinned(names));
            visit(path + Path{kEachKey}, thinned(inside), depth + 1);
            return;
        }

        // Lists that belong together: as long as each other, always, and not always the same.
        QStringList together;
        QStringList lists;
        for (const QString &key : std::as_const(keys)) {
            if (kinds.value(key) == 2 && std::all_of(values.cbegin(), values.cend(), [&](const QJsonValue &one) { const QJsonValue v = one[key]; return v.isArray() || v.isUndefined() || v.isNull(); }))
                lists.append(key);
        }
        if (lists.size() >= 2) {
            QHash<QString, QVector<qsizetype>> lengths;
            for (const QJsonValue &one : values) {
                for (const QString &key : std::as_const(lists))
                    lengths[key].append(one[key].toArray().size());
            }
            // The one with the boxes or outlines leads; else the longest group.
            for (const QString &lead : std::as_const(lists)) {
                QStringList group;
                for (const QString &key : std::as_const(lists)) {
                    if (lengths.value(key) == lengths.value(lead))
                        group.append(key);
                }
                const QVector<qsizetype> own = lengths.value(lead);
                const bool varies = std::any_of(own.cbegin(), own.cend(), [&](qsizetype n) { return n != own.first(); });
                const bool leads = std::any_of(values.cbegin(), values.cend(), [&](const QJsonValue &one) { const QJsonArray list = one[lead].toArray(); return !list.isEmpty() && (list.first().isArray() || list.first().isObject()); });
                // A list of boxes says enough when all images have as many objects. Pairs do not: three
                // points of an outline beside the three numbers of a colour.
                const bool boxes = std::all_of(values.cbegin(), values.cend(), [&](const QJsonValue &one) {
                    const QJsonArray list = one[lead].toArray();
                    return std::all_of(list.begin(), list.end(), [](const QJsonValue &item) { const qsizetype n = item.toArray().size(); return n == 4 || n == 5; });
                });
                if (group.size() >= 2 && (varies || (leads && (boxes || own.size() == 1))) && (group.size() > together.size() || (group.size() == together.size() && leads)))
                    together = group;
            }
        }
        for (const QString &key : std::as_const(keys)) {
            QVector<QJsonValue> inside;
            for (const QJsonValue &one : values) {
                const QJsonValue value = one[key];
                if (value.isUndefined())
                    continue;
                if (together.contains(key)) {
                    for (const QJsonValue &item : value.toArray())
                        inside.append(item);
                } else {
                    inside.append(value);
                }
            }
            visit(together.contains(key) ? path + Path{kTogether, key} : path + Path{key}, thinned(inside), depth + 1);
        }
    }

    const FolderScan &m_scan;
    bool m_isTable;
    QVector<Leaf> m_leaves;
};

// ---- what names mean -------------------------------------------------------------------------------

QString plainName(const QString &name)
{
    // "topLeft", "top_left" and "top-left" are the same.
    QString out;
    for (const QChar c : name) {
        if (c.isLetterOrNumber())
            out += c.toLower();
    }
    return out;
}

// 1 for a name that says it, less for one that has it in it.
double called(const Leaf &leaf, const QStringList &words, bool alsoWithin = true)
{
    const QString name = plainName(leaf.key());
    if (words.contains(name))
        return 1.0;
    if (alsoWithin) {
        for (const QString &word : words) {
            if (word.size() > 3 && name.contains(word))
                return 0.6;
        }
    }
    return 0.0;
}

const QStringList kImageWords{"image", "imagename", "filename", "file", "imagepath", "path", "imagefile", "img", "imgname", "imgpath", "frame", "name", "picture", "photo", "bild", "datei", "url", "imageurl", "src", "source", "imageid", "externalid", "key", "dateiname", "bilddatei", "fichier", "nomfichier", "archivo", "imagen", "immagine", "arquivo", "imagem", "bestand", "afbeelding"};
const QStringList kClassWords{"class", "label", "category", "classname", "labelname", "categoryname", "type", "name", "tag", "object", "objectname", "objecttype", "classid", "categoryid", "labelid", "cls", "klasse", "clase", "classe", "categorie", "etiqueta", "kind", "species", "title", "espece", "tipo", "clase", "categoria", "categorie", "soort", "sorte", "art", "etichetta", "rotulo", "defect", "objectclass", "cat", "catid", "clsid", "classindex", "labels", "classes", "categories"};
const QStringList kBoxWords{"bbox", "box", "boundingbox", "rect", "rectangle", "bndbox", "xyxy", "xywh", "roi", "region", "position", "bounds", "coordinates", "coords", "location", "boxes", "bboxes", "rahmen", "obb", "geometry", "ltwh", "ltrb", "cxcywh"};
const QStringList kOutlineWords{"polygon", "segmentation", "outline", "contour", "mask", "points", "vertices", "poly", "segment", "polygons", "segments", "boundary", "coordinates", "shape", "geometry", "contours", "masks", "exterior", "umriss"};
const QStringList kPointWords{"keypoints", "keypoint", "landmarks", "joints", "pose", "skeleton", "landmark", "kpts", "kps", "points"};
const QStringList kScoreWords{"score", "confidence", "conf", "prob", "probability", "certainty", "sicherheit", "konfidenz", "confianza", "confiance", "certeza", "wahrscheinlichkeit", "fiducia", "confianca"};
const QStringList kTrackWords{"track", "trackid", "tracking", "trackingid", "instanceid", "objectid", "trackletid", "personid", "targetid", "identity"};
const QStringList kAngleWords{"angle", "rotation", "theta", "rot", "orientation", "winkel"};
const QStringList kWordsWords{"text", "transcription", "ocr", "words", "plate", "utf8string", "transcript", "content", "string", "schriftzug", "texte", "texto", "testo", "kennzeichen"};
const QStringList kPhraseWords{"phrase", "expression", "refexp", "description", "caption", "referring"};
const QStringList kCaptionWords{"caption", "captions", "description", "text", "sentence", "sentences", "prompt", "summary", "alt", "beschreibung", "report", "legende", "leyenda", "descripcion", "descrizione", "descricao", "bildunterschrift", "didascalia", "beschrijving", "legenda"};
const QStringList kPartWords{"split", "subset", "set", "part", "partition", "fold", "usage"};
const QStringList kImageClassWords{"class", "label", "category", "tag", "tags", "weather", "scene", "timeofday", "classname", "labels", "categories", "attributes", "condition", "klasse", "season", "diagnosis"};

// Which side of a box a single number is, by its name and what it lies in.
std::optional<Meaning> sideOf(const Path &path)
{
    static const QHash<QString, Meaning> sides = [] {
        QHash<QString, Meaning> all;
        const auto add = [&all](Meaning meaning, const char *names) {
            for (const QString &name : QString::fromLatin1(names).split(QLatin1Char(' ')))
                all.insert(name, meaning);
        };
        add(Meaning::Left, "x x1 x0 xmin minx left l xleft leftx xtopleft topleftx tlx bboxx boxx bboxx1 bboxleft x1min xtl startx xstart bboxxmin tl0 bbleft upperleftx rectx links gauche izquierda sinistra esquerda");
        add(Meaning::Top, "y y1 y0 ymin miny top t ytop topy ytopleft toplefty tly bboxy boxy bboxy1 bboxtop ytl starty ystart bboxymin bbtop upperlefty recty oben haut arriba alto superior boven");
        add(Meaning::Right, "x2 xmax maxx right r xright rightx xbottomright bottomrightx brx bboxx2 bboxright xbr endx xend bboxxmax lowerrightx rechts droite derecha destra direita");
        add(Meaning::Bottom, "y2 ymax maxy bottom b ybottom bottomy ybottomright bottomrighty bry bboxy2 bboxbottom ybr endy yend bboxymax lowerrighty unten bas abajo basso inferior onder");
        add(Meaning::Width, "w width bboxw bboxwidth boxwidth boxw rectwidth bw dx wid bbwidth breite largeur ancho larghezza largura breedte");
        add(Meaning::Height, "h height bboxh bboxheight boxheight boxh rectheight bh dy hei bbheight hoehe hauteur altura altezza hoogte");
        add(Meaning::MiddleX, "cx xc centerx xcenter centrex xcentre xmid midx middlex ctrx bboxcenterx xmitte");
        add(Meaning::MiddleY, "cy yc centery ycenter centrey ycentre ymid midy middley ctry bboxcentery ymitte");
        return all;
    }();
    const QString own = plainName(path.value(path.size() - 1));
    // {"topLeft": {"x": 1, "y": 2}}, {"min": {"x": ...}}, {"center": {...}}
    if (path.size() > 1) {
        const QString above = plainName(path.at(path.size() - 2));
        static const QRegularExpression first(QStringLiteral("(topleft|tl|min|start|upperleft|p1|lefttop|lt)$")), second(QStringLiteral("(bottomright|br|max|end|lowerright|p2|rightbottom|rb)$")), middle(QStringLiteral("(center|centre|middle|mid)$"));
        if (own == QLatin1String("x") || own == QLatin1String("y")) {
            const bool x = own == QLatin1String("x");
            if (first.match(above).hasMatch())
                return x ? Meaning::Left : Meaning::Top;
            if (second.match(above).hasMatch())
                return x ? Meaning::Right : Meaning::Bottom;
            if (middle.match(above).hasMatch())
                return x ? Meaning::MiddleX : Meaning::MiddleY;
        }
    }
    const auto it = sides.constFind(own);
    return it == sides.constEnd() ? std::nullopt : std::optional<Meaning>(it.value());
}

bool isImageSize(const Path &path, bool *isWidth)
{
    static const QSet<QString> wide{"imagewidth", "imgwidth", "imgw", "imagew", "framewidth", "originalwidth", "widthpx", "picturewidth", "sizewidth"},
        high{"imageheight", "imgheight", "imgh", "imageh", "frameheight", "originalheight", "heightpx", "pictureheight", "sizeheight"};
    const QString own = plainName(path.value(path.size() - 1));
    const QString both = plainName(path.value(path.size() - 2)) + own;
    *isWidth = wide.contains(own) || wide.contains(both);
    return *isWidth || high.contains(own) || high.contains(both);
}

// ---- how well a way of reading fits -----------------------------------------------------------------

struct Fit
{
    int images = 0;
    int found = 0;
    int objects = 0;
    int good = 0;       // whose box lies on the image
    int unusable = 0;
    double share() const { return objects + unusable ? double(good) / (objects + unusable) : 0.0; }
};

class Judge
{
public:
    Judge(const FolderScan &scan, const QVector<Sample> &samples) : m_scan(scan), m_samples(samples), m_byPart(scan) {}

    QString imageFor(const QString &name, const QString &file, bool ownName)
    {
        const QString key = name + QChar(1) + file;
        const auto known = m_images.constFind(key);
        if (known != m_images.constEnd())
            return known.value();
        QString path;
        const QVector<FolderScan::Match> found = m_scan.findImages(name, file);
        if (!found.isEmpty())
            path = found.first().path;
        else if (ownName)
            path = m_byPart.find(name, file);
        m_images.insert(key, path);
        return path;
    }

    QSize sizeOf(const QString &path)
    {
        const auto known = m_sizes.constFind(path);
        if (known != m_sizes.constEnd())
            return known.value();
        // Reading the head of an image takes a while on another computer.
        const QSize size = m_sizes.size() < 80 ? FileIO::imageSize(m_scan.absolute(path)) : QSize();
        m_sizes.insert(path, size);
        return size;
    }

    Fit judge(const CustomFormat &format, bool strict = true)
    {
        Fit fit;
        for (const Sample &sample : m_samples) {
            for (const CustomImage &image : readTree(format, sample.root, m_most, strict)) {
                ++fit.images;
                const QString path = imageFor(image.name.isEmpty() ? DatasetPath::stemOf(sample.file) : image.name, sample.file, !image.name.isEmpty());
                fit.unusable += image.unusable;
                // Of an image that is not here, the size that the file gives has to do.
                if (path.isEmpty() && image.size.isEmpty())
                    continue;
                fit.found += !path.isEmpty();
                if (image.objects.isEmpty())
                    continue;
                QSize size = path.isEmpty() ? QSize() : sizeOf(path);
                if (size.isEmpty())
                    size = image.size;
                for (const CustomImage::Object &object : image.objects) {
                    ++fit.objects;
                    if (size.isEmpty() || !object.maskFile.isEmpty()) {
                        ++fit.good;
                        continue;
                    }
                    QRectF box = object.shape.boundingRect();
                    // What the file says its image is like counts for numbers in pixels: images
                    // are sometimes made smaller after they were labelled.
                    const QSizeF whole = format.units != CustomFormat::Units::Pixels ? QSizeF(1, 1) : image.size.isEmpty() ? QSizeF(size) : QSizeF(image.size);
                    const double spare = 0.015;
                    const bool inside = box.left() >= -spare * whole.width() && box.top() >= -spare * whole.height() && box.right() <= (1 + spare) * whole.width() && box.bottom() <= (1 + spare) * whole.height();
                    const bool large = object.shape.type() == ShapeType::Keypoint || object.shape.type() == ShapeType::Skeleton
                                       || (box.width() * size.width() / whole.width() >= 0.9 && box.height() * size.height() / whole.height() >= 0.9);
                    fit.good += inside && large;
                }
            }
        }
        return fit;
    }

    void takeMore() { m_most = 1000; }

    // The images of the sample are at least this wide and high.
    int smallestSide()
    {
        int side = 0;
        for (const QSize &size : std::as_const(m_sizes)) {
            if (!size.isEmpty())
                side = side == 0 ? std::min(size.width(), size.height()) : std::min({side, size.width(), size.height()});
        }
        return side;
    }

private:
    const FolderScan &m_scan;
    const QVector<Sample> &m_samples;
    ByPart m_byPart;
    int m_most = kSampleImages;
    QHash<QString, QString> m_images;
    QHash<QString, QSize> m_sizes;
};

// ---- making a suggestion ------------------------------------------------------------------------------

class Suggester
{
public:
    Suggester(const FolderScan &scan, const QVector<Sample> &samples, CustomFormat start, int imageCount)
        : m_scan(scan), m_samples(samples), m_format(std::move(start)), m_judge(scan, samples), m_fields(scan, m_format.kind == PlainTree::Kind::Table || m_format.kind == PlainTree::Kind::Sheet), m_imageCount(imageCount)
    {
        QVector<QJsonValue> roots;
        for (const Sample &one : samples)
            roots.append(one.root);
        m_fields.look(roots);
    }

    const QVector<Leaf> &leaves() const { return m_fields.leaves(); }

    std::optional<CustomFormats::Suggestion> run()
    {
        if (m_format.kind == PlainTree::Kind::Text) {
            m_format.set({}, Meaning::Caption);
            return result();
        }
        chooseImage();
        chooseGeometry();
        if (m_objects)
            chooseAboutObjects();
        chooseAboutImages();
        return result();
    }

private:
    bool used(const Leaf &leaf) const
    {
        return std::any_of(m_format.fields.cbegin(), m_format.fields.cend(), [&](const CustomFormat::Field &one) { return one.path == leaf.path; });
    }

    // The field whose values are images that are there.
    void chooseImage()
    {
        const Leaf *best = nullptr;
        double most = 0.0;
        const bool perFile = filesNameImages();
        for (const Leaf &leaf : leaves()) {
            if (leaf.kind != Leaf::Kind::Text && leaf.kind != Leaf::Kind::Number)
                continue;
            const double name = called(leaf, kImageWords);
            // Numbers are anything; as an image only where they are called so.
            if (leaf.kind == Leaf::Kind::Number && (name < 0.6 || !leaf.allWhole() || perFile))
                continue;
            QStringList distinct(leaf.texts);
            distinct.removeDuplicates();
            int found = 0, seen = 0, whole = 0;
            const qsizetype step = std::max<qsizetype>(1, distinct.size() / 60);
            for (qsizetype i = 0; i < distinct.size(); i += step) {
                ++seen;
                const QString &text = distinct.at(i);
                if (text.size() > 400 || text.contains(QLatin1Char('\n')))
                    continue;
                static const QRegularExpression ending(QStringLiteral("\\.(jpe?g|png|bmp|tiff?|webp|gif|ppm|pgm|jp2)(\\?.*)?$"), QRegularExpression::CaseInsensitiveOption);
                const bool file = ending.match(text).hasMatch();
                whole += file;
                // Without an ending it may be any word that is an image's name by chance: "car".
                found += (file || leaf.kind == Leaf::Kind::Number || text.size() > 2) && !m_judge.imageFor(text, m_samples.first().file, true).isEmpty();
            }
            const double share = seen ? double(found) / seen : 0.0;
            // Labels for images that are elsewhere still name them.
            const double score = share * 2 + name + 0.8 * whole / std::max(1, seen) + 0.3 * std::min(1.0, double(distinct.size()) / std::max(1, m_imageCount)) - 0.01 * double(leaf.path.size());
            // A part of the images with the labels of all of them.
            const bool mostHere = share >= 0.05 && share * double(distinct.size()) >= 0.6 * m_imageCount && m_imageCount >= 10;
            if ((share >= 0.4 || mostHere || (whole * 10 >= seen * 9 && share > 0.0)) && score > most) {
                most = score;
                best = &leaf;
                m_isPart = share < 0.5 && mostHere;
            }
        }
        if (m_isPart)
            m_judge.takeMore();    // few of the first ones may be here
        if (best && perFile && best->distinct() < m_samples.size() / 2)
            best = nullptr;    // every file names the same one: a leftover
        if (!best)
            return;
        m_format.set(best->path, Meaning::Image);
        m_image = containerOf(best->path);
        // {"image": {"bytes": ..., "path": ...}}: the bytes were taken out, and their names stand there.
    }

    bool filesNameImages()
    {
        int found = 0;
        for (const Sample &one : m_samples)
            found += !m_scan.findImages(DatasetPath::stemOf(one.file), one.file).isEmpty();
        return found * 2 > m_samples.size();
    }

    // Whether objects at this container can be told which image they are on.
    bool reaches(const Path &container)
    {
        if (!m_format.field(Meaning::Image) || leadsTo(m_image, container))
            return true;
        return refFor(container, nullptr);
    }

    // Images listed apart: the field here whose values are the numbers there.
    bool refFor(const Path &container, QPair<Path, Path> *pair)
    {
        const Leaf *bestRef = nullptr, *bestId = nullptr;
        double most = 0.0;
        for (const Leaf &ref : leaves()) {
            if (!leadsTo(containerOf(ref.path), container) || leadsTo(containerOf(ref.path), m_image) || ref.kind == Leaf::Kind::Numbers)
                continue;
            const QString name = plainName(ref.key());
            const double says = name.contains(QLatin1String("image")) || name.contains(QLatin1String("img")) || name.contains(QLatin1String("frame")) || name.contains(QLatin1String("file")) || name.contains(QLatin1String("picture")) ? 1.0 : 0.0;
            for (const Leaf &id : leaves()) {
                if (containerOf(id.path) != m_image || (id.kind != Leaf::Kind::Number && id.kind != Leaf::Kind::Text))
                    continue;
                const QSet<QString> there(id.texts.cbegin(), id.texts.cend());
                if (there.size() < id.texts.size() * 9 / 10)
                    continue;
                const auto fitting = std::count_if(ref.texts.cbegin(), ref.texts.cend(), [&](const QString &one) { return there.contains(one); });
                const double share = ref.texts.isEmpty() ? 0.0 : double(fitting) / double(ref.texts.size());
                const QString idName = plainName(id.key());
                const double score = share + says + (idName == QLatin1String("id") || idName.contains(QLatin1String("id")) ? 0.5 : 0.0);
                if (share > 0.3 && (says > 0 || share > 0.95) && score > most) {
                    most = score;
                    bestRef = &ref;
                    bestId = &id;
                }
            }
        }
        if (!bestRef)
            return false;
        if (pair)
            *pair = {bestRef->path, bestId->path};
        return true;
    }

    void link(CustomFormat *format, const Path &container)
    {
        if (!format->field(Meaning::Image) || leadsTo(m_image, container))
            return;
        QPair<Path, Path> pair;
        if (refFor(container, &pair)) {
            format->set(pair.first, Meaning::ImageRef);
            format->set(pair.second, Meaning::ImageId);
        }
    }

    struct Candidate
    {
        CustomFormat format;
        Path objects;
        double hint = 0.0;       // what the names say for it
        Fit fit;
        double score() const { return fit.share() + 0.25 * hint; }
        QString what;
    };

    QVector<CustomFormat::Units> unitsFor(double highest) const
    {
        using Units = CustomFormat::Units;
        if (highest <= 1.05)
            return {Units::Fraction};
        QVector<Units> all{Units::Pixels};
        if (highest <= 100.5)
            all.append(Units::Percent);
        if (highest <= 1000.5 && highest > 100.5)
            all.append(Units::Thousand);
        return all;
    }

    void tryCandidate(Candidate one)
    {
        link(&one.format, one.objects);
        one.fit = m_judge.judge(one.format);
        if (one.fit.objects > 0)
            m_candidates.append(one);
    }

    static double highestOf(const Leaf &leaf, int size = -1)
    {
        double most = 0.0;
        for (const QVector<double> &list : leaf.lists) {
            if (size >= 0 && list.size() != size)
                continue;
            for (double v : list)
                most = std::max(most, std::abs(v));
        }
        return most;
    }

    void chooseGeometry()
    {
        using Form = CustomFormat::BoxForm;
        // ---- a box in one field
        for (const Leaf &leaf : leaves()) {
            if (leaf.kind != Leaf::Kind::Numbers || used(leaf))
                continue;
            const Path container = containerOf(leaf.path);
            if (!reaches(container))
                continue;
            const double four = leaf.sharesOf(4), five = leaf.sharesOf(5), eight = leaf.sharesOf(8);
            const double name = called(leaf, kBoxWords);
            const QString plain = plainName(leaf.path.join(QLatin1Char('_')));
            if (four + five >= 0.9) {
                double highest = 0.0;
                for (const QVector<double> &list : leaf.lists) {
                    for (int i = 0; i < std::min<int>(4, list.size()); ++i)
                        highest = std::max(highest, std::abs(list.at(i)));
                }
                for (Form form : {Form::Corners, Form::CornerSize, Form::MiddleSize, Form::CornersYX, Form::Sides}) {
                    for (CustomFormat::Units units : unitsFor(highest)) {
                        Candidate one{m_format, container, name, {}, QStringLiteral("box")};
                        one.format.set(leaf.path, Meaning::Box);
                        one.format.boxForm = form;
                        one.format.units = units;
                        const auto says = [&plain](const char *words) { return plain.contains(QLatin1String(words)); };
                        if ((form == Form::Corners && (says("xyxy") || says("ltrb") || says("corner"))) || (form == Form::CornerSize && (says("xywh") || says("ltwh"))) || (form == Form::MiddleSize && (says("cxcywh") || says("xywhn") || says("center")))
                            || (form == Form::CornersYX && (says("yxyx") || (says("box2d") && units == CustomFormat::Units::Thousand))))
                            one.hint += 0.5;
                        // What is usual, for when the numbers allow several.
                        one.hint += form == Form::Corners ? 0.02 : form == Form::CornerSize && units == CustomFormat::Units::Pixels ? 0.012 : form == Form::MiddleSize && units == CustomFormat::Units::Fraction ? 0.012 : form == Form::CornersYX || form == Form::Sides ? -0.02 : 0.0;
                        one.hint += likely(units, highest, leaf.count);
                        tryCandidate(one);
                    }
                }
            } else if (eight >= 0.9) {
                for (CustomFormat::Units units : unitsFor(highestOf(leaf))) {
                    Candidate one{m_format, container, std::max(name, called(leaf, kOutlineWords)), {}, QStringLiteral("box")};
                    one.format.set(leaf.path, Meaning::Box);
                    one.format.units = units;
                    one.hint += likely(units, highestOf(leaf), leaf.count);
                    tryCandidate(one);
                }
            }
        }
        // ---- a box in several fields
        std::map<Path, QVector<QPair<const Leaf *, Meaning>>> parts;
        for (const Leaf &leaf : leaves()) {
            if (leaf.kind != Leaf::Kind::Number || used(leaf))
                continue;
            bool wide = false;
            if (isImageSize(leaf.path, &wide))
                continue;
            if (const std::optional<Meaning> side = sideOf(leaf.path))
                parts[containerOf(leaf.path)].append({&leaf, *side});
        }
        for (const auto &[container, sides] : parts) {
            if (sides.size() < 4 || !reaches(container))
                continue;
            const auto has = [&sides](Meaning meaning) { return std::any_of(sides.cbegin(), sides.cend(), [meaning](const auto &one) { return one.second == meaning; }); };
            const bool corners = has(Meaning::Left) && has(Meaning::Right) && has(Meaning::Top) && has(Meaning::Bottom);
            double highest = 0.0;
            Candidate one{m_format, container, 0.8, {}, QStringLiteral("box")};
            for (const auto &[leaf, meaning] : sides) {
                // With both corners, a width is that of the image.
                if (corners && (meaning == Meaning::Width || meaning == Meaning::Height))
                    continue;
                if (one.format.field(meaning))
                    continue;    // the first of two that are called alike
                one.format.set(leaf->path, meaning);
                for (double v : leaf->numbers)
                    highest = std::max(highest, std::abs(v));
            }
            if (!one.format.missing().isEmpty())
                continue;
            for (CustomFormat::Units units : unitsFor(highest)) {
                Candidate now = one;
                now.format.units = units;
                now.hint += likely(units, highest, sides.first().first->count);
                tryCandidate(now);
                if (!corners && has(Meaning::Left) && has(Meaning::Top) && !has(Meaning::MiddleX)) {
                    // "x, y, width, height": x and y can also be the middle.
                    const Path x = now.format.field(Meaning::Left)->path, y = now.format.field(Meaning::Top)->path;
                    now.format.set(x, Meaning::MiddleX);
                    now.format.set(y, Meaning::MiddleY);
                    now.hint += units == CustomFormat::Units::Fraction ? 0.01 : -0.01;
                    tryCandidate(now);
                }
            }
        }
        if ((m_format.kind == PlainTree::Kind::Table || m_format.kind == PlainTree::Kind::Sheet))
            chooseColumns();

        const Candidate *box = bestOf(m_candidates);
        const QVector<Candidate> boxes = m_candidates;
        const std::optional<Candidate> bestBox = box ? std::optional<Candidate>(*box) : std::nullopt;
        m_candidates.clear();

        // ---- outlines
        for (const Leaf &leaf : leaves()) {
            if ((leaf.kind != Leaf::Kind::Numbers && leaf.kind != Leaf::Kind::Rle) || used(leaf))
                continue;
            const Path container = containerOf(leaf.path);
            double name = called(leaf, kOutlineWords);
            // XML has a list of <pt> or <point> in <polygon>.
            if (static const QStringList kOne{"pt", "point", "vertex", "p"}; name == 0.0 && leaf.path.size() > 1 && kOne.contains(plainName(leaf.key()))) {
                Leaf above = leaf;
                above.path.removeLast();
                name = called(above, kOutlineWords);
            }
            const double keypoints = called(leaf, kPointWords.mid(0, 9));
            if (!reaches(container) || keypoints > name)
                continue;
            if (leaf.kind == Leaf::Kind::Rle) {
                Candidate one{m_format, container, 1.0, {}, QStringLiteral("outline")};
                one.format.set(leaf.path, Meaning::Outline);
                tryCandidate(one);
                continue;
            }
            const auto even = std::count_if(leaf.lists.cbegin(), leaf.lists.cend(), [](const QVector<double> &one) { return one.size() >= 6 && one.size() % 2 == 0; });
            QSet<qsizetype> sizes;
            for (const QVector<double> &list : leaf.lists)
                sizes.insert(list.size());
            const bool varies = sizes.size() > 1;
            if (even * 10 < leaf.lists.size() * 8 || (!varies && name == 0.0) || (leaf.sharesOf(8) >= 0.9 && bestBox && bestBox->fit.share() > 0.8))
                continue;
            for (CustomFormat::Units units : unitsFor(highestOf(leaf))) {
                Candidate one{m_format, container, name + likely(units, highestOf(leaf), leaf.count), {}, QStringLiteral("outline")};
                one.format.set(leaf.path, Meaning::Outline);
                one.format.units = units;
                tryCandidate(one);
            }
        }
        if (m_format.kind == PlainTree::Kind::Table)
            chooseRowOutline();
        const Candidate *outline = bestOf(m_candidates);
        const std::optional<Candidate> bestOutline = outline ? std::optional<Candidate>(*outline) : std::nullopt;
        m_candidates.clear();

        // ---- pictures of masks
        for (const Leaf &leaf : leaves()) {
            if (leaf.kind != Leaf::Kind::Text || used(leaf) || called(leaf, {"mask", "maskpath", "maskfile", "segmentationmask"}) == 0.0 || !reaches(containerOf(leaf.path)))
                continue;
            if (m_judge.imageFor(leaf.texts.first(), m_samples.first().file, true).isEmpty())
                continue;
            Candidate one{m_format, containerOf(leaf.path), 1.0, {}, QStringLiteral("mask")};
            one.format.set(leaf.path, Meaning::Mask);
            tryCandidate(one);
        }
        const std::optional<Candidate> bestMask = m_candidates.isEmpty() ? std::nullopt : std::optional<Candidate>(m_candidates.first());
        m_candidates.clear();

        // ---- points of skeletons
        for (const Leaf &leaf : leaves()) {
            if ((leaf.kind != Leaf::Kind::Numbers && leaf.kind != Leaf::Kind::PointMap) || used(leaf) || !reaches(containerOf(leaf.path)))
                continue;
            const double name = called(leaf, kPointWords.mid(0, 9));
            double highest = 0.0;
            int parts = 0;
            if (leaf.kind == Leaf::Kind::Numbers) {
                if (name == 0.0 || leaf.lists.first().size() < 4)
                    continue;
                bool threes = true, flags = true;
                for (const QVector<double> &list : leaf.lists) {
                    threes = threes && list.size() % 3 == 0;
                    for (qsizetype i = 2; i < list.size(); i += 3)
                        flags = flags && list.at(i) >= 0.0 && list.at(i) <= 2.0;
                }
                parts = threes && flags ? 3 : 2;
                for (const QVector<double> &list : leaf.lists) {
                    for (qsizetype i = 0; i < list.size(); ++i) {
                        if (parts == 2 || i % 3 != 2)
                            highest = std::max(highest, std::abs(list.at(i)));
                    }
                }
            } else {
                highest = 2.0;    // told by trying
            }
            for (CustomFormat::Units units : leaf.kind == Leaf::Kind::PointMap ? QVector<CustomFormat::Units>{CustomFormat::Units::Pixels, CustomFormat::Units::Fraction} : unitsFor(highest)) {
                Candidate one{m_format, containerOf(leaf.path), std::max(name, 0.5), {}, QStringLiteral("points")};
                one.format.set(leaf.path, Meaning::Points);
                one.format.units = units;
                one.format.pointParts = parts;
                tryCandidate(one);
            }
        }
        const Candidate *points = bestOf(m_candidates);
        const std::optional<Candidate> bestPoints = points ? std::optional<Candidate>(*points) : std::nullopt;

        // The most exact one leads: points, then outlines, then boxes. A box that says the same
        // about the same objects stays for those without the other.
        std::optional<Candidate> chosen;
        for (const std::optional<Candidate> &one : {bestPoints, bestOutline, bestMask, bestBox}) {
            if (!one || one->fit.share() < 0.5)
                continue;
            if (!chosen) {
                chosen = one;
                continue;
            }
            if (one->objects != chosen->objects || one->format.units != chosen->format.units)
                continue;
            for (const CustomFormat::Field &field : one->format.fields) {
                if (!chosen->format.field(field.meaning))
                    chosen->format.set(field.path, field.meaning);
            }
            chosen->format.boxForm = one->format.boxForm;
        }
        if (!chosen) {
            // Better something to correct than nothing.
            for (const std::optional<Candidate> &one : {bestBox, bestOutline, bestPoints}) {
                if (one && (!chosen || one->score() > chosen->score()) && one->hint >= 0.5)
                    chosen = one;
            }
        }
        if (!chosen)
            return;
        m_format = chosen->format;
        m_objects = chosen->objects;
        m_hasObjects = true;

        // Another way to read the numbers that fits just as well.
        const auto fieldsOfBox = [](const CustomFormat &format) {
            QSet<Path> paths;
            for (const CustomFormat::Field &one : format.fields) {
                if (CustomFormat::isOfBox(one.meaning))
                    paths.insert(one.path);
            }
            return paths;
        };
        const QSet<Path> own = fieldsOfBox(chosen->format);
        if (!bestBox || own.isEmpty() || own != fieldsOfBox(bestBox->format))
            return;
        for (const Candidate &one : boxes) {
            const bool same = one.format.boxForm == bestBox->format.boxForm && one.format.units == bestBox->format.units && one.format.fields == bestBox->format.fields;
            const bool usual = one.format.boxForm != Form::CornersYX && one.format.boxForm != Form::Sides;
            // Percent and thousandths also fit whatever is small enough: worth a word only for a large image.
            const bool units = one.format.units == bestBox->format.units || one.format.units == CustomFormat::Units::Pixels || (m_judge.smallestSide() > 260 && bestBox->fit.objects < 40);
            if (!same && usual && units && fieldsOfBox(one.format) == own && one.fit.share() >= bestBox->fit.share() - 0.01 && bestBox->hint - one.hint < 0.3) {
                m_doubts.append(tr("The numbers of the boxes could also be read in another way. Please look whether the boxes sit on the objects."));
                break;
            }
        }
    }

    // Pixels of a large image that never go beyond 100 are more likely percent.
    double likely(CustomFormat::Units units, double highest, int count)
    {
        const int side = m_judge.smallestSide();
        if (units == CustomFormat::Units::Percent)
            return side > 260 && highest > 85 && count >= 12 ? 0.05 : -0.1;
        if (units == CustomFormat::Units::Thousand)
            return highest > 900 && side > 0 && side > 1500 ? 0.0 : -0.05;
        return 0.0;
    }

    static const Candidate *bestOf(const QVector<Candidate> &all)
    {
        const Candidate *best = nullptr;
        for (const Candidate &one : all) {
            if (!best || one.score() > best->score())
                best = &one;
        }
        return best;
    }

    // Columns without names: four numbers beside each other that make boxes.
    void chooseColumns()
    {
        if (m_format.table.heads)
            return;
        QVector<const Leaf *> columns;
        for (const Leaf &leaf : leaves()) {
            if (leaf.path.size() == 2 && isNumber(leaf.path.last()))
                columns.append(&leaf);
        }
        std::sort(columns.begin(), columns.end(), [](const Leaf *a, const Leaf *b) { return a->path.last().toInt() < b->path.last().toInt(); });
        for (int i = 0; i + 3 < columns.size() && i < 12; ++i) {
            double highest = 0.0;
            bool fits = true;
            for (int k = 0; k < 4; ++k) {
                const Leaf *one = columns.at(i + k);
                fits = fits && one->kind == Leaf::Kind::Number && !used(*one) && one->path.last().toInt() == columns.at(i)->path.last().toInt() + k;
                for (double v : one->numbers)
                    highest = std::max(highest, std::abs(v));
            }
            if (!fits)
                continue;
            static const Meaning kSets[3][4] = {{Meaning::Left, Meaning::Top, Meaning::Right, Meaning::Bottom}, {Meaning::Left, Meaning::Top, Meaning::Width, Meaning::Height}, {Meaning::MiddleX, Meaning::MiddleY, Meaning::Width, Meaning::Height}};
            for (int set = 0; set < 3; ++set) {
                for (CustomFormat::Units units : unitsFor(highest)) {
                    Candidate one{m_format, columns.at(i)->path.mid(0, 1), 0.3, {}, QStringLiteral("box")};
                    for (int k = 0; k < 4; ++k)
                        one.format.set(columns.at(i + k)->path, kSets[set][k]);
                    one.format.units = units;
                    one.hint += (set == 0 ? 0.02 : set == 2 && units == CustomFormat::Units::Fraction ? 0.015 : 0.0) + likely(units, highest, columns.at(i)->count);
                    // A column that hardly changes is a number of a class, and no side.
                    if (columns.at(i)->allWhole() && columns.at(i)->distinct() <= std::max(3, columns.at(i)->count / 10) && highest > 20)
                        one.hint -= 0.1;
                    tryCandidate(one);
                }
            }
        }
    }

    // Rows of any length: "class x y x y x y ...".
    void chooseRowOutline()
    {
        if (m_format.table.heads)
            return;
        QSet<qsizetype> lengths;
        double highest = 0.0;
        int rows = 0;
        for (const Sample &sample : m_samples) {
            for (const QJsonValue &row : sample.root.toArray()) {
                lengths.insert(row.toObject().size());
                ++rows;
            }
        }
        if (lengths.size() < 2 || rows == 0 || *std::max_element(lengths.cbegin(), lengths.cend()) < 7)
            return;
        for (int from = 1; from <= 4; ++from) {
            const Path path{kEach, QString::number(from) + kRest};
            bool even = true;
            for (const qsizetype n : std::as_const(lengths))
                even = even && (n - from + 1) % 2 == 0;
            if (!even)
                continue;
            highest = 0.0;
            for (const Leaf &leaf : leaves()) {
                if (leaf.path.size() == 2 && leaf.path.last().toInt() >= from) {
                    for (double v : leaf.numbers)
                        highest = std::max(highest, std::abs(v));
                }
            }
            for (CustomFormat::Units units : unitsFor(highest)) {
                Candidate one{m_format, Path{kEach}, 0.8 + likely(units, highest, rows), {}, QStringLiteral("outline")};
                one.format.set(path, Meaning::Outline);
                one.format.units = units;
                tryCandidate(one);
            }
        }
    }

    void chooseAboutObjects()
    {
        // ---- the class
        const Leaf *best = nullptr;
        double most = 0.15;
        for (const Leaf &leaf : leaves()) {
            const Path container = containerOf(leaf.path);
            if ((leaf.kind != Leaf::Kind::Text && leaf.kind != Leaf::Kind::Number) || used(leaf) || !leadsTo(container, *m_objects) || (leaf.kind == Leaf::Kind::Number && !leaf.allWhole()))
                continue;
            if (insideOutline(leaf))
                continue;
            const double name = std::max(called(leaf, kClassWords), 0.0);
            const int distinct = leaf.distinct();
            const double few = 1.0 - double(distinct) / std::max(1, leaf.count);
            if (name == 0.0 && (few < 0.5 || leaf.count < 4))
                continue;
            if (called(leaf, kTrackWords + kScoreWords) >= 1.0 || plainName(leaf.key()) == QLatin1String("id"))
                continue;
            const bool own = container == *m_objects;
            // A number about the whole image, such as its height, that nothing calls a class is none.
            if (name == 0.0 && !own && leaf.kind == Leaf::Kind::Number)
                continue;
            const bool flag = std::all_of(leaf.texts.cbegin(), leaf.texts.cend(), [](const QString &t) { return t == QLatin1String("true") || t == QLatin1String("false") || t.isEmpty(); });
            const bool isLong = std::any_of(leaf.texts.cbegin(), leaf.texts.cend(), [](const QString &t) { return t.count(QLatin1Char(' ')) > 7; });
            double score = name * 1.5 + 0.4 * few + (leaf.kind == Leaf::Kind::Text ? 0.45 : 0.0) + (own ? 0.4 : 0.0) - (flag ? 2.0 : 0.0) - (isLong ? 1.0 : 0.0);
            const QString plain = plainName(leaf.key());
            // "type": "rectangle" is the kind of shape.
            static const QSet<QString> shapes{"rectangle", "rect", "polygon", "box", "bbox", "circle", "point", "line", "ellipse", "rectanglelabels", "bounding_box", "boundingbox"};
            if (std::all_of(leaf.texts.cbegin(), leaf.texts.cend(), [](const QString &t) { return shapes.contains(t.toLower()); }))
                score -= 2.0;
            if (plain == QLatin1String("type") || plain == QLatin1String("name") || plain == QLatin1String("object"))
                score -= 0.3;
            if (leaf.path.size() == 2 && isNumber(leaf.path.last()))
                score += 0.2;    // a column without a name
            if (score > most) {
                most = score;
                best = &leaf;
            }
        }
        if (best) {
            m_format.set(best->path, Meaning::Class);
            chooseClassNames(*best);
        } else {
            m_doubts.append(tr("No field gives a class; everything becomes \"object\"."));
        }

        // ---- the rest
        const auto take = [this](Meaning meaning, const QStringList &words, const std::function<bool(const Leaf &)> &may, bool within = true) {
            const Leaf *found = nullptr;
            double sure = 0.0;
            for (const Leaf &leaf : leaves()) {
                if (used(leaf) || containerOf(leaf.path) != *m_objects || !may(leaf) || insideOutline(leaf))
                    continue;
                const double name = called(leaf, words, within);
                if (name > sure) {
                    sure = name;
                    found = &leaf;
                }
            }
            if (found)
                m_format.set(found->path, meaning);
        };
        const auto isShare = [](const Leaf &leaf) { return leaf.kind == Leaf::Kind::Number && std::all_of(leaf.numbers.cbegin(), leaf.numbers.cend(), [](double v) { return v >= 0.0 && v <= 100.0; }); };
        take(Meaning::Score, kScoreWords, isShare);
        take(Meaning::Track, kTrackWords, [](const Leaf &leaf) { return leaf.kind == Leaf::Kind::Text || leaf.allWhole(); });
        if (m_format.field(Meaning::Box) || m_format.field(Meaning::Left) || m_format.field(Meaning::MiddleX))
            take(Meaning::Angle, kAngleWords, [](const Leaf &leaf) { return leaf.kind == Leaf::Kind::Number; });
        if (const CustomFormat::Field *angle = m_format.field(Meaning::Angle)) {
            for (const Leaf &leaf : leaves()) {
                if (leaf.path == angle->path)
                    m_format.radians = !leaf.allWhole() && std::all_of(leaf.numbers.cbegin(), leaf.numbers.cend(), [](double v) { return std::abs(v) <= 6.2832; });
            }
        }
        take(Meaning::Words, kWordsWords, [](const Leaf &leaf) { return leaf.kind == Leaf::Kind::Text; });
        take(Meaning::Phrase, kPhraseWords, [](const Leaf &leaf) { return leaf.kind == Leaf::Kind::Text; });
        // Simple things that are said about each object stay with it.
        for (const Leaf &leaf : leaves()) {
            if (used(leaf) || containerOf(leaf.path) != *m_objects || insideOutline(leaf) || (leaf.kind != Leaf::Kind::Text && leaf.kind != Leaf::Kind::Number) || (leaf.path.size() == 2 && isNumber(leaf.path.last())))
                continue;
            const QString plain = plainName(leaf.key());
            if (plain == QLatin1String("id") || plain.endsWith(QLatin1String("uuid")) || plain == QLatin1String("area") || leaf.distinct() > 20 || (leaf.distinct() > 1 && leaf.distinct() == leaf.count) || sideOf(leaf.path))
                continue;
            bool wide = false;
            if (!isImageSize(leaf.path, &wide))
                m_format.set(leaf.path, Meaning::Property);
        }
    }

    bool insideOutline(const Leaf &leaf) const
    {
        for (Meaning meaning : {Meaning::Outline, Meaning::Points, Meaning::Box}) {
            const CustomFormat::Field *field = m_format.field(meaning);
            if (field && leaf.path.size() > field->path.size() && leadsTo(field->path, leaf.path))
                return true;
            // The columns of a row that is an outline.
            if (field && field->path.last().endsWith(kRest) && leaf.path.size() == 2 && leaf.path.last().toInt() >= field->path.last().chopped(1).toInt())
                return true;
        }
        return false;
    }

    // Classes that are listed apart: {"categories": [{"id": 1, "name": "cat"}]}, ["cat", "dog"],
    // {"0": "cat", "1": "dog"}, {"cat": 0, "dog": 1}.
    void chooseClassNames(const Leaf &ref)
    {
        const QSet<QString> refs(ref.texts.cbegin(), ref.texts.cend());
        const Leaf *bestName = nullptr, *bestId = nullptr;
        double most = 0.0;
        for (const Leaf &name : leaves()) {
            const Path container = containerOf(name.path);
            if (name.kind != Leaf::Kind::Text || used(name) || container.isEmpty() || leadsTo(container, *m_objects) || leadsTo(container, m_image))
                continue;
            if (name.distinct() * 10 < name.count * 9 && m_samples.size() == 1)
                continue;
            const double says = called(name, {"name", "label", "title", "class", "category", "classname", "displayname"}) + (called(name, {"names", "classes", "categories", "labels", "labelmap", "classnames"}) > 0 ? 0.6 : 0.0)
                                + (std::any_of(container.cbegin(), container.cend(), [](const QString &step) { static const QStringList words{"categories", "classes", "labels", "names", "labelmap", "classnames", "classmap", "categorymap", "types"}; return words.contains(plainName(step)); }) ? 0.6 : 0.0);
            for (const Leaf &id : leaves()) {
                if (&id == &name || containerOf(id.path) != container || (id.kind != Leaf::Kind::Number && id.kind != Leaf::Kind::Text))
                    continue;
                const QSet<QString> there(id.texts.cbegin(), id.texts.cend());
                const auto fitting = std::count_if(refs.cbegin(), refs.cend(), [&](const QString &one) { return there.contains(one); });
                const double share = double(fitting) / std::max<qsizetype>(1, refs.size());
                if (share >= 0.9 && says + share > most) {
                    most = says + share;
                    bestName = &name;
                    bestId = &id;
                }
            }
            if (ref.kind == Leaf::Kind::Number && container.last() == kEach && says >= 0.6 && 0.5 + says > most) {
                double highest = 0.0;
                for (double v : ref.numbers)
                    highest = std::max(highest, v);
                if (highest < name.count) {
                    most = 0.5 + says;
                    bestName = &name;
                    bestId = nullptr;
                }
            }
        }
        if (!bestName)
            return;
        m_format.set(bestName->path, Meaning::ClassName);
        if (bestId)
            m_format.set(bestId->path, Meaning::ClassId);
    }

    void chooseAboutImages()
    {
        const auto ofImage = [this](const Leaf &leaf) { return containerOf(leaf.path) == m_image; };
        const bool flat = m_hasObjects && *m_objects == m_image;    // a row for each object, that also names its image
        for (const Leaf &leaf : leaves()) {
            bool wide = false;
            if (used(leaf) || leaf.kind != Leaf::Kind::Number || !ofImage(leaf))
                continue;
            if (isImageSize(leaf.path, &wide)) {
                m_format.set(leaf.path, wide ? Meaning::ImageWidth : Meaning::ImageHeight);
                continue;
            }
            const std::optional<Meaning> side = sideOf(leaf.path);
            const bool sized = (side == Meaning::Width || side == Meaning::Height) && std::all_of(leaf.numbers.cbegin(), leaf.numbers.cend(), [](double v) { return v >= 8 && v == std::floor(v); });
            if (sized && !(flat && m_format.field(side == Meaning::Width ? Meaning::Width : Meaning::Height)) && !m_format.field(side == Meaning::Width ? Meaning::ImageWidth : Meaning::ImageHeight))
                m_format.set(leaf.path, side == Meaning::Width ? Meaning::ImageWidth : Meaning::ImageHeight);
        }
        for (const Leaf &leaf : leaves()) {
            if (used(leaf) || leaf.kind != Leaf::Kind::Text || !ofImage(leaf) || called(leaf, kPartWords, false) == 0.0 || m_format.field(Meaning::Part))
                continue;
            if (std::all_of(leaf.texts.cbegin(), leaf.texts.cend(), [](const QString &one) { return DatasetPath::partOf(one).has_value(); }))
                m_format.set(leaf.path, Meaning::Part);
        }

        // ---- texts
        const auto near = [this](const Leaf &leaf) { const Path container = containerOf(leaf.path); return leadsTo(m_image, container) && !(m_hasObjects && container == *m_objects); };
        const Leaf *question = nullptr, *answer = nullptr;
        for (const Leaf &leaf : leaves()) {
            if (used(leaf) || (leaf.kind != Leaf::Kind::Text && leaf.kind != Leaf::Kind::Number) || !(near(leaf) || refFor(containerOf(leaf.path), nullptr)))
                continue;
            if (!question && leaf.kind == Leaf::Kind::Text && called(leaf, {"question", "query", "frage", "instruction"}, false) > 0)
                question = &leaf;
            if (!answer && called(leaf, {"answer", "answers", "response", "antwort", "multiplechoiceanswer"}, false) > 0)
                answer = &leaf;
        }
        if (question && answer && containerOf(answer->path) == containerOf(question->path)) {
            m_format.set(question->path, Meaning::Question);
            m_format.set(answer->path, Meaning::Answer);
            if (!near(*question))
                link(&m_format, containerOf(question->path));
        }
        for (const Leaf &leaf : leaves()) {
            if (used(leaf) || leaf.kind != Leaf::Kind::Text || flat)
                continue;
            const double words = std::accumulate(leaf.texts.cbegin(), leaf.texts.cend(), 0.0, [](double sum, const QString &one) { return sum + one.count(QLatin1Char(' ')) + 1; }) / std::max(1, int(leaf.texts.size()));
            if (words < 2.5 || called(leaf, kCaptionWords) == 0.0)
                continue;
            if (near(leaf)) {
                m_format.set(leaf.path, Meaning::Caption);
            } else if (!m_hasObjects && refFor(containerOf(leaf.path), nullptr)) {
                m_format.set(leaf.path, Meaning::Caption);
                link(&m_format, containerOf(leaf.path));
            }
        }

        // ---- classes of whole images
        const bool says = m_hasObjects || m_format.field(Meaning::Caption) || m_format.field(Meaning::Question);
        const Leaf *best = nullptr;
        double most = 0.0;
        for (const Leaf &leaf : leaves()) {
            if (used(leaf) || !near(leaf) || flat || (leaf.kind != Leaf::Kind::Text && !(leaf.kind == Leaf::Kind::Number && leaf.allWhole())))
                continue;
            const double name = called(leaf, kImageClassWords);
            const double few = 1.0 - double(leaf.distinct()) / std::max(1, leaf.count);
            const bool column = leaf.path.size() == 2 && isNumber(leaf.path.last()) && !m_format.table.heads;
            const bool isLong = std::any_of(leaf.texts.cbegin(), leaf.texts.cend(), [](const QString &t) { return t.size() > 60; });
            if (isLong || (name == 0.0 && !(column && !says && few > 0.4)) || (says && (name < 1.0 || leaf.kind == Leaf::Kind::Number)) || plainName(leaf.key()) == QLatin1String("id"))
                continue;
            const double score = name + few + (leaf.kind == Leaf::Kind::Text ? 0.3 : 0.0);
            if (score > most) {
                most = score;
                best = &leaf;
            }
        }
        if (best) {
            m_format.set(best->path, Meaning::ImageClass);
            if (!says)
                chooseClassNamesOfImages(*best);
        }
    }

    void chooseClassNamesOfImages(const Leaf &ref)
    {
        m_objects = m_image;
        chooseClassNames(ref);
        m_objects.reset();
    }

    std::optional<CustomFormats::Suggestion> result()
    {
        CustomFormats::Suggestion out;
        out.format = m_format;
        for (const Leaf &leaf : leaves())
            out.fields.append({leaf.path, leaf.examples, leaf.count});
        for (const CustomFormat::Field &field : m_format.fields) {
            if (std::none_of(out.fields.cbegin(), out.fields.cend(), [&](const CustomFormats::FieldSeen &one) { return one.path == field.path; }))
                out.fields.append({field.path, {}, 0});
        }
        out.doubts = m_doubts;
        const Fit fit = m_judge.judge(m_format, false);
        out.imagesFound = fit.images ? double(fit.found) / fit.images : 0.0;
        out.boxesFit = fit.objects + fit.unusable ? fit.share() : 1.0;
        out.objects = fit.objects;
        out.isPart = m_isPart;
        return out;
    }

    const FolderScan &m_scan;
    const QVector<Sample> &m_samples;
    CustomFormat m_format;
    Judge m_judge;
    Fields m_fields;
    int m_imageCount;
    Path m_image;
    std::optional<Path> m_objects;
    bool m_hasObjects = false;
    bool m_isPart = false;
    QVector<Candidate> m_candidates;
    QStringList m_doubts;
};

// ---- sample files -------------------------------------------------------------------------------------

QStringList spread(const QStringList &all, int most)
{
    if (all.size() <= most)
        return all;
    QStringList some;
    for (int i = 0; i < most; ++i)
        some << all.at(qsizetype(qint64(i) * all.size() / most));
    return some;
}

// Parquet with images in it brings them along: `taken` is then the folder that they went to.
QVector<Sample> samplesOf(const FolderScan &scan, const QStringList &files, CustomFormat *format, bool findStyle, std::shared_ptr<const FolderScan> *taken)
{
    QVector<Sample> samples;
    const QStringList some = spread(files, kSampleFiles);
    if (format->kind == PlainTree::Kind::Parquet) {
        QStringList absolute;
        for (const QString &file : files)
            absolute << scan.absolute(file);
        int images = 0;
        QSet<QString> names;
        const QString folder = TakenOut::folderFor(absolute);
        TakenOut::make(folder, absolute);
        for (const QString &file : some.mid(0, 3)) {
            QString error;
            const QJsonValue root = readParquet(scan.absolute(file), folder, 40, &names, &images, {}, &error);
            if (!root.isUndefined())
                samples.append({file, root});
        }
        if (images > 0)
            *taken = FolderScan::read(folder);
        return samples;
    }
    QVector<QPair<QString, QByteArray>> texts;
    for (const QString &file : some) {
        QString error;
        const QByteArray bytes = bytesOf(scan.absolute(file), &error);
        if (error.isEmpty() && !bytes.trimmed().isEmpty())
            texts.append({file, bytes});
    }
    if (findStyle && format->kind == PlainTree::Kind::Table) {
        // As most of the files are written. One that is no table is a text.
        QHash<QString, int> styles;
        QHash<QString, PlainTree::TableStyle> byName;
        int none = 0;
        for (const auto &[file, bytes] : std::as_const(texts)) {
            const std::optional<PlainTree::TableStyle> style = PlainTree::tableStyleOf(PlainTree::textOf(bytes));
            if (!style) {
                ++none;
                continue;
            }
            const QString name = QString(style->separator) + (style->heads ? QLatin1Char('1') : QLatin1Char('0'));
            ++styles[name];
            byName.insert(name, *style);
        }
        QString most;
        for (auto it = styles.constBegin(); it != styles.constEnd(); ++it) {
            if (it.value() > styles.value(most))
                most = it.key();
        }
        if (most.isEmpty() || none > styles.value(most))
            format->kind = PlainTree::Kind::Text;
        else
            format->table = byName.value(most);
    }
    if (findStyle && format->kind == PlainTree::Kind::Sheet && !texts.isEmpty()) {
        QString error;
        if (const auto rows = PlainTree::readSheet(texts.first().second, &error)) {
            QStringList lines;
            for (const QStringList &row : rows->mid(0, 40)) {
                QStringList cells;
                for (QString cell : row)
                    cells << QLatin1Char('"') + cell.replace(QLatin1Char('"'), QLatin1String("\"\"")) + QLatin1Char('"');
                lines << cells.join(QLatin1Char(','));
            }
            if (const auto style = PlainTree::tableStyleOf(lines.join(QLatin1Char('\n'))))
                format->table.heads = style->heads;
        }
    }
    for (const auto &[file, bytes] : std::as_const(texts)) {
        QString error;
        const QJsonValue root = PlainTree::parse(format->kind, bytes, format->table, &error);
        if (!root.isUndefined() && !root.isNull())
            samples.append({file, root});
    }
    return samples;
}

// The same way through the files that the format says: every field that it needs is there.
bool hasFields(const CustomFormat &format, const QVector<Sample> &samples)
{
    const QVector<CustomImage> images = [&] {
        QVector<CustomImage> all;
        for (const Sample &one : samples)
            all += readTree(format, one.root, 20, false);
        return all;
    }();
    int objects = 0, classes = 0, lost = 0, says = 0;
    for (const CustomImage &image : images) {
        objects += int(image.objects.size());
        lost += image.unusable;
        says += int(image.texts.size() + image.classes.size());
        for (const CustomImage::Object &object : image.objects)
            classes += !object.className.isEmpty();
    }
    const bool wantsObjects = std::any_of(format.fields.cbegin(), format.fields.cend(), [](const CustomFormat::Field &one) { return one.meaning == Meaning::Outline || one.meaning == Meaning::Points || one.meaning == Meaning::Mask || CustomFormat::isOfBox(one.meaning); });
    if (wantsObjects)
        return objects > 0 && lost * 4 <= objects && (!format.field(Meaning::Class) || classes * 2 > objects);
    return says > 0;
}

} // namespace

namespace CustomFormats {

// Files of the same kind that belong together: a folder of many, or one file and those like it.
QVector<DatasetSource> labelFiles(const FolderScan &scan)
{
    QVector<DatasetSource> all;
    for (const char *ending : {"json", "jsonl", "ndjson", "yaml", "yml", "xml", "csv", "tsv", "parquet", "xlsx", "txt"}) {
        const QMap<QString, QStringList> byFolder = scan.files(QLatin1String(ending));
        QMap<QString, QStringList> sets;    // by the name without train, val and test
        QHash<QString, int> counts;
        for (auto it = byFolder.constBegin(); it != byFolder.constEnd(); ++it) {
            QStringList files;
            for (const QString &name : it.value()) {
                if (!isNoLabelFile(name))
                    files.append(DatasetPath::join(it.key(), name));
            }
            if (files.isEmpty())
                continue;
            if (files.size() > 12) {
                const QString set = QStringLiteral("/") + DatasetPath::withoutPart(it.key()).section(QLatin1Char('/'), -1);
                sets[set].append(it.key());
                counts[set] += int(files.size());
                continue;
            }
            // Label files called like images belong together; others do by their names.
            QStringList named, others;
            for (const QString &file : std::as_const(files))
                (scan.findImages(DatasetPath::stemOf(file), file).isEmpty() ? others : named).append(file);
            if (!named.isEmpty()) {
                sets[QStringLiteral("//")] += named;
                counts[QStringLiteral("//")] += int(named.size());
            }
            for (const QString &file : std::as_const(others)) {
                static const QRegularExpression shard(QStringLiteral("[-_]?\\d+(?:-of-\\d+)?$"));
                const QString set = DatasetPath::withoutPart(DatasetPath::join(it.key(), DatasetPath::stemOf(file))).remove(shard);
                sets[set].append(file);
                ++counts[set];
            }
        }
        for (auto it = sets.constBegin(); it != sets.constEnd(); ++it) {
            DatasetSource source;
            source.formatId = formatId();
            source.files = it.value();
            source.labelFileCount = counts.value(it.key());
            const QString about = it.key().startsWith(QLatin1Char('/')) ? it.key().mid(1) : it.key();
            source.name = about == QLatin1String("/") ? QString() : DatasetPath::describe(about);
            all.append(source);
        }
    }
    // Many files first; a file or two beside them are seldom the labels.
    std::stable_sort(all.begin(), all.end(), [](const DatasetSource &a, const DatasetSource &b) { return a.labelFileCount > b.labelFileCount; });
    return all.mid(0, 12);
}

std::optional<Suggestion> suggest(const FolderScan &scan, const FolderScan::Progress &progress)
{
    std::optional<Suggestion> best;
    double most = -1.0;
    const QVector<DatasetSource> sources = labelFiles(scan);
    for (int i = 0; i < sources.size(); ++i) {
        if (progress && !progress(i, int(sources.size())))
            return std::nullopt;
        DatasetSource source = sources.at(i);
        const QStringList files = filesOf(scan, source);
        const std::optional<PlainTree::Kind> kind = files.isEmpty() ? std::nullopt : PlainTree::kindOf(files.first());
        if (!kind)
            continue;
        CustomFormat start;
        start.kind = *kind;
        std::shared_ptr<const FolderScan> taken;
        const QVector<Sample> samples = samplesOf(scan, files, &start, true, &taken);
        if (samples.isEmpty())
            continue;
        const FolderScan &images = taken ? *taken : scan;
        Suggester suggester(images, samples, start, images.imageCount());
        std::optional<Suggestion> one = suggester.run();
        if (!one)
            continue;
        const bool complete = one->format.missing().isEmpty();
        const bool objects = one->objects > 0;
        const double score = (complete ? 2.0 : 0.0) + one->imagesFound * 2.0 + (objects ? 1.0 + one->boxesFit : 0.0) + (one->format.kind == PlainTree::Kind::Text ? -1.0 : 0.0)
                             + 0.2 * std::min(1.0, double(source.labelFileCount) / std::max(1, scan.imageCount()));
        if (score > most) {
            most = score;
            source.custom = std::make_shared<CustomFormat>(one->format);
            source.confidence = one->isUsable() && (one->imagesFound >= 0.5 || one->isPart) && one->boxesFit >= 0.6 ? 40 : 5;
            one->source = source;
            best = one;
        }
    }
    return best;
}

std::optional<DatasetSource> sourceFor(const FolderScan &scan, const CustomFormat &format, const QString &name)
{
    for (DatasetSource source : labelFiles(scan)) {
        source.custom = std::make_shared<CustomFormat>(format);
        const QStringList files = filesOf(scan, source);
        if (files.isEmpty())
            continue;
        const std::optional<PlainTree::Kind> kind = PlainTree::kindOf(files.first());
        if (kind != format.kind && !(kind == PlainTree::Kind::Table && format.kind == PlainTree::Kind::Text) && !(kind == PlainTree::Kind::Json && format.kind == PlainTree::Kind::JsonLines))
            continue;
        CustomFormat copy = format;
        std::shared_ptr<const FolderScan> taken;
        const QVector<Sample> samples = samplesOf(scan, spread(files, 6), &copy, false, &taken);
        if (samples.isEmpty() || !hasFields(format, samples))
            continue;
        Judge judge(taken ? *taken : scan, samples);
        const Fit fit = judge.judge(format, false);
        if (fit.found == 0 || (fit.objects > 0 && fit.share() < 0.6))
            continue;
        source.name = name;
        source.confidence = 120;    // before all others: it was made for these files
        return source;
    }
    return std::nullopt;
}

struct Bench::Data
{
    std::shared_ptr<const FolderScan> scan;    // with the images: of the folder, or of what was taken out
    QVector<Sample> samples;
    std::unique_ptr<Judge> judge;
};

Bench::Bench() : d(std::make_unique<Data>()) {}
Bench::~Bench() = default;

std::shared_ptr<Bench> Bench::open(std::shared_ptr<const FolderScan> scan, const DatasetSource &source, const std::optional<CustomFormat> &format, QString *error)
{
    const QStringList files = filesOf(*scan, source);
    const std::optional<PlainTree::Kind> kind = files.isEmpty() ? std::nullopt : PlainTree::kindOf(files.first());
    if (!kind) {
        *error = tr("There are no such label files.");
        return nullptr;
    }
    CustomFormat start = format.value_or(CustomFormat());
    if (!format)
        start.kind = *kind;
    std::shared_ptr<Bench> bench(new Bench);
    std::shared_ptr<const FolderScan> taken;
    bench->d->samples = samplesOf(*scan, files, &start, !format, &taken);
    bench->d->scan = taken ? taken : scan;
    if (bench->d->samples.isEmpty()) {
        *error = tr("None of these files could be read.");
        return nullptr;
    }
    bench->d->judge = std::make_unique<Judge>(*bench->d->scan, bench->d->samples);
    CustomFormat bare;
    bare.kind = start.kind;
    bare.table = start.table;
    Suggester suggester(*bench->d->scan, bench->d->samples, bare, bench->d->scan->imageCount());
    bench->m_suggestion = suggester.run().value_or(Suggestion());
    bench->m_suggestion.source = source;
    // Of a format that is given, only the way of writing may be set: "read it as a table with ;".
    if (format && !format->fields.isEmpty())
        bench->change(*format);
    bench->m_suggestion.source.custom = std::make_shared<CustomFormat>(bench->m_suggestion.format);
    return bench;
}

void Bench::change(const CustomFormat &format)
{
    const Fit fit = d->judge->judge(format, false);
    m_suggestion.format = format;
    m_suggestion.imagesFound = fit.images ? double(fit.found) / fit.images : 0.0;
    m_suggestion.boxesFit = fit.objects + fit.unusable ? fit.share() : 1.0;
    m_suggestion.objects = fit.objects;
    m_suggestion.doubts.clear();
    m_suggestion.source.custom = std::make_shared<CustomFormat>(format);
    for (const CustomFormat::Field &field : format.fields) {
        if (std::none_of(m_suggestion.fields.cbegin(), m_suggestion.fields.cend(), [&](const FieldSeen &one) { return one.path == field.path; }))
            m_suggestion.fields.append({field.path, {}, 0});
    }
}

QVector<Shown> Bench::shown(int most) const
{
    QVector<Shown> out;
    const QVector<Sample> &files = d->samples;
    const FolderScan &images = *d->scan;
    Judge &judge = *d->judge;
    const CustomFormat &format = m_suggestion.format;
    QVector<Shown> without;
    for (const Sample &sample : files) {
        const int each = std::max(1, most * 3 / std::max(1, int(files.size())));
        int here = 0;
        for (const CustomImage &image : readTree(format, sample.root, files.size() > most ? 2 : kSampleImages, false)) {
            const QString path = judge.imageFor(image.name.isEmpty() ? DatasetPath::stemOf(sample.file) : image.name, sample.file, !image.name.isEmpty());
            if (path.isEmpty())
                continue;
            Shown one;
            one.path = images.absolute(path);
            one.size = judge.sizeOf(path);
            if (one.size.isEmpty())
                continue;
            const double sx = format.units != CustomFormat::Units::Pixels ? one.size.width() : image.size.isEmpty() ? 1.0 : double(one.size.width()) / image.size.width();
            const double sy = format.units != CustomFormat::Units::Pixels ? one.size.height() : image.size.isEmpty() ? 1.0 : double(one.size.height()) / image.size.height();
            for (const CustomImage::Object &object : image.objects) {
                AnnoShape shape = object.shape;
                QVector<QPointF> points = shape.points();
                for (QPointF &p : points)
                    p = QPointF(p.x() * sx, p.y() * sy);
                const QVector<int> flags = shape.visibilityFlags();
                shape.setPoints(points);
                shape.setVisibilityFlags(flags);
                one.objects.append({shape, object.className});
            }
            one.classes = image.classes;
            for (const ImageText &text : image.texts)
                one.texts << (text.kind == ImageText::Kind::Question ? text.text + QStringLiteral(" \u2014 ") + text.answer : text.text);
            const bool empty = one.objects.isEmpty() && one.classes.isEmpty() && one.texts.isEmpty();
            (empty ? without : out).append(one);
            if (out.size() >= most)
                return out;
            if (++here >= each && files.size() > 1)
                break;
        }
    }
    return out + without.mid(0, most - out.size());
}

} // namespace CustomFormats
