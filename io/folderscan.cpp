#include "folderscan.h"

#include "nuimagesformat.h"

#include "../core/naturalorder.h"
#include "../core/imagefoldersource.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace {

const QSet<QString> &imageExtensions()
{
    static const QSet<QString> set = [] {
        QSet<QString> all;
        for (const QString &filter : ImageFolderSource::supportedNameFilters())
            all.insert(filter.mid(2).toLower());   // "*.png" -> "png"
        return all;
    }();
    return set;
}

const QSet<QString> &labelExtensions()
{
    static const QSet<QString> set{"json", "xml", "txt", "yaml", "yml", "names", "labels", "csv", "tsv", "jsonl", "xlsx", "parquet", "ndjson", "tfrecord", "tfrecords", "record"};
    return set;
}

// Reads a JSON file just far enough to know its shape: the keys of the outer
// object (or of the first object in an outer array), and for each of those that
// is an array of objects, the keys of its first object.
class JsonShape
{
public:
    bool rootIsArray = false;
    QStringList keys;                       // outer keys
    QHash<QString, QStringList> inner;      // outer key -> keys of its first object

    // `decided` looks at what is known so far and returns true to stop.
    void read(QFile *file, const std::function<bool(const JsonShape &)> &decided)
    {
        QByteArray chunk;
        QByteArray text;
        bool inString = false;
        bool escaped = false;
        bool keyExpected = false;
        int depth = 0;
        QVector<bool> isObject;    // per depth
        QString outerKey;
        QSet<QString> innerDone;
        bool started = false;
        bool pendingKey = false;   // `text` may be a key: a ':' will tell

        while (!(chunk = file->read(1 << 20)).isEmpty()) {
            for (const char c : std::as_const(chunk)) {
                if (inString) {
                    if (escaped) {
                        escaped = false;
                    } else if (c == '\\') {
                        escaped = true;
                    } else if (c == '"') {
                        inString = false;
                        pendingKey = keyExpected;
                        continue;
                    }
                    if (keyExpected && text.size() < 128)
                        text.append(c);
                    continue;
                }
                switch (c) {
                case '"':
                    inString = true;
                    keyExpected = !isObject.isEmpty() && isObject.last() && wanted(depth);
                    text.clear();
                    break;
                case ':':
                    if (pendingKey) {
                        const QString key = QString::fromUtf8(text);
                        const int outerDepth = rootIsArray ? 2 : 1;
                        if (depth == outerDepth) {
                            keys.append(key);
                            outerKey = key;
                        } else if (depth == outerDepth + 2 && !innerDone.contains(outerKey)) {
                            inner[outerKey].append(key);
                        }
                        pendingKey = false;
                        if (decided(*this))
                            return;
                    }
                    break;
                case '{':
                case '[':
                    if (!started) {
                        started = true;
                        rootIsArray = c == '[';
                    }
                    pendingKey = false;
                    isObject.append(c == '{');
                    ++depth;
                    break;
                case '}':
                case ']':
                    pendingKey = false;
                    if (depth == (rootIsArray ? 2 : 1) + 2 && c == '}')
                        innerDone.insert(outerKey);
                    if (!isObject.isEmpty())
                        isObject.removeLast();
                    --depth;
                    if (depth <= (rootIsArray ? 1 : 0))
                        return;   // the first element, or everything, has been seen
                    break;
                case ',':
                    pendingKey = false;
                    break;
                default:
                    if (!started && c != ' ' && c != '\n' && c != '\r' && c != '\t'
                        && uchar(c) < 0x80) {
                        return;   // not JSON
                    }
                    break;
                }
            }
        }
    }

private:
    bool wanted(int depth) const { return depth <= (rootIsArray ? 4 : 3); }
};

