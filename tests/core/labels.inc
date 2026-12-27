// Labels that must not be lost or appear by themselves: tracks that are cut, joined and
// swapped, undo, files with missing images, and the numbers of classes.
#include "core/annotationcommands.h"
#include "core/datasetchange.h"
#include "core/shapeedits.h"
#include "trackers/trackcontroller.h"

#include <QThread>

#include <algorithm>
#include <memory>

namespace {

// Tracks in a state of their own, and where a track's box is on a frame: -1 when it is not there.
struct TrackBench
{
    ProjectAnnotationState state;

    static AnnoShape box(double x) { return AnnoShape::makeRect(QRectF(x, 50, 20, 20), 0); }
    AnnoTrack &add(int id, const QMap<int, double> &boxes)
    {
        AnnoTrack track(id, 0, ShapeType::Rect);
        for (auto it = boxes.constBegin(); it != boxes.constEnd(); ++it)
            track.setKeyframe(it.key(), box(it.value()));
        state.tracks.insertTrack(track);
        return *state.tracks.track(id);
    }
    double left(int id, int frame) const
    {
        const AnnoTrack *track = state.tracks.track(id);
        const std::optional<AnnoShape> shape = track ? track->shapeAt(frame) : std::nullopt;
        return shape ? shape->rect().left() : -1.0;
    }
    bool hidden(int id, int frame) const
    {
        const AnnoTrack *track = state.tracks.track(id);
        return track && track->isOccludedAt(frame);
    }
};

} // namespace

static void testJoinAndSwapWithGaps()
{
    std::printf("-- joining and swapping tracks that come and go\n");
    QString why;
    // One is there on 0-40 and 60-100, the other on 45-55: together they are all of it.
    TrackBench bench;
    bench.add(1, {{0, 0.0}, {40, 400.0}, {60, 600.0}, {100, 1000.0}});
    bench.state.tracks.track(1)->setKeyframe(41, TrackBench::box(410), true);
    bench.add(2, {{45, 450.0}, {55, 550.0}});
    CHECK(ShapeEdits::joinTracks(&bench.state, 2, 1, &why) && bench.state.tracks.trackCount() == 1);
    bool same = true;
    for (int f = 0; f <= 100; ++f) {
        const bool there = f <= 40 || (f >= 45 && f <= 55) || f >= 60;
        same = same && std::fabs(bench.left(1, f) - (there ? 10.0 * f : -1.0)) < 1e-6;
    }
    CHECK(same);

    // Where the second goes on at once, the last boxes of the first stay where they were.
    TrackBench direct;
    direct.add(1, {{0, 0.0}, {20, 0.0}});
    direct.state.tracks.track(1)->setOutside(20, true);
    direct.add(2, {{20, 300.0}, {30, 300.0}});
    CHECK(ShapeEdits::joinTracks(&direct.state, 1, 2, &why));
    CHECK(direct.left(1, 19) == 0.0 && direct.left(1, 10) == 0.0 && direct.left(1, 20) == 300.0 && direct.left(1, 30) == 300.0);

    // Swapped on a frame where the second has not come yet: nobody is there until it does.
    TrackBench swap;
    swap.add(1, {{0, 0.0}, {20, 200.0}});
    swap.add(2, {{30, 500.0}, {40, 500.0}});
    CHECK(ShapeEdits::swapTracks(&swap.state, 1, 2, 10, &why));
    CHECK(swap.left(1, 9) == 90.0 && swap.left(1, 10) == -1.0 && swap.left(1, 29) == -1.0 && swap.left(1, 30) == 500.0 && swap.left(1, 40) == 500.0);
    CHECK(swap.left(2, 9) == -1.0 && swap.left(2, 10) == 100.0 && swap.left(2, 20) == 200.0 && swap.left(2, 21) == -1.0);
    // And one that had ended long before stays away until it is there again.
    TrackBench ended;
    ended.add(1, {{0, 0.0}, {5, 50.0}});
    ended.add(2, {{0, 500.0}, {20, 500.0}});
    CHECK(ShapeEdits::swapTracks(&ended.state, 1, 2, 10, &why));
    CHECK(ended.left(1, 5) == 50.0 && ended.left(1, 6) == -1.0 && ended.left(1, 9) == -1.0 && ended.left(1, 10) == 500.0 && ended.left(2, 9) == 500.0
          && ended.left(2, 10) == -1.0);

    // Cut where it gets hidden, only the part from there on is.
    TrackBench cut;
    cut.add(1, {{0, 0.0}, {10, 100.0}, {20, 200.0}}).setOccluded(10, true);
    const int rest = ShapeEdits::splitTrack(&cut.state, 1, 10, &why);
    CHECK(rest > 0 && !cut.hidden(1, 9) && !cut.hidden(1, 5) && cut.hidden(rest, 10) && cut.hidden(rest, 15));
}

