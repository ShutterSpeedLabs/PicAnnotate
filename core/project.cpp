#include "fileio.h"
#include "project.h"
#include "annoshape.h"
#include "imagefoldersource.h"
#include "videoframesource.h"
#include "../remote/remotedisk.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMutex>
#include <QRegularExpression>
#include <QSet>
#include <QThread>

#include <algorithm>
#include <mutex>
#include <optional>

namespace {

// 4: folder frames are identified by file name (source.files), the source path
//    is also stored relative to the project file, empty frames with a review
//    status are kept, and annotations for missing images survive in
//    orphanFrames.
// 5: tags, fields and left-out marks of images, notes (saved searches), and the shapes and
//    marks that came with them.
//    Added since without a new number, as older programs ignore them: what waits for
//    missing images besides their shapes (source.missingFiles, orphanTracks,
//    splits.missing, media.missing by files) and labels.nextId.
constexpr int kProjectFormatVersion = 5;

QStringList toStringList(const QJsonArray &array)
{
    QStringList list;
    list.reserve(array.size());
    for (const QJsonValue &value : array)
        list.append(value.toString());
    return list;
}

bool samePath(const QString &a, const QString &b)
{
    return QDir::cleanPath(a).compare(QDir::cleanPath(b), Qt::CaseInsensitive) == 0;
}

// Where the source a project recorded is now. The relative path wins when it
// resolves: a project moved together with its images should follow them, even
// if the old absolute location still happens to exist.
QString resolveSourcePath(const QJsonObject &source, const QString &projectDir)
{
    const QString relative = source["relativePath"].toString();
    if (!relative.isEmpty()) {
        const QString candidate = QDir::cleanPath(QDir(projectDir).absoluteFilePath(relative));
        if (QFileInfo::exists(candidate))
            return candidate;
    }

    const QString absolute = source["path"].toString();
    // Written on another computer beside its images, it calls them as they are called there.
    if (!absolute.isEmpty() && RemoteDisk::isRemote(projectDir) && !RemoteDisk::isRemote(absolute)) {
        const QString there = RemoteDisk::pathFor(RemoteDisk::computerOf(projectDir), absolute);
        if (QFileInfo::exists(there))
            return there;
    }
    if (!absolute.isEmpty() && QFileInfo::exists(absolute))
        return absolute;
    return QString();
}

constexpr std::pair<DatasetPart, const char *> kSplitParts[] = {
    {DatasetPart::Train, "train"}, {DatasetPart::Val, "val"}, {DatasetPart::Test, "test"}};

// Frames of each part as [first, last] runs: a long video has far more frames
// than runs.
QJsonObject splitToJson(const DatasetSplit &split)
{
    QJsonObject obj;
    obj["seed"] = double(split.seed);
    obj["fractions"] = QJsonArray{split.val, split.test};
    for (const auto &[part, name] : kSplitParts) {
        QJsonArray runs;
        int first = -1;
        int last = -1;
        for (auto it = split.frames.constBegin(); it != split.frames.constEnd(); ++it) {
            if (it.value() != part)
                continue;
            if (first < 0 || it.key() != last + 1) {
                if (first >= 0)
                    runs.append(QJsonArray{first, last});
                first = it.key();
            }
            last = it.key();
        }
        if (first >= 0) {
            runs.append(QJsonArray{first, last});
            obj[QLatin1String(name)] = runs;
        }
    }
    QJsonObject missing;
    for (auto it = split.missing.constBegin(); it != split.missing.constEnd(); ++it) {
        for (const auto &[part, name] : kSplitParts) {
            if (part == it.value())
                missing[it.key()] = QLatin1String(name);
        }
    }
    if (!missing.isEmpty())
        obj["missing"] = missing;
    return obj;
}

// `mapFrame` turns an index of the saved file, below `savedCount`, into
// today's, or -1 when the image is gone. `files` are those of the saved file, and
// `frameOf` gives the number that a file has today; both only mean something in a folder.
template<typename MapFrame, typename FrameOf>
DatasetSplit splitFromJson(const QJsonObject &obj, int savedCount, const MapFrame &mapFrame,
                           const QStringList &files, const FrameOf &frameOf)
{
    DatasetSplit split;
    split.seed = quint32(obj["seed"].toDouble());
    split.val = obj["fractions"].toArray().at(0).toDouble();
    split.test = obj["fractions"].toArray().at(1).toDouble();
    for (const auto &[part, name] : kSplitParts) {
        for (const QJsonValue &run : obj[QLatin1String(name)].toArray()) {
            const int first = std::max(0, run.toArray().at(0).toInt(-1));
            const int last = std::min(savedCount - 1, run.toArray().at(1).toInt(-1));
            for (int saved = first; saved <= last; ++saved) {
                const int frame = mapFrame(saved);
                if (frame >= 0)
                    split.frames.insert(frame, part);
                else if (saved < files.size())
                    split.missing.insert(files.at(saved), part);
            }
        }
    }
    const QJsonObject missing = obj["missing"].toObject();
    for (auto it = missing.constBegin(); it != missing.constEnd(); ++it) {
        for (const auto &[part, name] : kSplitParts) {
            if (it.value().toString() != QLatin1String(name))
                continue;
            const int frame = frameOf(it.key());
            if (frame < 0)
                split.missing.insert(it.key(), part);
            else if (!split.frames.contains(frame))
                split.frames.insert(frame, part);
        }
    }
    return split;
}

} // namespace

bool Project::openFolder(const QString &path, QString *error)
{
    auto source = std::make_unique<ImageFolderSource>();
    if (!source->openFolder(path, error))
        return false;

    m_source = std::move(source);
    m_frames->setSource(m_source);
    m_sourceKind = SourceKind::Folder;
    m_sourcePath = path;
    m_currentIndex = 0;
    m_explicitFileList = false;
    m_listedFiles.clear();
    resetAnnotations();
    return true;
}

bool Project::openImage(const QString &filePath, QString *error)
{
    auto source = std::make_unique<ImageFolderSource>();
    if (!source->openSingleImage(filePath, error))
        return false;

    m_source = std::move(source);
    m_frames->setSource(m_source);
    m_sourceKind = SourceKind::Image;
    m_sourcePath = filePath;
    m_currentIndex = 0;
    m_explicitFileList = false;
    m_listedFiles.clear();
    resetAnnotations();
    return true;
}

