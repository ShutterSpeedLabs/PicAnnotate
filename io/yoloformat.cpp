#include "yoloformat.h"
#include "frameexporter.h"
#include "imageobjects.h"
#include "datasetassembler.h"
#include "iogeometry.h"
#include "splitplanner.h"

#include "../core/imagefoldersource.h"
#include "../core/project.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>

#include "../core/fileio.h"
#include "../remote/remotedisk.h"
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>

namespace {

// --- data.yaml -------------------------------------------------------------
//
// A full YAML parser is overkill here: Ultralytics dataset files use a handful of
// scalar keys plus a class list in one of three shapes. Anything outside that
// subset is reported rather than silently misread.
struct DataYaml
{
    QString rootPath;
    QStringList train;      // folders, or text files that list images
    QStringList val;
    QStringList test;
    QStringList names;
    int keypointCount = 0;
    int keypointDims = 3;
};

// A '#' starts a comment only outside quotes and at the start of the line or
// after whitespace, so a class called "c#" or 'no #1' survives.
QString stripInlineComment(const QString &line)
{
    QChar quote;
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (!quote.isNull()) {
            if (c == quote)
                quote = QChar();
            continue;
        }
        if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
            quote = c;
        } else if (c == QLatin1Char('#') && (i == 0 || line.at(i - 1).isSpace())) {
            return line.left(i);
        }
    }
    return line;
}

// The value of a YAML scalar: quotes removed, '' inside single quotes and
// backslash escapes inside double quotes undone.
QString unquoteYaml(const QString &raw)
{
    const QString text = raw.trimmed();
    if (text.size() >= 2 && text.startsWith(QLatin1Char('\'')) && text.endsWith(QLatin1Char('\'')))
        return text.mid(1, text.size() - 2).replace(QStringLiteral("''"), QStringLiteral("'"));
    if (text.size() >= 2 && text.startsWith(QLatin1Char('"')) && text.endsWith(QLatin1Char('"'))) {
        QString out;
        const QString body = text.mid(1, text.size() - 2);
        for (int i = 0; i < body.size(); ++i) {
            if (body.at(i) == QLatin1Char('\\') && i + 1 < body.size()) {
                const QChar next = body.at(++i);
                out.append(next == QLatin1Char('n') ? QChar(QLatin1Char('\n'))
                           : next == QLatin1Char('t') ? QChar(QLatin1Char('\t'))
                                                      : next);
            } else {
                out.append(body.at(i));
            }
        }
        return out;
    }
    return text;
}

// Single-quoted, so names such as no, on, null, 1e3, "a: b" or "#1" come back
// as the same string instead of a boolean, a number or a truncated comment.
QString quoteYaml(const QString &value)
{
    QString escaped = value;
    escaped.replace(QLatin1Char('\''), QStringLiteral("''"));
    return QLatin1Char('\'') + escaped + QLatin1Char('\'');
}

// The items of "[a, 'b, c']" or "{0: a, 1: b}", as they are written. False while the closing
// bracket is missing: such a list goes on in the next line.
bool splitInline(const QString &text, QStringList *items)
{
    const QChar close = text.startsWith(QLatin1Char('{')) ? QLatin1Char('}') : QLatin1Char(']');
    items->clear();
    QString current;
    QChar quote;
    for (int i = 1; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (!quote.isNull()) {
            const bool pair = i + 1 < text.size()
                              && ((quote == QLatin1Char('"') && c == QLatin1Char('\\')) || (quote == QLatin1Char('\'') && c == quote && text.at(i + 1) == quote));
            if (pair)
                current.append(text.at(i++));
            else if (c == quote)
                quote = QChar();
        } else if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
            // Only at the beginning of an item, not in "driver's".
            const QString before = current.trimmed();
            if (before.isEmpty() || before.endsWith(QLatin1Char(':')))
                quote = c;
        } else if (c == QLatin1Char(',') || c == close) {
            items->append(current);
            current.clear();
            if (c == close)
                return true;
            continue;
        }
        current.append(text.at(i));
    }
    items->append(current);
    return false;
}

// More than any dataset has. What a file claims beyond it is not believed, or a single line
// could fill the memory.
constexpr int kMostClasses = 100000;
constexpr int kMostKeypoints = 1000;

int indentOf(const QString &line)
{
    int indent = 0;
    while (indent < line.size() && line.at(indent) == QLatin1Char(' '))
        ++indent;
    return indent;
}

// What a key holds: one value, a list or a table by number, each on one line or several.
struct YamlValue
{
    QStringList list;
    QMap<int, QString> table;
};

// With `commas` a plain "a, b" is a list as well.
YamlValue yamlValue(const QStringList &lines, int at, bool commas = false)
{
    const auto lineAt = [&lines](int i) { return stripInlineComment(lines.at(i)); };
    const auto addPair = [](const QString &pair, QMap<int, QString> *table) {
        const int colon = pair.indexOf(QLatin1Char(':'));
        bool ok = false;
        const int number = colon < 0 ? -1 : unquoteYaml(pair.left(colon)).toInt(&ok);
        if (ok && number >= 0 && number < kMostClasses)
            table->insert(number, unquoteYaml(pair.mid(colon + 1)));
    };
    YamlValue out;
    QString value = lineAt(at);
    value = value.mid(value.indexOf(QLatin1Char(':')) + 1).trimmed();
    int next = at + 1;
    if (value.isEmpty()) {
        while (next < lines.size() && lineAt(next).trimmed().isEmpty())
            ++next;
        const QString first = next < lines.size() ? lineAt(next).trimmed() : QString();
        if (first.startsWith(QLatin1Char('[')) || first.startsWith(QLatin1Char('{'))) {
            value = first;
            ++next;
        }
    }
    if (value.startsWith(QLatin1Char('[')) || value.startsWith(QLatin1Char('{'))) {
        // Long lists are broken into lines, also between the words of a name.
        QStringList items;
        QString text = value;
        const QChar close = value.startsWith(QLatin1Char('{')) ? QLatin1Char('}') : QLatin1Char(']');
        for (QString line = value; !(line.contains(close) && splitInline(text, &items)); text += QLatin1Char(' ') + line) {
            if (next == lines.size()) {
                splitInline(text, &items);
                break;
            }
            line = lineAt(next++).trimmed();
        }
        for (const QString &item : std::as_const(items)) {
            if (value.startsWith(QLatin1Char('{')))
                addPair(item, &out.table);
            else if (const QString one = unquoteYaml(item); !one.isEmpty())
                out.list.append(one);
        }
        return out;
    }
    if (!value.isEmpty()) {
        QStringList items{value};
        if (commas)
            splitInline(QLatin1Char('[') + value + QLatin1Char(']'), &items);
        for (const QString &item : std::as_const(items))
            out.list.append(unquoteYaml(item));
        return out;
    }
    for (; next < lines.size(); ++next) {
        const QString line = lineAt(next), child = line.trimmed();
        if (child.isEmpty())
            continue;
        // The dashes of a list may stand right below the key, without being indented.
        const bool dash = child == QLatin1String("-") || child.startsWith(QLatin1String("- "));
        if (indentOf(line) == 0 && !dash)
            break;
        if (child.startsWith(QLatin1Char('-')))
            out.list.append(unquoteYaml(child.mid(1)));
        else
            addPair(child, &out.table);
    }
    return out;
}