static void testUndoKeepsClasses(const QString &root)
{
    std::printf("-- undo of a step over the whole project leaves other classes alone\n");
    const QString images = root + "/undo";
    makeImages(images, {"u1.png", "u2.png"});
    Project p;
    QString error;
    CHECK(p.openFolder(images, &error));
    AnnotationController controller(&p);
    const int car = p.labelSchema().addClass("car", Qt::red);
    const auto labelOn = [&p](int frame) {
        const QVector<AnnoShape> shapes = std::as_const(p).annotationsAt(frame).shapes();
        const LabelClass *label = shapes.isEmpty() ? nullptr : std::as_const(p).labelSchema().findClass(shapes.first().labelId());
        return label ? label->name : QString();
    };
    const auto undoAll = [&controller] { while (controller.undoStack()->canUndo()) controller.undoStack()->undo(); };
    const auto redoAll = [&controller] { while (controller.undoStack()->canRedo()) controller.undoStack()->redo(); };
    const auto classes = [&p] { return std::as_const(p).labelSchema().toJson(); };

    // A step without classes, then a class (which is no step), then a shape of it.
    DatasetChange tag;
    tag.text = "odd";
    tag.frames = {0};
    CHECK(tag.apply(&p, &controller) == 1);
    const int bus = p.labelSchema().addClass("bus", Qt::green);
    ImageClassSet night;
    night.schema.addClass("night", Qt::black);
    p.setImageClasses(night);
    controller.addShape(1, AnnoShape::makeRect(QRectF(1, 1, 9, 9), bus));
    undoAll();
    CHECK(p.labelSchema().findClass(bus) && !p.imageClasses().isEmpty() && std::as_const(p).annotationsAt(1).isEmpty() && std::as_const(p).annotationsAt(0).tags().isEmpty());
    redoAll();
    CHECK(labelOn(1) == "bus" && std::as_const(p).annotationsAt(0).tags() == QStringList{"odd"});

    // A step that brings a class itself, as an import does.
    undoAll();
    controller.clearHistory();
    const QJsonArray classesBefore = classes();
    const ProjectAnnotationState before = p.annotationState();
    const int truck = p.labelSchema().addClass("truck", Qt::blue);
    p.annotationsAt(0).addShape(AnnoShape::makeRect(QRectF(2, 2, 9, 9), truck));
    controller.recordProjectStateChange(before, p.annotationState(), "Import");
    const QJsonArray classesAfter = classes();
    controller.undoStack()->undo();
    CHECK(classes() == classesBefore && labelOn(0).isEmpty());
    controller.undoStack()->redo();
    CHECK(classes() == classesAfter && labelOn(0) == "truck");
    // A class and a colour after it: undone, only the import's class is gone, and its number stays its own.
    const int van = p.labelSchema().addClass("van", Qt::gray);
    p.labelSchema().setClassColor(car, Qt::yellow);
    controller.addShape(1, AnnoShape::makeRect(QRectF(3, 3, 9, 9), van));
    undoAll();
    CHECK(!p.labelSchema().findClass(truck) && p.labelSchema().findClass(van) && p.labelSchema().findClass(car)->color == QColor(Qt::yellow));
    CHECK(p.labelSchema().addClass("tram", Qt::cyan) > van);
    redoAll();
    CHECK(labelOn(0) == "truck" && labelOn(1) == "van" && p.labelSchema().classes().size() == 5 && p.labelSchema().findClass(car)->color == QColor(Qt::yellow));
    QSet<int> exported;
    for (const LabelClass &label : p.labelSchema().classes())
        exported.insert(label.exportIndex);
    CHECK(exported.size() == 5);

    // Back to a state from before a class was made: its number is not given to another.
    const ProjectAnnotationState now = p.annotationState();
    p.restoreAnnotationState(before);
    controller.recordProjectStateChange(now, p.annotationState(), "Go back");
    CHECK(!p.labelSchema().findClass(van));
    const int late = p.labelSchema().addClass("late", Qt::magenta);
    CHECK(!now.schema.findClass(late));
    controller.undoStack()->undo();
    CHECK(labelOn(1) == "van" && p.labelSchema().findClass(late));
}

