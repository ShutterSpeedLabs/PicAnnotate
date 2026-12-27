// What an export must never touch, and what must come back as it was.
#include "io/folderscan.h"
#include "io/imageobjects.h"

#include <QImageReader>
#include <QSemaphore>

static void colourImage(const QString &path, int number, int w = 64, int h = 48)
{
    QDir().mkpath(QFileInfo(path).path());
    QImage image(w, h, QImage::Format_RGB32);
    image.fill(QColor(20 * number + 10, 255 - 20 * number, 60));
    CHECK(image.save(path));
}

static QByteArray bytesOf(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

static QMap<QString, QByteArray> filesOf(const QString &folder)
{
    QMap<QString, QByteArray> files;
    for (const QString &name : QDir(folder).entryList(QDir::Files))
        files.insert(name, bytesOf(folder + '/' + name));
    return files;
}

// An outline and a track on every frame.
static void followed(Project *p, const QString &folder)
{
    QString error;
    CHECK(p->openFolder(folder, &error));
    const int car = p->labelSchema().addClass("car", Qt::red);
    const int id = p->tracks().createTrack(car, ShapeType::Rect);
    p->tracks().track(id)->setKeyframe(0, AnnoShape::makeRect(QRectF(4, 4, 10, 10), car));
    for (int f = 0; f < p->frameCount(); ++f) {
        FrameAnnotations a;
        a.addShape(AnnoShape::makePolygon({{20, 10}, {40, 10}, {40, 30}}, car));
        p->setAnnotations(f, a);
    }
}

static void testSequencesKeepOriginals(const QString &r)
{
    std::printf("-- sequences: every image arrives, and the originals stay\n");
    const IDatasetFormat *mot = FormatRegistry::formatById("mot"), *mots = FormatRegistry::formatById("mots");
    const auto number = [](int n, int digits = 6) { return QStringLiteral("%1.png").arg(n, digits, 10, QChar('0')); };

    // Names from 0, as KITTI has them, into another folder.
    for (int i = 0; i < 5; ++i)
        colourImage(r + "/zero/" + number(i), i);
    const auto originals = filesOf(r + "/zero");
    Project zero;
    followed(&zero, r + "/zero");
    for (const IDatasetFormat *format : {mot, mots}) {
        ExportOptions o;
        o.outputDir = r + "/out_" + format->id();
        const IoReport report = format->exportDataset(zero, o);
        const auto written = filesOf(o.outputDir + (format == mot ? "/zero/img1" : "/img1"));
        CHECK(report.ok && report.frames == 5 && written.size() == 5 && filesOf(r + "/zero") == originals);
        for (int i = 0; i < 5; ++i)
            CHECK(!originals.value(number(i)).isEmpty() && written.value(number(i + 1)) == originals.value(number(i)));
    }

    // Back into the dataset that is open: from 0, with eight digits, and every second one.
    const struct { const char *name; int first, digits, every; bool fine; } cases[] = {
        {"from0", 0, 6, 1, false}, {"eight", 1, 8, 1, false}, {"second", 1, 6, 2, false}, {"same", 1, 6, 1, true}};
    for (const auto &one : cases) {
        for (const IDatasetFormat *format : {mot, mots}) {
            const QString out = r + "/back_" + format->id() + (format == mot ? QString() : '/' + QString(one.name));
            const QString sequence = format == mot ? out + '/' + one.name : out;
            for (int i = 0; i < 6; ++i)
                colourImage(sequence + "/img1/" + number(one.first + i, one.digits), i);
            put(sequence + "/gt/gt.txt", "of the dataset\n");
            const auto before = filesOf(sequence + "/img1");
            Project p;
            followed(&p, sequence + "/img1");
            ExportOptions o;
            o.outputDir = out;
            o.everyNth = one.every;
            o.replacePreviousExport = true;
            const IoReport report = format->exportDataset(p, o);
            CHECK(report.ok == one.fine && filesOf(sequence + "/img1") == before);
            CHECK(one.fine || (report.error.contains("another folder") && bytesOf(sequence + "/gt/gt.txt") == "of the dataset\n"));
            CHECK(!one.fine || bytesOf(sequence + "/gt/gt.txt").startsWith("1"));
        }
    }
}

// A car behind a pole is one car, and a crowd is not a very large one.
static void testObjectsInPieces(const QString &r)
{
    std::printf("-- objects in several pieces, and crowds\n");
    colourImage(r + "/in/a.png", 1, 100, 80);
    colourImage(r + "/in/b.png", 2, 100, 80);
    const QJsonArray pieces{QJsonArray{10, 10, 30, 10, 30, 28, 20, 30, 10, 28}, QJsonArray{50, 10, 70, 12, 60, 30}};
    const QJsonObject car{{"id", 1}, {"image_id", 1}, {"category_id", 1}, {"iscrowd", 0}, {"bbox", QJsonArray{10, 10, 60, 20}}, {"segmentation", pieces}};
    const auto crowd = [](int id, int image) { return QJsonObject{{"id", id}, {"image_id", image}, {"category_id", 1}, {"iscrowd", 1}, {"bbox", QJsonArray{5, 40, 90, 30}}}; };
    put(r + "/in/instances.json", QJsonDocument(QJsonObject{{"images", QJsonArray{QJsonObject{{"id", 1}, {"file_name", "a.png"}, {"width", 100}, {"height", 80}}, QJsonObject{{"id", 2}, {"file_name", "b.png"}, {"width", 100}, {"height", 80}}}},
                                                                {"annotations", QJsonArray{car, crowd(2, 1), crowd(3, 2)}}, {"categories", QJsonArray{QJsonObject{{"id", 1}, {"name", "car"}}}}}).toJson());
    auto l = load(r + "/in");
    CHECK(l->format == "coco" && l->p.resolvedShapes(0).size() == 3);
    const QRectF whole(10, 10, 60, 20);
    // Which of them have a word for a crowd.
    const struct { const char *id; bool crowd; } all[] = {{"yolo", false}, {"createml", false}, {"kitti", true}, {"openimages", true}, {"widerface", true}, {"icdar", true}, {"tfrecord", true}, {"voc", true}, {"dota", true}};
    for (const auto &one : all) {
        ExportOptions o;
        o.outputDir = r + "/" + one.id;
        o.emptyFrames = ExportOptions::EmptyFrames::All;
        const IoReport report = FormatRegistry::formatById(one.id)->exportDataset(l->p, o);
        CHECK(report.ok && report.toText().contains("crowd") == !one.crowd);
        auto back = load(o.outputDir);
        const auto shapes = back->p.resolvedShapes(frame(back->p, "a.png"));
        const bool right = shapes.size() == (one.crowd ? 2 : 1) && sharedPart(shapes[0].boundingRect(), whole) > 0.9;
        if (!right) { std::printf("   %s:", one.id); for (const AnnoShape &s : shapes) std::printf(" [%.0f %.0f %.0f %.0f]", s.boundingRect().x(), s.boundingRect().y(), s.boundingRect().width(), s.boundingRect().height()); std::printf("\n"); }
        CHECK(right);
    }
    // The second image holds a crowd alone: that is no image without cars.
    CHECK(QFile::exists(r + "/yolo/labels/train/a.txt") && !QFile::exists(r + "/yolo/labels/train/b.txt") && !QFile::exists(r + "/yolo/images/train/b.png"));
    CHECK(bytesOf(r + "/yolo/labels/train/a.txt").trimmed() == "0 0.4 0.25 0.6 0.25");
}

// WIDER Face says more about a face than where it is, and that goes in and out as it is.
static void testMarksOfFaces(const QString &r)
{
    std::printf("-- WIDER Face: the marks of every face come back\n");
    colourImage(r + "/in/WIDER_val/images/a/a.png", 1, 100, 80);
    colourImage(r + "/in/WIDER_val/images/a/b.png", 2, 100, 80);
    const QByteArray faces = "3\n10 10 20 20 1 0 0 0 0 0\n40 10 20 20 2 1 1 0 2 1\n70 40 20 20 0 0 1 1 1 0\n";
    put(r + "/in/wider_face_split/wider_face_val_bbx_gt.txt", "a/a.png\n" + faces + "a/b.png\n0\n0 0 0 0 0 0 0 0 0 0\n");
    auto l = load(r + "/in");
    CHECK(l->format == "widerface" && l->p.frameCount() == 2);
    const auto shapes = l->p.resolvedShapes(frame(l->p, "a.png"));
    CHECK(shapes.size() == 3);
    const QVariantMap second = shapes.value(1).attributes();
    CHECK(second["blur"] == "heavy" && second["expression"] == "exaggerated" && second["illumination"] == "extreme" && second["pose"] == "atypical" && second["occlusion"] == "heavy");
    CHECK(!shapes.value(0).attributes().contains("pose") && shapes.value(0).attributes()["blur"] == "some");
    ExportOptions o;
    o.outputDir = r + "/out";
    o.emptyFrames = ExportOptions::EmptyFrames::All;
    CHECK(FormatRegistry::formatById("widerface")->exportDataset(l->p, o).ok);
    QByteArray all;
    for (const char *part : {"train", "val", "test"})
        all += bytesOf(r + "/out/wider_face_split/wider_face_" + part + "_bbx_gt.txt");
    CHECK(all.contains("a.png\n" + faces) && all.contains("b.png\n0\n0 0 0 0 0 0 0 0 0 0\n"));
}

// COCO's person_keypoints: people whose points nobody marked, and boxes larger than the points.
static void testPeopleOfPoseDatasets(const QString &r)
{
    std::printf("-- pose datasets: everybody stays, with the box the dataset gave\n");
    colourImage(r + "/in/a.png", 1, 100, 80);
    const auto person = [](int id, const QJsonArray &points, const QJsonArray &box, const QJsonArray &outline = {}) {
        QJsonObject one{{"id", id}, {"image_id", 1}, {"category_id", 1}, {"iscrowd", 0}, {"num_keypoints", points.at(2).toInt()}, {"keypoints", points}, {"bbox", box}};
        if (!outline.isEmpty()) one["segmentation"] = QJsonArray{QJsonValue(outline)};
        return one;
    };
    const QJsonArray nothing{0, 0, 0, 0, 0, 0, 0, 0, 0};
    put(r + "/in/person_keypoints_default.json", QJsonDocument(QJsonObject{{"images", QJsonArray{QJsonObject{{"id", 1}, {"file_name", "a.png"}, {"width", 100}, {"height", 80}}}},
        {"annotations", QJsonArray{person(1, {20, 10, 2, 30, 20, 1, 0, 0, 0}, {10, 5, 40, 60}), person(2, nothing, {60, 10, 30, 50}), person(3, nothing, {5, 66, 20, 12}, {5, 66, 25, 66, 20, 78, 8, 78})}},
        {"categories", QJsonArray{QJsonObject{{"id", 1}, {"name", "person"}, {"keypoints", QJsonArray{"nose", "left_hand", "right_hand"}}, {"skeleton", QJsonArray()}}}}}).toJson());
    auto l = load(r + "/in");
    const auto people = l->p.resolvedShapes(0);
    CHECK(people.size() == 3);
    if (people.size() != 3)
        return;
    CHECK(people[0].type() == ShapeType::Skeleton && people[1].type() == ShapeType::Rect && people[2].type() == ShapeType::Polygon);
    CHECK(near(people[1].rect(), QRectF(60, 10, 30, 50)) && near(people[2].boundingRect(), QRectF(5, 66, 20, 12)));

    const auto boxOf = [](const QJsonValue &annotation) { const QJsonArray b = annotation.toObject()["bbox"].toArray(); return QRectF(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble()); };

    // Out again: the same boxes, with and without the points.
    ExportOptions o;
    o.outputDir = r + "/coco";
    o.task = DatasetTask::Keypoints;
    CHECK(FormatRegistry::formatById("coco")->exportDataset(l->p, o).ok);
    const auto annotations = [](const QString &file) { return QJsonDocument::fromJson(bytesOf(file)).object()["annotations"].toArray(); };
    QJsonArray back = annotations(o.outputDir + "/annotations/person_keypoints.json");
    CHECK(back.size() == 3 && back[0].toObject()["bbox"].toArray() == QJsonArray({10, 5, 40, 60}) && back[1].toObject()["bbox"].toArray() == QJsonArray({60, 10, 30, 50}));
    CHECK(back[0].toObject()["num_keypoints"].toInt() == 2 && back[1].toObject()["num_keypoints"].toInt(-1) == 0 && back[2].toObject()["segmentation"].toArray().size() == 1);
    CHECK(!back[0].toObject()["attributes"].toObject().contains("skeleton_box"));
    o.outputDir = r + "/boxes";
    o.task = DatasetTask::Detection;
    CHECK(FormatRegistry::formatById("coco")->exportDataset(l->p, o).ok);
    back = annotations(o.outputDir + "/annotations/instances.json");
    CHECK(back.size() == 3 && near(boxOf(back[0]), QRectF(10, 5, 40, 60), 0.01));

    // Through YOLO, twice.
    o.task = DatasetTask::Keypoints;
    o.outputDir = r + "/yolo";
    CHECK(FormatRegistry::formatById("yolo")->exportDataset(l->p, o).ok);
    const QByteArray rows = bytesOf(o.outputDir + "/labels/train/a.txt");
    CHECK(rows.startsWith("0 0.3 0.4375 0.4 0.75 0.2 0.125 2 0.3 0.25 1 0 0 0") && rows.trimmed().split('\n').size() == 3);
    auto again = load(o.outputDir);
    CHECK(again->p.resolvedShapes(0).size() == 3 && again->p.resolvedShapes(0)[1].type() == ShapeType::Rect && near(again->p.resolvedShapes(0)[1].rect(), QRectF(60, 10, 30, 50)));
    o.outputDir = r + "/yolo2";
    CHECK(FormatRegistry::formatById("yolo")->exportDataset(again->p, o).ok && bytesOf(o.outputDir + "/labels/train/a.txt") == rows);

    // The box follows the points where they are moved.
    const QSize size(100, 80);
    AnnoShape moved = people[0];
    const auto pointsAt = [&](double x1, double x2, double scale = 1.0) { moved.setPoints({QPointF(x1, 10) * scale, QPointF(x2, 20) * scale, QPointF()}); moved.setVisibilityFlags({2, 1, 0}); return moved; };
    CHECK(near(SkeletonBox::of(people[0], size), QRectF(10, 5, 40, 60), 0.01));
    CHECK(near(SkeletonBox::of(pointsAt(20, 70), size), QRectF(10, 5, 60, 60), 0.01));            // one point beyond it
    CHECK(near(SkeletonBox::of(pointsAt(20, 30, 2), size * 2), QRectF(20, 10, 80, 120), 0.01));    // a larger image
    CHECK(near(SkeletonBox::of(pointsAt(60, 70), size), QRectF(50, 5, 40, 60), 0.01));             // all of them
    const QRectF mirrored = SkeletonBox::of(pointsAt(80, 70), size);
    CHECK(mirrored.contains(QRectF(70, 10, 10, 10)) && std::abs(mirrored.width() - 40) < 0.01);
}

// The ways in which data.yaml is written: by hand, by YOLOv5 and v7, by PyYAML.
static void testDataYaml(const QString &r)
{
    std::printf("-- YOLO: data.yaml as others write it\n");
    int number = 0;
    const auto names = [&](const QByteArray &yaml, const QByteArray &rows = "2 0.5 0.5 0.25 0.5\n") {
        const QString dir = r + QString("/%1").arg(number++);
        colourImage(dir + "/images/train/a.png", 1);
        put(dir + "/labels/train/a.txt", rows);
        put(dir + "/data.yaml", yaml);
        auto l = load(dir);
        QStringList out;
        for (const LabelClass &one : l->p.labelSchema().classes())
            out << one.name;
        CHECK(l->p.resolvedShapes(0).size() == 1);
        return out;
    };
    const QStringList three{"person", "traffic light", "driver's cab"};
    CHECK(names("train: images/train\nnc: 3\nnames: [ 'person', 'traffic light',\n         'driver''s cab' ]  # all\n") == three);
    CHECK(names("names: [person, traffic\n    light, driver's cab]\ntrain: images/train\n") == three);        // broken inside of a name
    CHECK(names("names:\n- person\n- traffic light\n- driver's cab\nnc: 3\ntrain: images/train\n") == three);
    CHECK(names("names:\n  - person\n  - \"traffic light\"\n\n  - driver's cab\ntrain: images/train\n") == three);
    CHECK(names("names: {0: person, 1: 'traffic light',\n  2: driver's cab}\ntrain: images/train\n") == three);
    CHECK(names("names:\n  0: person\n  2: driver's cab\n  1: traffic light\ntrain: images/train\n") == three);
    CHECK(names("names: person, traffic light, driver's cab\ntrain: images/train\n") == three);
    // Numbers that no dataset has take no memory, and spoil nothing else.
    CHECK(names("names:\n  2000000000: x\n  0: person\n  1: traffic light\n  2: driver's cab\n") == three);

    // Points on several lines, and a place that is a list below its key.
    CHECK(names("names: [body]\nkpt_shape:\n- 2\n- 3\nflip_idx:\n- 1\n- 0\ntrain:\n- images/train\n", "0 0.5 0.5 0.5 0.5 0.3 0.3 2 0.7 0.7 2\n") == QStringList{"body"});
    auto l = load(r + "/8");
    CHECK(l->p.resolvedShapes(0).value(0).type() == ShapeType::Skeleton && l->p.resolvedShapes(0).value(0).points().size() == 2);
    for (const char *shape : {"[2000000000, 3]", "[2, 1]", "[-1, 3]"}) {
        put(r + "/8/data.yaml", QByteArray("names: [body]\nkpt_shape: ") + shape + "\n");
        l = load(r + "/8");
        CHECK(!l->read.ok && l->read.error.contains("kpt_shape"));
    }
}

// Ids that are words or long numbers, and files that claim what cannot be.
static void testIdsAndHostileFiles(const QString &r)
{
    std::printf("-- ids that are words, and files that ask for too much\n");
    for (const char *name : {"a", "b"})
        colourImage(r + "/coco/" + name + ".png", 1);
    const auto image = [](const QJsonValue &id, const char *file) { return QJsonObject{{"id", id}, {"file_name", file}, {"width", 64}, {"height", 48}}; };
    const auto outline = [](const QJsonValue &id, const QJsonValue &image, const QJsonArray &rings) { return QJsonObject{{"id", id}, {"image_id", image}, {"category_id", "c-7"}, {"iscrowd", 0}, {"segmentation", rings}, {"bbox", QJsonArray{5, 5, 20, 20}}}; };
    const QJsonArray two{QJsonArray{5, 5, 15, 5, 10, 15}, QJsonArray{20, 5, 30, 5, 25, 15}};
    const double longNumber = 20260101123456.0;
    put(r + "/coco/instances.json", QJsonDocument(QJsonObject{{"images", QJsonArray{image("frankfurt_01", "a.png"), image(longNumber, "b.png")}},
        {"annotations", QJsonArray{outline("x", "frankfurt_01", two), outline("y", "frankfurt_01", two), outline(1, longNumber, {two[0]})}},
        {"categories", QJsonArray{QJsonObject{{"id", "c-7"}, {"name", "car"}}}}}).toJson());
    auto l = load(r + "/coco");
    const auto shapes = l->p.resolvedShapes(frame(l->p, "a.png"));
    CHECK(l->read.ok && shapes.size() == 4 && l->p.resolvedShapes(frame(l->p, "b.png")).size() == 1 && cls(l->p, shapes.value(0)) == "car");
    CHECK(ImageObject::of(shapes).size() == 2);   // two objects of two pieces each

    // Cityscapes' panoptic files; the third picture is on the server of a stranger.
    for (const char *name : {"a", "b", "c"})
        colourImage(r + QString("/panoptic/images/%1.png").arg(name), 1);
    QJsonArray images, annotations;
    int x = 0;
    for (const char *name : {"a", "b", "c"}) {
        QImage picture(64, 48, QImage::Format_RGB888);
        picture.fill(Qt::black);
        { QPainter paint(&picture); paint.fillRect(QRect(4 + x, 6, 12, 10), QColor(9, 0, 0)); }
        QDir().mkpath(r + "/panoptic/panoptic_val");
        CHECK(picture.save(r + QString("/panoptic/panoptic_val/%1_panoptic.png").arg(name)));
        images << image(QString("city_%1").arg(name), qPrintable(QString("%1.png").arg(name)));
        annotations << QJsonObject{{"image_id", QString("city_%1").arg(name)}, {"file_name", QString(name[0] == 'c' ? "//server.invalid/share/c_panoptic.png" : "%1_panoptic.png").replace("%1", name)},
                                   {"segments_info", QJsonArray{QJsonObject{{"id", 9}, {"category_id", 26}, {"iscrowd", 0}}}}};
        x += 20;
    }
    put(r + "/panoptic/panoptic_val.json", QJsonDocument(QJsonObject{{"images", images}, {"annotations", annotations}, {"categories", QJsonArray{QJsonObject{{"id", 26}, {"name", "car"}, {"isthing", 1}}}}}).toJson());
    l = load(r + "/panoptic");
    CHECK(l->format == "cocopanoptic" && l->p.resolvedShapes(frame(l->p, "a.png")).size() == 1 && l->p.resolvedShapes(frame(l->p, "b.png")).size() == 1);
    CHECK(near(l->p.resolvedShapes(frame(l->p, "b.png")).value(0).boundingRect(), QRectF(24, 6, 12, 10), 1.1) && l->read.toText().contains("1 picture(s)"));

    CHECK(DatasetPath::inside("a/b.png") == "a/b.png" && DatasetPath::inside("./b.png") == "b.png" && DatasetPath::inside("a/../b.png") == "b.png");
    for (const char *name : {"//server/share/x.png", "\\\\server\\share\\x.png", "C:/x.png", "c:x.png", "/etc/x.png", "../x.png", "a/../../x.png", ":/x.png", "", "."})
        CHECK(DatasetPath::inside(name).isEmpty());

    // Runs are added up before memory is asked for.
    bool ok = true;
    CHECK(CocoRle::toMask({5}, 2000000000, 2000000000, &ok).isEmpty() && !ok);
    CHECK(CocoRle::toMask({2147483648u, 2147483648u}, 65536, 65536, &ok).isEmpty() && !ok);
    CHECK(CocoRle::toMask({2, 3, 1}, 3, 2, &ok).size() == 6 && ok);
}

// One person who leaves and comes back: nobody is there in between.
static void testObjectsThatReturn(const QString &r)
{
    std::printf("-- tracks with a gap in which nothing is labelled\n");
    const auto there = [](const Project &p) {
        QString on;
        for (int f = 0; f < p.frameCount(); ++f)
            on += QString::number(p.resolvedShapes(f).size());
        return on;
    };
    for (const char *kind : {"mot", "sparse"})
        for (int i = 1; i <= 8; ++i)
            colourImage(r + QString("/%1/S/img1/%2.png").arg(kind).arg(i, 6, 10, QChar('0')), i);
    put(r + "/mot/S/gt/gt.txt", "1,1,5,6,20,10,1,1,1\n2,1,5,6,20,10,1,1,1\n3,1,5,6,20,10,1,1,1\n7,1,25,6,20,10,1,1,1\n8,1,25,6,20,10,1,1,1\n");
    auto l = load(r + "/mot");
    CHECK(l->format == "mot" && l->p.frameCount() == 8 && l->p.tracks().trackCount() == 1 && there(l->p) == "11100011");
    // Where only every third frame was labelled, a gap says nothing.
    put(r + "/sparse/S/gt/gt.txt", "1,1,5,6,20,10,1,1,1\n4,1,5,6,20,10,1,1,1\n7,1,5,6,20,10,1,1,1\n");
    CHECK(there(load(r + "/sparse")->p).startsWith("1111111"));

    // The program's own tracks, out of view for two frames, there and back.
    for (int i = 0; i < 7; ++i)
        colourImage(r + QString("/own/%1.png").arg(i), i);
    for (const ShapeType type : {ShapeType::Rect, ShapeType::Polygon}) {
        Project p;
        QString error;
        CHECK(p.openFolder(r + "/own", &error));
        const int car = p.labelSchema().addClass("car", Qt::red);
        const AnnoShape shape = type == ShapeType::Rect ? AnnoShape::makeRect(QRectF(4, 4, 20, 10), car) : AnnoShape::makePolygon({{4, 4}, {30, 6}, {12, 30}}, car);
        const int id = p.tracks().createTrack(car, type);
        p.tracks().track(id)->setKeyframe(0, shape);
        p.tracks().track(id)->setKeyframe(3, shape, true);
        p.tracks().track(id)->setKeyframe(5, shape);
        p.tracks().track(id)->setKeyframe(6, shape);
        CHECK(there(p) == "1110011");
        ExportOptions o;
        o.emptyFrames = ExportOptions::EmptyFrames::All;
        o.outputDir = r + (type == ShapeType::Rect ? "/out_mot" : "/out_mots");
        CHECK(FormatRegistry::formatById(type == ShapeType::Rect ? "mot" : "mots")->exportDataset(p, o).ok);
        l = load(o.outputDir);
        CHECK(l->p.frameCount() == 7 && l->p.tracks().trackCount() == 1 && there(l->p) == "1110011");
    }
}

// Stopped while a thread was at work, and started again before that one is done.
static void testStoppedAndStartedAgain(const QString &r)
{
    std::printf("-- public datasets: stopped and started again at once\n");
    put(r + "/x.txt", "of somebody");
    PublicDatasetFetch job;
    QStringList said;
    QObject::connect(&job, &PublicDatasetFetch::finished, &job, [&said](bool ok, const QString &error, int) { said << (ok ? "ok" : error.isEmpty() ? "stopped" : "refused"); });
    QSemaphore gate;
    bool wentOn = false;
    job.m_running = true;
    job.aside([&gate] { gate.acquire(); return QString(); }, [&wentOn] { wentOn = true; });
    job.cancel();
    PublicDatasetFetch::Request request;
    request.folder = r;   // not empty, so that it ends as soon as it begins
    job.start(request);
    CHECK(said == QStringList{"stopped"} && job.m_running);
    gate.release();
    QElapsedTimer clock;
    clock.start();
    while (job.m_running && clock.elapsed() < 10000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    CHECK(said == QStringList({"stopped", "refused"}) && !wentOn && !job.m_thread);

    // Stopped once more while it waits: nothing begins.
    job.m_running = true;
    job.aside([&gate] { gate.acquire(); return QString(); }, [&wentOn] { wentOn = true; });
    job.cancel();
    job.start(request);
    job.cancel();
    gate.release();
    while (job.m_thread && clock.elapsed() < 10000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    CHECK(said.mid(2) == QStringList({"stopped", "stopped"}) && !wentOn && !job.m_thread);
}

// Label Studio's template for text in images: one region comes in three results.
static void testLabelStudioRegions(const QString &r)
{
    std::printf("-- Label Studio: several results are one region\n");
    colourImage(r + "/full/k.png", 1);
    put(r + "/full/tasks.json", R"([{"id": 1, "data": {"image": "/data/upload/1/0f3a9c1e-k.png"}, "annotations": [{"was_cancelled": false, "result": [
        {"original_width": 64, "original_height": 48, "value": {"x": 25, "y": 25, "width": 50, "height": 25, "rotation": 0}, "id": "aa", "from_name": "bbox", "to_name": "image", "type": "rectangle"},
        {"original_width": 64, "original_height": 48, "value": {"x": 25, "y": 25, "width": 50, "height": 25, "rotation": 0, "labels": ["Sign"]}, "id": "aa", "from_name": "label", "to_name": "image", "type": "labels"},
        {"original_width": 64, "original_height": 48, "value": {"x": 25, "y": 25, "width": 50, "height": 25, "rotation": 0, "text": ["STOP"]}, "id": "aa", "from_name": "transcription", "to_name": "image", "type": "textarea"},
        {"original_width": 64, "original_height": 48, "value": {"x": 25, "y": 25, "width": 50, "height": 25, "rotation": 0, "choices": ["dirty"]}, "id": "aa", "from_name": "state", "to_name": "image", "type": "choices"},
        {"value": {"choices": ["rain"]}, "id": "bb", "from_name": "weather", "to_name": "image", "type": "choices"},
        {"value": {"text": ["A street."]}, "id": "cc", "from_name": "caption", "to_name": "image", "type": "textarea"}]}]}])");
    auto l = load(r + "/full");
    const auto shapes = l->p.resolvedShapes(0);
    CHECK(l->format == "labelstudio" && shapes.size() == 1 && l->p.labelSchema().classes().size() == 1);
    CHECK(near(shapes.value(0).rect(), QRectF(16, 12, 32, 12)) && cls(l->p, shapes.value(0)) == "Sign" && shapes.value(0).text().kind == ShapeText::Kind::Words && shapes.value(0).text().text == "STOP");
    CHECK(shapes.value(0).attributes().value("state") == "dirty" && l->p.labelSchema().classes().value(0).fields.size() == 1);
    CHECK(tags(l->p, 0) == QStringList{"rain"} && std::as_const(l->p).annotationsAt(0).texts().size() == 1);

    colourImage(r + "/min/k.png", 1);
    put(r + "/min/min.json", R"([{"id": 1, "image": "/data/upload/1/0f3a9c1e-k.png", "annotation_id": 3, "annotator": 1, "lead_time": 2,
        "bbox": [{"x": 25, "y": 25, "width": 50, "height": 25, "rotation": 0, "original_width": 64, "original_height": 48}],
        "label": [{"x": 25, "y": 25, "width": 50, "height": 25, "rotation": 0, "labels": ["Sign"], "original_width": 64, "original_height": 48}]}])");
    l = load(r + "/min");
    CHECK(l->format == "labelstudio" && l->p.resolvedShapes(0).size() == 1 && cls(l->p, l->p.resolvedShapes(0).value(0)) == "Sign" && l->p.labelSchema().classes().size() == 1);
}

