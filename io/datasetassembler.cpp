#include "datasetassembler.h"

#include "../remote/remotedisk.h"

#include "iogeometry.h"
#include "parallelfor.h"

#include "../core/fileio.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace {

// For labels given as one file, somewhere near the images: the closest folder
// around it that holds images. At most two levels up; further away lie other
// datasets.
std::shared_ptr<const FolderScan> scanAround(const QString &path, const FolderScan::Progress &progress)
{
    const QFileInfo info(path);
    if (info.isDir())
        return FolderScan::read(path, progress);
    QDir dir = info.absoluteDir();
    std::shared_ptr<FolderScan> scan = FolderScan::read(dir.absolutePath(), progress);
    for (int up = 0; up < 2 && scan && scan->imageCount() == 0; ++up) {
        if (!dir.cdUp() || dir.isRoot())
            break;
        scan = FolderScan::read(dir.absolutePath(), progress);
    }
    return scan;
}

void scaleShapes(FrameAnnotations *frame, double sx, double sy)
{
    for (int i = 0; i < frame->shapes().size(); ++i) {
        AnnoShape shape = frame->shapes().at(i);
        QVector<QPointF> points = shape.points();
        for (QPointF &p : points)
            p = QPointF(p.x() * sx, p.y() * sy);
        const QVector<int> flags = shape.visibilityFlags();
        shape.setPoints(points);
        shape.setVisibilityFlags(flags);
        frame->replaceShapeAt(i, shape);
    }
}

// Which version of the images this one is: its folder as seen from the label's. What the two have
// in common, such as the recording both belong to, is no version: with
//   berlin/rec1/labels/7.txt   berlin/rec1/raw/7.png   berlin/rec1/grey/7.png
//   berlin/rec2/labels/3.txt   berlin/rec2/raw/3.png   berlin/rec2/grey/3.png
// there are two versions, "raw" and "grey", and not four. kBeside: the label's own folder.
const QString kBeside = QStringLiteral(".");

QString versionOf(const QString &path, const QString &labelFile)
{
    QStringList folders = DatasetPath::withoutPart(DatasetPath::folderOf(path)).split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QStringList label = DatasetPath::withoutPart(DatasetPath::folderOf(labelFile)).split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (folders == label)
        return kBeside;
    while (!folders.isEmpty() && !label.isEmpty() && folders.first() == label.first()) {
        folders.removeFirst();
        label.removeFirst();
    }
    while (folders.size() > 1 && label.size() > 1 && folders.last() == label.last()) {
        folders.removeLast();
        label.removeLast();
    }
    return folders.isEmpty() ? QStringLiteral("..") : folders.join(QLatin1Char('/'));
}

} // namespace

DatasetAssembler::DatasetAssembler(const ImportOptions &options, ImportedDataset *out,
                                   IoReport *report)
    : m_options(options)
    , m_out(out)
    , m_report(report)
    , m_scan(options.scan ? options.scan : scanAround(options.path, options.progress))
{
    if (!m_scan)
        m_scan = std::make_shared<FolderScan>();   // cancelled: nothing will be found
}

DatasetAssembler::Image &DatasetAssembler::add(const QString &name, const QString &labelFile)
{
    m_images.push_back(Image());
    m_images.back().name = name;
    m_images.back().labelFile = labelFile;
    return m_images.back();
}

QSize DatasetAssembler::sizeOf(int image) const
{
    return FileIO::imageSize(m_scan->absolute(m_paths.at(image)));
}