static void testClassEditsUndone()
{
    std::printf("-- undo takes back the name, the colour and the rest of a class\n");
    Project p;
    AnnotationController controller(&p);
    LabelSchema &schema = p.labelSchema();
    const int car = schema.addClass("car", Qt::red), vehicle = schema.addClass("vehicle", Qt::blue);
    int told = 0;
    QObject::connect(&controller, &AnnotationController::labelSchemaChanged, [&told] { ++told; });
    QUndoStack *stack = controller.undoStack();
    const auto now = [&] { return *std::as_const(p).labelSchema().findClass(car); };
    const QJsonArray first = schema.toJson();

    // The same again and a class that is not there are no steps.
    controller.changeLabelClass(now());
    LabelClass nobody = now();
    nobody.id = 99;
    nobody.name = "nobody";
    controller.changeLabelClass(nobody);
    CHECK(stack->count() == 0 && told == 0);

    LabelClass wanted = now();
    wanted.name = "auto";
    controller.changeLabelClass(wanted);
    CHECK(now().name == "auto" && stack->undoText() == "Rename class" && told == 1);
    wanted.color = QColor("#35f5c5");
    controller.changeLabelClass(wanted);
    CHECK(now().color == QColor("#35f5c5") && stack->undoText() == "Change class color");
    wanted.allowedTypes = RectShapeFlag;
    wanted.parentId = vehicle;
    wanted.fields = {ClassField{"doors", ClassField::Kind::Number, {}, false, {}}};
    controller.changeLabelClass(wanted);
    CHECK(now().parentId == vehicle && now().fields.size() == 1 && stack->undoText() == "Edit class" && stack->count() == 3);
    const QJsonArray last = schema.toJson();

    stack->undo();
    CHECK(now().parentId == -1 && now().fields.isEmpty() && now().allowedTypes == AllShapeTypes && now().name == "auto");
    stack->undo();
    CHECK(now().color == QColor(Qt::red) && now().name == "auto");
    stack->undo();
    CHECK(schema.toJson() == first && told == 6);
    while (stack->canRedo())
        stack->redo();
    CHECK(schema.toJson() == last);

    // What came without a step stays: words for training, and a new class with the old name.
    ClassWords words;
    words.plural = "cars";
    schema.setClassWords(car, words);
    const int other = schema.addClass("Car", Qt::green);
    while (stack->canUndo())
        stack->undo();
    CHECK(now().words == words && now().name == "auto" && now().color == QColor(Qt::red) && schema.findClass(other)->name == "Car");
    while (stack->canRedo())
        stack->redo();
    CHECK(now().name == "auto" && now().color == QColor("#35f5c5") && now().words == words);

    // Renamed, removed, and both taken back.
    controller.clearHistory();
    wanted = now();
    wanted.name = "van";
    controller.changeLabelClass(wanted);
    controller.removeLabelClass(car);
    CHECK(!schema.findClass(car));
    stack->undo();
    CHECK(schema.findClass(car) && now().name == "van");
    stack->undo();
    CHECK(now().name == "auto" && schema.classIndex(car) == 0);
}