bool Project::openImageList(const QString &folderPath, const QStringList &fileNames, QString *error)
{
    auto source = std::make_unique<ImageFolderSource>();
    if (!source->openFileList(folderPath, fileNames, error))
        return false;

    m_source = std::move(source);
    m_frames->setSource(m_source);
    m_sourceKind = SourceKind::Folder;
    m_sourcePath = folderPath;
    m_currentIndex = 0;
    m_explicitFileList = true;
    m_listedFiles.clear();
    resetAnnotations();
    return true;
}

bool Project::openVideo(const QString &path, QString *error)
{
    auto source = std::make_unique<VideoFrameSource>();
    if (!source->openVideo(path, error))
        return false;

    m_source = std::move(source);
    m_frames->setSource(m_source);
    m_sourceKind = SourceKind::Video;
    m_sourcePath = path;
    m_currentIndex = 0;
    m_explicitFileList = false;
    m_listedFiles.clear();
    resetAnnotations();
    return true;
}

ProjectLoadResult Project::openDataset(const QString &videoPath, const QString &annotationPath)
{
    ProjectLoadResult result;
    QFile file(annotationPath);
    if (!file.open(QIODevice::ReadOnly)) {
        result.error = "Could not read annotation file: " + annotationPath;
        return result;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    file.close();
    if (doc.isNull()) {
        result.error = "Invalid annotation file: " + parseError.errorString();
        return result;
    }

    // The next save writes into this very file. Labels of another type would open as none at all,
    // and be gone after it.
    const QJsonObject source = doc.object()["source"].toObject();
    if (!source.contains("type")) {
        result.error = QString("%1 is not a PicAnnotate project. To load labels of another type, such as COCO, "
                               "use File > Import Dataset.")
                           .arg(QFileInfo(annotationPath).fileName());
        return result;
    }
    if (source["type"].toString() != "video") {
        result.error = QString("%1 holds annotations of images, not of a video. Open it with File > Open Project.")
                           .arg(QFileInfo(annotationPath).fileName());
        return result;
    }
    return loadProject(annotationPath, videoPath);
}

void Project::resetAnnotations()
{
    m_media = MediaTexts();
    m_annotations.clear();
    m_tracks.clear();
    m_frameSizeCache.clear();
    m_orphanFrames = QJsonObject();
    m_orphanTracks = QJsonArray();
    m_datasetSplit = DatasetSplit();
    m_seriesRule = SeriesRule();
    m_notes = ProjectNotes();
    m_screens = ScreenBook();
}

QVector<AnnoShape> Project::resolvedShapes(int index) const
{
    QVector<AnnoShape> shapes = annotationsAt(index).shapes();

    for (int trackId : m_tracks.trackIds()) {
        const AnnoTrack *track = m_tracks.track(trackId);
        if (!track)
            continue;
        if (const std::optional<AnnoShape> shape = track->shapeAt(index))
            shapes.append(*shape);
    }
    return shapes;
}

QVector<AnnoShape> Project::plainShapes(int index) const
{
    QVector<AnnoShape> shapes = resolvedShapes(index);
    for (AnnoShape &shape : shapes) {
        if (shape.type() == ShapeType::Ellipse || shape.isCurved())
            shape = shape.plain();
    }
    return shapes;
}

QVector<ShapeTarget> Project::shapeTargets(int index) const
{
    QVector<ShapeTarget> targets;

    const int frameShapeCount = annotationsAt(index).shapes().size();
    targets.reserve(frameShapeCount + m_tracks.trackCount());

    for (int i = 0; i < frameShapeCount; ++i) {
        ShapeTarget target;
        target.kind = ShapeTarget::Kind::Frame;
        target.frameShapeIndex = i;
        targets.append(target);
    }

    // Must walk tracks in the same order as resolvedShapes() so indices line up.
    for (int trackId : m_tracks.trackIds()) {
        const AnnoTrack *track = m_tracks.track(trackId);
        if (!track || !track->isLiveAt(index))
            continue;

        ShapeTarget target;
        target.kind = ShapeTarget::Kind::Track;
        target.trackId = trackId;
        targets.append(target);
    }
    return targets;
}

ShapeTarget Project::shapeTargetAt(int index, int shapeIndex) const
{
    const QVector<ShapeTarget> targets = shapeTargets(index);
    if (shapeIndex < 0 || shapeIndex >= targets.size())
        return ShapeTarget();
    return targets.at(shapeIndex);
}

bool Project::hasSource() const
{
    return m_source != nullptr;
}

int Project::frameCount() const
{
    return m_source ? m_source->frameCount() : 0;
}

double Project::frameRate() const
{
    return m_source ? m_source->frameRate() : 0.0;
}

int Project::currentIndex() const
{
    return m_currentIndex;
}

QImage Project::currentFrame() const
{
    return frameAt(m_currentIndex);
}

QImage Project::frameAt(int index) const
{
    const std::shared_ptr<FrameSource> source = m_source;
    if (!source || index < 0 || index >= source->frameCount())
        return QImage();
    for (;;) {
        // Asked first: what has been read between the two would otherwise count as missing.
        const bool ready = source->isReady(index);
        const QImage image = m_frames->frame(index);
        if (ready || !image.isNull())
            return image;
        QThread::msleep(5);
    }
}

bool Project::isFrameReady(int index) const
{
    return !m_source || m_source->isReady(index) || m_frames->contains(index);
}

bool Project::takeExactFrameCount()
{
    if (!m_source || !m_source->takeExactCount())
        return false;
    m_currentIndex = std::min(m_currentIndex, m_source->frameCount() - 1);
    return true;
}

void Project::prefetchAround(int index)
{
    if (!m_source)
        return;
    QVector<int> wanted{index + 1, index + 2};
    if (m_sourceKind != SourceKind::Video)
        wanted.append(index - 1);
    m_frames->prefetch(wanted);
}

QString Project::currentLabel() const
{
    return frameLabel(m_currentIndex);
}

QString Project::frameLabel(int index) const
{
    if (!m_source || index < 0 || index >= m_source->frameCount())
        return QString();
    return m_source->frameLabel(index);
}

QString Project::framePath(int index) const
{
    if (!m_source || index < 0 || index >= m_source->frameCount())
        return QString();
    return m_source->framePath(index);
}

QStringList Project::fileNames() const
{
    QStringList names;
    if (!m_source)
        return names;

    const int count = m_source->frameCount();
    names.reserve(count);
    for (int i = 0; i < count; ++i)
        names << m_source->frameLabel(i);
    return names;
}

QSize Project::frameSize(int index) const
{
    // A size stored with the annotations wins: it is what the shapes were
    // actually drawn against, even if the source file has since been replaced.
    const auto stored = m_annotations.constFind(index);
    if (stored != m_annotations.constEnd() && stored.value().hasImageSize())
        return stored.value().imageSize();

    // A check may ask on its own thread while the window paints.
    static QMutex mutex;
    {
        const QMutexLocker lock(&mutex);
        const auto cached = m_frameSizeCache.constFind(index);
        if (cached != m_frameSizeCache.constEnd())
            return cached.value();
    }

    if (!m_source || index < 0 || index >= m_source->frameCount())
        return QSize();

    const QSize size = m_source->frameSize(index);
    if (size.isValid() && !size.isEmpty()) {
        const QMutexLocker lock(&mutex);
        m_frameSizeCache.insert(index, size);
    }
    return size;
}

void Project::stampImageSize(int index)
{
    FrameAnnotations &frame = m_annotations[index];
    if (frame.hasImageSize())
        return;

    const QSize size = frameSize(index);
    if (size.isValid() && !size.isEmpty())
        frame.setImageSize(size);
}

bool Project::next()
{
    if (!m_source || m_currentIndex + 1 >= m_source->frameCount())
        return false;
    ++m_currentIndex;
    return true;
}

bool Project::previous()
{
    if (!m_source || m_currentIndex <= 0)
        return false;
    --m_currentIndex;
    return true;
}

bool Project::goToFrame(int index)
{
    if (!m_source || index < 0 || index >= m_source->frameCount())
        return false;
    m_currentIndex = index;
    return true;
}

FrameAnnotations &Project::currentAnnotations()
{
    return annotationsAt(m_currentIndex);
}

const FrameAnnotations &Project::currentAnnotations() const
{
    return annotationsAt(m_currentIndex);
}

FrameAnnotations &Project::annotationsAt(int index)
{
    // Handing out a mutable frame is the moment a shape is about to be added,
    // so record the frame size now while the source is still open.
    stampImageSize(index);
    return m_annotations[index];
}

const FrameAnnotations &Project::annotationsAt(int index) const
{
    static const FrameAnnotations empty;
    const auto it = m_annotations.constFind(index);
    return it == m_annotations.constEnd() ? empty : it.value();
}

void Project::setAnnotations(int index, const FrameAnnotations &annotations)
{
    // A reviewed frame with no shapes is information ("nothing here"), so only a
    // frame that is empty, unreviewed and unsized is dropped.
    if (!annotations.isWorthKeeping() && !annotations.hasImageSize()) {
        m_annotations.remove(index);
        return;
    }

    m_annotations[index] = annotations;
    stampImageSize(index);
}

QList<int> Project::annotatedFrameIndices() const
{
    QSet<int> indices;
    for (auto it = m_annotations.constBegin(); it != m_annotations.constEnd(); ++it) {
        if (it.value().hasContent())
            indices.insert(it.key());
    }
    for (int frame : m_tracks.coveredFrames())
        indices.insert(frame);

    QList<int> sorted = indices.values();
    std::sort(sorted.begin(), sorted.end());
    return sorted;
}

void ProjectAnnotationState::relink(const QHash<QString, QString> &names, int first)
{
    // Looked for first: changing the map would copy all of it, and links are few.
    QList<int> linked;
    for (auto it = std::as_const(frames).lowerBound(first); it != frames.constEnd(); ++it) {
        if (!it->links().isEmpty())
            linked.append(it.key());
    }
    for (int frame : std::as_const(linked))
        frames[frame].relink(names);
}

ProjectAnnotationState Project::annotationState() const
{
    ProjectAnnotationState state;
    state.frames = m_annotations;
    state.tracks = m_tracks;
    state.schema = m_labelSchema;
    state.imageClasses = m_imageClasses;
    state.wordings = m_wordings;
    state.media = m_media;
    state.orphanFrames = m_orphanFrames;
    state.orphanTracks = m_orphanTracks;
    return state;
}

void Project::restoreAnnotationState(const ProjectAnnotationState &state)
{
    m_annotations = state.frames;
    m_tracks = state.tracks;
    // A state from earlier does not know which numbers classes got since then.
    const LabelSchema schema = m_labelSchema;
    const LabelSchema imageSchema = m_imageClasses.schema;
    m_labelSchema = state.schema;
    m_labelSchema.keepNumbersOf(schema);
    m_imageClasses = state.imageClasses;
    m_imageClasses.schema.keepNumbersOf(imageSchema);
    m_wordings = state.wordings;
    m_media = state.media;
    m_orphanFrames = state.orphanFrames;
    m_orphanTracks = state.orphanTracks;
}

QList<int> Project::framesWithStatus(ReviewStatus status) const
{
    QList<int> frames;
    for (auto it = m_annotations.constBegin(); it != m_annotations.constEnd(); ++it) {
        if (it.value().status() == status)
            frames.append(it.key());
    }
    return frames;   // QMap iterates in key order
}

QList<int> Project::framesWithBoxesComplete() const
{
    QList<int> frames;
    for (auto it = m_annotations.constBegin(); it != m_annotations.constEnd(); ++it) {
        if (it.value().boxesComplete())
            frames.append(it.key());
    }
    return frames;
}

int Project::totalShapeCount() const
{
    int count = 0;
    for (auto it = m_annotations.constBegin(); it != m_annotations.constEnd(); ++it)
        count += it.value().shapes().size();

    // Counts what a frame would actually show, interpolated frames included.
    return count + m_tracks.liveShapeCount();
}

bool Project::hasLabels() const
{
    return totalShapeCount() > 0 || !m_media.conversations.isEmpty() || !m_media.events.isEmpty()
           || !annotatedFrameIndices().isEmpty();
}

bool Project::hasAnnotations(int index) const
{
    const auto it = m_annotations.constFind(index);
    if (it != m_annotations.constEnd() && it.value().hasContent())
        return true;
    return !m_tracks.tracksOnFrame(index).isEmpty();
}

void Project::clearAnnotations(int index)
{
    m_annotations.remove(index);
}

void Project::clearAllAnnotations()
{
    m_annotations.clear();
    m_tracks.clear();
    m_orphanFrames = QJsonObject();
    m_orphanTracks = QJsonArray();
}

int Project::nextTrackId() const
{
    int maxId = m_tracks.nextTrackId() - 1;
    for (auto it = m_annotations.constBegin(); it != m_annotations.constEnd(); ++it) {
        for (const AnnoShape &shape : it.value().shapes()) {
            if (shape.trackId() > maxId)
                maxId = shape.trackId();
            // One whose object is in pieces on every frame has no track of its own here.
            maxId = std::max(maxId, shape.attributes().value(QLatin1String(ShapeAttribute::kTrackOfPieces), -1).toInt());
        }
    }
    return maxId + 1;
}

void Project::migrateFrameShapesToTracks()
{
    // Collect the tracked shapes frame by frame, then rebuild them as tracks.
    QMap<int, QMap<int, AnnoShape>> byTrack;   // trackId -> frame -> shape

    for (auto it = m_annotations.begin(); it != m_annotations.end(); ++it) {
        const QVector<AnnoShape> shapes = it.value().shapes();

        FrameAnnotations rebuilt;
        rebuilt.setImageSize(it.value().imageSize());
        rebuilt.setStatus(it.value().status());
        rebuilt.setBoxesComplete(it.value().boxesComplete());
        rebuilt.setReviewNote(it.value().reviewNote());

        for (const AnnoShape &shape : shapes) {
            if (shape.trackId() < 0) {
                rebuilt.addShape(shape);
                continue;
            }
            byTrack[shape.trackId()].insert(it.key(), shape);
        }
        it.value() = rebuilt;
    }

    for (auto trackIt = byTrack.constBegin(); trackIt != byTrack.constEnd(); ++trackIt) {
        const QMap<int, AnnoShape> &frames = trackIt.value();
        if (frames.isEmpty())
            continue;

        const AnnoShape &first = frames.first();
        AnnoTrack track(trackIt.key(), first.labelId(), first.type());
        int before = -1;
        for (auto frameIt = frames.constBegin(); frameIt != frames.constEnd(); ++frameIt) {
            // Every frame it was on had its shape, so it was away in between.
            if (before >= 0 && frameIt.key() > before + 1)
                track.setKeyframe(before + 1, frames.value(before), true);
            track.setKeyframe(frameIt.key(), frameIt.value());
            before = frameIt.key();
        }

        m_tracks.insertTrack(track);
    }

    // Drop frames left holding nothing but a recorded image size. A review
    // status or text is information, so those frames stay.
    const QList<int> frames = m_annotations.keys();
    for (int frame : frames) {
        const FrameAnnotations &annotations = m_annotations.value(frame);
        if (!annotations.isWorthKeeping())
            m_annotations.remove(frame);
    }
}

QString Project::sourceDirectory() const
{
    if (m_sourcePath.isEmpty())
        return QString();
    if (m_sourceKind == SourceKind::Folder)
        return m_sourcePath;
    return QFileInfo(m_sourcePath).absolutePath();
}

int Project::currentFormatVersion()
{
    return kProjectFormatVersion;
}

int Project::formatVersionOf(const QString &filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return 0;

    // QJsonDocument writes keys in sorted order, so "version" is the last key of
    // a PicAnnotate project: the tail of the file is enough, and reading only it
    // keeps a save of a large project from parsing the old copy in full.
    constexpr qint64 kTail = 512;
    if (file.size() > kTail)
        file.seek(file.size() - kTail);
    const QString tail = QString::fromUtf8(file.read(kTail));
    static const QRegularExpression versionPattern(QStringLiteral("\"version\"\\s*:\\s*(\\d+)"));
    const QRegularExpressionMatch match = versionPattern.match(tail);
    if (match.hasMatch())
        return match.captured(1).toInt();

    file.seek(0);
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    return doc.isObject() ? doc.object()["version"].toInt(1) : 0;
}

// Opening a project asks first whether it is one, then where its images are, and then reads it.
// A file of a gigabyte is not read three times for that: what was read last stays until it is
// opened, as long as the file is the same.
namespace {

struct ReadFile
{
    QString path;
    QDateTime changed;
    qint64 size = -1;
    QJsonObject root;
};
std::mutex s_readMutex;
ReadFile s_read;

// Nothing when it cannot be read, and then why.
std::optional<QJsonObject> readRoot(const QString &filePath, bool keep, QString *error = nullptr)
{
    const QFileInfo info(filePath);
    const QDateTime changed = info.lastModified();
    const qint64 size = info.size();
    {
        std::lock_guard<std::mutex> lock(s_readMutex);
        if (s_read.path == filePath && s_read.size == size && s_read.changed == changed && changed.isValid()) {
            const QJsonObject root = s_read.root;
            if (!keep)
                s_read = ReadFile();
            return root;
        }
    }
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = "Could not read file: " + filePath;
        return std::nullopt;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (doc.isNull() || !doc.isObject()) {
        if (error)
            *error = "Invalid project file: " + parseError.errorString();
        return std::nullopt;
    }
    const QJsonObject root = doc.object();
    // Only for a moment, and only where it takes time.
    if (keep && size > (1 << 20)) {
        std::lock_guard<std::mutex> lock(s_readMutex);
        s_read = {filePath, changed, size, root};
    }
    return root;
}

} // namespace

bool Project::isProjectFile(const QString &filePath)
{
    const std::optional<QJsonObject> read = readRoot(filePath, true);
    if (!read)
        return false;
    const QJsonObject &root = *read;
    return root["source"].isObject() && root["source"].toObject().contains("type")
           && root.contains("frames");
}

bool Project::save(const QString &filePath, QString *error) const
{
    return writeSnapshot(snapshot(filePath), filePath, error);
}

ProjectSnapshot Project::snapshot(const QString &filePath) const
{
    ProjectSnapshot snap;

    QString sourceTypeName = "image";
    if (m_sourceKind == SourceKind::Folder)
        sourceTypeName = "folder";
    else if (m_sourceKind == SourceKind::Video)
        sourceTypeName = "video";

    QJsonObject source;
    source["type"] = sourceTypeName;
    // A project that lies on another computer with its images can be opened there as well.
    source["path"] = RemoteDisk::sameComputer(filePath, m_sourcePath) ? RemoteDisk::nativeOf(m_sourcePath) : m_sourcePath;

    // Relative to the project file, so a project copied or moved together with
    // its images still finds them. relativeFilePath() returns an absolute path
    // across drives, which is no better than "path", so it is left out then.
    const QString projectDir = QFileInfo(filePath).absolutePath();
    const bool together = RemoteDisk::computerOf(filePath) == RemoteDisk::computerOf(m_sourcePath);
    const QString relative = together ? QDir(projectDir).relativeFilePath(m_sourcePath) : QString();
    if (!relative.isEmpty() && QDir::isRelativePath(relative))
        source["relativePath"] = relative;

    if (m_sourceKind == SourceKind::Video && m_source) {
        const QSize size = m_source->frameSize(0);
        if (size.isValid() && !size.isEmpty()) {
            source["frameWidth"] = size.width();
            source["frameHeight"] = size.height();
        }
        source["frameRate"] = m_source->frameRate();
        // As the file says it, which is what opening it again compares with.
        source["frameCount"] = m_source->statedFrameCount();
    } else if (m_source) {
        // The file behind every frame index used below. This is what lets a load
        // put annotations back on the right image after the folder has changed.
        QJsonArray files;
        const int count = m_source->frameCount();
        for (int i = 0; i < count; ++i)
            files.append(m_source->frameLabel(i));
        source["files"] = files;
        if (m_explicitFileList)
            source["explicitFileList"] = true;
        // Beside them the files of the list that are not there now, with their places in it.
        if (!m_listedFiles.isEmpty()) {
            QSet<QString> present;
            for (int i = 0; i < count; ++i)
                present.insert(m_source->frameLabel(i));
            QJsonArray missing;
            for (qsizetype i = 0; i < m_listedFiles.size(); ++i) {
                if (!present.contains(m_listedFiles.at(i)))
                    missing.append(QJsonArray{i, m_listedFiles.at(i)});
            }
            if (!missing.isEmpty())
                source["missingFiles"] = missing;
        }
    }
    snap.source = source;
    snap.schema = m_labelSchema;
    snap.imageClasses = m_imageClasses;
    snap.wordings = m_wordings;
    snap.media = m_media;
    snap.tracks = m_tracks;
    snap.frames = m_annotations;
    snap.orphanFrames = m_orphanFrames;
    for (const QJsonValue &track : m_orphanTracks) {
        if (track["whole"].toBool() || m_tracks.track(track["id"].toInt(-1)))
            snap.orphanTracks.append(track);
    }
    snap.split = m_datasetSplit;
    snap.series = m_seriesRule;
    snap.prints = m_prints;
    if (m_sourceKind == SourceKind::Folder && !RemoteDisk::isRemote(m_sourcePath) && !m_imagesAreTemporary) {
        std::lock_guard<std::mutex> lock(m_prints->mutex);
        for (auto it = m_annotations.cbegin(); it != m_annotations.cend(); ++it) {
            const QString name = frameLabel(it.key());
            if (it.value().isWorthKeeping() && !name.isEmpty() && !m_prints->known.contains(name))
                snap.toPrint.insert(name, framePath(it.key()));
        }
    }
    snap.notes = m_notes;
    snap.screens = m_screens;
    return snap;
}

bool Project::writeSnapshot(const ProjectSnapshot &snap, const QString &filePath, QString *error)
{
    QJsonObject root;
    root["version"] = kProjectFormatVersion;
    root["source"] = snap.source;
    root["labels"] = snap.schema.toJsonObject();
    if (!snap.imageClasses.isEmpty()) {
        QJsonObject imageClasses = snap.imageClasses.schema.toJsonObject();
        imageClasses["onlyOne"] = snap.imageClasses.onlyOne;
        if (!snap.imageClasses.fields.isEmpty()) {
            QJsonArray fields;
            for (const ClassField &field : snap.imageClasses.fields)
                fields.append(field.toJson());
            imageClasses["fields"] = fields;
        }
        root["imageClasses"] = imageClasses;
    }
    if (!snap.wordings.isEmpty())
        root["questionWordings"] = snap.wordings.toJson();
    if (!snap.media.isEmpty())
        root["media"] = snap.media.toJson();
    root["tracks"] = snap.tracks.toJson();

    QJsonObject frames;
    for (auto it = snap.frames.constBegin(); it != snap.frames.constEnd(); ++it) {
        // Merely visiting a frame records its size, which is not worth saving on
        // its own. A review mark is, even with no shapes: it is what says an
        // empty frame was looked at and really has nothing in it.
        if (!it.value().isWorthKeeping())
            continue;
        frames[QString::number(it.key())] = it.value().toJson();
    }
    root["frames"] = frames;
    if (!snap.orphanFrames.isEmpty())
        root["orphanFrames"] = snap.orphanFrames;
    if (!snap.orphanTracks.isEmpty())
        root["orphanTracks"] = snap.orphanTracks;
    if (!snap.split.isEmpty() || !snap.split.missing.isEmpty())
        root["splits"] = splitToJson(snap.split);
    if (snap.series != SeriesRule())
        root["recordings"] = snap.series.toJson();
    if (!snap.notes.isEmpty())
        root["notes"] = snap.notes.toJson();
    if (!snap.screens.isEmpty())
        root["screens"] = snap.screens.toJson();
    if (!snap.predictions.isEmpty())
        root["predictions"] = snap.predictions.toJson();
    if (snap.prints) {
        // Not all at once in a large project: nobody waits minutes for a save. The next one goes on.
        QElapsedTimer clock;
        clock.start();
        QHash<QString, QString> found;
        for (auto it = snap.toPrint.cbegin(); it != snap.toPrint.cend() && clock.elapsed() < 1500; ++it) {
            if (const QString print = FileIO::fingerprint(it.value()); !print.isEmpty())
                found.insert(it.key(), print);
        }
        std::lock_guard<std::mutex> lock(snap.prints->mutex);
        snap.prints->known.insert(found);
        QJsonObject prints;
        for (auto it = snap.prints->known.cbegin(); it != snap.prints->known.cend(); ++it)
            prints.insert(it.key(), it.value());
        if (!prints.isEmpty())
            root["fingerprints"] = prints;
    }

    // Projects from an older format are rewritten in the new one on first save;
    // keep the original once, so going back to an older build stays possible.
    if (QFileInfo::exists(filePath)) {
        const int oldVersion = formatVersionOf(filePath);
        if (oldVersion > 0 && oldVersion < kProjectFormatVersion) {
            const QString backup = filePath + QStringLiteral(".v%1.bak").arg(oldVersion);
            if (!QFileInfo::exists(backup))
                FileIO::copyFile(filePath, backup);
        }
    }

    // QSaveFile rather than QFile: a short write or a full disk must not leave a
    // truncated project behind, and it must not be reported as a success.
    // Compact: indentation made large projects several times bigger and slower
    // to write and read, for a file people rarely open by hand.
    const QByteArray json = QJsonDocument(root).toJson(QJsonDocument::Compact);

    SaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = "Could not write file: " + filePath;
        return false;
    }

    if (file.write(json) != json.size()) {
        if (error)
            *error = "Could not write all of: " + filePath + " (" + file.errorString() + ")";
        file.cancelWriting();
        return false;
    }

    if (!file.commit()) {
        if (error)
            *error = "Could not finish writing: " + filePath + " (" + file.errorString() + ")";
        return false;
    }

    return true;
}