void DatasetAssembler::chooseVersions()
{
    const int n = count();
    if (m_pathsGiven) {
        m_paths.resize(n);
        for (int i = 0; i < n; ++i)
            m_paths[i] = m_images[i].name;
        return;
    }
    QVector<QVector<FolderScan::Match>> matches(n);
    QSet<QString> namedVersions;    // folders of images whose very path the labels give
    int several = 0;       // images there in more than one version
    QHash<QString, int> coverage;
    QSet<QString> labelled;    // folders with label files: the images there have labels of their own
    for (const Image &image : m_images)
        labelled.insert(DatasetPath::folderOf(image.labelFile));
    for (int i = 0; i < n; ++i) {
        const QString own = DatasetPath::folderOf(m_images[i].labelFile);
        const QString above = DatasetPath::folderOf(own);
        QString beside;        // the type of the image that lies with its label file
        QSet<QString> versions;
        QVector<FolderScan::Match> kept;
        int kinship = -1;
        for (const FolderScan::Match &match : m_scan->findImages(m_images[i].name, m_images[i].labelFile)) {
            const QString version = versionOf(match.path, m_images[i].labelFile);
            const QString folder = DatasetPath::folderOf(match.path);
            const QString type = match.path.section(QLatin1Char('.'), -1).toLower();
            // A photograph in "annotations", with the label file of its name, is what was labelled.
            // Masks are never kept as JPEG.
            const bool photo = folder == own && !m_images[i].labelFile.isEmpty()
                               && (type == QLatin1String("jpg") || type == QLatin1String("jpeg"));
            if (m_labelFolders.contains(folder)
                || (!match.exact && !photo && DatasetPath::looksLikeMasks(DatasetPath::withoutPart(
                       m_images[i].labelFile.isEmpty() || folder == own ? folder : DatasetPath::belowShared(folder, own))))) {
                continue;
            }
            if (folder == own)
                beside = type;
            // Of images with only the name in common, those in less related
            // folders are other images: frame 1 of another video.
            if (!match.exact) {
                // But next to the label's own folder, and of another type than the image in it, is
                // the same image once more: 7.jpg with 7.txt, and the 16 bits of it in raw/7.png.
                const bool again = !beside.isEmpty() && type != beside && !own.isEmpty()
                                   && DatasetPath::folderOf(folder) == above && !labelled.contains(folder);
                if (kinship >= 0 && match.kinship < kinship && !again)
                    continue;
                if (!again)
                    kinship = match.kinship;
            }
            if (!versions.contains(version)) {
                versions.insert(version);
                ++coverage[version];
            }
            kept.append(match);
        }
        matches[i] = kept;
        if (!kept.isEmpty() && kept.first().exact) {
            namedVersions.insert(versionOf(kept.first().path, m_images[i].labelFile));
        }
        several += versions.size() > 1 ? 1 : 0;
    }

    // Folders that hold about as many of the images as the fullest one are
    // versions of it. A few images that happen to share a name are not.
    // Neither are folders the labels name themselves: those hold different images.
    QStringList versions;
    if (several * 10 >= n && several > 0 && namedVersions.size() < 2) {
        int most = 0;
        for (int covered : std::as_const(coverage))
            most = std::max(most, covered);
        for (auto it = coverage.constBegin(); it != coverage.constEnd(); ++it) {
            if (it.value() * 2 >= most)
                versions.append(it.key());
        }
        versions.sort(Qt::CaseInsensitive);
    }
    QStringList folderNames;
    for (const QString &version : std::as_const(versions))
        folderNames.append(version.section(QLatin1Char('/'), -1));
    if (versions.size() < 2 || (versions.size() > 2 && DatasetPath::looksLikeSequences(folderNames)))
        versions.clear();

    // Which one the labels were made on: the one they name, else one of the size
    // and kind they state.
    QString chosen;
    if (!versions.isEmpty()) {
        QHash<QString, int> points;
        for (int k = 0; k < std::min(n, 25); ++k) {
            const int i = int(qint64(k) * n / std::min(n, 25));
            for (const FolderScan::Match &match : std::as_const(matches[i])) {
                const QString version = versionOf(match.path, m_images[i].labelFile);
                // With nothing else to go by, the image that lies with its label.
                int score = match.exact ? 100 : version == kBeside ? 5 : 0;
                const Image &image = m_images[i];
                if (!image.declaredSize.isEmpty() || image.channels > 0) {
                    QImageReader reader(m_scan->absolute(match.path));
                    if (!image.declaredSize.isEmpty() && reader.size() == image.declaredSize)
                        score += 10;
                    const QImage::Format format = reader.imageFormat();
                    const bool grey = format == QImage::Format_Grayscale8
                                      || format == QImage::Format_Grayscale16;
                    if (image.channels > 0 && format != QImage::Format_Invalid
                        && grey == (image.channels == 1)) {
                        score += 1;
                    }
                }
                points[version] += score;
            }
        }
        for (const QString &version : std::as_const(versions)) {
            if (chosen.isNull() || points.value(version) > points.value(chosen))
                chosen = version;
        }
        if (versions.contains(m_options.imageVersion))
            chosen = m_options.imageVersion;
        m_out->versions = versions;
        m_out->version = chosen;
    }

    m_paths.resize(n);
    for (int i = 0; i < n; ++i) {
        for (const FolderScan::Match &match : std::as_const(matches[i])) {
            if (versions.isEmpty() || versionOf(match.path, m_images[i].labelFile) == chosen) {
                m_paths[i] = match.path;
                break;
            }
        }
    }
}