// Which images go out: with a class alone where the format has classes of images, and
// without what the review keeps back.
static void testImagesWithClassesAlone(const QString &r)
{
    std::printf("-- images that have only a class, and what the review leaves out\n");
    for (int i = 0; i < 8; ++i)
        colourImage(r + QString("/src/%1.png").arg(i), i);
    Project p;
    QString error;
    CHECK(p.openFolder(r + "/src", &error));
    ImageClassSet classes;
    classes.onlyOne = true;
    const int day = classes.schema.ensureClass("day"), night = classes.schema.ensureClass("night");
    p.setImageClasses(classes);
    for (int f = 0; f < 6; ++f) {
        FrameAnnotations a;
        a.setImageClasses({f % 2 ? night : day});
        if (f == 1) a.setStatus(ReviewStatus::NeedsFix);
        if (f == 2 || f == 3) a.setStatus(ReviewStatus::Checked);
        if (f == 5) a.setLeftOut(true, "blurred");
        p.setAnnotations(f, a);
    }
    FrameAnnotations told;   // a caption is no class: only Label Studio takes it
    ImageText caption;
    caption.text = "A street.";
    told.setTexts({caption});
    p.setAnnotations(6, told);
    for (const char *id : {"classification", "cvat", "labelstudio", "bdd100k", "supervisely", "labelbox"}) {
        const IDatasetFormat *format = FormatRegistry::formatById(id);
        const auto images = [&](const char *folder, const std::function<void(ExportOptions *)> &change) {
            ExportOptions o;
            o.outputDir = r + "/" + id + "_" + folder;
            change(&o);
            const IoReport report = format->exportDataset(p, o);
            if (!report.ok) std::printf("   %s: %s\n", id, qPrintable(report.error));
            return report.frames;
        };
        const int captions = QLatin1String(id) == QLatin1String("labelstudio") ? 1 : 0;
        CHECK(images("usual", [](ExportOptions *) {}) == 4 + captions);                                          // 0, 2, 3, 4
        CHECK(images("fix", [](ExportOptions *o) { o->leaveOutNeedsFix = false; }) == 5 + captions);
        CHECK(images("checked", [](ExportOptions *o) { o->onlyChecked = true; }) == 2);
        CHECK(images("second", [](ExportOptions *o) { o->everyNth = 2; }) == 3 + captions);                       // 0, 2, 4 and 6
        if (QLatin1String(id) != QLatin1String("classification")) {
            auto l = load(r + "/" + id + "_usual");
            CHECK(l->format == id && tags(l->p, frame(l->p, "2.png")) == QStringList{"day"} && tags(l->p, frame(l->p, "3.png")) == QStringList{"night"});
        }
    }
    // Formats without classes of images still leave these images out.
    ExportOptions o;
    o.outputDir = r + "/kitti";
    CHECK(!FormatRegistry::formatById("kitti")->exportDataset(p, o).ok);
}

