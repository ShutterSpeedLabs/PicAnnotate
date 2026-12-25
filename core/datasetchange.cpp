#include "datasetchange.h"

#include "annotationcontroller.h"
#include "project.h"

#include <QCoreApplication>

#include <algorithm>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("DatasetChange", text);
}

// The part of an outline inside a rectangle, one side after the other.
QVector<QPointF> clipped(QVector<QPointF> outline, const QRectF &to)
{
    const auto cut = [&outline](const auto &inside, const auto &crossing) {
        QVector<QPointF> kept;
        for (int i = 0; i < outline.size(); ++i) {
            const QPointF &a = outline.at(i);
            const QPointF &b = outline.at((i + 1) % outline.size());
            if (inside(a))
                kept.append(a);
            if (inside(a) != inside(b))
                kept.append(crossing(a, b));
        }
        outline = kept;
    };
    const auto atX = [](double x) {
        return [x](const QPointF &a, const QPointF &b) { return QPointF(x, a.y() + (b.y() - a.y()) * (x - a.x()) / (b.x() - a.x())); };
    };
    const auto atY = [](double y) {
        return [y](const QPointF &a, const QPointF &b) { return QPointF(a.x() + (b.x() - a.x()) * (y - a.y()) / (b.y() - a.y()), y); };
    };
    cut([&](const QPointF &p) { return p.x() >= to.left(); }, atX(to.left()));
    cut([&](const QPointF &p) { return p.x() <= to.right(); }, atX(to.right()));
    cut([&](const QPointF &p) { return p.y() >= to.top(); }, atY(to.top()));
    cut([&](const QPointF &p) { return p.y() <= to.bottom(); }, atY(to.bottom()));
    return outline;
}

// False when nothing would be left of it, or it cannot be cut.
bool cutAtEdge(AnnoShape *shape, const QSize &size)
{
    const QRectF image(QPointF(0, 0), QSizeF(size));
    if (size.isEmpty() || image.contains(shape->boundingRect()))
        return false;
    if (shape->type() == ShapeType::Rect && !shape->isRotated()) {
        const QRectF inside = shape->rect().intersected(image);
        if (inside.width() < 1.0 || inside.height() < 1.0)
            return false;
        shape->setRect(inside);
        return true;
    }
    if (shape->type() == ShapeType::Polygon) {
        const QVector<QPointF> inside = clipped(shape->points(), image);
        if (inside.size() < 3)
            return false;
        shape->setPoints(inside);
        return true;
    }
    return false;
}

} // namespace

QString DatasetChange::describe() const
{
    switch (kind) {
    case Kind::AddTag: return tr("Tag images \"%1\"").arg(text);
    case Kind::RemoveTag: return tr("Take the tag \"%1\" off").arg(text);
    case Kind::LeaveOut: return tr("Leave images out");
    case Kind::TakeBack: return tr("Take images back in");
    case Kind::GiveImageClass: return tr("Give images a class");
    case Kind::SetPart: return tr("Set the part of images");
    case Kind::MarkEmpty: return tr("Mark images as empty");
    case Kind::SetImageField:
    case Kind::SetField: return tr("Set %1").arg(text);
    case Kind::SetClass: return tr("Change the class of objects");
    case Kind::Remove: return tr("Remove labels");
    case Kind::RemoveTracks: return tr("Remove tracks");
    case Kind::CutAtEdge: return tr("Cut labels at the edge");
    }
    return QString();
}