bool parseDataYaml(const QString &path, DataYaml *out, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (error)
            *error = QStringLiteral("Could not read ") + path;
        return false;
    }

    QStringList rawLines;
    QTextStream stream(&file);
    while (!stream.atEnd())
        rawLines.append(stream.readLine());

    YamlValue names;

    for (int i = 0; i < rawLines.size(); ++i) {
        const QString line = stripInlineComment(rawLines.at(i));
        if (line.trimmed().isEmpty())
            continue;
        if (indentOf(line) != 0)
            continue;

        const int colon = line.indexOf(':');
        if (colon < 0)
            continue;

        const QString key = line.left(colon).trimmed();
        if (key == QStringLiteral("path")) {
            out->rootPath = yamlValue(rawLines, i).list.value(0);
        } else if (key == QStringLiteral("train")) {
            out->train = yamlValue(rawLines, i).list;   // one folder, or several
        } else if (key == QStringLiteral("val")) {
            out->val = yamlValue(rawLines, i).list;
        } else if (key == QStringLiteral("test")) {
            out->test = yamlValue(rawLines, i).list;
        } else if (key == QStringLiteral("kpt_shape")) {
            const QStringList dims = yamlValue(rawLines, i, true).list;
            out->keypointCount = dims.value(0).toInt();
            if (dims.size() >= 2)
                out->keypointDims = dims.at(1).toInt();
            if (out->keypointCount < 0 || out->keypointCount > kMostKeypoints || out->keypointDims < 2 || out->keypointDims > 3) {
                if (error)
                    *error = QStringLiteral("data.yaml has a kpt_shape that cannot be right: [%1]. It is the number of points, then 2 or 3.").arg(dims.join(QStringLiteral(", ")));
                return false;
            }
        } else if (key == QStringLiteral("names")) {
            names = yamlValue(rawLines, i, true);
        }
    }

    if (!names.table.isEmpty()) {
        // Fill gaps so class indices keep lining up with positions.
        const int highest = names.table.lastKey();
        for (int i = 0; i <= highest; ++i)
            out->names.append(names.table.value(i, QStringLiteral("class_%1").arg(i)));
    } else {
        out->names = names.list.mid(0, kMostClasses);
    }

    if (out->names.isEmpty()) {
        if (error)
            *error = QStringLiteral("data.yaml has no usable \"names\" entry.");
        return false;
    }
    return true;
}

// Whether a file describes a YOLO dataset, whatever it is called.
bool describesDataset(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    bool names = false;
    bool places = false;
    while (!file.atEnd() && !(names && places)) {
        const QByteArray line = file.readLine(4096);
        names = names || line.startsWith("names:");
        places = places || line.startsWith("train:") || line.startsWith("val:") || line.startsWith("nc:");
    }
    return names && places;
}

QString locateDataYaml(const QString &path)
{
    const QFileInfo info(path);
    if (info.isFile())
        return info.absoluteFilePath();

    const QDir dir(path);
    for (const QString &candidate : {QStringLiteral("data.yaml"), QStringLiteral("data.yml"),
                                     QStringLiteral("dataset.yaml"), QStringLiteral("dataset.yml")}) {
        if (dir.exists(candidate))
            return dir.absoluteFilePath(candidate);
    }
    // Others are called after their dataset, such as coco128.yaml.
    for (const QString &name : dir.entryList({QStringLiteral("*.yaml"), QStringLiteral("*.yml")}, QDir::Files, QDir::Name)) {
        if (describesDataset(dir.absoluteFilePath(name)))
            return dir.absoluteFilePath(name);
    }
    return QString();
}

// Which part of the dataset an image is in, as data.yaml says it: by its folder, or by a text
// file that lists it.
class StatedParts
{
public:
    StatedParts(const DataYaml &yaml, const QString &yamlPath, const FolderScan &scan)
        : m_scan(scan)
        , m_root(scan.root())
    {
        const QDir beside = QFileInfo(yamlPath).absoluteDir();
        // `path` is often a folder of the computer that the dataset was made on.
        if (!yaml.rootPath.isEmpty())
            m_from.append(QDir::cleanPath(beside.absoluteFilePath(yaml.rootPath)));
        m_from.append(beside.absolutePath());
        for (const QString &entry : yaml.train)
            take(entry, DatasetPart::Train);
        for (const QString &entry : yaml.val)
            take(entry, DatasetPart::Val);
        for (const QString &entry : yaml.test)
            take(entry, DatasetPart::Test);
    }

    std::optional<DatasetPart> of(const QString &image) const
    {
        const QString path = image.toLower();
        if (const auto listed = m_images.constFind(path); listed != m_images.constEnd())
            return *listed;
        for (QString folder = DatasetPath::folderOf(path);; folder = DatasetPath::folderOf(folder)) {
            if (const auto known = m_folders.constFind(folder); known != m_folders.constEnd())
                return *known;
            if (folder.isEmpty())
                return std::nullopt;
        }
    }

private:
    using Parts = QHash<QString, std::optional<DatasetPart>>;

    // Relative to the scan's root; nothing for a place outside of it.
    std::optional<QString> inside(const QString &absolute) const
    {
        const QString relative = m_root.relativeFilePath(absolute);
        if (relative == QLatin1String("."))
            return QString();
        if (relative == QLatin1String("..") || relative.startsWith(QLatin1String("../")) || QDir::isAbsolutePath(relative))
            return std::nullopt;
        return relative;
    }

    void take(const QString &entry, DatasetPart part)
    {
        // Roboflow writes "../train/images" for a folder that lies beside the file.
        QString below = entry;
        while (below.startsWith(QLatin1String("../")) || below.startsWith(QLatin1String("./")))
            below = below.mid(below.indexOf(QLatin1Char('/')) + 1);
        for (const QString &from : std::as_const(m_from)) {
            for (const QString &way : {entry, below}) {
                const QFileInfo there(QDir::cleanPath(QDir(from).absoluteFilePath(way)));
                const std::optional<QString> place = inside(there.absoluteFilePath());
                if (way.isEmpty() || !place || !there.exists())
                    continue;
                if (there.isDir())
                    state(&m_folders, place->toLower(), part);
                else if (there.suffix().compare(QLatin1String("txt"), Qt::CaseInsensitive) == 0)
                    readList(there.absoluteFilePath(), *place, part);
                return;
            }
        }
    }

    void readList(const QString &path, const QString &place, DatasetPart part)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            return;
        while (!file.atEnd()) {
            const QString line = QString::fromUtf8(file.readLine()).trimmed();
            if (line.isEmpty())
                continue;
            const QVector<FolderScan::Match> found = m_scan.findImages(line, place);
            if (!found.isEmpty() && (found.first().exact || found.size() == 1))
                state(&m_images, found.first().path.toLower(), part);
        }
    }

    // The same images for training and validation, as in small trial datasets, divide nothing.
    static void state(Parts *parts, const QString &what, DatasetPart part)
    {
        const auto known = parts->constFind(what);
        parts->insert(what, known == parts->constEnd() || *known == part ? std::optional(part) : std::nullopt);
    }

    const FolderScan &m_scan;
    QDir m_root;
    QStringList m_from;
    Parts m_folders;
    Parts m_images;
};

