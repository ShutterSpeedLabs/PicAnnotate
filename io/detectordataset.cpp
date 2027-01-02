#include "detectordataset.h"

#include "datasetformat.h"
#include "frameexporter.h"
#include "imageobjects.h"
#include "splitplanner.h"

#include "../core/project.h"
#include "../remote/remotedisk.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace DetectorDataset {

namespace {

QString tr(const char *text, int n = -1)
{
    return QCoreApplication::translate("DetectorDataset", text, nullptr, n);
}

const char *const kParts[] = {"train", "valid", "test"};

double rounded(double value)
{
    return std::round(value * 100.0) / 100.0;
}

QVector<QPointF> smallestTurned(const QVector<QPointF> &outline)
{
    std::vector<cv::Point2f> ring;
    for (const QPointF &point : outline)
        ring.emplace_back(float(point.x()), float(point.y()));
    if (ring.size() < 3)
        return {};
    cv::Point2f corners[4];
    cv::minAreaRect(ring).points(corners);
    QVector<QPointF> out;
    for (const cv::Point2f &corner : corners)
        out.append(QPointF(double(corner.x), double(corner.y)));
    return out;
}

double areaOf(const QVector<QPointF> &ring)
{
    double twice = 0.0;
    for (qsizetype i = 0; i < ring.size(); ++i) {
        const QPointF &a = ring.at(i), &b = ring.at((i + 1) % ring.size());
        twice += a.x() * b.y() - a.y() * b.x();
    }
    return std::abs(twice) / 2.0;
}

// What a shape is for a task: nothing, or how it is written.
struct Object
{
    int labelId = -1;
    QRectF box;
    QVector<QVector<QPointF>> rings;
    QVector<QPointF> points;
    QVector<int> visibility;
    bool crowd = false;
};

bool hasPoints(const AnnoShape &shape)
{
    const QVector<int> seen = shape.visibilityFlags();
    return !shape.points().isEmpty() && (seen.isEmpty() || std::any_of(seen.cbegin(), seen.cend(), [](int flag) { return flag != int(PointVisibility::NotLabeled); }));
}

// The classes that a model for keypoints learns: those of which anyone has skeletons.
QSet<int> classesWithPoints(const Project &project, Task task)
{
    QSet<int> out;
    if (task != Task::Keypoints)
        return out;
    const auto look = [&out](const AnnoShape &shape) {
        if (shape.type() == ShapeType::Skeleton && hasPoints(shape))
            out.insert(shape.labelId());
    };
    for (const FrameAnnotations &frame : project.storedFrames()) {
        for (const AnnoShape &shape : frame.shapes())
            look(shape);
    }
    for (int id : project.tracks().trackIds()) {
        const AnnoTrack *track = project.tracks().track(id);
        for (int frame : track ? track->keyframeFrames() : QList<int>()) {
            if (const std::optional<AnnoShape> shape = track->shapeAt(frame))
                look(*shape);
        }
    }
    return out;
}

// `withPoints` are the classes that have skeletons, for keypoints. `misfits` counts shapes that are objects but cannot be written for this task, such as a
// box where outlines are learnt: the image would teach that nothing is there.
QVector<Object> objectsOn(const Project &project, int frame, Task task, const QSet<int> &withPoints, int *misfits)
{
    QVector<Object> out;
    QHash<QString, int> parts;
    for (const AnnoShape &shape : project.plainShapes(frame)) {
        const ShapeType type = shape.type();
        const bool region = type == ShapeType::Rect || type == ShapeType::Polygon;
        if (!region && type != ShapeType::Skeleton)
            continue;
        Object one;
        one.labelId = shape.labelId();
        if (!project.labelSchema().findClass(one.labelId))
            continue;
        one.crowd = shape.attributes().value(QLatin1String(ShapeAttribute::kCrowd)).toInt() == 1;
        one.box = shape.boundingRect();
        if (type == ShapeType::Polygon)
            one.rings = {shape.points()};
        switch (task) {
        case Task::Boxes:
            // With its hidden part, where the dataset says how far that reaches.
            one.box = SkeletonBox::of(shape, project.frameSize(frame));
            break;
        case Task::Outlines:
            if (type != ShapeType::Polygon) {
                ++*misfits;
                continue;
            }
            break;
        case Task::Turned:
            if (!region)
                continue;
            one.rings = {type == ShapeType::Rect ? shape.rotatedRectCorners() : smallestTurned(shape.points())};
            break;
        case Task::Keypoints:
            if (type != ShapeType::Skeleton) {
                // A class that has no skeletons at all is no concern of this model. In one that
                // has them, somebody is there whose points nobody has marked.
                *misfits += withPoints.contains(one.labelId) ? 1 : 0;
                continue;
            }
            one.points = shape.points();
            one.visibility = shape.visibilityFlags();
            if (!hasPoints(shape)) {
                ++*misfits;
                continue;
            }
            // The box that the dataset gave this person, else a little room: the points lie
            // inside of the object.
            if (const QRectF whole = SkeletonBox::of(shape, project.frameSize(frame)); whole != one.box)
                one.box = whole;
            else
                one.box.adjust(-0.05 * one.box.width() - 2, -0.05 * one.box.height() - 2, 0.05 * one.box.width() + 2, 0.05 * one.box.height() + 2);
            break;
        case Task::Classes:
            continue;
        }
        if (one.box.width() < 1.0 || one.box.height() < 1.0)
            continue;
        // The parts of one object, such as a car behind a pole.
        const QString group = shape.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString();
        const QString key = QStringLiteral("%1 %2").arg(one.labelId).arg(group);
        if (!group.isEmpty() && parts.contains(key)) {
            Object &whole = out[parts.value(key)];
            whole.box = whole.box.united(one.box);
            if (task == Task::Turned && !whole.rings.isEmpty())
                whole.rings = {smallestTurned(whole.rings.first() + one.rings.value(0))};
            else
                whole.rings += one.rings;
            continue;
        }
        if (!group.isEmpty())
            parts.insert(key, int(out.size()));
        out.append(one);
    }
    return out;
}

bool isUsable(const Project &project, int frame, bool onlyChecked)
{
    const FrameAnnotations &stored = project.annotationsAt(frame);
    return !stored.isLeftOut() && stored.status() != ReviewStatus::NeedsFix && stored.status() != ReviewStatus::Skipped
           && (!onlyChecked || stored.status() == ReviewStatus::Checked);
}

bool putImage(const Project &project, int frame, const QString &path, bool link, QString *error)
{
    const QString source = project.framePath(frame);
    if (link && !source.isEmpty() && !FrameExporter::asksForTurn(source)) {
        std::error_code failed;
        if (!FrameExporter::makeRoom(project, path, error))
            return false;
        std::filesystem::create_hard_link(std::filesystem::path(source.toStdWString()), std::filesystem::path(path.toStdWString()), failed);
        if (!failed)
            return true;
    }
    return FrameExporter::writeFrameImage(project, frame, path, error);
}

bool writeJson(const QString &path, const QJsonDocument &json, QString *error, bool compact = false)
{
    SaveFile file(path);
    if (file.open(QIODevice::WriteOnly) && file.write(json.toJson(compact ? QJsonDocument::Compact : QJsonDocument::Indented)) >= 0 && file.commit())
        return true;
    *error = tr("Could not write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
    return false;
}

} // namespace

QString nameOf(Task task)
{
    switch (task) {
    case Task::Boxes:     return QStringLiteral("boxes");
    case Task::Outlines:  return QStringLiteral("outlines");
    case Task::Turned:    return QStringLiteral("turned");
    case Task::Keypoints: return QStringLiteral("keypoints");
    case Task::Classes:   break;
    }
    return QStringLiteral("classes");
}

Supply supplyFor(const Project &project, Task task)
{
    Supply supply;
    const QSet<int> withPoints = classesWithPoints(project, task);
    for (int frame = 0; frame < project.frameCount(); ++frame) {
        if (!isUsable(project, frame, false))
            continue;
        if (task == Task::Classes) {
            const int classes = int(project.annotationsAt(frame).imageClasses().size());
            supply.images += classes > 0 ? 1 : 0;
            supply.objects += classes;
            continue;
        }
        int misfits = 0;
        const int objects = int(objectsOn(project, frame, task, withPoints, &misfits).size());
        if (misfits == 0 && objects > 0) {
            ++supply.images;
            supply.objects += objects;
        }
    }
    return supply;
}

QList<int> mirrored(const QStringList &pointNames)
{
    const auto side = [](const QString &name, bool *left) {
        QString text = QLatin1Char(' ') + name.toLower().replace(QLatin1Char('_'), QLatin1Char(' ')).replace(QLatin1Char('-'), QLatin1Char(' ')) + QLatin1Char(' ');
        for (const auto &[l, r] : {std::pair(" left ", " right "), std::pair(" l ", " r ")}) {
            if (text.contains(QLatin1String(l)) || text.contains(QLatin1String(r))) {
                *left = text.contains(QLatin1String(l));
                return text.replace(QLatin1String(l), QStringLiteral(" * ")).replace(QLatin1String(r), QStringLiteral(" * "));
            }
        }
        return QString();
    };
    QList<int> pairs;
    for (int i = 0; i < pointNames.size(); ++i) {
        bool left = false;
        const QString what = side(pointNames.at(i), &left);
        if (what.isEmpty() || !left)
            continue;
        for (int k = 0; k < pointNames.size(); ++k) {
            bool other = false;
            if (k != i && side(pointNames.at(k), &other) == what && !other)
                pairs << i << k;
        }
    }
    return pairs;
}

Result write(const Project &project, const QString &folder, const Options &options)
{
    Result result;
    const auto fail = [&result](const QString &why) {
        result.ok = false;
        result.error = why;
        return result;
    };

    // ---- which images, and what is on them -------------------------------------------------
    const bool ofImages = options.task == Task::Classes;
    QList<int> frames;
    QHash<int, QVector<Object>> objects;
    QHash<int, int> perClass;
    int mixed = 0;
    const QSet<int> withPoints = classesWithPoints(project, options.task);
    const ImageClassSet &imageClasses = project.imageClasses();
    for (int frame = 0; frame < project.frameCount(); ++frame) {
        if (!isUsable(project, frame, options.onlyChecked))
            continue;
        const FrameAnnotations &stored = project.annotationsAt(frame);
        if (ofImages) {
            // Without any class an image teaches something only where several are allowed,
            // and only when somebody said that none fits.
            if (stored.imageClasses().isEmpty() && (imageClasses.onlyOne || stored.status() != ReviewStatus::Checked))
                continue;
            for (int id : stored.imageClasses())
                ++perClass[id];
            frames.append(frame);
            continue;
        }
        int misfits = 0;
        const QVector<Object> here = objectsOn(project, frame, options.task, withPoints, &misfits);
        if (misfits > 0) {
            ++mixed;
            continue;
        }
        if (here.isEmpty() && !stored.boxesComplete())
            continue;
        for (const Object &one : here)
            ++perClass[one.labelId];
        objects.insert(frame, here);
        frames.append(frame);
    }
    if (mixed > 0 && options.task == Task::Keypoints)
        result.notes << tr("%n image(s) are left out, as some of their objects have no points yet, only a box or an outline.", mixed);
    else if (mixed > 0)
        result.notes << tr("%n image(s) are left out, as some of their objects have a box and no outline. AI > Boxes to Outlines draws them.", mixed);
    QVector<LabelClass> classes;
    for (const LabelClass &label : ofImages ? imageClasses.schema.classes() : project.labelSchema().classes()) {
        if (perClass.value(label.id) > 0) {
            classes.append(label);
            result.classes << label.name;
        }
    }
    if (classes.isEmpty())
        return fail(ofImages ? tr("No image has a class yet.") : tr("There is nothing of this kind labelled yet."));
    if (ofImages && classes.size() < 2 && imageClasses.onlyOne)
        return fail(tr("There is only one class, so there is nothing to tell apart."));
    if (frames.size() < 4)
        return fail(tr("There are only %n image(s) to learn from. A few dozen are the least that makes sense.", int(frames.size())));

    // ---- who is held out ---------------------------------------------------------------------
    ExportOptions split;
    split.valSplit = project.datasetSplit().val > 0.0 ? project.datasetSplit().val : options.val;
    split.testSplit = project.datasetSplit().test > 0.0 ? project.datasetSplit().test : options.test;
    const SplitPlan plan = planSplit(project, frames, split);
    result.split = plan.record;
    result.notes += plan.notes;
    QVector<int> partOf;
    int counts[3] = {0, 0, 0};
    for (DatasetPart part : plan.parts) {
        partOf.append(int(part));
        ++counts[int(part)];
    }
    if (counts[1] == 0 && counts[2] > 0) {
        // Held out it is either way, and the training needs some to choose its best by.
        for (int &part : partOf)
            part = part == 2 ? 1 : part;
    } else if (counts[1] == 0) {
        for (qsizetype i = 0; i < partOf.size(); i += std::max<qsizetype>(2, partOf.size() / std::max<qsizetype>(1, partOf.size() / 7))) {
            if (!project.annotationsAt(frames.at(i)).hasTag(QStringLiteral("AI-made")))
                partOf[i] = 1;
        }
        result.notes << tr("No image was held out, so a few were taken to choose the best model by. Set validation images in Dataset > Explore for scores you can trust.");
    }

    // ---- what an earlier one left ----------------------------------------------------------------
    const QDir root(folder);
    if (!root.mkpath(QStringLiteral(".")))
        return fail(tr("Could not make the folder %1.").arg(QDir::toNativeSeparators(folder)));
    FrameExporter::OwnImages own(project);
    for (const char *part : kParts) {
        // This may be a dataset that somebody opened to add to it.
        for (QDirIterator it(root.filePath(QLatin1String(part)), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories | QDirIterator::FollowSymlinks); it.hasNext();) {
            if (own.contains(it.next()))
                return fail(FrameExporter::ownImagesText());
        }
    }
    for (const char *part : kParts) {
        QDir old(root.filePath(QLatin1String(part)));
        // Only a folder that this has made is cleared.
        if (old.exists() && !QFileInfo::exists(root.filePath(QStringLiteral("task.json"))))
            return fail(tr("%1 has other files in it. Choose an empty folder.").arg(QDir::toNativeSeparators(folder)));
        if (old.exists())
            old.removeRecursively();
    }

    // ---- images and labels ------------------------------------------------------------------------
    QHash<int, int> place;
    QJsonArray categories, skeletons;
    QStringList firstPoints;
    for (int i = 0; i < classes.size(); ++i) {
        const LabelClass &label = classes.at(i);
        place.insert(label.id, i);
        QJsonObject category{{"id", i}, {"name", label.name}, {"supercategory", "none"}};
        if (options.task == Task::Keypoints) {
            const KeypointTemplate skeleton = project.labelSchema().templateForClass(label.id);
            QJsonArray edges, plain;
            for (const auto &[from, to] : skeleton.oneBasedEdges())
                edges.append(QJsonArray{from, to});
            for (const auto &[from, to] : skeleton.edges)
                plain.append(QJsonArray{from, to});
            category["keypoints"] = QJsonArray::fromStringList(skeleton.pointNames);
            category["skeleton"] = edges;
            skeletons.append(QJsonObject{{"class", label.name}, {"points", QJsonArray::fromStringList(skeleton.pointNames)}, {"edges", plain}});
            if (i == 0)
                firstPoints = skeleton.pointNames;
        }
        categories.append(category);
    }
    FrameExporter::NameAllocator names;
    QJsonArray images[3], annotations[3];
    QByteArray lines;
    int nextId = 1;
    for (qsizetype i = 0; i < frames.size(); ++i) {
        if (options.progress && !options.progress(int(i), int(frames.size())))
            return fail(QString());
        const int frame = frames.at(i);
        const int part = partOf.at(i);
        const QString partName = QLatin1String(kParts[part]);
        if (!root.mkpath(partName))
            return fail(tr("Could not make the folder %1.").arg(QDir::toNativeSeparators(root.filePath(partName))));
        const QString name = names.claim(partName, FrameExporter::imageFileName(project, frame));
        QString error;
        if (!putImage(project, frame, root.filePath(partName + QLatin1Char('/') + name), options.link, &error))
            return fail(error);
        ++result.images[part];
        if (ofImages) {
            QJsonArray own;
            for (int id : project.annotationsAt(frame).imageClasses()) {
                if (place.contains(id))
                    own.append(classes.at(place.value(id)).name);
            }
            result.objects += int(own.size());
            lines += QJsonDocument(QJsonObject{{"image", partName + QLatin1Char('/') + name}, {"classes", own}, {"part", partName}}).toJson(QJsonDocument::Compact) + '\n';
            continue;
        }
        const QSize size = project.frameSize(frame);
        images[part].append(QJsonObject{{"id", int(i) + 1}, {"file_name", name}, {"width", size.width()}, {"height", size.height()}});
        const QRectF whole(QPointF(0, 0), QSizeF(size));
        for (const Object &one : objects.value(frame)) {
            const QRectF box = one.box.intersected(whole);
            if (box.width() < 1.0 || box.height() < 1.0)
                continue;
            QJsonObject entry{{"id", nextId++}, {"image_id", int(i) + 1}, {"category_id", place.value(one.labelId)}, {"iscrowd", one.crowd ? 1 : 0},
                              {"bbox", QJsonArray{rounded(box.x()), rounded(box.y()), rounded(box.width()), rounded(box.height())}}};
            double area = box.width() * box.height();
            if (options.task == Task::Outlines || options.task == Task::Turned) {
                QJsonArray rings;
                area = 0.0;
                for (const QVector<QPointF> &ring : one.rings) {
                    QJsonArray flat;
                    QVector<QPointF> inside;
                    for (const QPointF &point : ring) {
                        const QPointF kept(std::clamp(point.x(), 0.0, whole.width()), std::clamp(point.y(), 0.0, whole.height()));
                        inside.append(kept);
                        flat.append(rounded(kept.x()));
                        flat.append(rounded(kept.y()));
                    }
                    if (inside.size() >= 3) {
                        rings.append(flat);
                        area += areaOf(inside);
                    }
                }
                if (rings.isEmpty())
                    continue;
                entry["segmentation"] = rings;
            } else {
                entry["segmentation"] = QJsonArray();
            }
            if (options.task == Task::Keypoints) {
                QJsonArray points;
                int labelled = 0;
                for (int k = 0; k < one.points.size(); ++k) {
                    const int seen = one.visibility.value(k, 2);
                    points.append(seen == 0 ? 0.0 : rounded(one.points.at(k).x()));
                    points.append(seen == 0 ? 0.0 : rounded(one.points.at(k).y()));
                    points.append(seen);
                    labelled += seen > 0 ? 1 : 0;
                }
                entry["keypoints"] = points;
                entry["num_keypoints"] = labelled;
            }
            entry["area"] = rounded(area);
            annotations[part].append(entry);
            ++result.objects;
        }
    }
    QString error;
    if (ofImages) {
        SaveFile file(root.filePath(QStringLiteral("images.jsonl")));
        if (!file.open(QIODevice::WriteOnly) || file.write(lines) != lines.size() || !file.commit())
            return fail(tr("Could not write %1: %2").arg(QDir::toNativeSeparators(file.fileName()), file.errorString()));
    } else {
        for (int part = 0; part < 3; ++part) {
            if (images[part].isEmpty())
                continue;
            const QJsonObject coco{{"info", QJsonObject{{"description", "Written by PicAnnotate"}}}, {"licenses", QJsonArray()}, {"images", images[part]},
                                   {"annotations", annotations[part]}, {"categories", categories}};
            if (!writeJson(root.filePath(QLatin1String(kParts[part]) + QStringLiteral("/_annotations.coco.json")), QJsonDocument(coco), &error, true))
                return fail(error);
        }
    }

    // ---- what is to be learnt, and the scripts -----------------------------------------------------
    QJsonObject task{{"task", nameOf(options.task)}, {"name", options.name}, {"classes", QJsonArray::fromStringList(result.classes)},
                     {"images", QJsonObject{{"train", result.images[0]}, {"valid", result.images[1]}, {"test", result.images[2]}}},
                     {"objects", result.objects}};
    if (ofImages)
        task["only_one"] = imageClasses.onlyOne;
    if (options.task == Task::Keypoints) {
        task["keypoints"] = skeletons;
        QJsonArray flips;
        for (int point : mirrored(firstPoints))
            flips.append(point);
        task["flip_pairs"] = flips;
    }
    if (!writeJson(root.filePath(QStringLiteral("task.json")), QJsonDocument(task), &error))
        return fail(error);
    for (const char *name : {"train_detector.py", "train_classes.py", "requirements.txt", "README.md"}) {
        QFile script(QStringLiteral(":/detector/") + QLatin1String(name));
        SaveFile copy(root.filePath(QLatin1String(name)));
        if (!script.open(QIODevice::ReadOnly) || !copy.open(QIODevice::WriteOnly) || copy.write(script.readAll()) < 0 || !copy.commit())
            return fail(tr("Could not write %1: %2").arg(QDir::toNativeSeparators(copy.fileName()), copy.errorString()));
    }
    const int rare = int(std::count_if(classes.begin(), classes.end(), [&perClass](const LabelClass &label) { return perClass.value(label.id) < 20; }));
    if (rare > 0)
        result.notes << tr("%n class(es) have fewer than 20 examples; the model will hardly find those.", rare);
    result.ok = true;
    return result;
}

} // namespace DetectorDataset
