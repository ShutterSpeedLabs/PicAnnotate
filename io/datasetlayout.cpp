#include "datasetlayout.h"

#include "../remote/remotedisk.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>

namespace {

constexpr int kVersion = 2;    // 2: with a custom format
constexpr qint64 kLargest = 4 << 20;    // of a file somebody sends
const QString kEnding = QStringLiteral(".dataset.json");

QString tr(const char *text) { return QCoreApplication::translate("DatasetLayouts", text); }

// "frameIndex_10_2019-11-26" and "frameIndex_20_2019-11-27" are one pattern.
QString pattern(const QString &name)
{
    static const QRegularExpression digits(QStringLiteral("\\d+"));
    return QString(name).replace(digits, QStringLiteral("#")).toLower();
}

// What at least four of five have in common, or "*".
QString common(const QStringList &texts)
{
    QHash<QString, int> count;
    QString most;
    for (const QString &text : texts) {
        if (++count[text] > count.value(most))
            most = text;
    }
    return count.value(most) * 5 >= texts.size() * 4 && !texts.isEmpty() ? most : QStringLiteral("*");
}

// Whether a pattern says something of its own, and not what half of all datasets are called.
bool isTelling(const QString &labels)
{
    static const QRegularExpression words(QStringLiteral("[^\\W\\d_]{3,}"), QRegularExpression::UseUnicodePropertiesOption);
    static const QSet<QString> kUsual{"labels", "label", "annotations", "annotation", "images", "image", "img", "imgs", "train", "val",
                                      "valid", "test", "frame", "frames", "txt", "xml", "xmls", "json", "obj", "data", "photo", "pic", "jpg", "png"};
    for (auto it = words.globalMatch(labels); it.hasNext();) {
        if (!kUsual.contains(it.next().captured()))
            return true;
    }
    return false;
}

bool matches(const QString &saved, const QString &here)
{
    const auto one = [](const QString &a, const QString &b) { return a == b || a == QLatin1String("*") || b == QLatin1String("*"); };
    const auto folderOf = [](const QString &s) { return s.left(s.lastIndexOf(QLatin1Char('/'))); };
    const auto nameOf = [](const QString &s) { return s.mid(s.lastIndexOf(QLatin1Char('/')) + 1); };
    const auto endingOf = [](const QString &s) { return s.mid(s.lastIndexOf(QLatin1Char('.')) + 1); };
    if (endingOf(saved) != endingOf(here) || !one(folderOf(saved), folderOf(here)))
        return false;
    const auto stemOf = [&](const QString &s) { const QString name = nameOf(s); return name.left(name.lastIndexOf(QLatin1Char('.'))); };
    return one(stemOf(saved), stemOf(here));
}

QString fileFor(const QString &name)
{
    // Any name is possible in the file; what the file is called only has to be allowed.
    static const QRegularExpression unusual(QStringLiteral("[^\\w \\-]"), QRegularExpression::UseUnicodePropertiesOption);
    const QString plain = QString(name).replace(unusual, QStringLiteral("_")).simplified().left(60);
    return QDir(DatasetLayouts::folder()).filePath(QStringLiteral("%1-%2%3").arg(plain).arg(qHash(name.toCaseFolded(), 0) & 0xffffff, 6, 16, QLatin1Char('0')).arg(kEnding));
}

struct Kept
{
    DatasetLayout layout;
    QString path;
    QDateTime when;
};

QVector<Kept> kept()
{
    QVector<Kept> list;
    const QFileInfoList files = QDir(DatasetLayouts::folder()).entryInfoList({QLatin1Char('*') + kEnding}, QDir::Files);
    for (const QFileInfo &file : files) {
        if (const std::optional<DatasetLayout> layout = DatasetLayouts::readFile(file.absoluteFilePath(), nullptr))
            list.append({*layout, file.absoluteFilePath(), file.lastModified()});
    }
    std::stable_sort(list.begin(), list.end(), [](const Kept &a, const Kept &b) { return a.when < b.when; });
    return list;
}

} // namespace