// A photo that is stored on its side and says so: its labels are those of the upright picture.
static void testPhotosOfPhones(const QString &r)
{
    std::printf("-- photos that say how they are to be turned\n");
    QImage stored(64, 48, QImage::Format_RGB32);
    stored.fill(Qt::darkGreen);
    QByteArray jpeg;
    { QBuffer buffer(&jpeg); buffer.open(QIODevice::WriteOnly); stored.save(&buffer, "JPG"); }
    // Right after the first two bytes: "turn it by a quarter, clockwise".
    jpeg.insert(2, QByteArray::fromHex("ffe1002245786966000049492a000800000001001201030001000000060000000000" "0000"));
    put(r + "/src/a.jpg", jpeg);
    Project p;
    QString error;
    CHECK(p.openFolder(r + "/src", &error) && p.frameSize(0) == QSize(48, 64));
    const QRectF box(4, 30, 20, 30);
    FrameAnnotations a;
    a.addShape(AnnoShape::makeRect(box, p.labelSchema().addClass("car", Qt::red)));
    p.setAnnotations(0, a);
    for (const char *id : {"openimages", "tfrecord"}) {
        ExportOptions o;
        o.outputDir = r + "/" + id;
        CHECK(FormatRegistry::formatById(id)->exportDataset(p, o).ok);
        auto l = load(o.outputDir);
        CHECK(l->format == id && l->p.frameSize(0) == QSize(48, 64) && near(l->p.resolvedShapes(0).value(0).rect(), box, 0.1));
        if (QLatin1String(id) == QLatin1String("tfrecord")) {
            const QImageReader taken(l->p.framePath(0));
            CHECK(taken.transformation() == QImageIOHandler::TransformationNone && taken.size() == QSize(48, 64));
        }
    }

    // As others write such a record: the box is on the image as it is stored.
    const auto varint = [](quint64 value) { QByteArray out; do { out.append(char((value & 0x7f) | (value > 0x7f ? 0x80 : 0))); value >>= 7; } while (value); return out; };
    const auto field = [&varint](int number, const QByteArray &content) { return varint(quint64(number) << 3 | 2) + varint(quint64(content.size())) + content; };
    const auto feature = [&field](const char *name, int kind, const QByteArray &list) { return field(1, field(1, name) + field(2, field(kind, field(1, list)))); };
    const auto one = [&feature](const char *name, float value) { QByteArray bytes(4, 0); qToLittleEndian(value, bytes.data()); return feature(name, 2, bytes); };
    const QByteArray record = field(1, feature("image/encoded", 1, jpeg) + feature("image/filename", 1, "b.jpg") + feature("image/width", 3, varint(64)) + feature("image/height", 3, varint(48))
                                           + one("image/object/bbox/xmin", 0.25f) + one("image/object/bbox/xmax", 0.5f) + one("image/object/bbox/ymin", 0.0f) + one("image/object/bbox/ymax", 0.25f)
                                           + feature("image/object/class/text", 1, "car"));
    QByteArray head(12, 0);
    qToLittleEndian<quint64>(quint64(record.size()), head.data());
    qToLittleEndian<quint32>(MoreFormats::maskedCrc32c(head.left(8)), head.data() + 8);
    put(r + "/others/train.tfrecord", head + record + QByteArray(4, 0));
    auto l = load(r + "/others");
    // 16 to 32 from the left and 0 to 12 from the top come to the upper right, 16 to 32 down.
    CHECK(l->p.frameSize(0) == QSize(48, 64) && near(l->p.resolvedShapes(0).value(0).rect(), QRectF(36, 16, 12, 16), 0.1));
}