bool DatasetAssembler::checkSizes()
{
    const int n = count();
    // Labels in 0-1, or without a size, need the image's own. A size that is
    // stated is checked too, as images are sometimes resized after labelling;
    // on a large set a sample tells, since such a set is resized as a whole.
    QVector<int> needed;
    QVector<int> stated;
    for (int i = 0; i < n; ++i) {
        if (m_paths.at(i).isEmpty())
            continue;
        const bool known = !m_images[i].normalised && !m_images[i].declaredSize.isEmpty();
        (known ? stated : needed).append(i);
    }
    QVector<QSize> actual(n);
    const auto readSizes = [&](const QVector<int> &images) {
        if (RemoteDisk::isRemote(m_scan->root())) {
            QStringList paths;
            for (int i : images)
                paths << m_scan->absolute(m_paths.at(i));
            if (!RemoteDisk::learnSizes(paths, m_options.progress))
                return false;
        }
        return parallelFor(int(images.size()),
                           [&](int k) { actual[images.at(k)] = sizeOf(images.at(k)); },
                           m_options.progress);
    };
    actual.detach();   // so the threads below each write into the one copy

    constexpr int kSample = 200;
    QVector<int> sample;
    for (int k = 0; k < std::min<int>(kSample, stated.size()); ++k)
        sample.append(stated.at(int(qint64(k) * stated.size() / std::min<int>(kSample, stated.size()))));
    if (!readSizes(sample + needed))
        return false;
    const bool trusted = std::all_of(sample.begin(), sample.end(), [&](int i) {
        return actual.at(i) == m_images[i].declaredSize;
    });
    if (!trusted) {
        QVector<int> rest;
        for (int i : std::as_const(stated)) {
            if (!actual.at(i).isValid())
                rest.append(i);
        }
        if (!readSizes(rest))
            return false;
    }

    int resized = 0;
    int rotated = 0;
    int mismatched = 0;
    int unreadable = 0;
    for (int i = 0; i < n; ++i) {
        if (m_paths.at(i).isEmpty())
            continue;
        Image &image = m_images[i];
        const QSize size = actual.at(i);
        if (!size.isValid() || size.isEmpty()) {
            if (image.normalised || image.declaredSize.isEmpty()) {
                ++unreadable;
                m_paths[i].clear();
            } else {
                image.content.setImageSize(image.declaredSize);
            }
            continue;
        }
        image.content.setImageSize(size);
        if (image.normalised) {
            scaleShapes(&image.content, size.width(), size.height());
        } else if (!image.declaredSize.isEmpty() && image.declaredSize != size) {
            const double sx = double(size.width()) / image.declaredSize.width();
            const double sy = double(size.height()) / image.declaredSize.height();
            if (std::abs(sx - sy) <= 0.01 * std::max(sx, sy)) {
                scaleShapes(&image.content, sx, sy);
                ++resized;
            } else if (image.declaredSize.transposed() == size) {
                ++rotated;
            } else {
                ++mismatched;
            }
        }
    }
    if (resized > 0) {
        m_report->warn(QStringLiteral("%1 image(s) are a different size than the labels say; their "
                                      "annotations were scaled to the actual image.").arg(resized));
    }
    if (rotated > 0) {
        m_report->warn(QStringLiteral("%1 image(s) are rotated 90 degrees relative to the size in "
                                      "the labels (often an EXIF orientation tag). Their "
                                      "annotations were imported unchanged and may be misplaced.")
                           .arg(rotated));
    }
    if (mismatched > 0) {
        m_report->warn(QStringLiteral("%1 image(s) differ in size and shape from what the labels "
                                      "say; their annotations may be misplaced.").arg(mismatched));
    }
    if (unreadable > 0)
        m_report->warn(QStringLiteral("%1 image(s) could not be read.").arg(unreadable));
    return true;
}