QString normalizedPair(double x, double y)
{
    return IoGeometry::formatNormalized(IoGeometry::clamp01(x)) + QLatin1Char(' ')
         + IoGeometry::formatNormalized(IoGeometry::clamp01(y));
}

const QStringList &exportSplitNames()
{
    static const QStringList names{QStringLiteral("train"), QStringLiteral("val"),
                                   QStringLiteral("test")};
    return names;
}

// Swaps the first left/right marker in a point name, keeping its case and
// separators: "left_eye" -> "right_eye", "L_Hand" -> "R_Hand", "wingL" ->
// "wingR". Empty when the name has no marker.
QString mirroredPointName(const QString &name)
{
    struct Pattern
    {
        QRegularExpression regex;
        QString left;
        QString right;
    };
    // Whole words first, then single-letter markers bounded by separators or a
    // case change, so "leg" or "flat" are never read as containing an "l".
    static const QVector<Pattern> patterns{
        {QRegularExpression(QStringLiteral("left"), QRegularExpression::CaseInsensitiveOption),
         QStringLiteral("left"), QStringLiteral("right")},
        {QRegularExpression(QStringLiteral("right"), QRegularExpression::CaseInsensitiveOption),
         QStringLiteral("right"), QStringLiteral("left")},
        {QRegularExpression(QStringLiteral("(?<![A-Za-z])[lL](?=[_\\-. ]|[A-Z]|$)")),
         QStringLiteral("l"), QStringLiteral("r")},
        {QRegularExpression(QStringLiteral("(?<![A-Za-z])[rR](?=[_\\-. ]|[A-Z]|$)")),
         QStringLiteral("r"), QStringLiteral("l")},
        {QRegularExpression(QStringLiteral("(?<=[a-z_\\-. ])[L](?=[_\\-. ]|$)")),
         QStringLiteral("l"), QStringLiteral("r")},
        {QRegularExpression(QStringLiteral("(?<=[a-z_\\-. ])[R](?=[_\\-. ]|$)")),
         QStringLiteral("r"), QStringLiteral("l")},
    };

    for (const Pattern &pattern : patterns) {
        const QRegularExpressionMatch match = pattern.regex.match(name);
        if (!match.hasMatch())
            continue;
        const QString found = match.captured(0);
        QString replacement = pattern.right;
        if (found.at(0).isUpper())
            replacement[0] = replacement.at(0).toUpper();
        if (found.size() > 1 && found == found.toUpper())
            replacement = replacement.toUpper();
        QString mirrored = name;
        mirrored.replace(match.capturedStart(0), match.capturedLength(0), replacement);
        return mirrored;
    }
    return QString();
}

} // namespace

QVector<int> YoloFormat::flipIndices(const QStringList &pointNames)
{
    QHash<QString, int> byName;
    for (int i = 0; i < pointNames.size(); ++i)
        byName.insert(pointNames.at(i).toLower(), i);

    QVector<int> flip(pointNames.size());
    bool anyPair = false;
    for (int i = 0; i < pointNames.size(); ++i) {
        flip[i] = i;
        const QString mirrored = mirroredPointName(pointNames.at(i)).toLower();
        const auto it = byName.constFind(mirrored);
        if (!mirrored.isEmpty() && it != byName.constEnd() && it.value() != i) {
            flip[i] = it.value();
            anyPair = true;
        }
    }
    // The pairing must be symmetric, or flipping twice would scramble points.
    for (int i = 0; i < flip.size(); ++i) {
        if (flip.at(flip.at(i)) != i)
            return {};
    }
    return anyPair ? flip : QVector<int>();
}

QStringList YoloFormat::filesReplacedByExport(const Project &project,
                                              const ExportOptions &options) const
{
    QStringList result;
    const QDir root(options.outputDir);
    if (options.outputDir.isEmpty() || !root.exists())
        return result;

    // The project's own images may live under the output folder; those are
    // never touched.
    FrameExporter::OwnImages own(project);

    const QDir labelsRoot(root.absoluteFilePath(QStringLiteral("labels")));
    for (const QFileInfo &cache : labelsRoot.entryInfoList({QStringLiteral("*.cache")}, QDir::Files))
        result.append(cache.absoluteFilePath());

    for (const QString &split : exportSplitNames()) {
        const QDir labels(labelsRoot.absoluteFilePath(split));
        for (const QFileInfo &file : labels.entryInfoList({QStringLiteral("*.txt")}, QDir::Files))
            result.append(file.absoluteFilePath());

        if (!options.copyImages)
            continue;   // the user put these images there; leave them be
        const QDir images(root.absoluteFilePath(QStringLiteral("images/") + split));
        for (const QFileInfo &file :
             images.entryInfoList(ImageFolderSource::supportedNameFilters(), QDir::Files)) {
            if (!own.contains(file.absoluteFilePath()))
                result.append(file.absoluteFilePath());
        }
    }
    return result;
}

