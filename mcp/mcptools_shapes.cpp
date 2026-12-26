// Shapes and tracks.
#include "mcptools_p.h"

#include "../core/annotationcontroller.h"
#include "../core/shapeedits.h"
#include "../picannotate.h"
#include "../trackers/trackcontroller.h"
#include "../ui/annotationgraphicsview.h"
#include "../ui/framenavigator.h"
#include "ui_picannotate.h"

#include <QUndoStack>
#include <QUuid>

using namespace McpSchema;

namespace {

QList<Prop> shapeProps(bool isNew)
{
    QList<Prop> props{
        {"class", str("Class name.")},
        {"box", box("For a box or an ellipse: [x, y, width, height] in image pixels.")},
        {"points", points("For every other type: [[x, y], ...] in image pixels.")},
        {"rotation", num("For a box or an ellipse: degrees clockwise about its centre.", -360, 360)},
        {"visibility", list("For a skeleton, one per point: 0 not labelled, 1 hidden, 2 visible.",
                            whole("", 0, 2))},
        {"locked", yes("Protect the shape from changes.")},
        {"text", str("Text about this shape.")},
        {"text_kind", str("Whether text describes the object, or is the words written in it.", {"description", "words"})},
        {"text_language", str("Language code (default en).")},
        {"text_written_by", str("Who wrote text: a model (default; it stays a draft until the user accepts it), "
                                "or a person, for words the user gave you.", {"model", "person"})},
        {"text_model", str("Name of the model that wrote text (default: your client's name).")},
        {"text_reviewed", yes("The user has checked text. Drafts are left out of training sets.")},
        {"attributes", QJsonObject{{"type", "object"}, {"description", "Extra named values, such as {\"occluded\": true}, and the fields of the class, such as "
                                                                             "{\"colour\": \"red\"}. null takes a value away."}}}};
    if (isNew)
        props.append({"type", str("Default: box when box is given, else polygon.",
                                  {"box", "polygon", "polyline", "keypoint", "skeleton", "ellipse"})});
    else
        props.append({"id", str("The shape's id from get_annotations.")});
    return props;
}

} // namespace

