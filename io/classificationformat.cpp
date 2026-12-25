#include "classificationformat.h"

#include "datasetassembler.h"
#include "exportloop.h"
#include "frameexporter.h"

#include "../core/imagefoldersource.h"
#include "../core/project.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QRegularExpression>

namespace {

// Folder names that say what files are, not what is on the pictures.
bool isGeneric(const QString &name)
{
    static const QSet<QString> kGeneric{
        "images", "image", "img", "imgs", "data", "labels", "jpegimages", "rgb", "thermal", "infrared",
        "visible", "ir", "vis", "depth", "frames", "raw", "annotations", "pictures", "photos", "analyticsdata"};
    return kGeneric.contains(name.toLower()) || DatasetPath::looksLikeMasks(name)
           || DatasetPath::withoutPart(name).isEmpty();
}

} // namespace

QVector<DatasetSource> ClassificationFormat::detect(const FolderScan &scan) const
{
    // Folders of images, by the folder they are in.
    QMap<QString, QStringList> children;
    for (auto it = scan.images().constBegin(); it != scan.images().constEnd(); ++it) {
        if (!it.key().isEmpty())
            children[DatasetPath::folderOf(it.key())].append(it.key().section(QLatin1Char('/'), -1));
    }
    // An image has one class, so folders of classes hold different images. The
    // same names in both are one scene in two versions, thermal and visible.
    const auto shareNames = [&scan](const QString &parent, const QStringList &names) {
        const auto stemsIn = [&](const QString &name) {
            QSet<QString> stems;
            for (const QString &file : scan.images().value(DatasetPath::join(parent, name)))
                stems.insert(DatasetPath::stemOf(file).toLower());
            return stems;
        };
        if (names.size() < 2 || names.size() > 12)
            return false;   // cat/1.jpg and dog/1.jpg are common; twelve versions are not
        const QSet<QString> first = stemsIn(names.at(0));
        const QSet<QString> second = stemsIn(names.at(1));
        const qsizetype fewer = std::min(first.size(), second.size());
        return fewer >= 20 && QSet<QString>(first).intersect(second).size() * 10 >= fewer * 9;
    };
    QMap<QString, QStringList> sets;       // without train and val -> folders of classes
    QMap<QString, QSet<QString>> classes;
    for (auto it = children.constBegin(); it != children.constEnd(); ++it) {
        QStringList names;
        for (const QString &name : it.value()) {
            if (!isGeneric(name))
                names.append(name);
        }
        if (names.size() < it->size() || shareNames(it.key(), names))
            continue;   // images/ beside labels/, or train/ beside val/
        const QString set = DatasetPath::withoutPart(it.key());
        sets[set].append(it.key());
        classes[set] += QSet<QString>(names.begin(), names.end());
    }
    QVector<DatasetSource> found;
    for (auto it = sets.constBegin(); it != sets.constEnd(); ++it) {
        const QSet<QString> &names = classes[it.key()];
        if (names.size() < 2)
            continue;
        DatasetSource source;
        source.formatId = id();
        source.name = DatasetPath::describe(it.key());
        source.files = it.value();
        source.labelFileCount = int(names.size());
        // A few folders of classes among many other images are more likely a corner
        // of something else.
        int images = 0;
        for (const QString &parent : std::as_const(it.value())) {
            for (const QString &name : names)
                images += int(scan.images().value(DatasetPath::join(parent, name)).size());
        }
        source.confidence = DatasetPath::looksLikeSequences(names.values()) ? 5
                            : images * 2 < scan.imageCount()   ? 8
                                                               : 40;
        found.append(source);
    }
    return found;
}