JsonKind kindOf(const JsonShape &shape)
{
    const auto has = [&](const char *key) { return shape.keys.contains(QLatin1String(key)); };
    const auto innerHas = [&](const char *outer, const char *key) {
        return shape.inner.value(QLatin1String(outer)).contains(QLatin1String(key));
    };
    if (shape.rootIsArray) {
        if (has("name") && has("labels"))
            return JsonKind::Scalabel;
        if (has("data") && (has("annotations") || has("completions") || has("predictions")))
            return JsonKind::LabelStudio;
        if (has("image") && (has("annotation_id") || has("lead_time") || has("annotator")))
            return JsonKind::LabelStudioMin;
        return JsonKind::Other;
    }
    if (innerHas("annotations", "image_id")
        && (innerHas("annotations", "category_id") || innerHas("annotations", "bbox") || innerHas("annotations", "caption"))) {
        return JsonKind::Coco;
    }
    if (has("images") && has("annotations") && has("categories"))
        return JsonKind::Coco;
    if (innerHas("frames", "name") && innerHas("frames", "labels"))
        return JsonKind::Scalabel;
    if (has("shapes") && has("imagePath"))
        return JsonKind::LabelMe;
    return JsonKind::Other;
}

QStringList naturallySorted(QStringList names)
{
    NaturalOrder::sort(&names);
    return names;
}

