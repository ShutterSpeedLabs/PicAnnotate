// Ellipses, curves, cutting, copying ahead, tracks, groups, links and levels of classes.
#include "core/shapeedits.h"
#include "io/cocoformat.h"
#include "io/edgepath.h"
#include "io/iogeometry.h"
#include "io/maskpaint.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

static double areaOfRing(const QVector<QPointF> &ring)
{
    return IoGeometry::polygonArea(ring);
}

static void testKindsOfShapes(const QString &root)
{
    std::printf("-- ellipses and curves\n");
    AnnoShape ellipse = AnnoShape::makeEllipse(QRectF(100, 50, 80, 40), 3);
    CHECK(ellipse.isBoxLike() && !ellipse.isRotated() && ellipse.boundingRect() == QRectF(100, 50, 80, 40));
    CHECK(std::fabs(areaOfRing(ellipse.outline()) - M_PI * 40 * 20) < 0.01 * M_PI * 800);
    ellipse.setRotation(90);
    CHECK(ellipse.isRotated());
    const QRectF turned = ellipse.boundingRect();
    CHECK(std::fabs(turned.width() - 40) < 1e-6 && std::fabs(turned.height() - 80) < 1e-6 && turned.center() == QPointF(140, 70));
    const AnnoShape plain = ellipse.plain();
    CHECK(plain.type() == ShapeType::Polygon && plain.id() == ellipse.id() && plain.labelId() == 3 && !plain.isRotated());
    CHECK(std::fabs(plain.boundingRect().width() - 40) < 0.6 && plain.points().size() >= 12);
    const AnnoShape back = AnnoShape::fromJson(ellipse.toJson());
    CHECK(back.type() == ShapeType::Ellipse && back.rotation() == 90 && back.rect() == ellipse.rect());

    // A curve through the corners of a square bulges out, and keeps its points.
    const QVector<QPointF> square{{0, 0}, {100, 0}, {100, 100}, {0, 100}};
    AnnoShape shape = AnnoShape::makePolygon(square, 1);
    CHECK(!shape.isCurved() && shape.outline() == square);
    shape.setCurve(AnnoShape::smoothCurve(square, true));
    CHECK(shape.isCurved() && shape.points() == square && shape.outline().size() > 20);
    CHECK(areaOfRing(shape.outline()) > 13000 && areaOfRing(shape.outline()) < 16500 && shape.boundingRect().left() < -5);
    for (const QPointF &p : square)
        CHECK(shape.outline().contains(p));
    CHECK(AnnoShape::fromJson(shape.toJson()).curve() == shape.curve());
    CHECK(shape.plain().type() == ShapeType::Polygon && !shape.plain().isCurved());
    shape.setPoints(square.mid(0, 3));
    CHECK(!shape.isCurved());                                         // its handles would be wrong
    AnnoShape line = AnnoShape::makePolyline({{0, 0}, {50, 50}, {100, 0}}, 1);
    line.setCurve(AnnoShape::smoothCurve(line.points(), false));
    CHECK(line.outline().first() == QPointF(0, 0) && line.outline().last() == QPointF(100, 0) && line.outline().size() > 5);
    AnnoShape box = AnnoShape::makeRect(QRectF(0, 0, 10, 10), 1);
    box.setCurve({{1, 1}, {1, 1}, {1, 1}, {1, 1}});
    CHECK(!box.isCurved());

    // Exports see polygons; the project keeps what was drawn.
    QDir().mkpath(root + "/images");
    CHECK(scene(1).save(root + "/images/a.png"));
    Project p;
    QString error;
    CHECK(p.openFolder(root + "/images", &error));
    LabelSchema schema;
    const int vehicle = schema.addClass("vehicle", Qt::gray);
    const int car = schema.addClass("car", Qt::red);
    const int van = schema.addClass("van", Qt::green);
    const int person = schema.addClass("person", Qt::blue);
    CHECK(schema.setClassParent(car, vehicle) && schema.setClassParent(van, car));
    CHECK(!schema.setClassParent(vehicle, van) && !schema.setClassParent(car, car) && !schema.setClassParent(car, 99));
    CHECK(schema.isKindOf(van, vehicle) && !schema.isKindOf(vehicle, van) && schema.pathOf(van) == "vehicle > car > van" && schema.depthOf(van) == 2);
    CHECK(schema.treeOrder() == QVector<int>({vehicle, car, van, person}));
    const LabelSchema again = LabelSchema::fromJsonObject(schema.toJsonObject());
    CHECK(again.isKindOf(van, vehicle));
    p.setLabelSchema(schema);
    FrameAnnotations frame;
    AnnoShape round = AnnoShape::makeEllipse(QRectF(20, 20, 60, 40), van, 30);
    AnnoShape rider = AnnoShape::makeRect(QRectF(30, 10, 20, 30), person);
    rider.setAttribute(QLatin1String(kTogetherAttribute), 1);
    frame.addShape(round);
    frame.addShape(rider);
    frame.setLinks({{rider.id(), round.id(), "drives"}, {rider.id(), "gone", "holds"}});
    p.setAnnotations(0, frame);
    CHECK(p.resolvedShapes(0).first().type() == ShapeType::Ellipse && p.plainShapes(0).first().type() == ShapeType::Polygon);
    QString why;
    const auto query = FrameQuery::read("vehicle", p, &why);
    CHECK(query && query->objects(p, {}).size() == 1);                // a van is a vehicle
    CHECK(FrameQuery::read("type = ellipse", p, &why)->objects(p, {}).size() == 1);

    ExportOptions options;
    options.outputDir = root + "/coco";
    options.task = DatasetTask::Segmentation;
    CHECK(CocoFormat().exportDataset(p, options).ok);
    options.outputDir = root + "/coco2";
    options.task = DatasetTask::Detection;
    CHECK(CocoFormat().exportDataset(p, options).ok);
    QDir out(root + "/coco2/annotations");
    QFile file(out.filePath(out.entryList({"*.json"}).value(0)));
    CHECK(file.open(QIODevice::ReadOnly));
    const QJsonObject coco = QJsonDocument::fromJson(file.readAll()).object();
    CHECK(coco["annotations"].toArray().size() == 2 && coco["relations"].toArray().size() == 1);
    const QJsonObject relation = coco["relations"].toArray().first().toObject();
    CHECK(relation["predicate"].toString() == "drives" && relation["subject_id"].toInt() == 2 && relation["object_id"].toInt() == 1);
    CHECK(coco["categories"].toArray().at(2)["supercategory"].toString() == "car");

    CHECK(p.save(root + "/p.json", &error));
    Project loaded;
    CHECK(loaded.loadProject(root + "/p.json").ok);
    CHECK(std::as_const(loaded).annotationsAt(0).links().size() == 2 && std::as_const(loaded).annotationsAt(0).links().first().name == "drives");
    // A shape takes its links along, and undo brings both back.
    AnnotationController edits(&loaded);
    edits.deleteShape(0, 0);
    CHECK(std::as_const(loaded).annotationsAt(0).links().size() == 1);
    edits.undoStack()->undo();
    CHECK(std::as_const(loaded).annotationsAt(0).links().size() == 2);
}