QString Project::sourceIn(const QString &filePath, bool *video)
{
    const std::optional<QJsonObject> read = readRoot(filePath, true);
    if (!read)
        return QString();
    const QJsonObject source = (*read)["source"].toObject();
    *video = source["type"].toString() == QLatin1String("video");
    const QString path = source["path"].toString();
    const QString computer = RemoteDisk::computerOf(filePath);
    return !computer.isEmpty() && !RemoteDisk::isRemote(path) ? RemoteDisk::pathFor(computer, path) : path;
}

bool Project::load(const QString &filePath, QString *error)
{
    const ProjectLoadResult result = loadProject(filePath);
    if (!result.ok && error)
        *error = result.error;
    return result.ok;
}

ProjectLoadResult Project::loadProject(const QString &filePath, const QString &sourceOverride)
{
    ProjectLoadResult result;

    const std::optional<QJsonObject> read = readRoot(filePath, false, &result.error);
    if (!read)
        return result;
    const QJsonObject &root = *read;
    result.formatVersion = root["version"].toInt(1);
    if (result.formatVersion > kProjectFormatVersion) {
        result.error = QString("Project was written by a newer version (format %1, this build reads %2).")
                           .arg(result.formatVersion)
                           .arg(kProjectFormatVersion);
        return result;
    }

    const QJsonObject source = root["source"].toObject();
    result.sourceType = source["type"].toString();
    result.recordedPath = source["path"].toString();

    if (result.sourceType != "folder" && result.sourceType != "image" && result.sourceType != "video") {
        result.error = "Unknown source type in project file";
        return result;
    }

    const QString sourcePath = sourceOverride.isEmpty()
                                   ? resolveSourcePath(source, QFileInfo(filePath).absolutePath())
                                   : sourceOverride;
    if (sourcePath.isEmpty() || !QFileInfo::exists(sourcePath)) {
        result.sourceMissing = true;
        result.error = QString("The %1 this project annotates was not found:\n%2")
                           .arg(result.sourceType, result.recordedPath);
        return result;
    }

    bool opened = false;
    if (result.sourceType == "folder") {
        if (source["explicitFileList"].toBool(false) && source.contains("files")) {
            // A dataset import chose these files and this order; keep both. Names
            // of images that were missing last time are offered again, in their
            // places, so that they come back with their annotations.
            QStringList files = toStringList(source["files"].toArray());
            for (const QJsonValue &one : source["missingFiles"].toArray())
                files.insert(qBound(qsizetype(0), qsizetype(one.toArray().at(0).toInteger()), files.size()), one.toArray().at(1).toString());
            // Older files only knew those with annotations.
            QSet<QString> known(files.begin(), files.end());
            const QJsonObject orphans = root["orphanFrames"].toObject();
            for (auto it = orphans.constBegin(); it != orphans.constEnd(); ++it) {
                if (!known.contains(it.key()))
                    files.append(it.key());
            }
            opened = openImageList(sourcePath, files, &result.error);
            m_listedFiles = files;
        } else {
            opened = openFolder(sourcePath, &result.error);
        }
    } else if (result.sourceType == "image") {
        opened = openImage(sourcePath, &result.error);
    } else {
        opened = openVideo(sourcePath, &result.error);
    }

    if (!opened)
        return result;

    if (!samePath(sourcePath, result.recordedPath) && !samePath(RemoteDisk::nativeOf(sourcePath), result.recordedPath) && !result.recordedPath.isEmpty())
        result.warnings << QString("The %1 was found at %2 (the project recorded %3).")
                               .arg(result.sourceType, sourcePath, result.recordedPath);

    if (result.sourceType == "video") {
        const int savedCount = source["frameCount"].toInt(0);
        if (savedCount > 0 && savedCount != frameCount())
            result.warnings << QString("The video now reports %1 frames, but the project was saved "
                                       "against %2. Check that it is the same file.")
                                   .arg(frameCount())
                                   .arg(savedCount);
    }

    applyAnnotationsFromJson(root, &result.warnings, &result.predictions);
    result.ok = true;
    return result;
}

