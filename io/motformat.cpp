#include "motformat.h"

#include "datasetassembler.h"
#include "exportloop.h"
#include "frameexporter.h"
#include "imageobjects.h"
#include "iogeometry.h"

#include "../core/fileio.h"
#include "../core/imagefoldersource.h"
#include "../core/project.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>

#include <algorithm>
#include <cmath>

namespace {

struct Row
{
    int frame = 0;
    int object = 0;
    QRectF rect;
    double counts = 1.0;     // 0: "not to be scored"
    int classId = -1;        // from 1
    double visible = 1.0;
};

bool readRow(const QByteArray &line, Row *row)
{
    const QList<QByteArray> parts = line.split(',');
    if (parts.size() < 6)
        return false;
    double values[9] = {0, 0, 0, 0, 0, 0, 1, -1, 1};
    for (int i = 0; i < std::min(9, int(parts.size())); ++i) {
        bool ok = false;
        values[i] = parts.at(i).trimmed().toDouble(&ok);
        if (!ok || !std::isfinite(values[i]))
            return false;
    }
    if (values[0] < 1 || values[0] != std::floor(values[0]) || values[1] != std::floor(values[1]))
        return false;
    row->frame = int(values[0]);
    row->object = int(values[1]);
    row->rect = QRectF(values[2], values[3], values[4], values[5]);
    row->counts = values[6];
    row->classId = int(values[7]);
    row->visible = values[8];
    return true;
}

// MOTChallenge's own numbers, for its datasets, which have no list of names.
QString challengeClass(int id)
{
    static const QStringList kNames{"pedestrian", "person on vehicle", "car", "bicycle", "motorbike", "non motorized vehicle",
                                    "static person", "distractor", "occluder", "occluder on the ground", "occluder full",
                                    "reflection", "crowd"};
    return id >= 1 && id <= kNames.size() ? kNames.at(id - 1) : QStringLiteral("class %1").arg(id);
}

QStringList readNames(const QString &path)
{
    QStringList names;
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        for (const QByteArray &line : file.readAll().split('\n')) {
            if (!line.trimmed().isEmpty())
                names.append(QString::fromUtf8(line).trimmed());
        }
    }
    return names;
}

} // namespace

QString SequenceImages::nameOf(const Project &project, int frame, int number)
{
    return QStringLiteral("%1.%2").arg(number, 6, 10, QLatin1Char('0')).arg(QFileInfo(FrameExporter::imageFileName(project, frame)).suffix());
}

bool SequenceImages::plan(const Project &project, const QHash<int, QString> &targets, IoReport *report)
{
    QSet<QString> folders;
    for (const QString &target : targets)
        folders.insert(QFileInfo(target).path());
    const QMap<int, QString> originals = originalsIn(project, QStringList(folders.cbegin(), folders.cend()));
    for (auto it = originals.constBegin(); it != originals.constEnd(); ++it) {
        const QFileInfo original(it.value()), wanted(targets.value(it.key()));
        if (!targets.contains(it.key()) || QFileInfo(wanted.path()).canonicalFilePath().compare(original.path(), Qt::CaseInsensitive) != 0
            || wanted.fileName().compare(original.fileName(), Qt::CaseInsensitive) != 0) {
            report->fail(QStringLiteral("The images of this project are in %1. This format gives every image a new number there, "
                                        "which would rename or replace them. Choose another folder.")
                             .arg(QDir::toNativeSeparators(original.path())));
            return false;
        }
        m_originals.insert(targets.value(it.key()), it.key());
    }
    return true;
}

bool SequenceImages::write(const Project &project, int frame, const QString &target, IoReport *report) const
{
    // The numbers move up when an image before this one could not be written.
    if (m_originals.value(target, frame) != frame) {
        report->fail(QStringLiteral("%1 is an image of this project and is not replaced. Choose another folder.").arg(QDir::toNativeSeparators(target)));
        return false;
    }
    QString error;
    if (FrameExporter::writeFrameImage(project, frame, target, &error))
        return true;
    if (error == FrameExporter::ownImagesText()) {
        report->fail(error);
        return false;
    }
    report->warn(error);
    ++report->skipped;
    return false;
}