// The words of a path that name a part of a dataset.
std::optional<DatasetPart> partOfWord(const QString &word)
{
    // "train", and as COCO writes it "train2017".
    static const QRegularExpression pattern(
        QStringLiteral("^(train|training|trn|val|valid|validation|eval|dev|test|testing)"
                       "(\\d{4})?$"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = pattern.match(word);
    if (!match.hasMatch())
        return std::nullopt;
    const QString name = match.captured(1).toLower();
    if (name.startsWith(QLatin1String("tr")))
        return DatasetPart::Train;
    if (name.startsWith(QLatin1String("test")))
        return DatasetPart::Test;
    return DatasetPart::Val;
}

const QRegularExpression &wordBreak()
{
    static const QRegularExpression pattern(QStringLiteral("[_\\-. ]"));
    return pattern;
}

} // namespace

// ---- FolderScan -------------------------------------------------------------

QString FolderScan::absolute(const QString &relative) const
{
    return QDir::cleanPath(m_root + QLatin1Char('/') + relative);
}

void FolderScan::add(const QString &relative)
{
    const int slash = relative.lastIndexOf(QLatin1Char('/'));
    const QString folder = slash < 0 ? QString() : relative.left(slash);
    const QString name = relative.mid(slash + 1);
    const QString extension = name.section(QLatin1Char('.'), -1).toLower();
    if (imageExtensions().contains(extension)) {
        m_images[folder].append(name);
        ++m_imageCount;
    } else if (labelExtensions().contains(extension)) {
        m_files[extension][folder].append(name);
    }
}

void FolderScan::finish()
{
    m_imageByPath.reserve(m_imageCount);
    m_imagesByStem.reserve(m_imageCount);
    for (auto it = m_images.begin(); it != m_images.end(); ++it) {
        it.value() = naturallySorted(it.value());
        for (const QString &name : std::as_const(it.value())) {
            const QString path = it.key().isEmpty() ? name : it.key() + QLatin1Char('/') + name;
            m_imageByPath.insert(path.toLower(), path);
            m_imagesByStem[DatasetPath::stemOf(path).toLower()].append(path);
        }
    }
    for (auto &byFolder : m_files) {
        for (QStringList &names : byFolder)
            names = naturallySorted(names);
    }
}

std::shared_ptr<FolderScan> FolderScan::read(const QString &folder, const Progress &progress)
{
    auto scan = std::make_shared<FolderScan>();
    scan->m_root = QDir(folder).absolutePath();
    const int prefix = int(scan->m_root.size()) + (scan->m_root.endsWith(QLatin1Char('/')) ? 0 : 1);

    // Links are not followed: one that points to a folder above would never end.
    int seen = 0;
    const auto take = [&](const QString &from, QDirIterator::IteratorFlags how) {
        QDirIterator it(from, QDir::Files, how);
        while (it.hasNext()) {
            scan->add(it.next().mid(prefix));
            if (++seen % 500 == 0 && progress && !progress(seen, 0))
                return false;
        }
        return true;
    };
    scan->m_leftAside = NuImages::unlabelledFolders(scan->m_root);
    if (scan->m_leftAside.isEmpty()) {
        if (!take(scan->m_root, QDirIterator::Subdirectories))
            return nullptr;
    } else {
        if (!take(scan->m_root, QDirIterator::NoIteratorFlags))
            return nullptr;
        for (const QFileInfo &one : QDir(scan->m_root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
            if (!scan->m_leftAside.contains(one.fileName()) && !take(one.absoluteFilePath(), QDirIterator::Subdirectories))
                return nullptr;
        }
    }
    scan->finish();
    return scan;
}

std::shared_ptr<FolderScan> FolderScan::readWithLabelsBeside(const QString &folder, int levels,
                                                             const Progress &progress)
{
    static const QSet<QString> kLabelFolders{"labels", "annotations", "annotation", "ann",
                                             "labelme", "xml", "xmls"};
    const QDir images(folder);
    QDir above = images;
    for (int up = 0; up < levels && above.cdUp() && !above.isRoot(); ++up) {
        QStringList found;
        const QFileInfoList entries = above.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QFileInfo &entry : entries) {
            const QString name = entry.fileName();
            const QString extension = entry.suffix().toLower();
            if (entry.isDir()) {
                if (kLabelFolders.contains(name.toLower()))
                    found.append(name);
            } else if (extension == QLatin1String("json") || extension == QLatin1String("yaml")
                       || extension == QLatin1String("yml") || extension == QLatin1String("names")
                       || name.compare(QLatin1String("annotations.xml"), Qt::CaseInsensitive) == 0
                       || name.compare(QLatin1String("classes.txt"), Qt::CaseInsensitive) == 0) {
                found.append(name);
            }
        }
        if (found.isEmpty())
            continue;

        auto scan = std::make_shared<FolderScan>();
        scan->m_root = above.absolutePath();
        scan->m_partial = true;
        found.append(above.relativeFilePath(images.absolutePath()));
        int seen = 0;
        for (const QString &name : std::as_const(found)) {
            const QFileInfo info(above.absoluteFilePath(name));
            if (info.isFile()) {
                scan->add(name);
                continue;
            }
            QDirIterator it(info.absoluteFilePath(), QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString relative = above.relativeFilePath(it.next());
                // Pictures beside the labels are masks or other images, not
                // part of the folder that was opened.
                const bool isImage = imageExtensions().contains(relative.section('.', -1).toLower());
                if (!isImage || relative.startsWith(found.last() + QLatin1Char('/')))
                    scan->add(relative);
                if (++seen % 500 == 0 && progress && !progress(seen, 0))
                    return nullptr;
            }
        }
        scan->finish();
        return scan;
    }
    return nullptr;
}

QVector<FolderScan::Match> FolderScan::findImages(const QString &name, const QString &labelFile) const
{
    QString wanted = name.trimmed();
    if (wanted.contains(QLatin1String("://")))
        wanted = QUrl(wanted).path();
    const int query = wanted.indexOf(QLatin1Char('?'));
    if (query >= 0)
        wanted.truncate(query);
    wanted.replace(QLatin1Char('\\'), QLatin1Char('/'));
    wanted = QDir::cleanPath(wanted);
    while (wanted.startsWith(QLatin1String("../")) || wanted.startsWith(QLatin1Char('/')))
        wanted = wanted.mid(wanted.startsWith(QLatin1Char('/')) ? 1 : 3);

    QVector<Match> found;
    const auto take = [&found](const QString &path, bool exact, int kinship) {
        for (const Match &known : std::as_const(found)) {
            if (known.path == path)
                return;
        }
        found.append({path, exact, kinship});
    };

    // The path as written, from the label file's folder up to the root, and the
    // same under an images/ folder there.
    QString from = DatasetPath::folderOf(labelFile);
    while (true) {
        const QString base = from.isEmpty() ? QString() : from + QLatin1Char('/');
        for (const QString &candidate : {base + wanted, base + QStringLiteral("images/") + wanted}) {
            const auto it = m_imageByPath.constFind(candidate.toLower());
            if (it != m_imageByPath.constEnd())
                take(it.value(), true, 0);
        }
        if (from.isEmpty())
            break;
        from = DatasetPath::folderOf(from);
    }

    // The same name elsewhere. Of several, first those whose folders have most in
    // common with the label's, then those with the extension the label file gives:
    // images/train/cam2/1.jpg for labels/train/cam2/1.txt, not the 1.jpg of
    // another camera.
    const QString fileName = wanted.section(QLatin1Char('/'), -1).toLower();
    // A name given without its extension may hold a dot of its own.
    QStringList others = m_imagesByStem.value(fileName);
    if (others.isEmpty())
        others = m_imagesByStem.value(DatasetPath::stemOf(fileName));
    if (others.isEmpty())
        return found;
    const std::optional<DatasetPart> part = DatasetPath::partOf(labelFile);
    const QStringList labelFolders = DatasetPath::folderOf(labelFile).toLower().split(QLatin1Char('/'));
    struct Other
    {
        QString path;
        int kinship;
        bool sameName;
    };
    QVector<Other> ranked;
    for (const QString &path : std::as_const(others)) {
        const QString folder = DatasetPath::folderOf(path);
        int kinship = part && DatasetPath::partOf(folder) == part ? 100 : 0;
        for (const QString &word : folder.toLower().split(QLatin1Char('/'), Qt::SkipEmptyParts))
            kinship += labelFolders.contains(word) ? 1 : 0;
        ranked.append({path, kinship, path.section(QLatin1Char('/'), -1).toLower() == fileName});
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const Other &a, const Other &b) {
        return a.kinship != b.kinship ? a.kinship > b.kinship : a.sameName && !b.sameName;
    });
    for (const Other &other : std::as_const(ranked))
        take(other.path, false, other.kinship);
    return found;
}