static void testCutting()
{
    std::printf("-- cutting, following a neighbour, following edges\n");
    const QVector<QPointF> square{{0, 0}, {100, 0}, {100, 100}, {0, 100}};
    const auto halves = ShapeEdits::cutRing(square, {{30, -10}, {30, 110}});
    CHECK(halves.has_value());
    if (halves) {
        const double a = areaOfRing(halves->first), b = areaOfRing(halves->second);
        CHECK(std::fabs(a + b - 10000) < 1e-6 && std::fabs(std::min(a, b) - 3000) < 1e-6);
    }
    // A bent cut; one that stops inside, or only touches, does nothing.
    const auto bent = ShapeEdits::cutRing(square, {{-10, 50}, {50, 20}, {110, 50}});
    CHECK(bent && std::fabs(areaOfRing(bent->first) + areaOfRing(bent->second) - 10000) < 1e-6 && std::max(bent->first.size(), bent->second.size()) == 5);
    CHECK(!ShapeEdits::cutRing(square, {{-10, 50}, {50, 50}}) && !ShapeEdits::cutRing(square, {{-10, -5}, {110, -5}}));
    // In and out through the same side.
    const auto corner = ShapeEdits::cutRing(square, {{20, -10}, {20, 30}, {60, 30}, {60, -10}});
    CHECK(corner && std::fabs(std::min(areaOfRing(corner->first), areaOfRing(corner->second)) - 1200) < 1e-6);
    // A shape like a U is cut where the line meets it first.
    const QVector<QPointF> u{{0, 0}, {20, 0}, {20, 80}, {80, 80}, {80, 0}, {100, 0}, {100, 100}, {0, 100}};
    const auto leg = ShapeEdits::cutRing(u, {{-10, 40}, {110, 40}});
    CHECK(leg && std::fabs(std::min(areaOfRing(leg->first), areaOfRing(leg->second)) - 800) < 1e-6);

    double away = 0.0;
    CHECK(ShapeEdits::nearestOn(square, true, {50, -7}, &away) == QPointF(50, 0) && std::fabs(away - 7) < 1e-9);
    CHECK(ShapeEdits::nearestOn(square, true, {-3, 50}, &away) == QPointF(0, 50));
    CHECK(ShapeEdits::nearestOn(square, false, {-3, 50}, &away) != QPointF(0, 50));   // the closing side is none of an open line
    CHECK(ShapeEdits::along(square, true, {90, 0}, {100, 20}) == QVector<QPointF>({{90, 0}, {100, 0}, {100, 20}}));
    CHECK(ShapeEdits::along(square, true, {10, 0}, {0, 20}) == QVector<QPointF>({{10, 0}, {0, 0}, {0, 20}}));
    CHECK(ShapeEdits::along(square, true, {20, 0}, {70, 0}) == QVector<QPointF>({{20, 0}, {70, 0}}));

    // The line between two corners of a bright box follows its edge rather than cutting
    // across it.
    QImage image(400, 300, QImage::Format_RGB32);
    image.fill(QColor(30, 30, 30));
    { QPainter p(&image); p.fillRect(100, 80, 200, 140, QColor(220, 220, 220)); }
    EdgePath edges;
    edges.setImage(image);
    CHECK(!edges.begin({-5, 10}) && edges.begin({100, 80}));
    const QVector<QPointF> way = edges.to({300, 220});
    CHECK(way.size() >= 3 && way.first() == QPointF(100, 80) && way.last() == QPointF(300, 220));
    double farthest = 0.0;
    for (const QPointF &p : way) {
        ShapeEdits::nearestOn({{100, 80}, {300, 80}, {300, 220}, {100, 220}}, true, p, &away);
        farthest = std::max(farthest, away);
    }
    CHECK(farthest < 3.0);
    CHECK(edges.to({2000, 2000}).last() == QPointF(2000, 2000));      // beyond what was looked at
}