QString MotFormat::sequenceName(const Project &project)
{
    const QString path = project.sourcePath();
    QString name = project.isVideoSource() ? QFileInfo(path).completeBaseName() : QDir(path).dirName();
    // A sequence that was imported lies in SEQUENCE/img1.
    if (name.compare(QLatin1String("img1"), Qt::CaseInsensitive) == 0)
        name = QFileInfo(QDir(path).absolutePath()).dir().dirName();
    static const QRegularExpression unusual(QStringLiteral("[^\\w.-]+"), QRegularExpression::UseUnicodePropertiesOption);
    name.replace(unusual, QStringLiteral("_"));
    return name.isEmpty() ? QStringLiteral("sequence") : name;
}

QVector<DatasetSource> MotFormat::detect(const FolderScan &scan) const
{
    DatasetSource source;
    source.formatId = id();
    source.confidence = 88;
    const QMap<QString, QStringList> texts = scan.files(QStringLiteral("txt"));
    for (auto it = texts.constBegin(); it != texts.constEnd(); ++it) {
        if (DatasetPath::stemOf(it.key()).compare(QLatin1String("gt"), Qt::CaseInsensitive) != 0)
            continue;
        for (const QString &name : it.value()) {
            if (name.compare(QLatin1String("gt.txt"), Qt::CaseInsensitive) != 0)
                continue;
            const QString file = DatasetPath::join(it.key(), name);
            Row row;
            if (readRow(scan.head(file).split('\n').first(), &row)) {
                source.files.append(file);
                ++source.labelFileCount;
            }
        }
    }
    return source.files.isEmpty() ? QVector<DatasetSource>() : QVector<DatasetSource>{source};
}

IoReport MotFormat::importDataset(const ImportOptions &given, ImportedDataset *out) const
{
    IoReport report;
    const std::optional<ImportOptions> options = DatasetReading::withDetectedSource(given, *this, &report);
    if (!options)
        return report;
    const FolderScan &scan = *options->scan;
    DatasetAssembler assembler(*options, out, &report);
    assembler.alsoTakeAllFrames();
    int ignored = 0, broken = 0;
    int firstId = 0;    // objects are counted from 1 in every sequence anew
    for (int at = 0; at < options->source.files.size(); ++at) {
        const QString relative = options->source.files.at(at);
        if (options->progress && !options->progress(at, int(options->source.files.size()))) {
            report.error = QStringLiteral("Import cancelled.");
            return report;
        }
        QFile file(scan.absolute(relative));
        if (!file.open(QIODevice::ReadOnly)) {
            report.warn(QStringLiteral("%1 could not be read.").arg(relative));
            continue;
        }
        const QString sequence = DatasetPath::folderOf(DatasetPath::folderOf(relative));
        const QStringList names = readNames(scan.absolute(DatasetPath::join(DatasetPath::folderOf(relative), QStringLiteral("labels.txt"))));
        const QSettings info(scan.absolute(DatasetPath::join(sequence, QStringLiteral("seqinfo.ini"))), QSettings::IniFormat);
        const QSize size(info.value(QStringLiteral("Sequence/imWidth")).toInt(), info.value(QStringLiteral("Sequence/imHeight")).toInt());
        const QString imageFolder =
            DatasetPath::join(sequence, info.value(QStringLiteral("Sequence/imDir"), QStringLiteral("img1")).toString());
        const QString extension = info.value(QStringLiteral("Sequence/imExt"), QStringLiteral(".jpg")).toString();

        // Images by their number, however many zeros they are written with.
        QMap<int, QString> images;
        for (const QString &name : scan.images().value(imageFolder)) {
            static const QRegularExpression digits(QStringLiteral("(\\d+)$"));
            const QRegularExpressionMatch number = digits.match(DatasetPath::stemOf(name));
            if (number.hasMatch())
                images.insert(number.captured(1).toInt(), name);
        }

        QMap<int, QVector<Row>> frames;
        int highest = 0;
        for (const QByteArray &line : file.readAll().split('\n')) {
            if (line.trimmed().isEmpty())
                continue;
            Row row;
            if (!readRow(line, &row)) {
                ++broken;
            } else if (row.counts == 0.0) {
                ++ignored;
            } else if (row.rect.width() <= 0.0 || row.rect.height() <= 0.0) {
                ++broken;
            } else {
                frames[row.frame].append(row);
                highest = std::max(highest, row.object);
            }
        }
        // Every frame has its rows, unless no two neighbours have any: then only some were labelled.
        bool everyFrame = false;
        for (auto it = frames.constBegin(); it != frames.constEnd(); ++it)
            everyFrame = everyFrame || frames.contains(it.key() + 1);
        QHash<int, int> last;    // the frame of each object's last row
        QHash<int, DatasetAssembler::Image *> added;
        for (auto it = frames.constBegin(); it != frames.constEnd(); ++it) {
            const QString name = images.value(it.key(), QStringLiteral("%1%2").arg(it.key(), 6, 10, QLatin1Char('0')).arg(extension));
            DatasetAssembler::Image &image = assembler.add(DatasetPath::join(imageFolder, name), relative);
            added.insert(it.key(), &image);
            if (size.width() > 0 && size.height() > 0)
                image.declaredSize = size;
            for (const Row &row : it.value()) {
                const QString className = row.classId < 1 ? names.value(0, QStringLiteral("object"))
                                          : names.isEmpty() ? challengeClass(row.classId)
                                                            : names.value(row.classId - 1, QStringLiteral("class %1").arg(row.classId));
                AnnoShape shape = AnnoShape::makeRect(row.rect, out->schema.ensureClass(className));
                if (row.object >= 0) {
                    shape.setTrackId(firstId + row.object);
                    // Back after some frames without a row: it was not there. That has to be said,
                    // as a frame may have no row of any object.
                    const int before = last.value(row.object, it.key());
                    const auto gap = images.upperBound(before);
                    if (everyFrame && it.key() > before && gap != images.constEnd() && gap.key() < it.key()) {
                        DatasetAssembler::Image *&away = added[gap.key()];
                        if (!away)
                            away = &assembler.add(DatasetPath::join(imageFolder, gap.value()), relative);
                        away->tracksLeave.append(firstId + row.object);
                    }
                    last.insert(row.object, it.key());
                }
                if (row.visible <= 0.0)
                    shape.setAttribute(QLatin1String(kOccludedAttribute), true);
                image.content.addShape(shape);
            }
        }
        firstId += highest + 1;
    }
    if (!assembler.finish())
        return report;
    if (ignored > 0) {
        report.note(QStringLiteral("%1 box(es) were left out that the dataset marks as not to be scored, such as "
                                   "reflections and people in vehicles.").arg(ignored));
    }
    if (broken > 0)
        report.warn(QStringLiteral("%1 line(s) could not be read.").arg(broken));
    return report;
}