bool DatasetAssembler::finish(bool mayStayUnmatched)
{
    if (m_images.empty()) {
        if (m_report->error.isEmpty())
            m_report->fail(QStringLiteral("The label files name no images."));
        return false;
    }
    chooseVersions();
    const bool anyFound = std::any_of(m_paths.begin(), m_paths.end(),
                                      [](const QString &path) { return !path.isEmpty(); });
    if (!anyFound) {
        if (!mayStayUnmatched) {
            m_report->fail(QStringLiteral("None of the %1 images the labels name were found in %2.")
                               .arg(count()).arg(QDir::toNativeSeparators(m_scan->root())));
            return false;
        }
        m_report->warn(QStringLiteral("Could not find the dataset's image files; annotations will "
                                      "be matched by file name against the source you already have "
                                      "open."));
        // By name alone, two images called the same in different folders cannot
        // be told apart: the first keeps the name.
        QHash<QString, QString> fullNames;
        int clashes = 0;
        for (int i = 0; i < count(); ++i) {
            const QString full = QDir::cleanPath(m_images[i].name).toLower();
            const QString base = full.section(QLatin1Char('/'), -1);
            const auto known = fullNames.constFind(base);
            if (known != fullNames.constEnd() && known.value() != full) {
                ++clashes;
                continue;
            }
            fullNames.insert(base, full);
            m_paths[i] = m_images[i].name.section(QLatin1Char('/'), -1);
            m_images[i].content.setImageSize(m_images[i].declaredSize);
        }
        if (clashes > 0) {
            m_report->warn(QStringLiteral("%1 image(s) share a file name with another image in a "
                                          "different folder and were skipped.").arg(clashes));
        }
    } else if (!checkSizes()) {
        m_report->fail(QStringLiteral("Cancelled."));
        return false;
    }

    // One folder that holds every image, and the images relative to it.
    QStringList used;
    for (const QString &path : std::as_const(m_paths)) {
        if (!path.isEmpty())
            used.append(path);
    }
    const QString common = DatasetPath::commonFolder(used);
    if (anyFound)
        m_out->imageDirectory = m_scan->absolute(common);
    const int prefix = common.isEmpty() ? 0 : int(common.size()) + 1;

    QSet<QString> listed;
    QHash<QString, DatasetPart> parts;
    QSet<int> partsSeen;
    for (int i = 0; i < count(); ++i) {
        const QString &path = m_paths.at(i);
        Image &image = m_images[i];
        if (path.isEmpty()) {
            ++m_out->missingImages;
            m_report->skipped += int(image.content.shapes().size());
            continue;
        }
        const QString key = path.mid(prefix);
        if (!listed.contains(key)) {
            listed.insert(key);
            m_out->imageFileNames.append(key);
        }

        std::optional<DatasetPart> part = image.part;
        if (!part && m_stated)
            part = m_stated(path);
        if (!part)
            part = DatasetPath::partOf(image.labelFile);
        if (!part)
            part = DatasetPath::partOf(DatasetPath::folderOf(path));
        if (part) {
            parts.insert(key, *part);
            partsSeen.insert(int(*part));
        }

        if (image.doubtful)
            m_out->doubtful.insert(key);
        if (image.content.hasContent() || image.content.boxesComplete()) {
            FrameAnnotations &frame = m_out->byFileName[key];
            if (!frame.hasContent()) {
                frame = image.content;
            } else {
                // The same image in two label files: both sets of labels.
                for (const AnnoShape &shape : image.content.shapes())
                    frame.addShape(shape);
                frame.setImageClasses(frame.imageClasses() + image.content.imageClasses());
                frame.setTexts(frame.texts() + image.content.texts());
            }
            m_out->emptyLabels.remove(key);
        } else if (image.saysNothing && !m_out->byFileName.contains(key)) {
            m_out->emptyLabels.insert(key, image.content.imageSize());
        }
        for (int track : std::as_const(image.tracksLeave))
            m_out->tracksLeave.append({key, track});
    }
    if (m_takeUnlabelled && anyFound) {
        QHash<QString, int> folders;   // with the labelled images in each
        for (const QString &path : std::as_const(used))
            ++folders[DatasetPath::folderOf(path)];
        // Listed afresh in the folders' order, so that neighbours stay neighbours.
        QStringList ordered;
        int unlabelled = 0;
        int leftOut = 0;
        for (auto it = m_scan->images().constBegin(); it != m_scan->images().constEnd(); ++it) {
            if (!folders.contains(it.key()))
                continue;
            // Labels for a few images of a large pool are a dataset of those few.
            if (!m_takeAllFrames && folders.value(it.key()) * 2 < it->size()) {
                for (const QString &name : it.value()) {
                    const QString key = DatasetPath::join(it.key(), name).mid(prefix);
                    if (listed.contains(key))
                        ordered.append(key);
                    else
                        ++leftOut;
                }
                continue;
            }
            const std::optional<DatasetPart> byFolder = DatasetPath::partOf(it.key());
            for (const QString &name : it.value()) {
                const QString key = DatasetPath::join(it.key(), name).mid(prefix);
                ordered.append(key);
                if (listed.contains(key))
                    continue;
                ++unlabelled;
                std::optional<DatasetPart> part = m_stated ? m_stated(DatasetPath::join(it.key(), name)) : std::nullopt;
                if (!part)
                    part = byFolder;
                if (part) {
                    parts.insert(key, *part);
                    partsSeen.insert(int(*part));
                }
            }
        }
        m_out->imageFileNames = ordered;
        if (unlabelled > 0)
            m_report->warn(QStringLiteral("%1 image(s) have no label file.").arg(unlabelled));
        if (leftOut > 0) {
            m_report->warn(QStringLiteral("%1 image(s) in the same folders have no labels and were left "
                                          "out, as most of the images there have none.").arg(leftOut));
        }
    }

    // One part alone is a folder name, not a division: someone who opens only
    // the val folder does not mean to train on nothing.
    if (partsSeen.size() > 1)
        m_out->parts = parts;

    for (const FrameAnnotations &frame : std::as_const(m_out->byFileName))
        m_report->shapes += int(frame.shapes().size());
    m_report->frames = int(m_out->byFileName.size());
    if (m_out->missingImages > 0 && !m_scan->isPartial()) {
        m_report->warn(QStringLiteral("%1 labelled image(s) are not in this folder and were left "
                                      "out.").arg(m_out->missingImages));
    }
    m_report->ok = true;
    return true;
}

