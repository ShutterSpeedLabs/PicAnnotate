#include "datasetmerge.h"

#include "datasetdetector.h"
#include "datasetimporter.h"
#include "datasetrecipe.h"
#include "formatregistry.h"
#include "frameexporter.h"
#include "imagelikeness.h"
#include "imageobjects.h"
#include "projectversions.h"

#include "../core/project.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>

#include <algorithm>
#include <filesystem>

namespace {

QString tr(const char *text, int n = -1)
{
    return QCoreApplication::translate("DatasetMerge", text, nullptr, n);
}

bool openSource(const QString &path, int levelsAbove, Project *project, QString *error)
{
    if (Project::isProjectFile(path)) {
        const ProjectLoadResult loaded = project->loadProject(path);
        if (!loaded.ok)
            *error = loaded.sourceMissing ? tr("The images of %1 are not where they were: %2").arg(QFileInfo(path).fileName(), loaded.recordedPath) : loaded.error;
        return loaded.ok;
    }
    const QFileInfo info(path);
    const DatasetDetector::Result found = DatasetDetector::detect(info.isFile() ? info.absolutePath() : path, {}, levelsAbove);
    if (!found.scan || !found.hasLabels()) {
        // Images alone are welcome too.
        if (info.isDir() && project->openFolder(path, error) && project->frameCount() > 0)
            return true;
        *error = tr("Neither labels nor images were found in %1.").arg(QDir::toNativeSeparators(path));
        return false;
    }
    int chosen = 0;
    if (info.isFile()) {
        const QString file = QDir(found.scan->root()).relativeFilePath(info.absoluteFilePath());
        for (int i = 0; i < found.sources.size(); ++i) {
            if (found.sources.at(i).files.contains(file))
                chosen = i;
        }
    }
    ImportedDataset dataset;
    const IoReport read = FormatRegistry::formatById(found.sources.at(chosen).formatId)->importDataset(DatasetDetector::optionsFor(found, found.sources.at(chosen)), &dataset);
    if (!read.ok) {
        *error = read.error;
        return false;
    }
    const IoReport applied = DatasetImporter::apply(*project, dataset, true, true, true);
    if (!applied.ok)
        *error = applied.error;
    return applied.ok;
}

double overlap(const QRectF &a, const QRectF &b)
{
    const QRectF both = a.intersected(b);
    if (both.width() <= 0.0 || both.height() <= 0.0)
        return 0.0;
    const double shared = both.width() * both.height();
    return shared / (a.width() * a.height() + b.width() * b.height() - shared);
}

// "Cars" and "car" are the same word.
QString plainWord(const QString &name)
{
    QString text = name.toLower().simplified();
    text.replace(QLatin1Char('_'), QLatin1Char(' ')).replace(QLatin1Char('-'), QLatin1Char(' '));
    if (text.size() > 3 && text.endsWith(QLatin1Char('s')) && !text.endsWith(QLatin1String("ss")) && !text.endsWith(QLatin1String("us")))
        text.chop(1);
    return text;
}

} // namespace

bool DatasetMerge::look(const QString &path, Source *source, QString *error)
{
    Project project;
    if (!openSource(path, source->levelsAbove, &project, error))
        return false;
    source->path = path;
    const QFileInfo info(path);
    source->name = info.isDir() ? info.fileName() : info.completeBaseName();
    source->images = project.frameCount();
    source->imagesAt = project.sourcePath();
    source->imageNames = project.isVideoSource() ? QStringList() : project.fileNames();
    source->objects = 0;
    source->classes.clear();
    for (const LabelClass &label : project.labelSchema().classes())
        source->classes << label.name;
    for (int frame = 0; frame < project.frameCount(); ++frame)
        source->objects += int(std::as_const(project).resolvedShapes(frame).size());
    return true;
}

void DatasetMerge::suggestNames(QVector<Source> *sources)
{
    QHash<QString, QString> first;
    for (Source &source : *sources) {
        for (const QString &name : std::as_const(source.classes)) {
            const QString word = plainWord(name);
            if (!first.contains(word))
                first.insert(word, name);
            if (!source.rename.contains(name))
                source.rename.insert(name, first.value(word));
        }
    }
}