void Project::applyAnnotationsFromJson(const QJsonObject &root, QStringList *warnings, ProjectPredictions *predictions)
{
    // Format 1 wrote the schema as a bare array of classes; format 2 wraps it in
    // an object so keypoint templates travel with it.
    const QJsonValue labelsValue = root["labels"];
    m_labelSchema = labelsValue.isArray() ? LabelSchema::fromJson(labelsValue.toArray())
                                          : LabelSchema::fromJsonObject(labelsValue.toObject());
    const QJsonObject imageClasses = root["imageClasses"].toObject();
    m_imageClasses.schema = LabelSchema::fromJsonObject(imageClasses);
    m_imageClasses.onlyOne = imageClasses["onlyOne"].toBool();
    m_imageClasses.fields.clear();
    for (const QJsonValue &v : imageClasses["fields"].toArray()) {
        const ClassField field = ClassField::fromJson(v.toObject());
        if (ClassField::isGoodName(field.name))
            m_imageClasses.fields.append(field);
    }
    m_wordings = QuestionWordings::fromJson(root["questionWordings"].toObject());

    resetAnnotations();

    const int version = root["version"].toInt(1);
    const QJsonObject source = root["source"].toObject();
    const int count = frameCount();

    // Image frames are identified by file, not by position: a folder that gained
    // or lost an image shifts every later index, and the annotations must follow
    // their files rather than their old positions. Video frames are positions.
    const bool byName = m_sourceKind == SourceKind::Folder || m_sourceKind == SourceKind::Image;
    bool legacyOrder = false;
    QStringList savedFiles;
    if (byName) {
        if (source.contains("files")) {
            savedFiles = toStringList(source["files"].toArray());
        } else if (m_sourceKind == SourceKind::Image) {
            savedFiles = {frameLabel(0)};
        } else {
            // Format 3 and earlier stored indices into the folder's name-sorted
            // listing. Reproducing that listing maps them exactly as those builds
            // would have, and from here on they are tracked by name.
            savedFiles = ImageFolderSource::legacyFolderOrder(m_sourcePath);
            legacyOrder = true;
        }
    }

    QHash<QString, int> indexByName;
    if (byName) {
        indexByName.reserve(count);
        for (int i = 0; i < count; ++i)
            indexByName.insert(frameLabel(i), i);
    }

    // Images that are not there under their names, but under others: known by what is in them. Only
    // looked for when labels would be without an image otherwise.
    {
        std::lock_guard<std::mutex> lock(m_prints->mutex);
        m_prints->known.clear();
        const QJsonObject prints = root["fingerprints"].toObject();
        for (auto it = prints.constBegin(); it != prints.constEnd(); ++it)
            m_prints->known.insert(it.key(), it.value().toString());
    }
    int renamed = 0;
    if (m_sourceKind == SourceKind::Folder && !RemoteDisk::isRemote(m_sourcePath)) {
        std::lock_guard<std::mutex> lock(m_prints->mutex);
        QHash<QString, QString> gone;       // what is in it -> its name then
        for (auto it = m_prints->known.cbegin(); it != m_prints->known.cend(); ++it) {
            if (!indexByName.contains(it.key()))
                gone.insert(it.value(), it.key());
        }
        // Of images that are all the same nobody knows which one a new name stands for.
        QHash<QString, int> alike;
        for (const QString &print : std::as_const(m_prints->known))
            ++alike[print];
        gone.removeIf([&alike](const auto &one) { return alike.value(one.key()) > 1; });
        const QSet<QString> then(savedFiles.cbegin(), savedFiles.cend());
        QHash<QString, int> back;           // the old name -> the image now
        QSet<QString> twice;
        for (int i = 0; i < count && !gone.isEmpty(); ++i) {
            if (then.contains(frameLabel(i)))
                continue;
            const QString print = FileIO::fingerprint(framePath(i));
            const QString before = gone.value(print);
            if (before.isEmpty())
                continue;
            if (back.contains(before))
                twice.insert(before);       // two that are the same: nobody knows which it was
            back.insert(before, i);
        }
        for (auto it = back.cbegin(); it != back.cend(); ++it) {
            if (twice.contains(it.key()))
                continue;
            indexByName.insert(it.key(), it.value());
            m_prints->known.insert(frameLabel(it.value()), m_prints->known.take(it.key()));
            ++renamed;
        }
    }
    if (renamed > 0 && warnings) {
        *warnings << QString("%1 image(s) have other names now. They were recognised by their content, and their labels are there. "
                             "Save the project to keep it so.").arg(renamed);
    }

    const auto mapFrame = [&](int savedIndex) -> int {
        if (!byName)
            return savedIndex;
        if (savedIndex < 0 || savedIndex >= savedFiles.size())
            return -1;
        return indexByName.value(savedFiles.at(savedIndex), -1);
    };
    const auto orphanKey = [&](int savedIndex) -> QString {
        if (byName && savedIndex >= 0 && savedIndex < savedFiles.size())
            return savedFiles.at(savedIndex);
        return QStringLiteral("#%1").arg(savedIndex);
    };

    const auto frameOf = [&](const QString &file) { return indexByName.value(file, -1); };

    const auto frameNow = [&](int saved) {
        const int frame = mapFrame(saved);
        return frame < count ? frame : -1;
    };
    m_media = byName ? MediaTexts::fromJson(root["media"].toObject(), frameNow, orphanKey, frameOf)
                     : MediaTexts::fromJson(root["media"].toObject(), frameNow);

    if (predictions) {
        *predictions = ProjectPredictions::fromJson(root["predictions"].toObject(), [&](int saved) {
            const int frame = mapFrame(saved);
            return frame < count ? frame : -1;
        });
    }

    int moved = 0;
    const QJsonObject frames = root["frames"].toObject();
    for (auto it = frames.constBegin(); it != frames.constEnd(); ++it) {
        bool ok = false;
        const int savedIndex = it.key().toInt(&ok);
        if (!ok)
            continue;

        const int frameIndex = mapFrame(savedIndex);
        if (frameIndex < 0) {
            m_orphanFrames.insert(orphanKey(savedIndex), it.value());
            continue;
        }
        if (frameIndex != savedIndex)
            ++moved;
        m_annotations[frameIndex] = FrameAnnotations::fromJson(it.value().toObject());
    }

    // Annotations left behind by an earlier load reattach when their image is
    // back; the rest stay parked so the next save does not lose them.
    QSet<QString> back;
    const QJsonObject orphans = root["orphanFrames"].toObject();
    for (auto it = orphans.constBegin(); it != orphans.constEnd(); ++it) {
        int frameIndex = -1;
        if (it.key().startsWith(QLatin1Char('#'))) {
            if (!byName) {
                bool ok = false;
                const int index = it.key().mid(1).toInt(&ok);
                if (ok && index >= 0 && index < count)
                    frameIndex = index;
            }
        } else if (byName) {
            frameIndex = indexByName.value(it.key(), -1);
        }

        if (frameIndex >= 0 && !m_annotations.contains(frameIndex)) {
            m_annotations[frameIndex] = FrameAnnotations::fromJson(it.value().toObject());
            back.insert(it.key());
        } else {
            m_orphanFrames.insert(it.key(), it.value());
        }
    }

    // Tracks: the keyframes on images that are not there wait by their files.
    struct Waiting
    {
        QJsonObject track;
        QJsonArray keyframes;
    };
    QMap<int, Waiting> waiting;
    QSet<QString> filesOfTracks;
    const auto wait = [&](const QJsonObject &track, QJsonObject keyframe, const QString &file) {
        Waiting &here = waiting[track["id"].toInt(-1)];
        if (here.keyframes.isEmpty())
            here.track = track;
        keyframe.remove(QLatin1String("frame"));
        keyframe["file"] = file;
        here.keyframes.append(keyframe);
        filesOfTracks.insert(file);
    };
    if (root.contains("tracks")) {
        QJsonArray tracks = root["tracks"].toArray();
        if (byName) {
            QJsonArray remapped;
            for (const QJsonValue &trackValue : tracks) {
                QJsonObject track = trackValue.toObject();
                const QJsonArray saved = track["keyframes"].toArray();
                QJsonArray keyframes;
                bool isHere = false;
                for (qsizetype k = 0; k < saved.size(); ++k) {
                    QJsonObject keyframe = saved.at(k).toObject();
                    const int savedIndex = keyframe["frame"].toInt(-1);
                    int frameIndex = mapFrame(savedIndex);
                    isHere = isHere || frameIndex >= 0;
                    if (frameIndex < 0) {
                        wait(track, keyframe, orphanKey(savedIndex));
                        if (!keyframe["outside"].toBool())
                            continue;
                        // It was away from there on. The next image says so instead, or
                        // boxes that nobody drew would fill the gap.
                        const int next = k + 1 < saved.size() ? saved.at(k + 1)["frame"].toInt(-1) : int(savedFiles.size());
                        for (int later = savedIndex + 1; later < next && frameIndex < 0; ++later)
                            frameIndex = mapFrame(later);
                        if (frameIndex < 0)
                            continue;
                    }
                    keyframe["frame"] = frameIndex;
                    keyframes.append(keyframe);
                }
                if (!isHere)
                    continue;
                track["keyframes"] = keyframes;
                remapped.append(track);
            }
            tracks = remapped;
        }
        m_tracks = TrackTimeline::fromJson(tracks);
    } else if (version < 3) {
        migrateFrameShapesToTracks();
    }

    if (byName) {
        for (const QJsonValue &value : root["orphanTracks"].toArray()) {
            const QJsonObject saved = value.toObject();
            const int id = saved["id"].toInt(-1);
            for (const QJsonValue &one : saved["keyframes"].toArray()) {
                const QString file = one["file"].toString();
                const int frameIndex = frameOf(file);
                if (frameIndex < 0) {
                    wait(saved, one.toObject(), file);
                    continue;
                }
                if (!m_tracks.track(id)) {
                    QJsonObject empty = saved;
                    empty.remove(QLatin1String("keyframes"));
                    m_tracks.insertTrack(AnnoTrack::fromJson(empty));
                }
                AnnoTrack *track = m_tracks.track(id);
                const TrackKeyframe keyframe = TrackKeyframe::fromJson(one.toObject());
                if (!track || track->type() != keyframe.shape.type() || track->hasKeyframeAt(frameIndex))
                    continue;
                track->setKeyframe(frameIndex, keyframe.shape, keyframe.outside, keyframe.occluded);
                back.insert(file);
            }
        }
        for (auto it = waiting.begin(); it != waiting.end(); ++it) {
            QJsonObject track = it->track;
            track["keyframes"] = it->keyframes;
            track["whole"] = !m_tracks.track(it.key());
            m_tracks.reserveId(it.key());
            m_orphanTracks.append(track);
        }
    } else {
        m_orphanTracks = root["orphanTracks"].toArray();
    }

    // No new track gets the number of an object in pieces.
    m_tracks.reserveId(nextTrackId() - 1);

    // Files from before "boxes complete" was recorded: a frame marked done whose
    // shapes are all on tracks was as complete as one with shapes of its own.
    const auto isLegacyDone = [](const QJsonValue &frame) {
        const QJsonObject obj = frame.toObject();
        return !obj.contains("boxesComplete") && obj["status"].toString() == QLatin1String("completed");
    };
    for (auto it = frames.constBegin(); it != frames.constEnd(); ++it) {
        if (!isLegacyDone(it.value()))
            continue;
        const auto stored = m_annotations.find(mapFrame(it.key().toInt()));
        if (stored != m_annotations.end() && !m_tracks.tracksOnFrame(stored.key()).isEmpty())
            stored->setBoxesComplete(true);
    }

    m_datasetSplit = splitFromJson(root["splits"].toObject(),
                                   byName ? int(savedFiles.size()) : count, mapFrame, savedFiles, frameOf);
    m_seriesRule = SeriesRule::fromJson(root["recordings"].toObject());
    m_notes = ProjectNotes::fromJson(root["notes"].toObject());
    m_screens = ScreenBook::fromJson(root["screens"].toObject());

    if (!warnings)
        return;

    if (legacyOrder && !frames.isEmpty()) {
        *warnings << QStringLiteral(
            "This project was saved by an older version that stored annotations by position. "
            "They were matched to the folder's images in name order, as before. If images were "
            "added, removed or renamed since then, check the results; from now on annotations "
            "are stored by file name.");
    }
    if (moved > 0 && !legacyOrder) {
        *warnings << QString("%1 annotated image(s) changed position because the folder changed; "
                             "their annotations moved with them.")
                         .arg(moved);
    }
    if (!back.isEmpty()) {
        *warnings << QString("Annotations for %1 image(s) that were missing earlier have been "
                             "reattached.")
                         .arg(back.size());
    }
    if (!byName) {
        if (!m_orphanFrames.isEmpty()) {
            *warnings << QString("%1 annotated image(s) are missing from the video. Their annotations "
                                 "are kept in the project file and reattach if the images return.")
                             .arg(m_orphanFrames.size());
        }
        return;
    }
    QSet<QString> labelled = filesOfTracks;
    for (auto it = m_orphanFrames.constBegin(); it != m_orphanFrames.constEnd(); ++it)
        labelled.insert(it.key());
    for (const QJsonValue &entry : m_media.missing) {
        for (const QJsonValue &file : entry["files"].toArray()) {
            if (frameOf(file.toString()) < 0)
                labelled.insert(file.toString());
        }
    }
    QSet<QString> missing = labelled;
    for (const QStringList &files : {savedFiles, m_listedFiles, QStringList(m_datasetSplit.missing.keys())}) {
        for (const QString &file : files) {
            if (!indexByName.contains(file))
                missing.insert(file);
        }
    }
    if (!missing.isEmpty()) {
        QString text = QString("%1 image(s) of this project are missing from the folder.").arg(missing.size());
        if (!labelled.isEmpty()) {
            text += QString(" %1 of them have labels, which are kept in the project file and come "
                            "back when the images do.").arg(labelled.size());
        }
        *warnings << text;
    }
}