namespace DatasetReading {

bool addOutline(FrameAnnotations *frame, const QVector<QPointF> &points, int labelId,
                int *boxesFromPolygons, const QVariantMap &attributes, double tolerance)
{
    if (points.size() < 3)
        return false;
    AnnoShape shape;
    if (const std::optional<QRectF> box = AnnoShape::rectFromCorners(points, tolerance)) {
        shape = AnnoShape::makeRect(*box, labelId);
        if (boxesFromPolygons)
            ++*boxesFromPolygons;
    } else {
        shape = AnnoShape::makePolygon(points, labelId);
    }
    if (!attributes.isEmpty())
        shape.setAttributes(attributes);
    frame->addShape(shape);
    return true;
}

std::optional<QVector<LabelFile>> readAll(const ImportOptions &options, const QStringList &folders,
                                          const QString &extension, IoReport *report)
{
    const FolderScan &scan = *options.scan;
    QVector<LabelFile> files;
    const QMap<QString, QStringList> names = scan.files(extension);
    for (const QString &folder : folders) {
        for (const QString &name : names.value(folder))
            files.append({folder, name, {}, false});
    }
    LabelFile *data = files.data();
    // On another computer: a thousand with one question. Where that is not known there, or
    // something went wrong, those that are not read yet are read one by one.
    if (RemoteDisk::isRemote(scan.root())) {
        constexpr int kTogether = 1000;
        QVector<QPair<int, int>> runs;    // first, how many: all of one folder
        for (int i = 0; i < files.size(); ++i) {
            if (runs.isEmpty() || runs.last().second == kTogether || files.at(i).folder != files.at(runs.last().first).folder)
                runs.append({i, 0});
            ++runs.last().second;
        }
        const auto fetch = [&](int run) {
            const auto [first, count] = runs.at(run);
            QStringList wanted;
            for (int i = first; i < first + count; ++i)
                wanted.append(data[i].name);
            QVector<std::optional<QByteArray>> texts;
            if (!RemoteDisk::readTogether(scan.absolute(data[first].folder), wanted, &texts))
                return false;
            for (int i = 0; i < count; ++i) {
                data[first + i].read = texts.at(i).has_value();
                data[first + i].text = texts.at(i).value_or(QByteArray());
            }
            return true;
        };
        const int all = int(files.size());
        if (!runs.isEmpty() && fetch(0)) {
            const bool went = parallelFor(int(runs.size()) - 1, [&](int i) { fetch(i + 1); }, [&](int done, int) { return options.keepGoing(std::min(all, (done + 1) * all / int(runs.size())), all); });
            if (!went) {
                report->fail(QStringLiteral("Cancelled."));
                return std::nullopt;
            }
        }
    }
    const bool finished = parallelFor(int(files.size()), [&scan, data](int i) {
        if (data[i].read)
            return;
        QFile file(scan.absolute(DatasetPath::join(data[i].folder, data[i].name)));
        if (file.open(QIODevice::ReadOnly)) {
            data[i].text = file.readAll();
            data[i].read = true;
        }
    }, options.progress);
    if (!finished) {
        report->fail(QStringLiteral("Cancelled."));
        return std::nullopt;
    }
    int unreadable = 0;
    for (const LabelFile &file : std::as_const(files))
        unreadable += file.read ? 0 : 1;
    if (unreadable > 0)
        report->warn(QStringLiteral("%1 label file(s) could not be read.").arg(unreadable));
    return files;
}

SingleFiles singleFiles(const ImportOptions &options, const FolderScan &scan)
{
    SingleFiles files;
    if (options.scan) {
        files.relative = options.source.files;
        for (const QString &file : options.source.files)
            files.absolute.append(scan.absolute(file));
    } else {
        files.relative = {QDir(scan.root()).relativeFilePath(options.path)};
        files.absolute = {options.path};
    }
    return files;
}

std::optional<ImportOptions> withDetectedSource(const ImportOptions &options,
                                                const IDatasetFormat &format, IoReport *report)
{
    if (options.scan)
        return options;
    ImportOptions reading = options;
    const QFileInfo info(options.path);
    const std::shared_ptr<FolderScan> scan =
        FolderScan::read(info.isDir() ? options.path : info.absolutePath(), options.progress);
    if (!scan) {
        report->fail(QStringLiteral("Cancelled."));
        return std::nullopt;
    }
    const QVector<DatasetSource> found = format.detect(*scan);
    if (found.isEmpty()) {
        report->fail(QStringLiteral("No %1 labels were found in %2.")
                         .arg(format.displayName(), QDir::toNativeSeparators(scan->root())));
        return std::nullopt;
    }
    reading.scan = scan;
    reading.source = found.first();
    return reading;
}

int imageClass(ImportedDataset *out, const QString &name)
{
    return out->imageClasses.schema.ensureClass(name.trimmed());
}

} // namespace DatasetReading