QJsonObject DatasetLayout::toJson() const
{
    QJsonObject classes;
    for (auto it = classNames.constBegin(); it != classNames.constEnd(); ++it)
        classes.insert(it.key(), it.value());
    QJsonObject json{{"picannotate_dataset", custom ? kVersion : 1}, {"name", name},
                     {"recognised_by", QJsonObject{{"format", format}, {"labels", labels}, {"image_versions", QJsonArray::fromStringList(versions)}}},
                     {"class_names", classes}, {"empty_label_file", emptyIsNothing ? "nothing on the image" : "not labelled yet"}};
    if (!version.isEmpty())
        json.insert("image_version", version);
    if (series != SeriesRule())
        json.insert("recordings", series.toJson());
    if (custom)
        json.insert("custom_format", custom->toJson());
    if (atOnce)
        json.insert("open_at_once", true);
    if (!this->classes.isEmpty())
        json.insert("classes_seen", QJsonArray::fromStringList(this->classes));
    return json;
}

std::optional<DatasetLayout> DatasetLayout::fromJson(const QJsonObject &json, QString *error)
{
    const int version = json["picannotate_dataset"].toInt();
    if (version < 1 || version > kVersion) {
        if (error)
            *error = version > kVersion ? tr("This configuration was made by a newer PicAnnotate.") : tr("This file is no dataset configuration of PicAnnotate.");
        return std::nullopt;
    }
    DatasetLayout layout;
    layout.name = json["name"].toString().simplified().left(100);
    const QJsonObject by = json["recognised_by"].toObject();
    layout.format = by["format"].toString();
    layout.labels = by["labels"].toString();
    for (const QJsonValue &one : by["image_versions"].toArray())
        layout.versions.append(one.toString());
    layout.version = json["image_version"].toString();
    const QJsonObject classes = json["class_names"].toObject();
    for (auto it = classes.constBegin(); it != classes.constEnd() && layout.classNames.size() < 10000; ++it) {
        if (const QString to = it.value().toString().simplified().left(200); !to.isEmpty())
            layout.classNames.insert(it.key(), to);
    }
    layout.emptyIsNothing = json["empty_label_file"].toString().startsWith(QLatin1String("nothing"));
    layout.series = SeriesRule::fromJson(json["recordings"].toObject());
    layout.atOnce = json["open_at_once"].toBool();
    for (const QJsonValue &one : json["classes_seen"].toArray())
        layout.classes.append(one.toString());
    if (json.contains("custom_format"))
        layout.custom = CustomFormat::fromJson(json["custom_format"].toObject());
    if (layout.name.isEmpty() || layout.format.isEmpty() || (layout.format == CustomFormats::formatId() && !layout.custom)) {
        if (error)
            *error = tr("This file is no dataset configuration of PicAnnotate.");
        return std::nullopt;
    }
    return layout;
}

bool DatasetLayout::operator==(const DatasetLayout &other) const
{
    return name == other.name && format == other.format && labels == other.labels && versions == other.versions && version == other.version
           && classNames == other.classNames && emptyIsNothing == other.emptyIsNothing && series == other.series && custom == other.custom && atOnce == other.atOnce && classes == other.classes;
}