int DatasetChange::apply(Project *project, AnnotationController *annotations) const
{
    if (kind == Kind::SetPart) {
        DatasetSplit split = project->datasetSplit();
        int changed = 0;
        for (int frame : frames) {
            const auto before = split.frames.constFind(frame);
            changed += before == split.frames.constEnd() || before.value() != part ? 1 : 0;
            split.frames.insert(frame, part);
        }
        project->setDatasetSplit(split);
        return changed;
    }

    const ProjectAnnotationState before = project->annotationState();
    ProjectAnnotationState after = before;
    int changed = 0;
    if (!isAboutObjects()) {
        const LabelClass *imageClass = before.imageClasses.schema.findClass(label);
        if (kind == Kind::GiveImageClass && !imageClass)
            return 0;
        for (int frame : frames) {
            if (frame < 0 || frame >= project->frameCount())
                continue;
            FrameAnnotations one = after.frames.value(frame);
            const FrameAnnotations was = one;
            switch (kind) {
            case Kind::AddTag:
                one.setTags(one.tags() + QStringList{text});
                changed += one.tags() != was.tags() ? 1 : 0;
                break;
            case Kind::RemoveTag: {
                QStringList tags = one.tags();
                changed += tags.removeIf([this](const QString &tag) { return tag.compare(text, Qt::CaseInsensitive) == 0; }) > 0 ? 1 : 0;
                one.setTags(tags);
                break;
            }
            case Kind::LeaveOut:
                changed += one.isLeftOut() ? 0 : 1;
                one.setLeftOut(true, text);
                break;
            case Kind::TakeBack:
                changed += one.isLeftOut() ? 1 : 0;
                one.setLeftOut(false);
                break;
            case Kind::GiveImageClass:
                changed += one.imageClasses().contains(label) ? 0 : 1;
                one.setImageClasses(before.imageClasses.onlyOne ? QVector<int>{label} : one.imageClasses() + QVector<int>{label});
                break;
            case Kind::MarkEmpty:
                if (!one.hasContent() && before.tracks.tracksOnFrame(frame).isEmpty() && !one.isDone()) {
                    one.markDone(true, false);
                    ++changed;
                }
                break;
            case Kind::SetImageField: {
                QVariantMap fields = one.fields();
                if (value.isValid())
                    fields.insert(text, value);
                else
                    fields.remove(text);
                changed += fields != one.fields() ? 1 : 0;
                one.setFields(fields);
                break;
            }
            default:
                break;
            }
            if (one.status() == ReviewStatus::Unlabeled && one.hasContent() && !was.hasContent())
                one.setStatus(ReviewStatus::InProgress);
            after.frames.insert(frame, one);
        }
    } else {
        QSet<int> tracksDone;
        QHash<QString, QString> gone;   // tracks, for the links to them
        for (const auto &[frame, ref] : objects) {
            const bool ofTrack = ref.startsWith(QLatin1String("track:"));
            const int trackId = ofTrack ? ref.mid(6).toInt() : -1;
            AnnoTrack *track = ofTrack ? after.tracks.track(trackId) : nullptr;
            const auto stored = after.frames.find(frame);
            const int index = ofTrack || stored == after.frames.end() ? -1 : stored->indexOfShapeId(ref);
            if (!track && index < 0)
                continue;
            // Nothing there to change; a keyframe without a shape would be an empty one.
            if (track && !track->isLiveAt(frame) && (kind == Kind::SetField || kind == Kind::CutAtEdge))
                continue;
            AnnoShape shape = track ? track->shapeAt(frame).value_or(AnnoShape()) : stored->shapes().at(index);
            const auto put = [&] {
                if (track)
                    track->setKeyframe(frame, shape, false, track->isOccludedAt(frame));
                else
                    stored->replaceShapeAt(index, shape);
                ++changed;
            };
            switch (kind) {
            case Kind::SetClass:
                if (track) {
                    if (track->labelId() != label && !tracksDone.contains(trackId)) {
                        track->setLabelId(label);
                        ++changed;
                    }
                    tracksDone.insert(trackId);
                } else if (shape.labelId() != label) {
                    shape.setLabelId(label);
                    put();
                }
                break;
            case Kind::SetField: {
                QVariantMap values = shape.attributes();
                if (value.isValid())
                    values.insert(text, value);
                else
                    values.remove(text);
                if (values != shape.attributes()) {
                    shape.setAttributes(values);
                    put();
                }
                break;
            }
            case Kind::Remove:
                if (track) {
                    if (track->keyframeCount() > 1 && track->removeKeyframe(frame)) {
                        ++changed;
                    } else if (track->keyframeCount() <= 1 && after.tracks.removeTrack(trackId)) {
                        gone.insert(ref, QString());
                        ++changed;
                    }
                } else {
                    stored->removeShapeAt(index);
                    ++changed;
                }
                break;
            case Kind::RemoveTracks:
                if (track && after.tracks.removeTrack(trackId)) {
                    gone.insert(ref, QString());
                    ++changed;
                }
                break;
            case Kind::CutAtEdge:
                if (cutAtEdge(&shape, project->frameSize(frame)))
                    put();
                break;
            default:
                break;
            }
        }
        if (!gone.isEmpty())
            after.relink(gone);
    }
    if (changed == 0)
        return 0;
    project->restoreAnnotationState(after);
    annotations->recordProjectStateChange(before, after, describe());
    annotations->notifyTracksChanged();   // the command itself only repaints when undone or redone
    return changed;
}