// Pictures that number the objects, as Cityscapes and KITTI write them.
static void testInstancePictures(const QString &r)
{
    std::printf("-- masks that number the objects: Cityscapes and KITTI\n");
    const auto picture = [](const QString &path, const QVector<QPair<QRect, int>> &areas) {
        QImage image(64, 48, QImage::Format_Grayscale16);
        image.fill(0);
        for (const auto &[area, value] : areas)
            for (int y = area.top(); y <= area.bottom(); ++y)
                for (int x = area.left(); x <= area.right(); ++x)
                    reinterpret_cast<quint16 *>(image.scanLine(y))[x] = quint16(value);
        QDir().mkpath(QFileInfo(path).path());
        CHECK(image.save(path));
    };
    const QRect road(0, 30, 64, 18), first(5, 5, 12, 10), second(25, 5, 12, 10), many(45, 5, 12, 10), edge(0, 0, 64, 2);
    const auto found = [](const Loaded &l) {
        QMap<QString, int> count;
        for (const AnnoShape &s : l.p.resolvedShapes(0))
            ++count[cls(l.p, s) + (s.attributes().value(ShapeAttribute::kCrowd).toInt() == 1 ? " (crowd)" : "")];
        return count;
    };
    const QMap<QString, int> wanted{{"road", 1}, {"car", 2}, {"person (crowd)", 1}};

    colourImage(r + "/city/leftImg8bit/train/aachen/aachen_0_1_leftImg8bit.png", 1);
    picture(r + "/city/gtFine/train/aachen/aachen_0_1_gtFine_instanceIds.png", {{road, 7}, {first, 26000}, {second, 26001}, {many, 24}, {edge, 3}});
    // The same without the objects, which stays what is opened first.
    QImage classes(64, 48, QImage::Format_Grayscale8);
    classes.fill(7);
    CHECK(classes.save(r + "/city/gtFine/train/aachen/aachen_0_1_gtFine_labelIds.png"));
    auto l = load(r + "/city");
    int instances = -1;
    for (int i = 0; i < l->found.sources.size(); ++i)
        instances = l->found.sources[i].formatId == "instancemasks" ? i : instances;
    CHECK(l->format == "masks" && instances > 0);
    if (instances > 0) {
        l = load(r + "/city", instances);
        CHECK(l->read.ok && l->p.frameCount() == 1 && l->p.frameLabel(0).endsWith("_leftImg8bit.png") && found(*l) == wanted);
    }

    for (const char *folder : {"image_2", "semantic_rgb"})
        colourImage(r + QString("/kitti/training/%1/000000_10.png").arg(folder), 2);
    CHECK(QDir().mkpath(r + "/kitti/training/semantic") && classes.save(r + "/kitti/training/semantic/000000_10.png"));
    picture(r + "/kitti/training/instance/000000_10.png", {{road, 7 * 256}, {first, 26 * 256 + 1}, {second, 26 * 256 + 2}, {many, 24 * 256}, {edge, 3 * 256}});
    l = load(r + "/kitti");
    CHECK(l->format == "instancemasks" && l->p.framePath(0).contains("image_2") && found(*l) == wanted);
}