IoReport ClassificationFormat::importDataset(const ImportOptions &given, ImportedDataset *out) const
{
    IoReport report;
    const std::optional<ImportOptions> options = DatasetReading::withDetectedSource(given, *this, &report);
    if (!options)
        return report;
    const FolderScan &scan = *options->scan;

    // The classes in the order of their names, as training code numbers them.
    QMap<QString, QString> names;
    QVector<QPair<QString, QString>> folders;   // folder, class
    for (const QString &parent : options->source.files) {
        for (auto it = scan.images().constBegin(); it != scan.images().constEnd(); ++it) {
            if (it.key().isEmpty() || DatasetPath::folderOf(it.key()) != parent)
                continue;
            const QString name = it.key().section(QLatin1Char('/'), -1);
            names.insert(name.toLower(), name);
            folders.append({it.key(), name});
        }
    }
    for (const QString &name : std::as_const(names))
        DatasetReading::imageClass(out, name);
    out->imageClasses.onlyOne = true;

    QStringList paths;
    QSet<int> partsSeen;
    QHash<QString, int> classOf;
    for (const auto &[folder, name] : std::as_const(folders)) {
        const int classId = DatasetReading::imageClass(out, name);
        for (const QString &file : scan.images().value(folder)) {
            const QString path = DatasetPath::join(folder, file);
            paths.append(path);
            classOf.insert(path, classId);
        }
    }
    const QString common = DatasetPath::commonFolder(paths);
    const int prefix = common.isEmpty() ? 0 : int(common.size()) + 1;
    out->imageDirectory = scan.absolute(common);
    for (const QString &path : std::as_const(paths)) {
        const QString key = path.mid(prefix);
        out->imageFileNames.append(key);
        FrameAnnotations frame;
        frame.setImageClasses({classOf.value(path)});
        out->byFileName.insert(key, frame);
        // The class folder is no part, even if it is called "test".
        if (const std::optional<DatasetPart> part =
                DatasetPath::partOf(DatasetPath::folderOf(DatasetPath::folderOf(path)))) {
            out->parts.insert(key, *part);
            partsSeen.insert(int(*part));
        }
    }
    if (partsSeen.size() < 2)
        out->parts.clear();
    report.frames = int(paths.size());
    report.ok = !paths.isEmpty();
    if (!report.ok)
        report.fail(QStringLiteral("No folders of classes were found."));
    return report;
}