QStringList DatasetMerge::labelledInPart(const QVector<Source> &sources)
{
    QStringList order;
    QMap<QString, QStringList> have;        // class -> the sources that label it
    QMap<QString, QString> names;
    QStringList labelled;                   // sources that have any label at all
    for (const Source &one : sources) {
        if (one.objects <= 0)
            continue;
        labelled.append(one.name);
        for (const QString &label : one.classes) {
            const QString name = one.rename.value(label, label).simplified();
            const QString key = name.toCaseFolded();
            if (name.isEmpty())
                continue;
            if (!names.contains(key)) {
                names.insert(key, name);
                order.append(key);
            }
            if (!have[key].contains(one.name))
                have[key].append(one.name);
        }
    }
    QStringList said;
    for (const QString &key : std::as_const(order)) {
        QStringList without;
        for (const QString &one : std::as_const(labelled)) {
            if (!have.value(key).contains(one))
                without.append(one);
        }
        if (!without.isEmpty())
            said.append(QCoreApplication::translate("DatasetMerge", "%1 is not labelled in %2").arg(names.value(key), without.join(QStringLiteral(", "))));
    }
    return said;
}

DatasetMerge::Result DatasetMerge::merge(const QVector<Source> &sources, const QString &folder, const Options &options, Project *out)
{
    Result result;
    const auto fail = [&result](const QString &why) {
        result.ok = false;
        result.error = why;
        return result;
    };
    const QDir root(folder);
    if (root.exists() && !root.isEmpty())
        return fail(tr("%1 is not empty. Choose a new folder for the merged dataset.").arg(QDir::toNativeSeparators(folder)));
    if (!root.mkpath(QStringLiteral("images")))
        return fail(tr("Could not make the folder %1.").arg(QDir::toNativeSeparators(folder)));
    const QDir images(root.filePath(QStringLiteral("images")));

    ImportedDataset merged;
    merged.imageDirectory = images.absolutePath();
    merged.imageClasses.onlyOne = true;
    merged.keepReview = true;
    FrameExporter::NameAllocator names;
    QHash<QString, QString> byPrint;                              // fingerprint of a file -> its image here
    struct Look
    {
        ImageLikeness likeness;
        QString name;
        int source;
    };
    QVector<Look> looks;
    int nextTrack = 1, nextGroup = 1;
    bool anyParts = false, severalClasses = false;
    int notJoined = 0;

    for (int s = 0; s < sources.size(); ++s) {
        const Source &source = sources.at(s);
        Project from;
        QString error;
        if (!openSource(source.path, source.levelsAbove, &from, &error))
            return fail(error);
        const Project &project = from;
        // Its classes under the names they get.
        QHash<int, int> become;
        for (const LabelClass &label : project.labelSchema().classes()) {
            const QString name = source.rename.value(label.name, label.name).simplified();
            if (name.isEmpty())
                continue;
            const LabelClass *there = merged.schema.findClassByName(name);
            const int id = there ? there->id : merged.schema.addClass(name, merged.schema.findClassByName(name) ? QColor() : label.color);
            become.insert(label.id, id);
            // Fields of both: each class keeps every question that one of them had.
            QVector<ClassField> fields = merged.schema.findClass(id)->fields;
            for (const ClassField &field : label.fields) {
                if (std::none_of(fields.cbegin(), fields.cend(), [&field](const ClassField &one) { return one.name.compare(field.name, Qt::CaseInsensitive) == 0; }))
                    fields.append(field);
            }
            merged.schema.setClassFields(id, fields);
            if (const KeypointTemplate *skeleton = project.labelSchema().findKeypointTemplate(label.keypointTemplateId); skeleton && merged.schema.findClass(id)->keypointTemplateId.isEmpty()) {
                merged.schema.addKeypointTemplate(*skeleton);
                merged.schema.setClassKeypointTemplate(id, skeleton->id);
            }
        }
        QHash<int, int> imageClass;
        for (const LabelClass &label : project.imageClasses().schema.classes())
            imageClass.insert(label.id, merged.imageClasses.schema.ensureClass(label.name));
        severalClasses = severalClasses || (!project.imageClasses().schema.classes().isEmpty() && !project.imageClasses().onlyOne);
        const DatasetSplit split = project.datasetSplit();
        anyParts = anyParts || !split.isEmpty();
        QHash<int, int> track;
        QHash<QString, QString> group;

        for (int frame = 0; frame < project.frameCount(); ++frame) {
            if (options.progress && !options.progress(source.name, frame, project.frameCount()))
                return fail(QString());
            const FrameAnnotations &stored = project.annotationsAt(frame);
            FrameAnnotations labels = stored;
            QVector<AnnoShape> shapes;
            for (AnnoShape shape : project.resolvedShapes(frame)) {
                if (!become.contains(shape.labelId()))
                    continue;
                shape.setLabelId(become.value(shape.labelId()));
                if (shape.trackId() >= 0) {
                    if (!track.contains(shape.trackId()))
                        track.insert(shape.trackId(), nextTrack++);
                    shape.setTrackId(track.value(shape.trackId()));
                } else if (const int whose = ImageObject::trackOf(shape); whose >= 0) {
                    if (!track.contains(whose))
                        track.insert(whose, nextTrack++);
                    shape.setAttribute(QLatin1String(ShapeAttribute::kTrackOfPieces), track.value(whose));
                }
                // Parts of one object are tied by a word that another source may use too.
                const QString tied = shape.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString();
                if (!tied.isEmpty()) {
                    if (!group.contains(tied))
                        group.insert(tied, QString::number(nextGroup++));
                    shape.setAttribute(QLatin1String(ShapeAttribute::kObjectGroup), group.value(tied));
                }
                shapes.append(shape);
            }
            if (options.onlyLabelled && shapes.isEmpty() && !stored.hasContent() && !stored.boxesComplete())
                continue;
            while (!labels.isEmpty())
                labels.removeShapeAt(int(labels.shapes().size()) - 1);
            for (const AnnoShape &shape : std::as_const(shapes))
                labels.addShape(shape);
            // They went with the shapes that were taken out above.
            QVector<ShapeLink> links = stored.links();
            links.removeIf([&labels](const ShapeLink &link) { return labels.indexOfShapeId(link.from) < 0 || labels.indexOfShapeId(link.to) < 0; });
            labels.setLinks(links);
            QVector<int> classes;
            for (int id : stored.imageClasses())
                classes.append(imageClass.value(id));
            labels.setImageClasses(classes);

            // The same file, or the same picture in another file.
            QString double1;
            const QString file = project.framePath(frame);
            const QString print = file.isEmpty() ? QString() : ProjectVersions::fingerprint(file);
            ImageLikeness look;
            if (options.doubles != Doubles::Keep) {
                double1 = print.isEmpty() ? QString() : byPrint.value(print);
                look = file.isEmpty() ? ImageLikeness::ofImage(project.frameAt(frame)) : ImageLikeness::ofFile(file);
                // Neighbours in a video are not the same image: only between sources.
                if (double1.isEmpty() && look.valid && !look.flat) {
                    for (const Look &other : std::as_const(looks)) {
                        if (other.source == s)
                            break;      // they are in the order of the sources
                        if (ImageLikeness::nearlySame(look, other.likeness) && !ImageLikeness::somethingMoved(look, other.likeness)) {
                            double1 = other.name;
                            break;
                        }
                    }
                }
            }
            if (!double1.isEmpty()) {
                ++result.doubled;
                FrameAnnotations &first = merged.byFileName[double1];
                if (options.doubles == Doubles::JoinLabels) {
                    // Where nobody has labelled one of the two, only the other one says anything.
                    const bool firstBlank = first.shapes().isEmpty() && !first.boxesComplete(), secondBlank = shapes.isEmpty() && !labels.boxesComplete();
                    const bool complete = firstBlank ? labels.boxesComplete() : first.boxesComplete() && (labels.boxesComplete() || secondBlank);
                    // The same picture may be there in another size: its labels go where the
                    // same things are on the image that stays.
                    const QSizeF to = first.imageSize(), of = labels.hasImageSize() ? labels.imageSize() : project.frameSize(frame);
                    const bool known = first.hasImageSize() && !of.isEmpty();
                    for (AnnoShape shape : std::as_const(shapes)) {
                        if (known && to != of) {
                            const auto scaled = DatasetTransform::moved(shape, QTransform::fromScale(to.width() / of.width(), to.height() / of.height()), to, 0.0);
                            if (!scaled) {
                                ++notJoined;
                                continue;
                            }
                            shape = *scaled;
                        } else if (!known) {
                            ++notJoined;
                            continue;
                        }
                        const QVector<AnnoShape> there = first.shapes();
                        if (std::none_of(there.cbegin(), there.cend(), [&shape](const AnnoShape &one) {
                                return one.labelId() == shape.labelId() && overlap(one.boundingRect(), shape.boundingRect()) > 0.5;
                            })) {
                            AnnoShape taken = shape;
                            taken.setTrackId(-1);
                            taken.removeAttribute(QLatin1String(ShapeAttribute::kTrackOfPieces));
                            first.addShape(taken);
                            ++result.objects;
                        }
                    }
                    QVector<int> both = first.imageClasses();
                    for (int id : std::as_const(classes)) {
                        if (!both.contains(id))
                            both.append(id);
                    }
                    first.setImageClasses(both);
                    first.setBoxesComplete(complete);
                }
                continue;
            }
            const QString wanted = FrameExporter::imageFileName(project, frame);
            // Every source may have an 0001.jpg.
            QString name = names.claim(QString(), wanted);
            if (name != wanted)
                name = names.claim(QString(), QString(source.name).replace(QLatin1Char(' '), QLatin1Char('_')) + QLatin1Char('_') + wanted);
            const QString target = images.filePath(name);
            bool there = false;
            if (options.link && !file.isEmpty() && !FrameExporter::asksForTurn(file)) {
                std::error_code failed;
                std::filesystem::create_hard_link(std::filesystem::path(file.toStdWString()), std::filesystem::path(target.toStdWString()), failed);
                there = !failed;
            }
            if (!there && !FrameExporter::writeFrameImage(project, frame, target, &error))
                return fail(error);
            if (labels.imageSize().isEmpty())
                labels.setImageSize(project.frameSize(frame));
            merged.imageFileNames << name;
            merged.byFileName.insert(name, labels);
            if (const auto part = split.frames.constFind(frame); part != split.frames.constEnd())
                merged.parts.insert(name, part.value());
            if (!print.isEmpty())
                byPrint.insert(print, name);
            if (look.valid)
                looks.append({look, name, s});
            result.objects += int(shapes.size());
            ++result.images;
        }
    }
    if (merged.imageFileNames.isEmpty())
        return fail(tr("Nothing is left with these settings."));
    // One image may have come by a second class.
    merged.imageClasses.onlyOne = !severalClasses && std::all_of(merged.byFileName.cbegin(), merged.byFileName.cend(), [](const FrameAnnotations &one) { return one.imageClasses().size() <= 1; });
    if (!anyParts)
        merged.parts.clear();
    const IoReport applied = DatasetImporter::apply(*out, merged, true, true, true);
    if (!applied.ok)
        return fail(applied.error);
    if (result.doubled > 0)
        result.notes << (options.doubles == Doubles::JoinLabels ? tr("%n image(s) were there twice; their labels were joined.", result.doubled)
                                                                : tr("%n image(s) were there twice; the first one was kept.", result.doubled));
    if (notJoined > 0)
        result.notes << tr("%n label(s) of these could not be joined and are left out, as the size of their image is not known.", notJoined);
    if (anyParts)
        result.notes << tr("Images keep the part, training or validation, that they had.");
    result.ok = true;
    return result;
}