void McpTools::addShapeTools()
{
    add("get_annotations", "Read the labels on frames",
        "Every shape on one or more frames, with its id, class and geometry, and the frame's texts.",
        object({frames("The frames, at most 50 (default: the current one).")}), NeedSource, true, false,
        Simple([this](const QJsonObject &args) {
            const QJsonArray wanted = args.value("frames").toArray({w->project.currentIndex() + 1});
            if (wanted.size() > 50)
                return McpResult::fail("At most 50 frames at a time.");
            QJsonArray out;
            for (const QJsonValue &v : wanted) {
                if (v.toInt() > w->project.frameCount())
                    return McpResult::fail(QString("There is no frame %1.").arg(v.toInt()));
                out.append(frameJson(v.toInt() - 1, true));
            }
            return McpResult::ok({{"frames", out}});
        }));

    add("add_shapes", "Draw shapes",
        "Draws boxes, polygons, polylines, keypoints or skeletons on a frame. One undo step.",
        object({frame(), {"shapes", list("The shapes.", object(shapeProps(true), {"class"}), 1, 2000)},
                {"create_classes", yes("Add classes that do not exist yet.")}}, {"shapes"}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            QString error;
            const int f = frameFrom(args, &error);
            if (f < 0)
                return McpResult::fail(error);
            // Everything is checked first, so a mistake in one leaves none
            // drawn, nor any class made for it.
            const LabelSchema classesBefore = std::as_const(w->project).labelSchema();
            const auto refuse = [&](const QString &why) {
                if (std::as_const(w->project).labelSchema().classes().size() != classesBefore.classes().size()) {
                    w->project.labelSchema() = classesBefore;
                    classesChanged();
                }
                return McpResult::fail(why + " Nothing was drawn.");
            };
            QVector<AnnoShape> made;
            const QJsonArray given = args.value("shapes").toArray();
            for (int i = 0; i < given.size(); ++i) {
                AnnoShape shape;
                if (!readShape(given.at(i).toObject(), &shape, true, args.value("create_classes").toBool(), &error)
                    || !placeInImage(f, &shape, &error))
                    return refuse(QString("shapes[%1]: %2").arg(i).arg(error));
                made.append(shape);
            }
            showFrame(f);
            QJsonArray ids;
            w->annotations->beginCompound(tr("Agent: draw %1 shape(s)").arg(made.size()));
            for (const AnnoShape &shape : std::as_const(made)) {
                w->annotations->addShape(f, shape);
                ids.append(shape.id());
            }
            w->annotations->endCompound();
            return McpResult::ok({{"frame", f + 1}, {"ids", ids}, {"shapes_on_frame", int(w->project.resolvedShapes(f).size())}});
        }));

    add("edit_shapes", "Change shapes",
        "Moves, reshapes, relabels, locks or annotates existing shapes; only what is given changes. For a "
        "track, geometry changes on this frame (as a new keyframe) and class or lock on every frame.",
        object({frame(), {"shapes", list("The changes.", object(shapeProps(false), {"id"}), 1, 2000)},
                {"create_classes", yes("Add classes that do not exist yet.")}}, {"shapes"}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            QString error;
            const int f = frameFrom(args, &error);
            if (f < 0)
                return McpResult::fail(error);
            struct Change { QString ref; AnnoShape before, after; };
            QVector<Change> changes;
            const LabelSchema classesBefore = std::as_const(w->project).labelSchema();
            const auto refuse = [&](const QString &why) {
                if (std::as_const(w->project).labelSchema().classes().size() != classesBefore.classes().size()) {
                    w->project.labelSchema() = classesBefore;
                    classesChanged();
                }
                return McpResult::fail(why + " Nothing was changed.");
            };
            const QVector<AnnoShape> shapes = w->project.resolvedShapes(f);
            const QJsonArray given = args.value("shapes").toArray();
            for (int i = 0; i < given.size(); ++i) {
                const QJsonObject from = given.at(i).toObject();
                const QString ref = from.value("id").toString();
                const int index = findShape(f, ref);
                if (index < 0)
                    return refuse(QString("shapes[%1]: no shape \"%2\" on frame %3.").arg(i).arg(ref).arg(f + 1));
                // A shape listed twice carries on from its first change.
                qsizetype at = 0;
                while (at < changes.size() && changes.at(at).ref != ref)
                    ++at;
                if (at == changes.size())
                    changes.append({ref, shapes.at(index), shapes.at(index)});
                AnnoShape &after = changes[at].after;
                if (after.isLocked() && from.value("locked").toBool(true))
                    return refuse(QString("shapes[%1]: that shape is locked. Unlock it with locked: false.").arg(i));
                if (!readShape(from, &after, false, args.value("create_classes").toBool(), &error)
                    || ((from.contains("box") || from.contains("points")) && !placeInImage(f, &after, &error)))
                    return refuse(QString("shapes[%1]: %2").arg(i).arg(error));
            }
            showFrame(f);
            w->annotations->beginCompound(tr("Agent: change %1 shape(s)").arg(changes.size()));
            for (const Change &c : std::as_const(changes)) {
                const int track = c.before.trackId();
                if (track >= 0) {
                    if (c.after.isLocked() != c.before.isLocked())
                        w->annotations->setTrackLocked(track, c.after.isLocked());
                    if (c.after.labelId() != c.before.labelId())
                        w->annotations->setTrackLabel(track, c.after.labelId());
                    AnnoShape shape = c.after;
                    // Fields that do not change on an object are said once for the whole track.
                    const LabelClass *label = std::as_const(w->project).labelSchema().findClass(c.after.labelId());
                    QVariantMap was = c.before.attributes();
                    for (const ClassField &field : label ? label->fields : QVector<ClassField>()) {
                        const QVariant value = shape.attributes().value(field.name);
                        if (field.mayChange || value == was.value(field.name))
                            continue;
                        w->annotations->setTrackAttribute(track, field.name, value);
                        value.isValid() ? void(was.insert(field.name, value)) : void(was.remove(field.name));
                    }
                    shape.setLabelId(c.before.labelId());
                    if (shape.points() == c.before.points() && shape.rotation() == c.before.rotation()
                        && shape.visibilityFlags() == c.before.visibilityFlags() && shape.text() == c.before.text()
                        && shape.attributes() == was)
                        continue;   // no keyframe for a change of class alone
                    shape.setLabelId(c.after.labelId());
                    w->annotations->editShape(f, findShape(f, c.ref), shape, tr("Edit shape"));
                } else {
                    w->annotations->editShape(f, findShape(f, c.ref), c.after, tr("Edit shape"));
                }
            }
            w->annotations->endCompound();
            QJsonArray after;
            const QVector<AnnoShape> now = w->project.resolvedShapes(f);
            for (const Change &c : std::as_const(changes)) {
                const int index = findShape(f, c.ref);
                if (index >= 0)
                    after.append(shapeJson(now.at(index), index + 1));
            }
            return McpResult::ok({{"frame", f + 1}, {"shapes", after}});
        }));

    add("delete_shapes", "Delete shapes",
        "Deletes shapes from a frame. For an object followed through a video use edit_track. One undo step.",
        object({frame(), {"ids", list("Ids from get_annotations.", str("Id"), 1)},
                {"all", yes("Every shape drawn on this frame; tracks and locked shapes stay.")}}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            QString error;
            const int f = frameFrom(args, &error);
            if (f < 0)
                return McpResult::fail(error);
            const bool all = args.value("all").toBool();
            if (all == args.contains("ids"))
                return McpResult::fail("Pass either ids or all: true.");
            const QVector<AnnoShape> shapes = w->project.resolvedShapes(f);
            QVector<int> indices;
            if (all) {
                for (int i = 0; i < shapes.size(); ++i) {
                    if (shapes.at(i).trackId() < 0 && !shapes.at(i).isLocked())
                        indices.append(i);
                }
            } else {
                for (const QJsonValue &v : args.value("ids").toArray()) {
                    const int index = findShape(f, v.toString());
                    const QString why = index < 0 ? QString("no shape \"%1\" on frame %2").arg(v.toString()).arg(f + 1)
                        : shapes.at(index).trackId() >= 0 ? QString("\"%1\" is a track; use edit_track").arg(v.toString())
                        : shapes.at(index).isLocked() ? QString("\"%1\" is locked").arg(v.toString()) : QString();
                    if (!why.isEmpty())
                        return McpResult::fail("Nothing was deleted: " + why + ".");
                    if (!indices.contains(index))
                        indices.append(index);
                }
            }
            // From the last down, so the remaining positions stay right.
            std::sort(indices.begin(), indices.end(), std::greater<int>());
            showFrame(f);
            if (!indices.isEmpty()) {
                w->annotations->beginCompound(tr("Agent: delete %1 shape(s)").arg(indices.size()));
                for (int index : std::as_const(indices))
                    w->annotations->deleteShape(f, index);
                w->annotations->endCompound();
            }
            return McpResult::ok({{"deleted", int(indices.size())}, {"shapes_left", int(w->project.resolvedShapes(f).size())}});
        }));

    add("copy_shapes", "Copy shapes to other frames",
        "Copies shapes from one frame onto others, at the same place. One undo step.",
        object({{"from_frame", whole("Frame to copy from (default: the current one).", 1)},
                {"ids", list("Which shapes (default: all).", str("Id"), 1)},
                {"to_frames", list("Frames to copy onto. The same frame duplicates.", whole("Frame number, from 1", 1), 1, 10000)}},
               {"to_frames"}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            QString error;
            const int f = frameFrom(args, &error, "from_frame");
            if (f < 0)
                return McpResult::fail(error);
            const QVector<AnnoShape> shapes = w->project.resolvedShapes(f);
            QVector<AnnoShape> picked;
            if (args.contains("ids")) {
                for (const QJsonValue &v : args.value("ids").toArray()) {
                    const int index = findShape(f, v.toString());
                    if (index < 0)
                        return McpResult::fail(QString("No shape \"%1\" on frame %2.").arg(v.toString()).arg(f + 1));
                    picked.append(shapes.at(index));
                }
            } else {
                picked = shapes;
            }
            if (picked.isEmpty())
                return McpResult::fail("That frame has no shapes to copy.");
            const QJsonArray targets = args.value("to_frames").toArray();
            for (const QJsonValue &v : targets) {
                if (v.toInt() > w->project.frameCount())
                    return McpResult::fail(QString("There is no frame %1. Nothing was copied.").arg(v.toInt()));
            }
            w->annotations->beginCompound(tr("Agent: copy %1 shape(s)").arg(picked.size()));
            for (const QJsonValue &v : targets) {
                const int target = v.toInt() - 1;
                QVector<AnnoShape> copies = picked;
                for (AnnoShape &copy : copies) {
                    copy.setId(QUuid::createUuid().toString(QUuid::WithoutBraces));
                    copy.setTrackId(-1);
                    copy.setLocked(false);
                    copy.setSource(ShapeSource::Manual);
                }
                // The parts of an object must not become parts of another one there.
                ShapeEdits::tieAnew(&copies, w->project.resolvedShapes(target));
                for (const AnnoShape &copy : std::as_const(copies))
                    w->annotations->addShape(target, copy);
            }
            w->annotations->endCompound();
            showFrame(targets.last().toInt() - 1);
            return McpResult::ok({{"copied", int(picked.size())}, {"onto_frames", int(targets.size())}});
        }));

    add("arrange_shapes", "Group, link, order or cut shapes",
        "What shapes have to do with each other: group and ungroup them, link one to another with a word such as \"rides\", put them in "
        "front of or behind others, mark them as partly hidden or cut off by the edge of the image; cut an outline or box in two along a "
        "line, or make outlines curved or straight. One undo step.",
        object({frame(), {"action", str("What to do.", {"group", "ungroup", "link", "unlink", "to_front", "to_back", "partly_hidden", "fully_visible",
                                                        "cut_off", "not_cut_off", "cut", "curve", "straighten", "to_polygon"})},
                {"ids", list("The shapes, by id from get_annotations; for link the first belongs to the second.", str("Id"), 1, 200)},
                {"name", str("For link: the word between them.")}, {"line", points("For cut: a line that goes across the shape.", 2)}}, {"action", "ids"}),
        NeedBoth, false, false, Simple([this](const QJsonObject &args) {
            QString error;
            const int f = frameFrom(args, &error);
            if (f < 0)
                return McpResult::fail(error);
            QStringList refs;
            QVector<int> indices;
            for (const QJsonValue &v : args.value("ids").toArray()) {
                const int index = findShape(f, v.toString());
                if (index < 0)
                    return McpResult::fail(QString("No shape \"%1\" on frame %2.").arg(v.toString()).arg(f + 1));
                refs << v.toString();
                indices << index;
            }
            const QString action = args.value("action").toString();
            showFrame(f);
            w->ui->graphicsView->selectShapes(indices);
            const int before = w->annotations->undoStack()->count();
            const QVector<AnnoShape> was = w->project.resolvedShapes(f);
            const auto markAs = [&](const char *name, const QString &text, bool on) {
                QVector<int> which;
                for (int index : std::as_const(indices)) {
                    if (was.at(index).attributes().value(QLatin1String(name)).toBool() != on)
                        which << index;
                }
                w->ui->graphicsView->selectShapes(which);
                if (!which.isEmpty())
                    w->toggleMark(name, text);
            };
            if (action == "group" || action == "ungroup") {
                if (action == "group" && refs.size() < 2)
                    return McpResult::fail("A group needs two shapes at least.");
                w->groupSelection(action == "group");
            } else if (action == "link") {
                const QString name = args.value("name").toString().simplified();
                if (refs.size() != 2 || name.isEmpty())
                    return McpResult::fail("link needs two ids and a name.");
                FrameAnnotations updated = std::as_const(w->project).annotationsAt(f);
                updated.setLinks(updated.links() + QVector<ShapeLink>{{refs.at(0), refs.at(1), name}});
                w->annotations->setFrameAnnotations(f, updated, tr("Agent: link objects"));
            } else if (action == "unlink") {
                w->removeLinks();
            } else if (action == "to_front" || action == "to_back") {
                w->orderSelection(action == "to_front");
            } else if (action == "partly_hidden" || action == "fully_visible") {
                markAs(kOccludedAttribute, tr("partly hidden"), action == "partly_hidden");
            } else if (action == "cut_off" || action == "not_cut_off") {
                markAs(kTruncatedAttribute, tr("cut off"), action == "cut_off");
            } else if (action == "cut") {
                QVector<QPointF> line;
                for (const QJsonValue &v : args.value("line").toArray())
                    line.append(QPointF(v.toArray().at(0).toDouble(), v.toArray().at(1).toDouble()));
                if (line.size() < 2)
                    return McpResult::fail("cut needs a line: [[x, y], [x, y], ...].");
                w->cutAlong(line);
                if (w->project.resolvedShapes(f).size() == was.size())
                    return McpResult::fail("The line has to go across the shape, from one side to the other. Tracks cannot be cut like this.");
            } else if (action == "curve" || action == "straighten") {
                w->bendOutlines(action == "curve");
            } else {
                w->turnIntoPolygons();
            }
            QJsonArray shapes;
            const QVector<AnnoShape> now = w->project.resolvedShapes(f);
            for (int i = 0; i < now.size(); ++i) {
                if (refs.contains(shapeRef(now.at(i))) || i >= was.size())
                    shapes.append(shapeJson(now.at(i), i + 1));
            }
            return McpResult::ok({{"changed", w->annotations->undoStack()->count() != before}, {"shapes", shapes}});
        }));

    add("convert_box_polygons", "Turn box-shaped polygons into boxes",
        "On every frame, turns polygons that are only a box's four corners into boxes. One undo step.",
        object({}), NeedBoth, false, false, Simple([this](const QJsonObject &) {
            return McpResult::ok({{"converted", w->annotations->convertBoxPolygonsToRects()}});
        }));
}