QStringList MotFormat::filesReplacedByExport(const Project &project, const ExportOptions &options) const
{
    const QString sequence = sequenceName(project);
    QStringList files = ExportLoop::leftovers(project, options.outputDir, {sequence + QStringLiteral("/gt")}, {QStringLiteral("*.txt")});
    files += ExportLoop::leftovers(project, options.outputDir, {sequence}, {QStringLiteral("seqinfo.ini")});
    if (options.copyImages) {
        files += ExportLoop::leftovers(project, options.outputDir, {sequence + QStringLiteral("/img1")},
                                       ImageFolderSource::supportedNameFilters());
    }
    return files;
}

IoReport MotFormat::exportDataset(const Project &project, const ExportOptions &given) const
{
    IoReport report;
    if (!ExportLoop::ready(project, given, &report))
        return report;
    bool any = !project.tracks().isEmpty();
    const QMap<int, FrameAnnotations> stored = any ? QMap<int, FrameAnnotations>() : project.storedFrames();
    for (auto it = stored.cbegin(); !any && it != stored.cend(); ++it)
        any = std::any_of(it->shapes().cbegin(), it->shapes().cend(), [](const AnnoShape &shape) { return ImageObject::trackOf(shape) >= 0; });
    if (!any) {
        report.fail(QStringLiteral("Nothing to export: this format holds tracks, and there are none. Follow an object with "
                                   "Start Tracking, or find them all with AI › Find Tracks."));
        return report;
    }
    ExportOptions options = given;
    // Frames follow one another: a sequence is not divided, and has no holes.
    options.valSplit = options.testSplit = 0.0;
    QList<int> frames;
    for (int frame = 0; frame < project.frameCount(); frame += std::max(1, options.everyNth))
        frames.append(frame);
    const QString sequence = sequenceName(project);
    const QDir root(options.outputDir);
    const QString imageFolder = root.filePath(sequence + QStringLiteral("/img1/"));
    SequenceImages images;
    if (given.copyImages) {
        QHash<int, QString> targets;
        for (int frame : frames) {
            if (!project.frameSize(frame).isEmpty())   // the loop leaves the others out
                targets.insert(frame, imageFolder + SequenceImages::nameOf(project, frame, int(targets.size()) + 1));
        }
        if (!images.plan(project, targets, &report))
            return report;
        FileIO::makePath(imageFolder);
        options.copyImages = false;   // written below, as only there the number is known
    }
    if (options.replacePreviousExport) {
        for (const QString &path : filesReplacedByExport(project, given))
            QFile::remove(path);
    }

    QByteArray rows;
    QSize size;
    bool sizesDiffer = false;
    int loose = 0, bounds = 0, number = 0;
    QSet<int> written;
    QString extension;
    const auto write = [&](const ExportLoop::Frame &frame) {
        // Trackers read 000001.jpg, 000002.jpg ... whatever the frames were called.
        if (given.copyImages && !images.write(project, frame.index, imageFolder + SequenceImages::nameOf(project, frame.index, number + 1), &report)) {
            --report.frames;   // the loop counts this one, but it is not there
            return report.error.isEmpty();
        }
        ++number;
        sizesDiffer = sizesDiffer || (size.isValid() && frame.size != size);
        if (!size.isValid())
            size = frame.size;
        extension = QLatin1Char('.') + QFileInfo(frame.fileName).suffix();
        QSet<int> here;
        for (const ImageObject &object : ImageObject::of(frame.shapes)) {
            const AnnoShape &shape = object.first();
            const LabelClass *label = project.labelSchema().findClass(shape.labelId());
            if (!label)
                continue;
            const int track = object.track();
            // One row for each object of a frame: a copy of its pieces that somebody has made is none.
            if (track < 0 || here.contains(track)) {
                ++loose;
                continue;
            }
            const QRectF box = IoGeometry::clampRectToImage(object.box(frame.size), frame.size);
            if (!IoGeometry::isExportableRect(box)) {
                ++report.skipped;
                continue;
            }
            bounds += shape.type() != ShapeType::Rect || shape.isRotated() ? 1 : 0;
            const bool hidden = shape.attributes().value(QLatin1String(kOccludedAttribute)).toBool();
            const auto n = [](double value) { return QByteArray::number(std::round(value * 100.0) / 100.0, 'g', 10); };
            rows += QByteArray::number(number) + ',' + QByteArray::number(track + 1) + ',' + n(box.x()) + ',' + n(box.y())
                    + ',' + n(box.width()) + ',' + n(box.height()) + ",1," + QByteArray::number(label->exportIndex + 1)
                    + (hidden ? ",0\n" : ",1\n");
            here.insert(track);
            written.insert(track);
            ++report.shapes;
        }
        return true;
    };
    if (!ExportLoop::run(project, options, frames, &report,
                         [&](const ExportLoop::Frame &) { return sequence + QStringLiteral("/img1"); }, write)) {
        return report;
    }
    report.split.reset();   // nothing was divided

    const double rate = (project.clipRate() > 0.0 ? project.clipRate() : 25.0) / std::max(1, options.everyNth);
    const QByteArray info = QStringLiteral("[Sequence]\nname=%1\nimDir=img1\nframeRate=%2\nseqLength=%3\nimWidth=%4\nimHeight=%5\nimExt=%6\n")
                                .arg(sequence).arg(rate, 0, 'g', 6).arg(number).arg(size.width()).arg(size.height()).arg(extension).toUtf8();
    const QByteArray names = project.labelSchema().exportClassNames().join(QLatin1Char('\n')).toUtf8() + '\n';
    if (!ExportLoop::writeFile(root.filePath(sequence + QStringLiteral("/gt/gt.txt")), rows, &report)
        || !ExportLoop::writeFile(root.filePath(sequence + QStringLiteral("/gt/labels.txt")), names, &report)
        || !ExportLoop::writeFile(root.filePath(sequence + QStringLiteral("/seqinfo.ini")), info, &report)) {
        return report;
    }
    report.tracks = int(written.size());
    report.outputs << sequence + QStringLiteral("/gt/gt.txt") << sequence + QStringLiteral("/gt/labels.txt")
                   << sequence + QStringLiteral("/seqinfo.ini");
    if (given.copyImages)
        report.outputs << QStringLiteral("%1/img1/ (%2 frames)").arg(sequence).arg(number);
    if (loose > 0) {
        report.warn(QStringLiteral("%1 shape(s) belong to no track and were left out: this format holds tracks only.").arg(loose));
    }
    if (bounds > 0)
        report.note(QStringLiteral("%1 outline(s) or rotated box(es) were written as the upright box around them.").arg(bounds));
    if (sizesDiffer)
        report.warn(QStringLiteral("The images are not all of one size, as those of a video are."));
    if (given.valSplit > 0.0 || given.testSplit > 0.0)
        report.note(QStringLiteral("The sequence was not divided into parts: its frames belong together."));
    report.ok = true;
    return report;
}