QStringList ClassificationFormat::filesReplacedByExport(const Project &project,
                                                        const ExportOptions &options) const
{
    QStringList files;
    const QDir root(options.outputDir);
    if (options.outputDir.isEmpty() || !root.exists())
        return files;
    if (root.exists(QStringLiteral("labels.csv")))
        files.append(root.absoluteFilePath(QStringLiteral("labels.csv")));
    if (!options.copyImages)
        return files;
    QStringList folders;
    for (const char *part : {"train", "val", "test"}) {
        const QDir dir(root.absoluteFilePath(QLatin1String(part)));
        folders.append(QLatin1String(part));
        for (const QString &name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
            folders.append(QLatin1String(part) + QLatin1Char('/') + name);
    }
    return files + ExportLoop::leftovers(project, options.outputDir, folders,
                                         ImageFolderSource::supportedNameFilters());
}

IoReport ClassificationFormat::exportDataset(const Project &project, const ExportOptions &options) const
{
    IoReport report;
    if (!ExportLoop::ready(project, options, &report))
        return report;
    const LabelSchema &schema = project.imageClasses().schema;
    QList<int> frames = framesToExportAnd(project, options, hasImageClasses);
    frames.removeIf([&project](int frame) { return !hasImageClasses(project.annotationsAt(frame)); });
    const bool several = std::any_of(frames.cbegin(), frames.cend(), [&project](int frame) { return project.annotationsAt(frame).imageClasses().size() > 1; });
    const QMap<int, FrameAnnotations> &stored = project.storedFrames();
    if (frames.isEmpty() && std::any_of(stored.cbegin(), stored.cend(), hasImageClasses)) {
        report.fail(QStringLiteral("Of the images with a class, none is left: see which images this export leaves out."));
        return report;
    }
    if (frames.isEmpty()) {
        report.fail(QStringLiteral("No image has a class of its own yet. Give images classes in the "
                                   "Image Classes panel."));
        return report;
    }
    if (!several && !options.copyImages) {
        report.fail(QStringLiteral("In this format the folder an image is in is its class, so the "
                                   "images have to be copied."));
        return report;
    }
    if (options.replacePreviousExport) {
        for (const QString &path : filesReplacedByExport(project, options))
            QFile::remove(path);
    }

    const QDir root(options.outputDir);
    const auto quoted = [](QString text) {
        if (text.contains(QLatin1Char(',')) || text.contains(QLatin1Char('"')) || text.contains(QLatin1Char('\n')))
            text = QLatin1Char('"') + text.replace(QLatin1Char('"'), QLatin1String("\"\"")) + QLatin1Char('"');
        return text;
    };
    // Class names as folder names: some characters are not allowed there.
    const auto folderName = [](QString name) {
        static const QRegularExpression forbidden(QStringLiteral("[<>:\"/\\\\|?*\\x00-\\x1f]"));
        name.replace(forbidden, QStringLiteral("_"));
        while (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' ')))
            name.chop(1);
        return name.isEmpty() ? QStringLiteral("_") : name;
    };
    QHash<QString, QString> taken;
    for (const LabelClass &one : schema.classes()) {
        const QString other = taken.value(folderName(one.name).toLower(), one.name);
        if (!several && other != one.name) {
            report.fail(QStringLiteral("The classes \"%1\" and \"%2\" would share one folder. Rename one "
                                       "of them.").arg(other, one.name));
            return report;
        }
        taken.insert(folderName(one.name).toLower(), one.name);
    }

    QString table = QStringLiteral("filename,split");
    for (const LabelClass &one : schema.classes())
        table += QLatin1Char(',') + quoted(one.name);
    table += QLatin1Char('\n');
    QMap<QString, int> perClass;
    const auto imageFolder = [&](const ExportLoop::Frame &frame) {
        const QString part = FrameExporter::splitName(frame.part);
        if (several)
            return part;
        const LabelClass *one = schema.findClass(frame.stored->imageClasses().first());
        return part + QLatin1Char('/') + folderName(one ? one->name : QString());
    };
    const auto write = [&](const ExportLoop::Frame &frame) {
        const QString path = imageFolder(frame) + QLatin1Char('/') + frame.fileName;
        table += quoted(options.copyImages ? path : QDir::fromNativeSeparators(project.framePath(frame.index)))
                 + QLatin1Char(',') + FrameExporter::splitName(frame.part);
        for (const LabelClass &one : schema.classes()) {
            const bool has = frame.stored->imageClasses().contains(one.id);
            table += has ? QStringLiteral(",1") : QStringLiteral(",0");
            perClass[one.name] += has ? 1 : 0;
        }
        table += QLatin1Char('\n');
        return true;
    };
    if (!ExportLoop::run(project, options, frames, &report, imageFolder, write))
        return report;
    if (!ExportLoop::writeFile(root.filePath(QStringLiteral("labels.csv")), table.toUtf8(), &report))
        return report;

    report.outputs << QStringLiteral("labels.csv (one column per class)");
    if (options.copyImages) {
        report.outputs << (several ? QStringLiteral("train/, val/, test/ (images)")
                                   : QStringLiteral("train/, val/, test/, with a folder per class"));
    }
    if (several) {
        report.warn(QStringLiteral("Some images have more than one class, so they are not sorted into "
                                   "class folders: labels.csv says which classes each image has."));
    }
    QStringList none;
    for (auto it = perClass.constBegin(); it != perClass.constEnd(); ++it) {
        if (it.value() == 0)
            none << it.key();
    }
    if (!none.isEmpty())
        report.warn(QStringLiteral("No image has the class %1.").arg(none.join(QStringLiteral(", "))));
    report.ok = true;
    return report;
}