// YOLO's turned boxes: out, back, and out again.
static void testTurnedBoxes(const QString &r)
{
    std::printf("-- YOLO: turned boxes come back turned\n");
    colourImage(r + "/src/a.png", 1, 200, 160);
    Project p;
    QString error;
    CHECK(p.openFolder(r + "/src", &error));
    const int ship = p.labelSchema().addClass("ship", Qt::red);
    const QVector<double> angles{30, 90, 135, 200, 330};
    FrameAnnotations a;
    for (double angle : angles) {
        AnnoShape box = AnnoShape::makeRect(QRectF(70, 70, 60, 20), ship);
        box.setRotation(angle);
        a.addShape(box);
    }
    a.addShape(AnnoShape::makePolygon({{20, 10}, {60, 30}, {50, 50}, {10, 30}, {15, 20}}, ship));       // within a box turned by about 27 degrees
    a.addShape(AnnoShape::makePolygon({{100, 100}, {160, 104}, {150, 150}, {96, 140}}, ship));         // four corners, but no box
    p.setAnnotations(0, a);
    ExportOptions o;
    o.outputDir = r + "/obb";
    o.task = DatasetTask::OrientedDetection;
    const IoReport report = FormatRegistry::formatById("yolo")->exportDataset(p, o);
    CHECK(report.ok && report.shapes == 7 && report.toText().contains("2 outline(s)"));
    auto l = load(o.outputDir);
    const auto back = l->p.resolvedShapes(0);
    CHECK(l->format == "yolo" && back.size() == 7);
    for (int i = 0; i < std::min(angles.size(), back.size()); ++i) {
        const double off = std::remainder(back[i].rotation() - angles[i], 360.0);
        // One that stands on its side is an upright box, as before.
        const bool upright = angles[i] == 90 && !back[i].isRotated() && near(back[i].rect(), QRectF(90, 50, 20, 60), 0.1);
        CHECK(back[i].type() == ShapeType::Rect && (upright || (std::abs(off) < 0.1 && near(back[i].rect(), QRectF(70, 70, 60, 20), 0.1))));
    }
    const QByteArray rows = bytesOf(o.outputDir + "/labels/train/a.txt");
    o.outputDir = r + "/again";
    CHECK(FormatRegistry::formatById("yolo")->exportDataset(l->p, o).ok);
    const auto first = [](const QByteArray &text) { QVector<double> numbers; for (const QByteArray &one : text.left(text.indexOf('\n')).split(' ')) numbers << one.toDouble(); return numbers; };
    const QVector<double> before = first(rows), after = first(bytesOf(o.outputDir + "/labels/train/a.txt"));
    CHECK(before.size() == 9 && after.size() == 9 && std::equal(before.begin(), before.end(), after.begin(), [](double x, double y) { return std::abs(x - y) < 1e-5; }));

    // Outlines of four corners stay what they are.
    CHECK(!ImageObject::asTurnedBox(a.shapes()[6]) && !ImageObject::asTurnedBox(AnnoShape::makePolygon({{0.1, 0.1}, {0.5, 0.2}, {0.4, 0.6}, {0.0, 0.5}}, ship)));
    CHECK(!ImageObject::asTurnedBox(AnnoShape::makePolygon({{10, 10}, {50, 20}, {60, 60}, {20, 50}}, ship)));    // a rhombus
}