IoReport YoloFormat::exportDataset(const Project &project, const ExportOptions &options) const
{
    IoReport report;

    if (!project.hasSource()) {
        report.fail(QStringLiteral("Open a source before exporting."));
        return report;
    }
    if (options.outputDir.isEmpty()) {
        report.fail(QStringLiteral("No output directory selected."));
        return report;
    }

    const QList<int> frameIndices = FrameExporter::framesToExport(project, options);
    if (frameIndices.isEmpty()) {
        report.fail(QStringLiteral("Nothing to export: no annotated frames."));
        return report;
    }

    const LabelSchema &schema = project.labelSchema();
    if (schema.classes().isEmpty()) {
        report.fail(QStringLiteral("The project has no label classes to export."));
        return report;
    }

    if (!options.copyImages && project.isVideoSource()) {
        report.fail(QStringLiteral("A video source has no image files to point at. "
                                   "Enable \"copy images\" to export frames."));
        return report;
    }

    QDir outputRoot(options.outputDir);
    if (!outputRoot.mkpath(QStringLiteral("."))) {
        report.fail(QStringLiteral("Could not create output directory: ") + options.outputDir);
        return report;
    }

    // Pose datasets declare one kpt_shape for every class, so settle on K up
    // front by looking at the skeletons that are actually going to be written.
    int keypointCount = 0;
    if (options.task == DatasetTask::Keypoints) {
        QSet<int> distinctCounts;
        for (int frameIndex : frameIndices) {
            for (const AnnoShape &shape : project.plainShapes(frameIndex)) {
                if (shape.type() != ShapeType::Skeleton)
                    continue;
                const int count = schema.templateForClass(shape.labelId()).pointCount();
                distinctCounts.insert(count);
                keypointCount = qMax(keypointCount, count);
            }
        }

        if (keypointCount == 0) {
            report.fail(QStringLiteral("Pose export needs skeleton shapes, and none were found."));
            return report;
        }
        if (distinctCounts.size() > 1) {
            report.warn(QStringLiteral("Classes use keypoint templates of different lengths; "
                                       "kpt_shape is [%1, 3] and shorter skeletons are padded "
                                       "with unlabeled points.").arg(keypointCount));
        }
    }

    // One template shared by every skeleton class gives a flip_idx; mixed
    // templates cannot share one, and Ultralytics then disables flipping.
    QVector<int> flipIdx;
    if (options.task == DatasetTask::Keypoints) {
        QSet<QString> templateIds;
        KeypointTemplate shared;
        for (const LabelClass &label : schema.classes()) {
            if (!label.allows(ShapeType::Skeleton))
                continue;
            const KeypointTemplate tmpl = schema.templateForClass(label.id);
            templateIds.insert(tmpl.id);
            shared = tmpl;
        }
        if (templateIds.size() == 1 && shared.pointCount() == keypointCount)
            flipIdx = flipIndices(shared.pointNames);
        if (flipIdx.isEmpty()) {
            report.warn(QStringLiteral("No left/right point pairs were found in the keypoint "
                                       "names, so data.yaml has no flip_idx and Ultralytics "
                                       "will train without horizontal flips."));
        }
    }

    if (options.replacePreviousExport) {
        int removed = 0;
        QStringList failed;
        for (const QString &path : filesReplacedByExport(project, options)) {
            if (QFile::remove(path))
                ++removed;
            else
                failed.append(QFileInfo(path).fileName());
        }
        if (removed > 0) {
            report.warn(QStringLiteral("Removed %1 file(s) left by an earlier export.")
                            .arg(removed));
        }
        if (!failed.isEmpty()) {
            report.warn(QStringLiteral("Could not remove %1 old file(s), e.g. %2; they will "
                                       "be mixed into this dataset.")
                            .arg(failed.size())
                            .arg(failed.first()));
        }
    } else {
        const int leftovers = filesReplacedByExport(project, options).size();
        if (leftovers > 0) {
            report.warn(QStringLiteral("The output folder already holds %1 label/image file(s) "
                                       "from an earlier export, which Ultralytics will train on "
                                       "too.")
                            .arg(leftovers));
        }
    }

    const SplitPlan plan = planSplit(project, frameIndices, options);
    const QVector<FrameExporter::Split> &splits = plan.parts;
    report.useSplit(plan.record, plan.notes);
    FrameExporter::NameAllocator names;
    QSet<QString> createdDirs;
    const auto ensureDir = [&](const QString &relative) -> bool {
        if (createdDirs.contains(relative))
            return true;
        if (!outputRoot.mkpath(relative)) {
            report.fail(QStringLiteral("Could not create directory: ") + relative);
            return false;
        }
        createdDirs.insert(relative);
        return true;
    };

    QMap<FrameExporter::Split, int> splitCounts;
    int sameNameSkipped = 0;
    int keypointsOutside = 0;
    int crowds = 0;
    int around = 0;

    for (int ordinal = 0; ordinal < frameIndices.size(); ++ordinal) {
        if (!options.keepGoing(ordinal, frameIndices.size())) {
            report.error = QStringLiteral("Export cancelled. Files already written to the output "
                                          "folder were left there.");
            return report;
        }
        const int frameIndex = frameIndices.at(ordinal);
        const QSize imageSize = project.frameSize(frameIndex);
        if (!imageSize.isValid() || imageSize.isEmpty()) {
            report.warn(QStringLiteral("Frame %1 skipped: image size unknown.").arg(frameIndex));
            ++report.skipped;
            continue;
        }

        const double width = imageSize.width();
        const double height = imageSize.height();
        const FrameExporter::Split splitKind = splits.at(ordinal);
        const QString splitDir = FrameExporter::splitName(splitKind);

        QStringList rows;
        const int crowdsBefore = crowds;
        // The resolved view, so interpolated track frames get labels too.
        const QVector<AnnoShape> shapes = project.plainShapes(frameIndex);
        // An object has one box, in however many pieces it is; outlines are written one by one.
        for (const ImageObject &object : ImageObject::of(shapes, options.task != DatasetTask::Segmentation)) {
            const AnnoShape &shape = object.first();
            if (object.isCrowd()) {
                ++crowds;
                continue;
            }
            const int classIndex = schema.exportIndex(shape.labelId());
            if (classIndex < 0) {
                report.warn(QStringLiteral("Shape with no label skipped on frame %1.").arg(frameIndex));
                ++report.skipped;
                continue;
            }

            if (options.task == DatasetTask::Detection) {
                // A polyline has a usable bounding box; a lone point does not and
                // belongs in the pose task rather than a zero-area row.
                if (shape.type() == ShapeType::Keypoint) {
                    report.warn(QStringLiteral("Keypoint shapes have no extent and were skipped for "
                                               "detect export; export the Keypoints task to keep them."));
                    ++report.skipped;
                    continue;
                }

                const QRectF box = IoGeometry::clampRectToImage(object.box(imageSize), imageSize);
                if (!IoGeometry::isExportableRect(box)) {
                    ++report.skipped;
                    continue;
                }
                if (shape.isRotated()) {
                    report.warn(QStringLiteral("Rotated boxes were written as their axis-aligned "
                                               "bounds. Export the \"Oriented detection\" task to "
                                               "keep the angle."));
                }

                rows.append(QStringLiteral("%1 %2 %3 %4 %5")
                                .arg(classIndex)
                                .arg(IoGeometry::formatNormalized(IoGeometry::clamp01(box.center().x() / width)))
                                .arg(IoGeometry::formatNormalized(IoGeometry::clamp01(box.center().y() / height)))
                                .arg(IoGeometry::formatNormalized(IoGeometry::clamp01(box.width() / width)))
                                .arg(IoGeometry::formatNormalized(IoGeometry::clamp01(box.height() / height))));
                ++report.shapes;

            } else if (options.task == DatasetTask::OrientedDetection) {
                const bool single = shape.type() == ShapeType::Rect && object.pieces.size() == 1;
                if (shape.type() != ShapeType::Rect && shape.type() != ShapeType::Polygon && shape.type() != ShapeType::Skeleton) {
                    report.warn(QStringLiteral("%1 shapes were skipped for OBB export; only "
                                               "boxes and outlines have an angle.")
                                    .arg(shapeTypeToString(shape.type())));
                    ++report.skipped;
                    continue;
                }

                if (!IoGeometry::isExportableRect(single ? shape.rect() : object.box(imageSize))) {
                    ++report.skipped;
                    continue;
                }
                around += single ? 0 : 1;

                // Four corners, clockwise from the box's own top-left. Clamped
                // individually: a rotated box can poke past an edge at one corner
                // while the others stay inside.
                const QVector<QPointF> corners =
                    IoGeometry::clampPointsToImage(object.turnedBox(imageSize), imageSize);
                if (corners.size() != 4) {
                    ++report.skipped;
                    continue;
                }

                QStringList parts{QString::number(classIndex)};
                for (const QPointF &p : corners)
                    parts.append(normalizedPair(p.x() / width, p.y() / height));
                rows.append(parts.join(' '));
                ++report.shapes;

            } else if (options.task == DatasetTask::Segmentation) {
                QVector<QPointF> ring;
                if (shape.type() == ShapeType::Polygon)
                    ring = IoGeometry::clampPointsToImage(shape.points(), imageSize);
                else if (shape.type() == ShapeType::Rect)
                    ring = IoGeometry::clampPointsToImage(shape.rotatedRectCorners(), imageSize);
                else if (shape.type() == ShapeType::Polyline) {
                    // Closed into a ring, because a YOLO segment row is a polygon.
                    // Unlike COCO there is no attribute channel to record the
                    // original kind in, so this direction is one-way.
                    ring = IoGeometry::clampPointsToImage(shape.points(), imageSize);
                    report.warn(QStringLiteral("Polyline shapes were closed into segment polygons; "
                                               "YOLO has no open-path geometry and cannot restore them "
                                               "on re-import."));
                } else {
                    report.warn(QStringLiteral("%1 shapes were skipped for segment export.")
                                    .arg(shapeTypeToString(shape.type())));
                    ++report.skipped;
                    continue;
                }

                if (ring.size() < 3) {
                    ++report.skipped;
                    continue;
                }

                QStringList parts{QString::number(classIndex)};
                for (const QPointF &p : ring)
                    parts.append(normalizedPair(p.x() / width, p.y() / height));
                rows.append(parts.join(' '));
                ++report.shapes;

            } else if (options.task == DatasetTask::Keypoints) {
                // A Keypoint is a one-point skeleton; the slot loop below pads to
                // the dataset-wide kpt_shape and already handles short shapes.
                // A person of a pose dataset without marked points has a box alone.
                const bool withoutPoints = SkeletonBox::isWithoutPoints(shape);
                if (shape.type() != ShapeType::Skeleton && shape.type() != ShapeType::Keypoint && !withoutPoints) {
                    report.warn(QStringLiteral("%1 shapes were skipped for pose export.")
                                    .arg(shapeTypeToString(shape.type())));
                    ++report.skipped;
                    continue;
                }

                const QRectF box = IoGeometry::clampRectToImage(object.box(imageSize), imageSize);
                if (!IoGeometry::isExportableRect(box)) {
                    // A pose row is an instance box plus its points, so a shape
                    // with no extent has nothing to anchor. COCO keypoints can
                    // hold one; YOLO pose structurally cannot.
                    if (shape.type() == ShapeType::Keypoint) {
                        report.warn(QStringLiteral("Keypoint shapes have no instance box and were "
                                                   "skipped for pose export; export COCO Keypoints "
                                                   "to keep them."));
                    } else {
                        report.warn(QStringLiteral("Degenerate box skipped for pose export on frame %1.")
                                        .arg(frameIndex));
                    }
                    ++report.skipped;
                    continue;
                }

                QStringList parts{QString::number(classIndex)};
                parts.append(IoGeometry::formatNormalized(IoGeometry::clamp01(box.center().x() / width)));
                parts.append(IoGeometry::formatNormalized(IoGeometry::clamp01(box.center().y() / height)));
                parts.append(IoGeometry::formatNormalized(IoGeometry::clamp01(box.width() / width)));
                parts.append(IoGeometry::formatNormalized(IoGeometry::clamp01(box.height() / height)));

                const QVector<QPointF> points = withoutPoints ? QVector<QPointF>() : shape.points();
                for (int i = 0; i < keypointCount; ++i) {
                    const PointVisibility visibility =
                        i < points.size() ? shape.visibilityAt(i) : PointVisibility::NotLabeled;

                    if (i >= points.size() || visibility == PointVisibility::NotLabeled) {
                        parts.append(QStringLiteral("0 0 0"));
                        continue;
                    }
                    const QPointF p = points.at(i);
                    // Off the image: clamping it to the edge and keeping its
                    // visibility would teach a position the point is not at.
                    if (p.x() < -1.0 || p.y() < -1.0 || p.x() > width + 1.0 || p.y() > height + 1.0) {
                        parts.append(QStringLiteral("0 0 0"));
                        ++keypointsOutside;
                        continue;
                    }
                    parts.append(normalizedPair(p.x() / width, p.y() / height));
                    parts.append(QString::number(static_cast<int>(visibility)));
                }
                rows.append(parts.join(' '));
                ++report.shapes;
            }
        }

        // An image with nothing but a crowd is no image without objects.
        if (rows.isEmpty() && (!options.includesEmptyFrames() || crowds > crowdsBefore))
            continue;

        const QString imagesRelative = QStringLiteral("images/") + splitDir;
        const QString labelsRelative = QStringLiteral("labels/") + splitDir;
        if (!ensureDir(imagesRelative) || !ensureDir(labelsRelative))
            return report;

        const QString sourceName = FrameExporter::imageFileName(project, frameIndex);
        // a.jpg and a.png would both write labels/a.txt; the second gets a_1.
        const QString fileName = names.claim(splitDir, sourceName);
        if (fileName != sourceName && !options.copyImages) {
            // Without copying, the image keeps its name and the label must too.
            ++sameNameSkipped;
            ++report.skipped;
            continue;
        }
        if (options.copyImages) {
            const QString destPath =
                outputRoot.absoluteFilePath(imagesRelative + QLatin1Char('/') + fileName);
            QString copyError;
            if (!FrameExporter::writeFrameImage(project, frameIndex, destPath, &copyError)) {
                if (copyError == FrameExporter::ownImagesText()) {
                    report.fail(copyError);
                    return report;
                }
                report.warn(copyError);
                ++report.skipped;
                continue;
            }
        }

        const QString labelPath = outputRoot.absoluteFilePath(
            labelsRelative + QLatin1Char('/') + QFileInfo(fileName).completeBaseName()
            + QStringLiteral(".txt"));

        QByteArray content;
        for (const QString &row : rows)
            content += row.toUtf8() + '\n';
        if (QString problem; !FileIO::writeForExport(labelPath, content, &problem)) {
            report.fail(QStringLiteral("Could not write %1: %2").arg(labelPath, problem));
            return report;
        }

        ++report.frames;
        ++splitCounts[splitKind];
    }

    if (names.renamedCount() > 0) {
        report.warn(QStringLiteral("%1 image(s) shared a file name stem with another frame and "
                                   "were exported with a _N suffix.")
                        .arg(names.renamedCount()));
    }
    if (sameNameSkipped > 0) {
        report.warn(QStringLiteral("%1 frame(s) were skipped: their file name stem is taken by "
                                   "another frame (a.jpg / a.png share a.txt). Enable \"copy "
                                   "images\" to export them renamed.")
                        .arg(sameNameSkipped));
    }
    if (crowds > 0)
        report.note(ImageObject::crowdNote(crowds));
    if (around > 0)
        report.note(QStringLiteral("%1 outline(s) were written as the smallest turned box around them.").arg(around));
    if (keypointsOutside > 0) {
        report.warn(QStringLiteral("%1 keypoint(s) lay outside their image and were written as "
                                   "not labeled.")
                        .arg(keypointsOutside));
    }

    if (report.frames == 0) {
        report.fail(QStringLiteral("Nothing was written — every frame was skipped."));
        return report;
    }

    // --- data.yaml -----------------------------------------------------------
    QStringList yaml;
    yaml << QStringLiteral("# Generated by PicAnnotate (%1)").arg(datasetTaskToString(options.task));
    yaml << QStringLiteral("path: %1").arg(quoteYaml(QDir::toNativeSeparators(outputRoot.absolutePath())));
    yaml << QStringLiteral("train: images/train");

    const int trainCount = splitCounts.value(FrameExporter::Split::Train);
    const int valCount = splitCounts.value(FrameExporter::Split::Val);
    const int testCount = splitCounts.value(FrameExporter::Split::Test);
    if (valCount > 0) {
        yaml << QStringLiteral("val: images/val");
    } else {
        // Ultralytics requires a val key; pointing it at train is the usual
        // stand-in, but the user should know it is not a real holdout.
        yaml << QStringLiteral("val: images/train");
        report.warn(QStringLiteral("No validation split was produced, so data.yaml points "
                                   "\"val\" at the training images."));
    }

    if (testCount > 0)
        yaml << QStringLiteral("test: images/test");

    // Indices are each class's stable export index, so a removed class leaves a
    // placeholder rather than shifting every later class down by one.
    const QStringList classNames = schema.exportClassNames();
    yaml << QStringLiteral("nc: %1").arg(classNames.size());
    if (options.task == DatasetTask::Keypoints) {
        yaml << QStringLiteral("kpt_shape: [%1, 3]").arg(keypointCount);
        if (!flipIdx.isEmpty()) {
            QStringList values;
            for (int index : std::as_const(flipIdx))
                values.append(QString::number(index));
            yaml << QStringLiteral("flip_idx: [%1]").arg(values.join(QStringLiteral(", ")));
        }
    }

    yaml << QStringLiteral("names:");
    for (int i = 0; i < classNames.size(); ++i)
        yaml << QStringLiteral("  %1: %2").arg(i).arg(quoteYaml(classNames.at(i)));
    const int placeholders = int(classNames.size() - schema.classes().size());
    if (placeholders > 0) {
        report.warn(QStringLiteral("%1 class id(s) belong to removed classes and are listed as "
                                   "unused_N, so the ids of earlier exports keep their meaning.")
                        .arg(placeholders));
    }

    const QString yamlPath = outputRoot.absoluteFilePath(QStringLiteral("data.yaml"));
    SaveFile yamlFile(yamlPath);
    if (!yamlFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
        report.fail(QStringLiteral("Could not write ") + yamlPath);
        return report;
    }
    {
        QTextStream yamlStream(&yamlFile);
        for (const QString &line : yaml)
            yamlStream << line << '\n';
        yamlStream.flush();
        if (yamlStream.status() != QTextStream::Ok) {
            report.fail(QStringLiteral("Could not write all of ") + yamlPath);
            yamlFile.cancelWriting();
            return report;
        }
    }
    if (!yamlFile.commit()) {
        report.fail(QStringLiteral("Could not finish writing ") + yamlPath
                    + QStringLiteral(": ") + yamlFile.errorString());
        return report;
    }

    report.outputs << QStringLiteral("data.yaml")
                   << QStringLiteral("labels/train (%1 files)").arg(trainCount);
    if (valCount > 0)
        report.outputs << QStringLiteral("labels/val (%1 files)").arg(valCount);
    if (testCount > 0)
        report.outputs << QStringLiteral("labels/test (%1 files)").arg(testCount);
    if (options.copyImages)
        report.outputs << QStringLiteral("images/");
    else
        report.warn(QStringLiteral("Images were not copied; place them under images/ yourself "
                                   "before training."));

    report.ok = true;
    return report;
}