namespace DatasetLayouts {

DatasetLayout describe(const DatasetDetector::Result &found, const DatasetSource &source, const ImportedDataset &read)
{
    DatasetLayout layout;
    layout.format = source.formatId;
    layout.versions = read.versions;
    if (source.custom)
        layout.custom = *source.custom;

    QStringList folders;
    QStringList names;
    QString ending;
    for (const char *extension : {"txt", "xml", "json", "jsonl", "ndjson", "yaml", "yml", "csv", "tsv", "xlsx", "parquet"}) {
        const QMap<QString, QStringList> files = found.scan->files(QLatin1String(extension));
        for (const QString &one : source.files) {
            const auto in = files.constFind(one);
            if (in == files.constEnd() || in->isEmpty())
                continue;
            ending = QLatin1String(extension);
            folders.append(pattern(DatasetPath::withoutPart(one).section(QLatin1Char('/'), -1)));
            const int step = std::max(1, int(in->size()) / 25);
            for (int i = 0; i < in->size(); i += step)
                names.append(pattern(DatasetPath::stemOf(in->at(i))));
        }
        if (!ending.isEmpty())
            break;
    }
    if (ending.isEmpty()) {    // files that hold the labels of many images
        for (const QString &one : source.files) {
            folders.append(pattern(DatasetPath::withoutPart(DatasetPath::folderOf(one)).section(QLatin1Char('/'), -1)));
            names.append(pattern(DatasetPath::withoutPart(DatasetPath::stemOf(one))));
            ending = QFileInfo(one).suffix().toLower();
        }
    }
    layout.labels = common(folders) + QLatin1Char('/') + common(names) + QLatin1Char('.') + ending;

    QString root = QDir(found.scan->root()).dirName();
    if (root.isEmpty())
        root = tr("Dataset");
    root[0] = root.at(0).toUpper();
    layout.name = freeName(root);
    for (const LabelClass &label : read.schema.classes())
        layout.classes.append(label.name);
    for (const LabelClass &label : read.imageClasses.schema.classes())
        layout.classes.append(label.name);
    layout.classes.removeDuplicates();
    layout.classes.sort();
    return layout;
}

bool isNumbered(const QString &className)
{
    static const QRegularExpression number(QStringLiteral("^(class_)?\\d+$"));
    return number.match(className).hasMatch();
}

bool fitsExactly(const DatasetLayout &saved, const DatasetLayout &here, const ImportedDataset &read, const IoReport &report)
{
    if (!report.ok || read.imageFileNames.isEmpty() || !report.problems.isEmpty() || read.missingImages > 0 || fit(saved, here, read.schema) != Fit::Yes)
        return false;
    if (!saved.version.isEmpty() && saved.version != read.version)
        return false;
    return std::all_of(here.classes.cbegin(), here.classes.cend(), [&](const QString &name) { return saved.classes.contains(name) || saved.classNames.contains(name); });
}

bool leavesOpen(const ImportedDataset &read)
{
    if (read.versions.size() > 1)
        return true;
    const QVector<LabelClass> &classes = read.schema.classes();
    return std::any_of(classes.begin(), classes.end(), [](const LabelClass &label) { return isNumbered(label.name); });
}

Fit fit(const DatasetLayout &saved, const DatasetLayout &here, const LabelSchema &classes)
{
    if (saved.format != here.format || (!saved.custom && !matches(saved.labels, here.labels)))
        return Fit::No;
    // Of a custom format it is the fields that tell, wherever the files lie.
    if (saved.custom && !(here.custom && *saved.custom == *here.custom))
        return Fit::No;
    if (!saved.version.isEmpty() && !here.versions.contains(saved.version))
        return Fit::No;
    int shared = 0;
    for (const QString &version : saved.versions)
        shared += here.versions.contains(version) ? 1 : 0;
    if (shared * 2 < std::max(saved.versions.size(), here.versions.size()))
        return Fit::No;

    int known = 0;
    for (const LabelClass &label : classes.classes())
        known += saved.classNames.contains(label.name) ? 1 : 0;
    const int all = int(classes.classes().size());
    if (!saved.classNames.isEmpty() && all > 0 && known == 0)
        return Fit::No;
    const bool telling = isTelling(saved.labels) || saved.versions.size() > 1 || saved.custom;
    return telling && (saved.classNames.isEmpty() || known == all) ? Fit::Yes : Fit::Perhaps;
}

int best(const QVector<DatasetLayout> &saved, const DatasetLayout &here, const LabelSchema &classes, Fit atLeast)
{
    int found = -1;
    Fit most = Fit::No;
    for (int i = 0; i < saved.size(); ++i) {
        const Fit one = fit(saved.at(i), here, classes);
        if (one != Fit::No && one >= atLeast && one >= most) {
            most = one;
            found = i;
        }
    }
    return found;
}

void apply(const DatasetLayout &layout, ImportedDataset *dataset)
{
    // Names first that nothing has, so that two classes can swap theirs.
    QHash<int, int> becomes;
    QVector<QPair<int, QString>> renamed;
    for (const LabelClass &label : dataset->schema.classes()) {
        const QString to = layout.classNames.value(label.name).simplified();
        if (!to.isEmpty() && to != label.name)
            renamed.append({label.id, to});
    }
    for (const auto &[id, to] : std::as_const(renamed))
        dataset->schema.renameClass(id, QStringLiteral("\u0001%1").arg(id));
    for (const auto &[id, to] : std::as_const(renamed)) {
        if (const LabelClass *same = dataset->schema.findClassByName(to)) {
            becomes.insert(id, same->id);
            dataset->schema.removeClass(id);
        } else {
            dataset->schema.renameClass(id, to);
        }
    }
    if (!becomes.isEmpty()) {
        for (FrameAnnotations &frame : dataset->byFileName) {
            const QVector<AnnoShape> shapes = frame.shapes();
            for (int i = 0; i < shapes.size(); ++i) {
                if (const auto to = becomes.constFind(shapes.at(i).labelId()); to != becomes.constEnd()) {
                    AnnoShape shape = shapes.at(i);
                    shape.setLabelId(to.value());
                    frame.replaceShapeAt(i, shape);
                }
            }
        }
    }

    if (layout.emptyIsNothing) {
        for (auto it = dataset->emptyLabels.constBegin(); it != dataset->emptyLabels.constEnd(); ++it) {
            FrameAnnotations &frame = dataset->byFileName[it.key()];
            if (!frame.hasImageSize())
                frame.setImageSize(it.value());
            frame.setBoxesComplete(true);
        }
    }
    dataset->series = layout.series;
}

QString folder()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/dataset-configurations");
}