void McpTools::addTrackTools()
{
    const auto trackJson = [this](int id) {
        const AnnoTrack *track = std::as_const(w->project).tracks().track(id);
        if (!track)
            return QJsonObject();
        const LabelClass *label = std::as_const(w->project).labelSchema().findClass(track->labelId());
        QJsonArray keys;
        const QList<int> frames = track->keyframeFrames();
        for (int i = 0; i < frames.size() && i < 200; ++i)
            keys.append(frames.at(i) + 1);
        return QJsonObject{{"track_id", id}, {"id", QString("track:%1").arg(id)},
                           {"class", label ? QJsonValue(label->name) : QJsonValue()},
                           {"first_frame", track->firstFrame() + 1}, {"last_frame", track->lastFrame() + 1},
                           {"keyframes", track->keyframeCount()}, {"keyframe_frames", keys},
                           {"locked", track->isLocked()}};
    };

    add("list_tracks", "List tracks", "Objects followed through a video, with the frames they span.",
        object({}), NeedSource, true, false, Simple([this, trackJson](const QJsonObject &) {
            QJsonArray out;
            for (int id : std::as_const(w->project).tracks().trackIds())
                out.append(trackJson(id));
            return McpResult::ok({{"tracks", out}});
        }));

    add("track_object", "Follow an object through the video",
        "Follows a box forward from a frame with the NanoTrack tracker, until it is lost, the video ends or "
        "end_frame. The box becomes a track. One undo step.",
        object({frame(), {"id", str("The box's id from get_annotations.")},
                {"end_frame", whole("Stop at this frame.", 1)}, wait()}, {"id"}),
        NeedBoth, false, false, Handler([this, trackJson](const QJsonObject &args, const McpDone &done) {
            QString error;
            const int f = frameFrom(args, &error);
            const int index = f < 0 ? -1 : findShape(f, args.value("id").toString());
            if (index < 0) {
                done(McpResult::fail(f < 0 ? error : QString("No shape \"%1\" on frame %2.")
                                                         .arg(args.value("id").toString()).arg(f + 1)));
                return;
            }
            if (w->project.resolvedShapes(f).at(index).type() != ShapeType::Rect) {
                done(McpResult::fail("Only boxes can be tracked."));
                return;
            }
            const int last = std::min(args.value("end_frame").toInt(w->project.frameCount()), w->project.frameCount()) - 1;
            if (last <= f) {
                done(McpResult::fail("There are no later frames to follow it through."));
                return;
            }
            if (w->frameNavigator->isPlaying())
                w->frameNavigator->togglePlayback();
            showFrame(f);
            const auto job = startJob("track", last - f);
            auto links = std::make_shared<QList<QMetaObject::Connection>>();
            auto trackId = std::make_shared<int>(-1);
            *links << connect(w->trackController, &TrackController::statusChanged, this,
                              [job](const QString &text) { job->message = text; });
            *links << connect(w->trackController, &TrackController::trackingStarted, this,
                              [trackId](int id) { *trackId = id; });
            *links << connect(w->trackController, &TrackController::frameAdvanced, this, [this, job, f, last](int at) {
                job->done = at - f;
                if (at >= last)
                    w->trackController->stop();
            });
            *links << connect(w->trackController, &TrackController::trackingStopped, this, [this, job, trackId, trackJson, last] {
                QJsonObject out = trackJson(*trackId);
                out.insert("ended", out.value("last_frame").toInt() > last ? "Followed to the last frame asked for."
                                                                           : job->message);
                finishJob(job, out);
            }, Qt::QueuedConnection);   // after the final status message
            job->cleanup = [links] { for (const auto &link : std::as_const(*links)) disconnect(link); };
            job->cancel = [this] { w->trackController->stop(); };
            if (!w->startTrackingShape(index, &error)) {
                finishJob(job, {}, error.isEmpty() ? job->message : error);
            }
            answerWhenDone(job, waitSeconds(args), done);
        }));

    add("edit_track", "Edit a track",
        "Changes one track: set or delete a keyframe, mark the object absent, present, hidden or visible "
        "from a frame, end the track there, lock it, change its class, or delete it. create makes a track "
        "from a shape, create_from_shapes from it and the shapes that follow it on the next frames. split makes a track of its own "
        "of everything from the frame on; join puts another track of the same object to it, and swap exchanges the two from the frame on.",
        object({{"action", str("What to do.", {"create", "set_keyframe", "delete_keyframe", "mark_absent", "mark_present",
                                               "mark_occluded", "mark_visible", "end_here", "set_class", "lock", "unlock",
                                               "delete", "create_from_shapes", "split", "join", "swap"})},
                {"other_track", whole("For join and swap: the other track.")},
                {"track_id", whole("The track (not for create).")}, frame(),
                {"id", str("For create: the shape's id.")}, {"box", box("For set_keyframe: [x, y, width, height].")},
                {"points", points("For set_keyframe on a track that is not a box.")}, {"class", str("For set_class.")}},
               {"action"}),
        NeedBoth, false, false, Simple([this, trackJson](const QJsonObject &args) {
            QString error;
            const QString action = args.value("action").toString();
            const int f = frameFrom(args, &error);
            if (f < 0)
                return McpResult::fail(error);
            if (action == "create") {
                const int index = findShape(f, args.value("id").toString());
                if (index < 0)
                    return McpResult::fail("Pass id: the shape to make a track of.");
                const int id = w->annotations->promoteToTrack(f, index);
                return id < 0 ? McpResult::fail("That shape cannot become a track.") : McpResult::ok(trackJson(id));
            }
            if (action == "create_from_shapes") {
                QString why = "Pass id: the first of the shapes.";
                int made = -1;
                w->editState(tr("Agent: make a track of shapes"), [&](ProjectAnnotationState &state, QString *) {
                    made = ShapeEdits::gather(&state, ShapeEdits::following(state, f, args.value("id").toString(), w->project.frameCount()), &why);
                    return made >= 0;
                });
                return made < 0 ? McpResult::fail(why) : McpResult::ok(trackJson(made));
            }
            const int id = args.value("track_id").toInt(-1);
            const AnnoTrack *track = std::as_const(w->project).tracks().track(id);
            if (!track)
                return McpResult::fail("There is no such track. See list_tracks.");
            if (action == "split" || action == "join" || action == "swap") {
                const int other = args.value("other_track").toInt(-1);
                const AnnoTrack *second = std::as_const(w->project).tracks().track(other);
                if (track->isLocked() || (second && second->isLocked()))
                    return McpResult::fail("A track is locked. Use action unlock first.");
                QString why;
                int result = id;
                const bool done = w->editState(tr("Agent: correct tracks"), [&](ProjectAnnotationState &state, QString *) {
                    if (action == "split")
                        return (result = ShapeEdits::splitTrack(&state, id, f, &why)) >= 0;
                    if (action == "swap")
                        return ShapeEdits::swapTracks(&state, id, other, f, &why);
                    const AnnoTrack *a = state.tracks.track(id);
                    const AnnoTrack *b = state.tracks.track(other);
                    if (a && b && b->firstFrame() < a->firstFrame())
                        result = other;
                    return ShapeEdits::joinTracks(&state, id, other, &why);
                });
                return done ? McpResult::ok(trackJson(result)) : McpResult::fail(why);
            }
            if (track->isLocked() && action != "unlock")
                return McpResult::fail("That track is locked. Use action unlock first.");
            const bool spans = track->spans(f);
            const auto notHere = [&] { return McpResult::fail(QString("The track is not on frame %1; it spans %2 to %3.")
                                           .arg(f + 1).arg(track->firstFrame() + 1).arg(track->lastFrame() + 1)); };
            if (action == "set_keyframe") {
                const int from = std::clamp(f, track->firstFrame(), track->lastFrame());
                std::optional<AnnoShape> shape = track->shapeAt(from);
                if (!shape)
                    shape = track->keyframes().value(track->keyframeAtOrBefore(from)).shape;
                QJsonObject geometry;
                for (const char *key : {"box", "points"}) {
                    if (args.contains(key))
                        geometry.insert(key, args.value(key));
                }
                if (geometry.isEmpty() || !readShape(geometry, &*shape, false, false, &error)
                    || !placeInImage(f, &*shape, &error))
                    return McpResult::fail(error.isEmpty() ? "Pass box or points." : error);
                shape->setSource(ShapeSource::Manual);
                w->annotations->setTrackKeyframe(id, f, *shape, tr("Agent: set keyframe"));
            } else if (action == "delete_keyframe") {
                if (!track->hasKeyframeAt(f))
                    return McpResult::fail(QString("The track has no keyframe on frame %1.").arg(f + 1));
                if (track->keyframeCount() == 1)
                    return McpResult::fail("That is the track's only keyframe. Use action delete to remove the track.");
                w->annotations->removeTrackKeyframe(id, f);
            } else if (action == "end_here") {
                if (!spans) return notHere();
                w->annotations->endTrackAt(id, f);
            } else if (action == "mark_absent" || action == "mark_present") {
                if (!spans) return notHere();
                w->annotations->setTrackOutside(id, f, action == "mark_absent");
            } else if (action == "mark_occluded" || action == "mark_visible") {
                if (!spans) return notHere();
                w->annotations->setTrackOccluded(id, f, action == "mark_occluded");
            } else if (action == "lock" || action == "unlock") {
                w->annotations->setTrackLocked(id, action == "lock");
            } else if (action == "set_class") {
                const LabelClass *label = std::as_const(w->project).labelSchema().findClassByName(args.value("class").toString());
                if (!label)
                    return McpResult::fail("Pass class: an existing class name.");
                w->annotations->setTrackLabel(id, label->id);
            } else if (action == "delete") {
                w->annotations->deleteTrack(id);
                return McpResult::ok({{"deleted_track", id}});
            }
            showFrame(f);
            return McpResult::ok(trackJson(id));
        }));
}