QVector<FolderScan::LabelSet> FolderScan::labelSets(
    const QString &extension, const std::function<std::optional<bool>(const QString &)> &isIt) const
{
    static const QSet<QString> kLabelWords{"labels", "label", "annotations", "annotation", "ann", "anns",
                                           "xml", "xmls", "json", "jsons", "txt", "labelme", "labeltxt"};
    struct Group
    {
        LabelSet set;
        QSet<QString> stems;
        bool besideImages = true;   // the labels lie among the images themselves
    };
    QMap<QString, Group> groups;
    const QMap<QString, QStringList> byFolder = files(extension);
    for (auto it = byFolder.constBegin(); it != byFolder.constEnd(); ++it) {
        int looked = 0;
        int right = 0;
        const int step = std::max(1, int(it->size()) / 20);
        for (int i = 0; i < it->size() && looked < 20; i += step) {
            const std::optional<bool> answer = isIt(DatasetPath::join(it.key(), it->at(i)));
            if (!answer)
                continue;
            ++looked;
            right += *answer ? 1 : 0;
        }
        if (looked == 0 || right * 10 < looked * 7)
            continue;

        // labels/cam1 and labels/cam2 are parts of what is in labels/.
        QStringList kept;
        for (const QString &segment : DatasetPath::withoutPart(it.key()).split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
            kept.append(segment);
            if (kLabelWords.contains(segment.toLower()))
                break;
        }
        Group &group = groups[kept.join(QLatin1Char('/'))];
        group.set.folders.append(it.key());
        group.set.files += int(it->size());
        group.besideImages = group.besideImages && m_images.contains(it.key());
        for (const QString &name : it.value())
            group.stems.insert(DatasetPath::stemOf(name).toLower());
    }

    QVector<Group> sets;
    for (auto it = groups.begin(); it != groups.end(); ++it) {
        it->set.name = DatasetPath::describe(it.key());
        bool joined = false;
        for (Group &known : sets) {
            const bool differentImages = (it->besideImages && known.besideImages)
                                         || !it->stems.intersects(known.stems);
            if (!differentImages)
                continue;
            known.set.folders += it->set.folders;
            known.set.files += it->set.files;
            known.set.name = DatasetPath::describe(DatasetPath::commonFolder({known.set.folders.first() + QLatin1Char('/'),
                                                                              it->set.folders.first() + QLatin1Char('/')}));
            known.stems += it->stems;
            known.besideImages = known.besideImages && it->besideImages;
            joined = true;
            break;
        }
        if (!joined)
            sets.append(it.value());
    }
    QVector<LabelSet> found;
    LabelSet all;
    all.name = QStringLiteral("all of them together");
    for (const Group &group : std::as_const(sets)) {
        found.append(group.set);
        all.folders += group.set.folders;
        all.files += group.set.files;
    }
    std::stable_sort(found.begin(), found.end(),
                     [](const LabelSet &a, const LabelSet &b) { return a.files > b.files; });
    if (found.size() > 1)
        found.append(all);
    return found;
}