static void testHiddenStaysHidden(const QString &root)
{
    std::printf("-- \"partly hidden\" is not lost by moving, cutting or tracking a box\n");
    const QString images = root + "/hidden";
    QStringList names;
    for (int i = 0; i < 12; ++i)
        names << QString("h%1.png").arg(i);
    makeImages(images, names);
    Project p;
    QString error;
    CHECK(p.openFolder(images, &error));
    AnnotationController controller(&p);
    const auto hidden = [&p](int frame) {
        const QVector<AnnoShape> shapes = std::as_const(p).resolvedShapes(frame);
        return !shapes.isEmpty() && shapes.first().attributes().value(QLatin1String(kOccludedAttribute)).toBool();
    };
    const int id = controller.startTrack(0, AnnoShape::makeRect(QRectF(80, 10, 10, 10), 0), ShapeType::Rect);
    controller.setTrackKeyframe(id, 10, AnnoShape::makeRect(QRectF(95, 10, 10, 10), 0));   // beyond the edge at 100
    controller.setTrackOccluded(id, 2, true);
    CHECK(!hidden(1) && hidden(2) && hidden(9) && !hidden(10));

    // Moved between keyframes, in the hidden part and before it.
    controller.editShape(5, 0, AnnoShape::makeRect(QRectF(85, 20, 10, 10), 0));
    CHECK(p.tracks().track(id)->hasKeyframeAt(5) && hidden(5) && hidden(9) && !hidden(10));
    controller.editShape(1, 0, AnnoShape::makeRect(QRectF(80, 20, 10, 10), 0));
    CHECK(!hidden(1) && hidden(2));
    controller.undoStack()->undo();
    controller.undoStack()->undo();
    CHECK(!p.tracks().track(id)->hasKeyframeAt(5) && hidden(5));
    controller.undoStack()->redo();
    CHECK(p.tracks().track(id)->hasKeyframeAt(5) && hidden(5));

    // Taken away on a hidden image and put back, it is as before.
    controller.setTrackOutside(id, 7, true);
    CHECK(std::as_const(p).resolvedShapes(7).isEmpty());
    controller.setTrackOutside(id, 7, false);
    CHECK(hidden(7));

    // Cut at the edge of the image, on a hidden keyframe and on one that is not.
    controller.setTrackKeyframe(id, 8, AnnoShape::makeRect(QRectF(95, 10, 10, 10), 0));
    DatasetChange cut;
    cut.kind = DatasetChange::Kind::CutAtEdge;
    cut.objects = {{8, QString("track:%1").arg(id)}, {10, QString("track:%1").arg(id)}, {11, QString("track:%1").arg(id)}};
    CHECK(cut.apply(&p, &controller) == 2);
    CHECK(hidden(8) && !hidden(10) && std::as_const(p).resolvedShapes(8).first().rect().right() == 100.0 && !p.tracks().track(id)->hasKeyframeAt(11));

    // A hidden box of one image that becomes a track.
    AnnoShape box = AnnoShape::makeRect(QRectF(1, 1, 10, 10), 0);
    box.setAttribute(QLatin1String(kOccludedAttribute), true);
    controller.addShape(11, box);
    const int made = controller.promoteToTrack(11, 0);
    CHECK(made >= 0 && made != id && hidden(11) && std::as_const(p).annotationsAt(11).isEmpty());
}

static void testTrackedBoxKeepsValues()
{
    std::printf("-- a tracked box keeps what was said about the object\n");
    AnnoShape start = AnnoShape::makeRect(QRectF(10, 10, 20, 20), 3);
    start.setAttributes({{"colour", "red"}, {QLatin1String(kConfidenceAttribute), 0.9}, {QLatin1String(kModelAttribute), "yolo"}});
    start.setRotation(15.0);
    ShapeText phrase;
    phrase.text = "the red car";
    start.setText(phrase);
    start.setSource(ShapeSource::Predicted);
    const AnnoShape next = TrackController::followed(start, QRect(14, 12, 20, 20));
    CHECK(next.rect() == QRectF(14, 12, 20, 20) && next.labelId() == 3 && next.rotation() == 15.0 && next.text() == phrase);
    CHECK(next.attributes().size() == 1 && next.attributes().value("colour").toString() == "red" && next.source() == ShapeSource::Tracked && next.id() != start.id());
}