// What was written and not read, or read and not written.
static void testNothingLostOnTheWay(const QString &r)
{
    std::printf("-- LabelMe, CVAT, COCO, MOTS: what an export writes comes back\n");
    colourImage(r + "/src/a.png", 1, 100, 80);
    Project p;
    QString error;
    CHECK(p.openFolder(r + "/src", &error));
    const int car = p.labelSchema().addClass("car", Qt::red);
    p.labelSchema().setClassFields(car, {ClassField{"colour", ClassField::Kind::Text, {}, false, {}}});
    AnnoShape box = AnnoShape::makeRect(QRectF(30, 30, 40, 10), car), outline = AnnoShape::makePolygon({{5, 5}, {25, 5}, {15, 25}}, car);
    box.setRotation(25);
    box.setAttributes({{"difficult", 1}, {kOccludedAttribute, true}, {"colour", "blue"}, {kOrderAttribute, 3}});
    FrameAnnotations a;
    a.addShape(box);
    a.addShape(outline);
    a.setLinks({{outline.id(), box.id(), "beside"}});
    p.setAnnotations(0, a);

    const auto there = [&](const char *id, DatasetTask task = DatasetTask::Detection) {
        ExportOptions o;
        o.outputDir = r + "/" + id;
        o.task = task;
        CHECK(FormatRegistry::formatById(id)->exportDataset(p, o).ok);
        return load(o.outputDir);
    };
    auto l = there("labelme");
    AnnoShape back = l->p.resolvedShapes(0).value(0);
    CHECK(back.type() == ShapeType::Rect && std::abs(back.rotation() - 25) < 0.1 && near(back.rect(), QRectF(30, 30, 40, 10), 0.1));
    CHECK(back.attributes().value("difficult").toInt() == 1 && back.attributes().value(kOccludedAttribute).toBool() && !back.attributes().contains(kTruncatedAttribute));
    CHECK(back.attributes().value("colour") == "blue" && back.order() == 3 && !back.attributes().contains(kShapeTypeAttribute));
    CHECK(l->p.resolvedShapes(0).value(1).type() == ShapeType::Polygon && l->p.resolvedShapes(0).value(1).attributes().isEmpty());

    l = there("cvat");
    CHECK(l->p.resolvedShapes(0).value(0).order() == 3 && l->p.resolvedShapes(0).value(1).attributes().isEmpty());

    l = there("coco", DatasetTask::Segmentation);
    const QVector<ShapeLink> links = std::as_const(l->p).annotationsAt(0).links();
    const auto shapes = l->p.resolvedShapes(0);
    CHECK(shapes.size() == 2 && links.size() == 1 && links.value(0) == (ShapeLink{shapes.value(1).id(), shapes.value(0).id(), "beside"}));

    // Ten classes, with a track, a loose outline and a crowd of the last one.
    Project many;
    CHECK(many.openFolder(r + "/src", &error));
    int last = -1;
    for (int i = 1; i <= 10; ++i)
        last = many.labelSchema().addClass(QString("class %1").arg(QChar('a' + i - 1)), Qt::red);
    const int track = many.tracks().createTrack(last, ShapeType::Polygon);
    many.tracks().track(track)->setKeyframe(0, AnnoShape::makePolygon({{5, 5}, {25, 5}, {15, 25}}, last));
    AnnoShape loose = AnnoShape::makePolygon({{40, 5}, {60, 5}, {50, 25}}, last), crowd = AnnoShape::makePolygon({{5, 40}, {60, 40}, {30, 70}}, last);
    crowd.setAttribute(ShapeAttribute::kCrowd, 1);
    FrameAnnotations three;
    three.addShape(loose);
    three.addShape(crowd);
    many.setAnnotations(0, three);
    ExportOptions o;
    o.outputDir = r + "/mots";
    CHECK(FormatRegistry::formatById("mots")->exportDataset(many, o).ok);
    l = load(o.outputDir);
    int named = 0, ignored = 0;
    for (const AnnoShape &s : l->p.resolvedShapes(0)) {
        named += cls(l->p, s) == "class j" ? 1 : 0;
        ignored += s.attributes().value(ShapeAttribute::kCrowd).toInt() == 1 ? 1 : 0;
    }
    CHECK(l->p.resolvedShapes(0).size() == 3 && named == 2 && ignored == 1);
}