namespace {

// A row of a label file: a class index and numbers, all but the angle of some
// oriented formats within the image. Anything else in a .txt is not a label.
bool parseRow(const QString &line, int *classIndex, QVector<double> *values)
{
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    const QStringList tokens = line.split(spaces, Qt::SkipEmptyParts);
    if (tokens.isEmpty())
        return false;
    bool ok = false;
    *classIndex = tokens.first().toInt(&ok);
    if (!ok) {
        // Some tools write the class as "0.0".
        const double number = tokens.first().toDouble(&ok);
        if (!ok || number != std::floor(number))
            return false;
        *classIndex = int(number);
    }
    values->clear();
    for (int i = 1; i < tokens.size(); ++i) {
        values->append(tokens.at(i).toDouble(&ok));
        if (!ok)
            return false;
    }
    return *classIndex >= 0;
}

std::optional<bool> looksLikeLabels(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    int rows = 0;
    while (!file.atEnd() && rows < 5) {
        QByteArray start = file.readLine(4096);
        if (!start.endsWith('\n') && !file.atEnd()) {
            // A fine outline is longer. The number that was cut and the rest are no row of their own.
            start.truncate(std::max<qsizetype>(0, start.lastIndexOf(' ')));
            while (!file.atEnd() && !file.readLine(65536).endsWith('\n')) { }
        }
        const QString line = QString::fromUtf8(start).trimmed();
        if (line.isEmpty())
            continue;
        int classIndex = 0;
        QVector<double> values;
        if (!parseRow(line, &classIndex, &values) || values.size() < 4 || classIndex > 10000)
            return false;
        for (int i = 0; i < 4; ++i) {
            if (values.at(i) < -0.5 || values.at(i) > 1.5)
                return false;
        }
        ++rows;
    }
    // Nothing but empty lines: an image without objects, as an empty file is.
    if (rows == 0)
        return std::nullopt;
    return true;
}

// Class names kept beside the labels, one per line: classes.txt from labelImg,
// obj.names from Darknet.
QStringList namesBeside(const FolderScan &scan, const QStringList &labelFolders)
{
    static const QSet<QString> kNames{"classes.txt", "classes.names", "obj.names", "names.txt",
                                      "labels.txt", "class_names.txt", "_darknet.labels",
                                      "data.names", "coco.names"};
    QStringList folders = labelFolders;
    for (const QString &folder : labelFolders) {
        for (QString up = folder; !up.isEmpty(); up = DatasetPath::folderOf(up))
            folders.append(DatasetPath::folderOf(up));
    }
    folders.append(QString());
    folders.removeDuplicates();
    for (const char *extension : {"txt", "names", "labels"}) {
        const QMap<QString, QStringList> files = scan.files(QLatin1String(extension));
        for (const QString &folder : std::as_const(folders)) {
            for (const QString &name : files.value(folder)) {
                const QString path = scan.absolute(DatasetPath::join(folder, name));
                if (!kNames.contains(name.toLower()) || looksLikeLabels(path).value_or(false))
                    continue;
                QFile file(path);
                if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
                    continue;
                QStringList names;
                for (const QString &line : QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'))) {
                    if (!line.trimmed().isEmpty())
                        names.append(line.trimmed());
                }
                if (!names.isEmpty())
                    return names;
            }
        }
    }
    return {};
}

} // namespace