static void testTracksAndGroups()
{
    std::printf("-- tracks, copies and groups\n");
    ProjectAnnotationState state;
    const int car = state.schema.addClass("car", Qt::red);
    const int person = state.schema.addClass("person", Qt::green);
    const auto at = [&](double x, int label) { return AnnoShape::makeRect(QRectF(x, 50, 20, 20), label); };
    const auto track = [&](int id, int from, int to, double start, double step) {
        AnnoTrack one(id, car, ShapeType::Rect);
        one.setKeyframe(from, at(start, car));
        one.setKeyframe(to, at(start + step * (to - from), car));
        state.tracks.insertTrack(one);
    };
    const auto left = [&](int id, int frame) {
        const AnnoTrack *one = state.tracks.track(id);
        const auto shape = one ? one->shapeAt(frame) : std::nullopt;
        return shape ? shape->rect().left() : -1.0;
    };
    QString why;
    track(1, 0, 20, 0, 10);
    const int second = ShapeEdits::splitTrack(&state, 1, 8, &why);
    CHECK(second == 2 && left(1, 7) == 70 && left(1, 8) == -1 && left(2, 7) == -1 && left(2, 8) == 80 && left(2, 20) == 200);
    CHECK(ShapeEdits::splitTrack(&state, 1, 0, &why) < 0 && !why.isEmpty());
    // Together again it is as before.
    CHECK(ShapeEdits::joinTracks(&state, 2, 1, &why) && !state.tracks.track(2));
    for (int f = 0; f <= 20; ++f)
        CHECK(left(1, f) == 10 * f);
    // With a pause it is out of sight in between.
    track(5, 30, 40, 500, 1);
    CHECK(ShapeEdits::joinTracks(&state, 1, 5, &why) && left(1, 20) == 200 && left(1, 21) == -1 && left(1, 29) == -1 && left(1, 30) == 500);
    track(6, 15, 35, 0, 1);
    CHECK(!ShapeEdits::joinTracks(&state, 1, 6, &why) && why.contains("image 16"));
    // Two that pass each other.
    ProjectAnnotationState passing;
    passing.schema = state.schema;
    state = passing;
    track(1, 0, 10, 0, 10);
    track(2, 0, 10, 100, -10);
    CHECK(ShapeEdits::swapTracks(&state, 1, 2, 6, &why));
    CHECK(left(1, 5) == 50 && left(1, 6) == 40 && left(1, 10) == 0 && left(2, 5) == 50 && left(2, 6) == 60 && left(2, 10) == 100);
    CHECK(!ShapeEdits::swapTracks(&state, 1, 2, 60, &why) && !ShapeEdits::swapTracks(&state, 1, 1, 6, &why));

    // Boxes that follow each other become a track; the person beside them does not.
    state = passing;
    for (int f = 0; f < 12; ++f) {
        if (f == 5)
            continue;
        state.frames[f].addShape(at(200 + 3 * f, car));
        state.frames[f].addShape(at(202 + 3 * f, person));
    }
    const QString first = state.frames[2].shapes().first().id();
    const auto chain = ShapeEdits::following(state, 2, first, 12);
    CHECK(chain.size() == 9 && chain.last().first == 11);
    const int made = ShapeEdits::gather(&state, chain, &why);
    CHECK(made >= 0 && left(made, 2) == 206 && left(made, 5) == 215 && left(made, 11) == 233 && state.frames[2].shapes().size() == 1
          && state.frames[0].shapes().size() == 2);
    CHECK(ShapeEdits::gather(&state, {{0, state.frames[0].shapes().first().id()}}, &why) < 0);

    // Copies ahead and back; the second time nothing is doubled.
    state = passing;
    state.frames[5].addShape(at(10, car));
    const QString ref = state.frames[5].shapes().first().ref();
    CHECK(ShapeEdits::copyAhead(&state, 5, {ref}, 3, 8) == 2 && state.frames[7].shapes().size() == 1 && state.frames[7].shapes().first().id() != ref);
    CHECK(ShapeEdits::copyAhead(&state, 5, {ref}, 3, 8) == 0 && ShapeEdits::copyAhead(&state, 5, {ref}, -9, 8) == 5);

    // Two parts of one object, copied to where another object has their number: still two parts of
    // one object there, and not of that one. A free number stays.
    {
        ProjectAnnotationState tied;
        const auto part = [&](double x, const char *number) {
            AnnoShape shape = at(x, car);
            shape.setAttribute(QLatin1String(ShapeAttribute::kObjectGroup), QString::fromLatin1(number));
            return shape;
        };
        const auto numberOf = [&](int frame, int index) { return tied.frames.value(frame).shapes().value(index).attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString(); };
        tied.frames[0].addShape(part(10, "1"));
        tied.frames[0].addShape(part(60, "1"));
        tied.frames[1].addShape(part(200, "1"));
        const QStringList refs{tied.frames[0].shapes().at(0).ref(), tied.frames[0].shapes().at(1).ref()};
        CHECK(ShapeEdits::copyAhead(&tied, 0, refs, 2, 9) == 4);
        CHECK(numberOf(1, 0) == "1" && numberOf(1, 1) == "2" && numberOf(1, 2) == "2");
        CHECK(numberOf(2, 0) == "1" && numberOf(2, 1) == "1");
        // One of the copies was deleted: it comes back as a part of the same object.
        tied.frames[2].removeShapeAt(0);
        CHECK(ShapeEdits::copyAhead(&tied, 0, refs, 2, 9) == 1 && numberOf(2, 0) == "1" && numberOf(2, 1) == "1");
        // On the image they come from, the originals have the number. Groups go the same way.
        QVector<AnnoShape> copies = tied.frames[0].shapes();
        for (AnnoShape &copy : copies)
            copy.setAttribute(QLatin1String(kTogetherAttribute), 4);
        const QVector<AnnoShape> there = copies;
        ShapeEdits::tieAnew(&copies, there);
        CHECK(copies[0].attributes().value(ShapeAttribute::kObjectGroup) == QVariant(QString("2")) && copies[1].attributes() == copies[0].attributes()
              && copies[0].attributes().value(kTogetherAttribute) == QVariant(5));
    }

    state.frames[5].addShape(at(12, person));
    const QStringList both{ref, state.frames[5].shapes().last().ref()};
    CHECK(ShapeEdits::group(&state, 5, both) == 1 && ShapeEdits::group(&state, 5, {both.last()}) == 2);
    CHECK(state.frames[5].shapes().first().attributes().value(QLatin1String(kTogetherAttribute)).toInt() == 1);
    ShapeEdits::ungroup(&state, 5, both);
    CHECK(!state.frames[5].shapes().first().attributes().contains(QLatin1String(kTogetherAttribute)));
}