// Pictures of labels are called like the images. Opened as images, these folders are taken.
static void testLabelPicturesBesideOriginals(const QString &r)
{
    std::printf("-- pictures of labels never replace the images of the project\n");
    const struct { const char *id, *folder; } all[] = {{"masks", "masks/train"}, {"instancemasks", "instances"}, {"cocopanoptic", "annotations/panoptic_train"}};
    for (const auto &one : all) {
        const QString out = r + "/" + one.id, folder = out + "/" + one.folder;
        for (int i = 0; i < 3; ++i)
            colourImage(folder + QString("/%1.png").arg(i), i);
        const auto before = filesOf(folder);
        Project p;
        followed(&p, folder);
        ExportOptions o;
        o.outputDir = out;
        o.task = DatasetTask::Segmentation;
        o.replacePreviousExport = true;
        const IoReport refused = FormatRegistry::formatById(one.id)->exportDataset(p, o);
        CHECK(!refused.ok && refused.error.contains("another folder") && filesOf(folder) == before);
        o.outputDir = out + "/new";
        CHECK(FormatRegistry::formatById(one.id)->exportDataset(p, o).ok && filesOf(folder) == before);
    }
}

static void testFaithful(const QString &r)
{
    testSequencesKeepOriginals(r + "/seq");
    testObjectsInPieces(r + "/pieces");
    testPeopleOfPoseDatasets(r + "/pose");
    testMarksOfFaces(r + "/faces");
    testDataYaml(r + "/yaml");
    testIdsAndHostileFiles(r + "/ids");
    testObjectsThatReturn(r + "/away");
    testStoppedAndStartedAgain(r + "/again");
    testLabelStudioRegions(r + "/ls");
    testImagesWithClassesAlone(r + "/classes");
    testPhotosOfPhones(r + "/turned");
    testInstancePictures(r + "/instances");
    testTurnedBoxes(r + "/obb");
    testNothingLostOnTheWay(r + "/kept");
    testLabelPicturesBesideOriginals(r + "/beside");
}