// What the rows of a dataset without data.yaml tell about themselves.
namespace {

struct RowKind
{
    int points = 0;            // key points of each object; 0: none
    int dims = 3;
    bool allCorners = false;   // four corners in every row
};

RowKind kindOfRows(const QVector<DatasetReading::LabelFile> &files)
{
    RowKind kind;
    int rows = 0;
    qsizetype size = 0;
    bool flags = true, inside = true;    // third values that are 0, 1 or 2; points inside the row's box
    int marked = 0;
    for (const DatasetReading::LabelFile &file : files) {
        for (const QString &line : QString::fromUtf8(file.text).split(QLatin1Char('\n'))) {
            int classIndex = 0;
            QVector<double> v;
            if (line.trimmed().isEmpty() || !parseRow(line, &classIndex, &v))
                continue;
            if (rows++ == 0)
                size = v.size();
            if (v.size() != size || size < 6)
                return kind;
            // The points of an outline mostly lie outside of the "box" that its first two would make.
            // Three flags or more in every row are proof enough: a hidden foot may be outside.
            const auto fits = [&](double x, double y) {
                return (x == 0.0 && y == 0.0) || (std::abs(x - v.at(0)) <= v.at(2) * 0.75 + 0.02 && std::abs(y - v.at(1)) <= v.at(3) * 0.75 + 0.02);
            };
            if ((size - 4) % 3 == 0 && flags) {
                for (qsizetype i = 4; i < size && flags; i += 3) {
                    flags = (v.at(i + 2) == 0.0 || v.at(i + 2) == 1.0 || v.at(i + 2) == 2.0) && (size >= 13 || v.at(i + 2) == 0.0 || fits(v.at(i), v.at(i + 1)));
                    marked += v.at(i + 2) > 0.0;
                }
            } else {
                flags = false;
            }
            for (qsizetype i = 4; i + 1 < size && inside; i += 2)
                inside = fits(v.at(i), v.at(i + 1));
        }
    }
    if (flags && marked > 0) {
        kind.points = int((size - 4) / 3);
    } else if (rows >= 5 && size % 2 == 0 && size != 8 && inside) {
        kind.points = int((size - 4) / 2);
        kind.dims = 2;
    }
    if (kind.points > kMostKeypoints)
        kind.points = 0;
    kind.allCorners = rows > 0 && size == 8 && kind.points == 0;
    return kind;
}

} // namespace