static void testBulkChanges(const QString &root)
{
    std::printf("-- changes to many at once\n");
    QDir().mkpath(root);
    for (int i = 0; i < 4; ++i)
        CHECK(scene(i).save(QString("%1/i%2.png").arg(root).arg(i)));
    Project p;
    QString error;
    CHECK(p.openFolder(root, &error));
    AnnotationController edits(&p);
    const int car = p.labelSchema().addClass("car", Qt::red);
    const int bus = p.labelSchema().addClass("bus", Qt::green);
    edits.addShape(0, AnnoShape::makeRect(QRectF(300, 100, 60, 40), car));
    edits.addShape(0, AnnoShape::makePolygon({{-20, 10}, {40, 10}, {40, 50}, {-20, 50}}, car));
    edits.addShape(1, AnnoShape::makeRect(QRectF(10, 10, 20, 20), car));
    edits.clearHistory();
    const Project &c = p;
    DatasetChange change;
    change.kind = DatasetChange::Kind::CutAtEdge;
    change.objects = {{0, c.annotationsAt(0).shapes().at(0).ref()}, {0, c.annotationsAt(0).shapes().at(1).ref()}, {1, c.annotationsAt(1).shapes().at(0).ref()}, {2, "gone"}};
    CHECK(change.apply(&p, &edits) == 2 && c.annotationsAt(0).shapes().at(0).rect() == QRectF(300, 100, 20, 40));
    CHECK(c.annotationsAt(0).shapes().at(1).boundingRect() == QRectF(0, 10, 40, 40) && edits.undoStack()->count() == 1);
    change.kind = DatasetChange::Kind::SetClass;
    change.label = bus;
    CHECK(change.apply(&p, &edits) == 3 && change.apply(&p, &edits) == 0);
    change.kind = DatasetChange::Kind::Remove;
    CHECK(change.apply(&p, &edits) == 3 && c.totalShapeCount() == 0);
    change.kind = DatasetChange::Kind::MarkEmpty;
    change.frames = {0, 1, 2};
    CHECK(change.apply(&p, &edits) == 3 && c.annotationsAt(2).boxesComplete());
    edits.undoStack()->undo();
    edits.undoStack()->undo();
    CHECK(c.totalShapeCount() == 3 && c.annotationsAt(0).shapes().first().labelId() == bus);
    change.kind = DatasetChange::Kind::SetPart;
    change.part = DatasetPart::Test;
    CHECK(change.apply(&p, &edits) == 3 && p.datasetSplit().count(DatasetPart::Test) == 3);
}