static void testLinksFollowTracks(const QString &root)
{
    std::printf("-- links of objects that become tracks, are joined, cut or deleted\n");
    const QString images = root + "/links";
    QStringList names;
    for (int i = 0; i < 12; ++i)
        names << QString("l%1.png").arg(i);
    makeImages(images, names);
    Project p;
    QString error;
    CHECK(p.openFolder(images, &error));
    AnnotationController controller(&p);
    const auto links = [&p](int frame) {
        QStringList said;
        for (const ShapeLink &link : std::as_const(p).annotationsAt(frame).links())
            said << link.from + " " + link.name + " " + link.to;
        return said.join("; ");
    };
    const AnnoShape rider = AnnoShape::makeRect(QRectF(1, 1, 10, 10), 0);
    const AnnoShape bike = AnnoShape::makeRect(QRectF(1, 11, 10, 10), 1);
    controller.addShape(0, rider);
    controller.addShape(0, bike);
    p.annotationsAt(0).setLinks({{rider.id(), bike.id(), "rides"}});
    const QString drawn = links(0);

    // The bicycle is followed: the rider still rides it, and undo brings the first link back.
    const int track = controller.promoteToTrack(0, 1);
    const QString ref = QString("track:%1").arg(track);
    CHECK(track >= 0 && links(0) == rider.id() + " rides " + ref);
    controller.undoStack()->undo();
    CHECK(links(0) == drawn && std::as_const(p).annotationsAt(0).shapes().size() == 2);
    controller.undoStack()->redo();
    CHECK(links(0) == rider.id() + " rides " + ref);

    // Deleted, it leaves no link that a later track with its number would take over.
    controller.setTrackKeyframe(track, 9, bike);
    FrameAnnotations later = std::as_const(p).annotationsAt(8);
    later.addShape(rider);
    later.setLinks({{rider.id(), ref, "rides"}});
    controller.setFrameAnnotations(8, later, "Link");
    const QString before = links(0);
    controller.endTrackAt(track, 6);
    CHECK(links(0) == before && links(8).isEmpty());
    controller.undoStack()->undo();
    CHECK(links(0) == before && links(8) == before);
    controller.deleteTrack(track);
    CHECK(links(0).isEmpty() && links(8).isEmpty());
    controller.undoStack()->undo();
    CHECK(links(0) == before && links(8) == before && p.tracks().track(track));
    DatasetChange remove;
    remove.kind = DatasetChange::Kind::RemoveTracks;
    remove.objects = {{0, ref}};
    CHECK(remove.apply(&p, &controller) == 1 && links(0).isEmpty() && links(8).isEmpty());
    controller.undoStack()->undo();
    CHECK(links(8) == before);

    // Cut, from there on the link is to the second part; joined, to the one that is left.
    ProjectAnnotationState state = p.annotationState();
    QString why;
    const int rest = ShapeEdits::splitTrack(&state, track, 5, &why);
    CHECK(rest >= 0 && state.frames[0].links().value(0).to == ref && state.frames[8].links().value(0).to == QString("track:%1").arg(rest));
    CHECK(ShapeEdits::joinTracks(&state, rest, track, &why) && state.frames[8].links().value(0).to == ref);
    AnnoTrack other(40, 1, ShapeType::Rect);
    other.setKeyframe(0, bike);
    other.setKeyframe(9, bike);
    state.tracks.insertTrack(other);
    CHECK(ShapeEdits::swapTracks(&state, track, 40, 5, &why) && state.frames[0].links().value(0).to == ref && state.frames[8].links().value(0).to == "track:40");
}