QVector<DatasetLayout> all()
{
    QVector<DatasetLayout> list;
    for (const Kept &one : kept())
        list.append(one.layout);
    return list;
}

bool save(const DatasetLayout &layout, QString *error)
{
    if (layout.name.simplified().isEmpty()) {
        if (error)
            *error = tr("Give the configuration a name.");
        return false;
    }
    if (!QDir().mkpath(folder())) {
        if (error)
            *error = tr("The folder %1 cannot be made.").arg(QDir::toNativeSeparators(folder()));
        return false;
    }
    QString path = fileFor(layout.name.simplified());
    for (const Kept &one : kept()) {
        if (one.layout.name.compare(layout.name.simplified(), Qt::CaseInsensitive) == 0)
            path = one.path;
    }
    return writeFile(layout, path, error);
}

bool remove(const QString &name, QString *error)
{
    for (const Kept &one : kept()) {
        if (one.layout.name.compare(name.simplified(), Qt::CaseInsensitive) != 0)
            continue;
        QFile file(one.path);
        if (file.remove())
            return true;
        if (error)
            *error = file.errorString();
        return false;
    }
    if (error)
        *error = tr("There is no configuration \"%1\".").arg(name);
    return false;
}

bool rename(const QString &from, const QString &to, QString *error)
{
    const QString wanted = to.simplified();
    const QVector<Kept> list = kept();
    const Kept *old = nullptr;
    for (const Kept &one : list) {
        if (one.layout.name.compare(from.simplified(), Qt::CaseInsensitive) == 0) {
            old = &one;
        } else if (one.layout.name.compare(wanted, Qt::CaseInsensitive) == 0) {
            if (error)
                *error = tr("There is a configuration \"%1\" already.").arg(wanted);
            return false;
        }
    }
    if (!old || wanted.isEmpty()) {
        if (error)
            *error = wanted.isEmpty() ? tr("Give the configuration a name.") : tr("There is no configuration \"%1\".").arg(from);
        return false;
    }
    DatasetLayout layout = old->layout;
    layout.name = wanted;
    return writeFile(layout, old->path, error);
}

bool writeFile(const DatasetLayout &layout, const QString &path, QString *error)
{
    SaveFile file(path);    // also beside a folder on another computer
    if (file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(layout.toJson()).toJson()) > 0 && file.commit())
        return true;
    if (error)
        *error = file.errorString();
    return false;
}

std::optional<DatasetLayout> readFile(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > kLargest) {
        if (error)
            *error = file.isOpen() ? tr("This file is no dataset configuration of PicAnnotate.") : file.errorString();
        return std::nullopt;
    }
    return DatasetLayout::fromJson(QJsonDocument::fromJson(file.readAll()).object(), error);
}

QString freeName(const QString &wanted)
{
    QSet<QString> taken;
    for (const Kept &one : kept())
        taken.insert(one.layout.name.toCaseFolded());
    QString name = wanted;
    for (int i = 2; taken.contains(name.toCaseFolded()); ++i)
        name = QStringLiteral("%1 %2").arg(wanted).arg(i);
    return name;
}

QString besideName(const QString &folder)
{
    const QDir dir(folder);
    QDir above = dir;
    if (dir.dirName().isEmpty() || !above.cdUp())
        return {};
    return above.absoluteFilePath(dir.dirName() + kEnding);
}

std::optional<DatasetLayout> besideOf(const QString &folder)
{
    QStringList files;
    if (const QString beside = besideName(folder); !beside.isEmpty())
        files << beside;
    const QStringList inside = QDir(folder).entryList({QLatin1Char('*') + kEnding}, QDir::Files);
    for (const QString &name : inside)
        files << QDir(folder).absoluteFilePath(name);
    for (const QString &file : std::as_const(files)) {
        if (QFileInfo::exists(file)) {
            if (const std::optional<DatasetLayout> layout = readFile(file, nullptr))
                return layout;
        }
    }
    return std::nullopt;
}

} // namespace DatasetLayouts