QByteArray FolderScan::head(const QString &file, int bytes) const
{
    QFile input(absolute(file));
    return input.open(QIODevice::ReadOnly) ? input.read(bytes) : QByteArray();
}

JsonKind FolderScan::jsonKind(const QString &file) const
{
    {
        const std::lock_guard<std::mutex> lock(m_kindMutex);
        const auto known = m_kinds.constFind(file);
        if (known != m_kinds.constEnd())
            return known.value();
    }
    JsonKind kind = JsonKind::Other;
    QFile input(absolute(file));
    if (input.open(QIODevice::ReadOnly)) {
        JsonShape shape;
        shape.read(&input, [&kind](const JsonShape &sofar) {
            kind = kindOf(sofar);
            return kind != JsonKind::Other;
        });
        kind = kindOf(shape);
    }
    const std::lock_guard<std::mutex> lock(m_kindMutex);
    m_kinds.insert(file, kind);
    return kind;
}

// ---- DatasetPath ------------------------------------------------------------

namespace DatasetPath {

std::optional<DatasetPart> partOf(const QString &path)
{
    std::optional<DatasetPart> found;
    for (const QString &segment : path.split(QLatin1Char('/'))) {
        for (const QString &word : segment.split(wordBreak())) {
            if (const std::optional<DatasetPart> part = partOfWord(word))
                found = part;
        }
    }
    return found;
}

QString withoutPart(const QString &path)
{
    QStringList segments;
    for (const QString &segment : path.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        QString kept;
        int start = 0;
        // Word by word, so that the breaks between the kept words stay as they are.
        for (int i = 0; i <= segment.size(); ++i) {
            if (i < segment.size() && !wordBreak().match(segment.at(i)).hasMatch())
                continue;
            const QString word = segment.mid(start, i - start);
            if (!partOfWord(word)) {
                if (!kept.isEmpty() && start > 0)
                    kept += segment.at(start - 1);
                kept += word;
            }
            start = i + 1;
        }
        if (!kept.isEmpty())
            segments.append(kept);
    }
    return segments.join(QLatin1Char('/'));
}

QString join(const QString &folder, const QString &name)
{
    return folder.isEmpty() ? name : folder + QLatin1Char('/') + name;
}

QString commonFolder(const QStringList &paths)
{
    QStringList common;
    QString last;
    bool first = true;
    for (const QString &path : paths) {
        const QString folder = folderOf(path);
        if (!first && folder == last)
            continue;   // most are beside the one before
        last = folder;
        const QStringList parts = folder.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (first) {
            common = parts;
            first = false;
            continue;
        }
        int same = 0;
        while (same < common.size() && same < parts.size() && common.at(same) == parts.at(same))
            ++same;
        common.resize(same);
    }
    return common.join(QLatin1Char('/'));
}

bool looksLikeSequences(const QStringList &folderNames)
{
    // ImageNet calls its classes n02102040, by the number of a word in WordNet.
    static const QRegularExpression wordNet(QStringLiteral("^n\\d{8}$"));
    if (!folderNames.isEmpty() && std::all_of(folderNames.cbegin(), folderNames.cend(), [](const QString &name) { return wordNet.match(name).hasMatch(); }))
        return false;
    static const QRegularExpression numbered(QStringLiteral("^(.*?)(\\d+)$"));
    QHash<QString, int> prefixes;
    for (const QString &name : folderNames) {
        const QRegularExpressionMatch match = numbered.match(name);
        if (match.hasMatch())
            ++prefixes[match.captured(1)];
    }
    int most = 0;
    for (int n : std::as_const(prefixes))
        most = std::max(most, n);
    if (folderNames.size() <= 10 && prefixes.value(QString()) == folderNames.size())
        return false;
    return most * 10 >= folderNames.size() * 8;
}

QString describe(const QString &path)
{
    static const QSet<QString> kEmpty{"annotations", "annotation", "labels", "label", "coco",
                                      "_annotations.coco", "data", "json", "xml", "dataset", "default"};
    static const QSet<QString> kExtensions{"json", "xml", "txt", "yaml", "yml"};
    QStringList words;
    for (QString segment : path.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        const int dot = int(segment.lastIndexOf(QLatin1Char('.')));
        if (dot > 0 && kExtensions.contains(segment.mid(dot + 1).toLower()))
            segment.truncate(dot);
        if (!kEmpty.contains(segment.toLower()) && !segment.isEmpty())
            words.append(segment);
    }
    // bdd100k_ins_seg_labels/bdd100k/ins_seg/polygons says most of it twice.
    QStringList telling;
    for (int i = 0; i < words.size(); ++i) {
        bool said = false;
        for (int j = 0; j < words.size() && !said; ++j) {
            said = j != i && words.at(j).contains(words.at(i), Qt::CaseInsensitive)
                   && (words.at(j).size() > words.at(i).size() || j < i);
        }
        if (!said)
            telling.append(words.at(i));
    }
    return telling.join(QStringLiteral(" / "));
}

QString folderOf(const QString &path)
{
    const int slash = path.lastIndexOf(QLatin1Char('/'));
    return slash < 0 ? QString() : path.left(slash);
}

QString stemOf(const QString &path)
{
    const QString name = path.mid(path.lastIndexOf(QLatin1Char('/')) + 1);
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    return dot > 0 ? name.left(dot) : name;
}

QString inside(const QString &name)
{
    QString path = name;
    path = QDir::cleanPath(path.replace(QLatin1Char('\\'), QLatin1Char('/')));
    const bool outside = path.startsWith(QLatin1Char('/')) || path == QLatin1String("..") || path.startsWith(QLatin1String("../"))
                         || path.startsWith(QLatin1Char(':')) || (path.size() > 1 && path.at(1) == QLatin1Char(':'));
    return outside || path == QLatin1String(".") ? QString() : path;
}

QString idOf(const QJsonValue &value)
{
    if (value.isString())
        return value.toString();
    if (!value.isDouble())
        return {};
    const double number = value.toDouble();
    return number == std::floor(number) && std::abs(number) < 9e18 ? QString::number(value.toInteger(qint64(number))) : QString::number(number, 'g', 17);
}

bool looksLikeMasks(const QString &folder)
{
    static const QRegularExpression pattern(
        QStringLiteral("(^|[/_\\-. ])(masks?|segmentation(class|object)?|seg|colou?r_?maps?|"
                       "labels?|gt_?fine|gt_?coarse|ground_?truth|annot(ated|ations?)?)($|[/_\\-. ])"),
        QRegularExpression::CaseInsensitiveOption);
    // The deepest folder that says something counts: coco8-seg/images holds photographs.
    static const QRegularExpression photographs(QStringLiteral("^(images?|imgs?|jpegimages|photos?|pictures|frames|rgb)$"),
                                                QRegularExpression::CaseInsensitiveOption);
    const QStringList parts = folder.split(QLatin1Char('/'));
    for (qsizetype i = parts.size() - 1; i >= 0; --i) {
        if (photographs.match(parts.at(i)).hasMatch())
            return false;
        if (pattern.match(parts.at(i)).hasMatch())
            return true;
    }
    return false;
}

QString belowShared(const QString &folder, const QString &other)
{
    const QStringList a = folder.split(QLatin1Char('/')), b = other.split(QLatin1Char('/'));
    qsizetype same = 0;
    while (same < a.size() && same < b.size() && a.at(same) == b.at(same))
        ++same;
    return a.mid(same).join(QLatin1Char('/'));
}

} // namespace DatasetPath