static void testOldTracksWithGaps(const QString &root)
{
    std::printf("-- a track of an old file that was away for a while\n");
    const QString images = root + "/old";
    QStringList names;
    for (int i = 0; i < 9; ++i)
        names << QString("o%1.png").arg(i);
    makeImages(images, names);
    QJsonObject frames;
    for (int i : {0, 1, 2, 6, 7}) {
        AnnoShape shape = AnnoShape::makeRect(QRectF(10 * i, 1, 5, 5), 0);
        shape.setTrackId(4);
        frames[QString::number(i)] = QJsonObject{{"status", "in_progress"}, {"shapes", QJsonArray{shape.toJson()}}};
    }
    const QJsonObject old{{"version", 2}, {"source", QJsonObject{{"type", "folder"}, {"path", images}}}, {"labels", QJsonObject()}, {"frames", frames}};
    writeText(root + "/old.json", QJsonDocument(old).toJson());
    Project p;
    CHECK(p.loadProject(root + "/old.json").ok);
    const AnnoTrack *track = p.tracks().track(4);
    CHECK(track != nullptr);
    if (!track)
        return;
    QString there;
    for (int f = 0; f < 9; ++f)
        there += track->isLiveAt(f) ? QChar('x') : QChar('.');
    CHECK(there == "xxx...xx." && track->shapeAt(1)->rect().left() == 10.0 && track->shapeAt(6)->rect().left() == 60.0);
}

static void testSizesOnTwoThreads(const QString &root)
{
    std::printf("-- sizes of images asked for on two threads\n");
    const QString images = root + "/sizes";
    QStringList names;
    for (int i = 0; i < 60; ++i)
        names << QString("s%1.png").arg(i);
    makeImages(images, names, QSize(24, 16));
    ImageFolderSource source;
    QString error;
    CHECK(source.openFolder(images, &error));
    const auto count = [&source] {
        int right = 0;
        for (int round = 0; round < 20; ++round) {
            for (int i = 0; i < source.frameCount(); ++i)
                right += source.frameSize(i) == QSize(24, 16) ? 1 : 0;
        }
        return right;
    };
    int there = 0;
    std::unique_ptr<QThread> thread(QThread::create([&] { there = count(); }));
    thread->start();
    const int here = count();
    thread->wait();
    CHECK(here == 1200 && there == 1200);
}

static void testClassNumbersAreNotReused(const QString &root)
{
    std::printf("-- the number of a deleted class is not given to another one after opening again\n");
    const QString images = root + "/numbers";
    makeImages(images, {"n1.png"});
    Project p;
    QString error;
    CHECK(p.openFolder(images, &error));
    p.labelSchema().addClass("car", Qt::red);
    const int bus = p.labelSchema().addClass("bus", Qt::green);
    CHECK(p.labelSchema().removeClass(bus) && p.save(root + "/numbers.json", &error));
    Project q;
    CHECK(q.loadProject(root + "/numbers.json").ok);
    CHECK(q.labelSchema().toJsonObject() == p.labelSchema().toJsonObject());
    CHECK(q.labelSchema().addClass("van", Qt::blue) > bus);

    // Files from before that was kept still open.
    QJsonObject old = p.labelSchema().toJsonObject();
    old.remove("nextId");
    CHECK(LabelSchema::fromJsonObject(old).addClass("van", Qt::blue) == bus);
}