QVector<DatasetSource> YoloFormat::detect(const FolderScan &scan) const
{
    const QVector<FolderScan::LabelSet> sets =
        scan.labelSets(QStringLiteral("txt"), [&scan](const QString &file) -> std::optional<bool> {
            // Without an image of its name it is a readme or a list of files, and an
            // empty one is an image without objects.
            const QString path = scan.absolute(file);
            if (scan.findImages(DatasetPath::stemOf(file), file).isEmpty() || QFileInfo(path).size() == 0)
                return std::nullopt;
            return looksLikeLabels(path);
        });
    QVector<DatasetSource> found;
    for (const FolderScan::LabelSet &set : sets) {
        DatasetSource source;
        source.formatId = id();
        source.name = set.name;
        source.files = set.folders;
        source.labelFileCount = set.files;
        source.confidence = 85;
        found.append(source);
    }
    return found;
}

IoReport YoloFormat::importDataset(const ImportOptions &options, ImportedDataset *out) const
{
    IoReport report;
    if (!out) {
        report.fail(QStringLiteral("Internal error: no destination for imported data."));
        return report;
    }

    // ---- where the names of the classes are ---------------------------------
    QString yamlPath = options.scan ? QString() : locateDataYaml(options.path);
    ImportOptions reading = options;
    if (!options.scan) {
        const QFileInfo info(yamlPath.isEmpty() ? options.path : yamlPath);
        const QString folder = info.isDir() ? info.absoluteFilePath() : info.absolutePath();
        const std::shared_ptr<FolderScan> scan = FolderScan::read(folder, options.progress);
        if (!scan) {
            report.fail(QStringLiteral("Cancelled."));
            return report;
        }
        const QVector<DatasetSource> found = detect(*scan);
        if (found.isEmpty()) {
            report.fail(QStringLiteral("No YOLO label files (.txt beside or below %1, one per "
                                       "image) were found.")
                            .arg(QDir::toNativeSeparators(folder)));
            return report;
        }
        reading.scan = scan;
        reading.source = found.last();   // with several sets, that one has them all
    }
    const FolderScan &scan = *reading.scan;
    if (yamlPath.isEmpty()) {
        // The one nearest to the labels.
        for (QString folder = DatasetPath::folderOf(reading.source.files.value(0) + QLatin1Char('/'));;
             folder = DatasetPath::folderOf(folder)) {
            yamlPath = locateDataYaml(scan.absolute(folder));
            if (!yamlPath.isEmpty() || folder.isEmpty())
                break;
        }
    }

    DataYaml yaml;
    if (!yamlPath.isEmpty()) {
        QString yamlError;
        if (!parseDataYaml(yamlPath, &yaml, &yamlError)) {
            report.fail(yamlError);
            return report;
        }
    } else {
        yaml.names = namesBeside(scan, reading.source.files);
    }
    const bool namesKnown = !yaml.names.isEmpty();

    // ---- the label files ----------------------------------------------------
    const std::optional<QVector<DatasetReading::LabelFile>> files =
        DatasetReading::readAll(reading, reading.source.files, QStringLiteral("txt"), &report);
    if (!files)
        return report;
    // Public sets often come without their data.yaml. What it would say about the rows shows in them.
    const RowKind rows = kindOfRows(*files);
    const bool pointsFoundOut = yaml.keypointCount == 0 && rows.points > 0;
    if (pointsFoundOut) {
        yaml.keypointCount = rows.points;
        yaml.keypointDims = rows.dims;
    }

    QString templateId;
    if (yaml.keypointCount > 0) {
        QStringList pointNames;
        pointNames.reserve(yaml.keypointCount);
        // COCO-17 is by far the most common pose layout, so borrow its names and
        // edges when the count matches; otherwise fall back to positional names.
        const KeypointTemplate coco = KeypointTemplate::coco17();
        if (yaml.keypointCount == coco.pointCount()) {
            pointNames = coco.pointNames;
        } else {
            for (int i = 0; i < yaml.keypointCount; ++i)
                pointNames.append(QStringLiteral("point_%1").arg(i));
        }

        templateId = QStringLiteral("yolo_pose_%1").arg(yaml.keypointCount);
        out->schema.addKeypointTemplate(
            KeypointTemplate::fromNames(templateId, QStringLiteral("YOLO pose (%1)").arg(yaml.keypointCount),
                                        pointNames, yaml.keypointCount == coco.pointCount()
                                                        ? coco.edges
                                                        : QVector<QPair<int, int>>()));
    }
    ShapeTypeFlags allowed = RectShapeFlag | PolygonShapeFlag | EllipseShapeFlag;
    if (yaml.keypointCount > 0)
        allowed |= SkeletonShapeFlag;

    DatasetAssembler assembler(reading, out, &report);
    assembler.alsoTakeUnlabelledImages();
    if (!yamlPath.isEmpty()) {
        assembler.setStatedParts([stated = std::make_shared<StatedParts>(yaml, yamlPath, scan)](const QString &image) {
            return stated->of(image);
        });
    }
    QVector<int> classIds;   // by index
    const auto classFor = [&](int index) {
        while (classIds.size() <= index) {
            const int next = int(classIds.size());
            classIds.append(out->schema.ensureClass(
                next < yaml.names.size() ? yaml.names.at(next) : QStringLiteral("class_%1").arg(next),
                allowed, templateId));
        }
        return classIds.at(index);
    };
    if (namesKnown)
        classFor(int(yaml.names.size()) - 1);

    int boxPolygons = 0;
    for (const DatasetReading::LabelFile &file : *files) {
        const QString stem = DatasetPath::stemOf(file.name);
        const QString where = file.place();
        if (!file.read) {
            ++report.skipped;
            continue;
        }
        if (scan.findImages(stem, where).isEmpty()) {
            if (!scan.isPartial()) {
                report.warn(QStringLiteral("No image found for %1.")
                                .arg(DatasetPath::join(file.folder, file.name)));
                ++report.skipped;
            }
            continue;
        }

        DatasetAssembler::Image &image = assembler.add(stem, where);
        image.normalised = true;
        image.saysNothing = true;
        int lineNumber = 0;
        for (const QString &line : QString::fromUtf8(file.text).split(QLatin1Char('\n'))) {
            ++lineNumber;
            if (line.trimmed().isEmpty())
                continue;
            image.saysNothing = false;
            const auto skip = [&](const QString &why) {
                report.warn(QStringLiteral("%1:%2 %3").arg(file.name).arg(lineNumber).arg(why));
                ++report.skipped;
            };
            int classIndex = 0;
            QVector<double> values;
            if (!parseRow(line, &classIndex, &values)) {
                skip(QStringLiteral("contains non-numeric values."));
                continue;
            }
            if (values.size() < 4) {
                skip(QStringLiteral("has too few values."));
                continue;
            }
            if ((namesKnown && classIndex >= yaml.names.size()) || classIndex > 10000) {
                skip(QStringLiteral("references class index %1, which the dataset does not "
                                    "define.").arg(classIndex));
                continue;
            }
            const int labelId = classFor(classIndex);

            int count = int(values.size());
            const int poseCount = 4 + yaml.keypointCount * yaml.keypointDims;
            if (yaml.keypointCount > 0 && count == poseCount) {
                QVector<QPointF> points;
                QVector<int> flags;
                for (int i = 0; i < yaml.keypointCount; ++i) {
                    const int base = 4 + i * yaml.keypointDims;
                    points.append(QPointF(values.at(base), values.at(base + 1)));
                    flags.append(yaml.keypointDims >= 3
                                     ? static_cast<int>(values.at(base + 2))
                                     : static_cast<int>(PointVisibility::Visible));
                }
                const QRectF box(values.at(0) - values.at(2) / 2.0, values.at(1) - values.at(3) / 2.0, values.at(2), values.at(3));
                AnnoShape shape = AnnoShape::makeSkeleton(points, labelId, flags);
                if (shape.labeledPointCount() > 0) {
                    SkeletonBox::keep(&shape, box, QSize(1, 1));
                } else {
                    // Somebody whose points nobody marked is there all the same.
                    shape = AnnoShape::makeRect(box.intersected(QRectF(0, 0, 1, 1)), labelId);
                    SkeletonBox::markWithoutPoints(&shape);
                }
                image.content.addShape(shape);
                continue;
            }
            if (count == 5) {
                count = 4;   // a detector's output: the fifth is its confidence
            }
            if (count == 4) {
                const double left = values.at(0) - values.at(2) / 2.0;
                const double top = values.at(1) - values.at(3) / 2.0;
                const QRectF box(QPointF(IoGeometry::clamp01(left), IoGeometry::clamp01(top)),
                                 QPointF(IoGeometry::clamp01(left + values.at(2)),
                                         IoGeometry::clamp01(top + values.at(3))));
                AnnoShape shape = AnnoShape::makeRect(box, labelId);
                if (values.size() == 5) {
                    shape.setAttribute(QLatin1String(kConfidenceAttribute), values.at(4));
                    shape.setSource(ShapeSource::Predicted);
                }
                image.content.addShape(shape);
            } else if (count >= 6 && count % 2 == 0) {
                QVector<QPointF> points;
                for (int i = 0; i + 1 < count; i += 2) {
                    points.append(QPointF(IoGeometry::clamp01(values.at(i)),
                                          IoGeometry::clamp01(values.at(i + 1))));
                }
                // A box written as its four corners, in any order, is a box. In
                // 0-1 half a pixel is about this much.
                DatasetReading::addOutline(&image.content, points, labelId, &boxPolygons, {}, 0.0005);
            } else {
                skip(QStringLiteral("has %1 values, which matches no YOLO row shape for this "
                                    "dataset.").arg(count));
            }
        }
    }

    if (assembler.count() == 0) {
        report.fail(QStringLiteral("No label file could be paired with an image."));
        return report;
    }
    if (!assembler.finish())
        return report;
    // Turned boxes are written as their corners. Whether these are square shows only in pixels.
    int turned = 0, corners = 0, nearly = 0;
    for (FrameAnnotations &frame : out->byFileName) {
        for (int i = 0; i < frame.shapes().size(); ++i) {
            if (const std::optional<AnnoShape> box = ImageObject::asTurnedBox(frame.shapes().at(i))) {
                frame.replaceShapeAt(i, *box);
                ++turned;
            } else {
                const AnnoShape &outline = frame.shapes().at(i);
                if (outline.type() != ShapeType::Polygon || outline.points().size() != 4)
                    continue;
                ++corners;
                // Of its smallest box a kite fills half.
                const QRectF around = ImageObject::boxAround(outline.points(), outline.labelId()).rect();
                nearly += std::abs(IoGeometry::polygonArea(outline.points())) >= 0.8 * around.width() * around.height();
            }
        }
    }
    // Where every row has four corners and most of them are boxes, the others are boxes too, only
    // set less exactly. Training programs take them so.
    if (corners > 0 && rows.allCorners && (turned + boxPolygons + nearly) * 10 >= (turned + boxPolygons + corners) * 9) {
        for (FrameAnnotations &frame : out->byFileName) {
            for (int i = 0; i < frame.shapes().size(); ++i) {
                const AnnoShape outline = frame.shapes().at(i);
                if (outline.type() != ShapeType::Polygon || outline.points().size() != 4)
                    continue;
                AnnoShape box = ImageObject::boxAround(outline.points(), outline.labelId());
                box.setId(outline.id());
                frame.replaceShapeAt(i, box);
            }
        }
        report.note(QStringLiteral("%1 row(s) have corners that are not quite square; each was opened as the smallest turned box around them.").arg(corners));
        turned += corners;
    }
    if (pointsFoundOut)
        report.note(QStringLiteral("The dataset does not say how many key points an object has. Going by the rows it is %1.").arg(yaml.keypointCount));
    if (turned > 0)
        report.note(QStringLiteral("%1 row(s) are the corners of turned boxes and were opened as such.").arg(turned));
    if (!namesKnown) {
        report.warn(QStringLiteral("The dataset does not say what its classes are called (no "
                                   "data.yaml or classes.txt), so they are named class_0, class_1 "
                                   "and so on. Rename them in the Labels panel."));
    }
    if (boxPolygons > 0) {
        report.warn(QStringLiteral("%1 polygon row(s) were just a box's four corners and were "
                                   "imported as boxes.")
                        .arg(boxPolygons));
    }
    return report;
}