static void testMissingImagesKeepEverything(const QString &root)
{
    std::printf("-- images that are missing for a while lose nothing\n");
    const QString images = root + "/away";
    const QString file = root + "/away.json";
    QStringList names;
    for (int i = 0; i < 8; ++i)
        names << QString("m%1.png").arg(i);
    makeImages(images, names);
    const auto readJson = [&file] { return QJsonDocument::fromJson(readText(file).toUtf8()).object(); };
    const auto hide = [&](const QString &name) { return QFile::rename(images + "/" + name, root + "/" + name); };
    const auto show = [&](const QString &name) { return QFile::rename(root + "/" + name, images + "/" + name); };

    QString error;
    Conversation chat;
    TimedEvent event;
    for (const bool listed : {true, false}) {
        // As an import opens it, in an order of its own; then as a plain folder.
        Project p;
        QStringList order = names;
        if (listed)
            std::reverse(order.begin(), order.end());
        CHECK(listed ? p.openImageList(images, order, &error) : p.openFolder(images, &error));
        const auto box = [](double x) { return AnnoShape::makeRect(QRectF(x, 1, 5, 5), 0); };
        AnnoTrack part(1, 0, ShapeType::Rect);      // on 0 to 7, hidden from 3 on
        part.setKeyframe(0, box(0));
        part.setKeyframe(3, box(30), false, true);
        part.setKeyframe(7, box(70));
        p.tracks().insertTrack(part);
        AnnoTrack whole(2, 0, ShapeType::Rect);     // only on the image that will be missing
        whole.setKeyframe(3, box(33));
        p.tracks().insertTrack(whole);
        DatasetSplit split;
        split.frames = {{0, DatasetPart::Train}, {3, DatasetPart::Val}, {5, DatasetPart::Test}};
        p.setDatasetSplit(split);
        chat = Conversation::aboutImages({0, 3});
        chat.turns.append(Conversation::Turn{"What is different?", "The car is gone."});
        event = TimedEvent::between(3, 6, "a car leaves");
        MediaTexts media;
        media.conversations.append(chat);
        media.events.append(event);
        p.setMediaTexts(media);
        CHECK(p.save(file, &error));
        const QJsonObject before = readJson();

        // Two are missing, one of them without any label. It is opened and saved twice like that.
        CHECK(hide(order.at(3)) && hide(order.at(4)));
        for (int round = 0; round < 2; ++round) {
            Project q;
            const ProjectLoadResult read = q.loadProject(file);
            CHECK(read.ok && q.frameCount() == 6);
            const QString said = read.warnings.join("\n");
            CHECK(said.contains(listed || round == 0 ? "2 image(s) of this project are missing" : "1 image(s) of this project are missing")
                  && said.contains("1 of them have labels"));
            CHECK(q.tracks().trackCount() == 1 && q.nextTrackId() == 3 && q.mediaTexts().conversations.isEmpty() && q.mediaTexts().missing.size() == 2);
            CHECK(q.datasetSplit().count(DatasetPart::Val) == 0 && q.datasetSplit().missing.size() == 1);
            CHECK(q.save(file, &error));
        }
        CHECK(show(order.at(3)) && show(order.at(4)));
        Project back;
        const ProjectLoadResult read = back.loadProject(file);
        CHECK(read.ok && back.fileNames() == order && !read.warnings.join("\n").contains("missing from"));
        CHECK(back.mediaTexts() == media && back.datasetSplit() == split);
        CHECK(back.save(file, &error));
        const QJsonObject after = readJson();
        if (after != before)
            std::printf("     %s\n     %s\n", QJsonDocument(before).toJson(QJsonDocument::Compact).constData(), QJsonDocument(after).toJson(QJsonDocument::Compact).constData());
        CHECK(after == before);
    }

    // Where the image is missing on which the object went away, no box appears instead.
    Project p;
    CHECK(p.openFolder(images, &error));
    AnnoTrack gap(1, 0, ShapeType::Rect);
    gap.setKeyframe(0, AnnoShape::makeRect(QRectF(1, 1, 5, 5), 0));
    gap.setKeyframe(2, AnnoShape::makeRect(QRectF(1, 1, 5, 5), 0), true);
    gap.setKeyframe(6, AnnoShape::makeRect(QRectF(9, 1, 5, 5), 0));
    p.tracks().insertTrack(gap);
    CHECK(p.save(file, &error) && hide("m2.png"));
    {
        Project q;
        CHECK(q.loadProject(file).ok);
        const AnnoTrack *track = q.tracks().track(1);
        CHECK(track && track->isLiveAt(1) && !track->isLiveAt(2) && !track->isLiveAt(4) && track->isLiveAt(5));   // m6 is the sixth now
        // Deleted while an image was missing, the track does not come back with it.
        q.tracks().removeTrack(1);
        CHECK(q.save(file, &error) && show("m2.png"));
    }
    Project q;
    CHECK(q.loadProject(file).ok && q.tracks().isEmpty());
}
