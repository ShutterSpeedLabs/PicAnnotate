// Scores of detectors, kept runs, least sure images, and two sets of labels.
#include "ai/exampledetector.h"
#include "ai/labelcomparison.h"
#include "io/cocorle.h"
#include "io/detectionscores.h"
#include "io/framenames.h"
#include "io/leastsure.h"
#include "io/modelruns.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

static DetectionScores::Found foundAt(int frame, int label, double x, double y, double w, double h, double score)
{
    DetectionScores::Found one;
    one.frame = frame;
    one.labelId = label;
    one.box = QRectF(x, y, w, h);
    one.score = score;
    return one;
}

static bool nearly(double a, double b, double by = 1e-6)
{
    return std::fabs(a - b) < by;
}

static void plainImages(const QString &folder, int count, QSize size = QSize(640, 480))
{
    QDir().mkpath(folder);
    QImage image(size, QImage::Format_RGB32);
    image.fill(QColor(60, 70, 80));
    for (int i = 0; i < count; ++i)
        image.save(QStringLiteral("%1/img%2.png").arg(folder).arg(i, 3, 10, QLatin1Char('0')));
}

static void testScores(const QString &tmp)
{
    std::printf("-- scores of a detector\n");
    using namespace DetectionScores;
    plainImages(tmp + "/scores", 4);
    Project project;
    QString error;
    CHECK(project.openFolder(tmp + "/scores", &error));
    const int car = project.labelSchema().addClass("car", Qt::red);
    const int bus = project.labelSchema().addClass("bus", Qt::blue);
    const int bird = project.labelSchema().addClass("bird", Qt::green);
    const auto put = [&project](int frame, int label, const QRectF &box, bool crowd = false) {
        FrameAnnotations all = project.annotationsAt(frame);
        AnnoShape shape = AnnoShape::makeRect(box, label);
        if (crowd)
            shape.setAttribute(QLatin1String(ShapeAttribute::kCrowd), 1);
        all.addShape(shape);
        project.setAnnotations(frame, all);
    };
    put(0, car, QRectF(100, 100, 100, 100));
    put(0, car, QRectF(300, 100, 100, 100));
    put(1, car, QRectF(100, 100, 100, 100));
    put(1, bus, QRectF(300, 100, 200, 100));
    put(2, car, QRectF(10, 10, 20, 20));
    put(3, car, QRectF(0, 0, 400, 400), true);

    // Everything right, with the boxes as they are.
    QVector<Found> all{foundAt(0, car, 100, 100, 100, 100, 0.9), foundAt(0, car, 300, 100, 100, 100, 0.8), foundAt(1, car, 100, 100, 100, 100, 0.7),
                       foundAt(1, bus, 300, 100, 200, 100, 0.9), foundAt(2, car, 10, 10, 20, 20, 0.6)};
    Result r = compute(project, all, {0, 1, 2, 3});
    CHECK(r.finished && r.images == 4 && r.labelled == 5 && nearly(r.ap, 1.0) && nearly(r.ap50, 1.0) && nearly(r.small, 1.0) && r.mistakes.isEmpty());
    CHECK(r.classes.size() == 2 && r.classes[0].labelId == car && r.classes[0].labelled == 4 && r.classes[0].right == 4 && r.classes[0].missed == 0);
    CHECK(r.table[0][0] == 4 && r.table[1][1] == 1 && r.table[2][0] == 0);

    // What lies in a crowd neither helps nor hurts.
    r = compute(project, all + QVector<Found>{foundAt(3, car, 50, 50, 80, 80, 0.95), foundAt(3, car, 200, 50, 80, 80, 0.94)}, {0, 1, 2, 3});
    CHECK(nearly(r.ap, 1.0) && r.mistakes.isEmpty());

    // One wrong first: precision 1/2, 2/3 ... at the recalls; by hand after COCO's rule.
    QVector<Found> some{foundAt(0, car, 500, 300, 50, 50, 0.95), all[0], all[1]};
    r = compute(project, some, {0, 1, 2, 3});
    // Two of four found, the best precision from there on is 2/3: 51 of 101 recalls.
    CHECK(nearly(r.of(car)->ap50, 51.0 / 101.0 * 2.0 / 3.0) && nearly(r.of(bus)->ap, 0.0));
    CHECK(r.count(Mistake::Kind::Missed) == 3 && r.count(Mistake::Kind::NothingThere) == 1);

    // Boxes a little off: right at 0.5 and wrong at 0.75. Overlap of 80 of 120: 0.667.
    r = compute(project, {foundAt(1, bus, 340, 100, 200, 100, 0.9)}, {1});
    CHECK(nearly(r.of(bus)->ap50, 1.0) && nearly(r.of(bus)->ap75, 0.0) && nearly(r.of(bus)->ap, 0.4));

    // Every kind of mistake.
    const QVector<Found> wrong{foundAt(0, car, 100, 100, 100, 100, 0.9), foundAt(0, car, 103, 100, 100, 100, 0.8),   // twice
                               foundAt(0, bus, 300, 100, 100, 100, 0.9),                                             // another class
                               foundAt(1, car, 160, 100, 100, 100, 0.9),                                             // beside it
                               foundAt(1, bird, 500, 400, 50, 50, 0.9), foundAt(1, -1, 0, 0, 10, 10, 0.9)};
    Options options;
    options.threshold = 0.5;
    r = compute(project, wrong, {0, 1, 2}, options);
    CHECK(r.unknown == 1 && r.count(Mistake::Kind::Doubled) == 1 && r.count(Mistake::Kind::OtherClass) == 1
          && r.count(Mistake::Kind::Place) == 1 && r.count(Mistake::Kind::NothingThere) == 1 && r.count(Mistake::Kind::Missed) == 3);
    const int carAt = 0, busAt = 1;
    CHECK(r.table[carAt][busAt] == 1 && r.table[carAt][carAt] == 1 && r.table[carAt].last() == 2 && r.classes[2].name == "bird" && r.classes[2].ap < 0);
    CHECK(r.of(car)->right == 1 && r.of(car)->wrong == 2 && r.of(car)->missed == 3);
    CHECK(r.mistakesByFrame().value(0) == 2 && !r.mistakes.first().found.box.isNull());
    // Scores below the threshold do not count there.
    options.threshold = 0.85;
    CHECK(compute(project, wrong, {0, 1, 2}, options).count(Mistake::Kind::Doubled) == 0);
    // Classes that a model cannot know are left out, and said.
    options.classes = {car};
    r = compute(project, all, {0, 1, 2}, options);
    CHECK(nearly(r.ap, 1.0) && r.notKnown == QStringList{"bus"} && r.classes.size() == 1);
    // The best threshold leaves out what is mostly wrong.
    QVector<Found> noisy = all;
    for (int i = 0; i < 20; ++i)
        noisy.append(foundAt(i % 3, car, 400 + 5 * i, 300, 30, 40, 0.3));
    r = compute(project, noisy, {0, 1, 2});
    CHECK(r.threshold > 0.3 && r.threshold <= 0.6 && r.of(car)->bestThreshold == 0.6 && nearly(r.of(car)->bestF1, 1.0));
    CHECK(toCsv(r).contains("car,4,1.0000,1.0000"));

    // Outlines: the same box, and 63 % of its pixels.
    FrameAnnotations outline;
    outline.addShape(AnnoShape::makePolygon({{100, 100}, {200, 100}, {200, 200}, {100, 200}}, car));
    project.setAnnotations(2, outline);
    Found triangle = foundAt(2, car, 100, 100, 100, 100, 0.9);
    triangle.outline = {{100, 100}, {200, 100}, {200, 200}, {174, 200}};
    options = Options();
    CHECK(nearly(compute(project, {triangle}, {2}, options).ap, 1.0));
    options.byOutline = true;
    CHECK(nearly(compute(project, {triangle}, {2}, options).ap, 0.3));   // right at 0.5, 0.55 and 0.6
    // Two parts of one object are one label.
    FrameAnnotations parts;
    for (const QRectF &box : {QRectF(100, 100, 40, 100), QRectF(160, 100, 40, 100)}) {
        AnnoShape part = AnnoShape::makePolygon({box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft()}, car);
        part.setAttribute(QLatin1String(ShapeAttribute::kObjectGroup), "a");
        parts.addShape(part);
    }
    project.setAnnotations(2, parts);
    CHECK(nearly(compute(project, {foundAt(2, car, 100, 100, 100, 100, 0.9)}, {2}).ap, 1.0));
    // By outline each part counts for itself, and nothing between them: the pole is not the car.
    Found halves = foundAt(2, car, 100, 100, 100, 100, 0.9);
    halves.outline = joined({{{100, 100}, {140, 100}, {140, 200}, {100, 200}}, {{160, 100}, {200, 100}, {200, 200}, {160, 200}}});
    CHECK(nearly(compute(project, {halves}, {2}, options).ap, 1.0));
    CHECK(nearly(compute(project, {foundAt(2, car, 100, 100, 100, 100, 0.9)}, {2}, options).ap, 0.7));   // 0.8 of the box
    // Three parts, and the size of them all together: 27 x 27 is small, the box around them is not.
    FrameAnnotations three;
    QVector<QVector<QPointF>> rings;
    for (const QPointF &at : {QPointF(300, 100), QPointF(360, 100), QPointF(330, 160)}) {
        rings.append({at, at + QPointF(9, 0), at + QPointF(9, 27), at + QPointF(0, 27)});
        AnnoShape part = AnnoShape::makePolygon(rings.last(), car);
        part.setAttribute(QLatin1String(ShapeAttribute::kObjectGroup), "b");
        three.addShape(part);
    }
    project.setAnnotations(2, three);
    Found those = foundAt(2, car, 300, 100, 69, 87, 0.9);
    those.outline = joined(rings);
    r = compute(project, {those}, {2}, options);
    CHECK(nearly(r.ap, 1.0) && nearly(r.small, 1.0) && r.medium < 0);

    // ---- files of other programs ----------------------------------------------------------
    std::printf("-- results of other programs, kept runs, least sure images\n");
    const auto write = [](const QString &path, const QByteArray &text) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        CHECK(file.open(QIODevice::WriteOnly) && file.write(text) == text.size());
    };
    QList<int> frames;
    write(tmp + "/r.json", R"([{"image_id": 1, "category_id": 1, "bbox": [100, 100, 100, 100], "score": 0.9}, {"image_id": 2, "category_id": 2, "bbox": [300, 100, 200, 100], "score": 0.8}])");
    QVector<Found> found = read(project, tmp + "/r.json", &frames, &error);
    CHECK(found.size() == 2 && frames == QList<int>({0, 1}) && found[0].labelId == car && found[1].labelId == bus && found[1].box == QRectF(300, 100, 200, 100));
    write(tmp + "/names.json", R"({"images": [{"id": 7, "file_name": "x/img002.jpg"}, {"id": 8, "file_name": "img003.png"}], "categories": [{"id": 5, "name": "BUS"}],
        "annotations": [{"image_id": 7, "category_id": 5, "bbox": [1, 2, 3, 4], "score": 0.5}, {"image_id": 99, "category_id": 5, "bbox": [1, 2, 3, 4]}]})");
    found = read(project, tmp + "/names.json", &frames, &error);
    CHECK(found.size() == 1 && found[0].frame == 2 && found[0].labelId == bus && frames == QList<int>({2, 3}));
    write(tmp + "/yolo/labels/img000.txt", "0 0.25 0.25 0.5 0.5 0.75\n1 0.1 0.1 0.2 0.1 0.2 0.2 0.6\n");
    found = read(project, tmp + "/yolo", &frames, &error);
    CHECK(found.size() == 2 && found[0].box == QRectF(0, 0, 320, 240) && nearly(found[0].score, 0.75) && found[1].outline.size() == 3 && found[1].labelId == bus);
    write(tmp + "/plain/img000.txt", "0 0.25 0.25 0.5 0.5\n");
    error.clear();
    CHECK(read(project, tmp + "/plain", &frames, &error).isEmpty() && error.contains("scores"));
    error.clear();
    CHECK(read(project, tmp + "/nowhere.json", &frames, &error).isEmpty() && !error.isEmpty());

    // ---- which images a file is about -------------------------------------------------------
    {
        const QString folder = tmp + "/coco names";
        QDir().mkpath(folder);
        QStringList names;
        for (int number : {139, 285, 632, 724, 776, 785})
            names << QString("%1.png").arg(number, 12, 10, QChar('0'));
        for (const QString &name : std::as_const(names)) {
            QImage image(64, 48, QImage::Format_RGB32);
            image.fill(Qt::gray);
            CHECK(image.save(folder + '/' + name));
        }
        Project set;
        CHECK(set.openFolder(folder, &error) && set.frameCount() == 6);
        const int thing = set.labelSchema().addClass("thing", Qt::red);
        DatasetSplit split;
        split.val = 0.5;
        for (int f = 0; f < 6; ++f) {
            FrameAnnotations a;
            a.addShape(AnnoShape::makeRect(QRectF(5, 5, 20, 20), thing));
            a.setBoxesComplete(f != 5);
            set.setAnnotations(f, a);
            split.frames.insert(f, f < 2 ? DatasetPart::Train : DatasetPart::Val);
        }
        set.setDatasetSplit(split);
        // Numbers are those in the names. On 724 and 776 nothing was found, which counts, but not
        // what trains, and not 785, where nobody has said that all is labelled.
        write(tmp + "/numbers.json", R"([{"image_id": 632, "category_id": 1, "bbox": [5, 5, 20, 20], "score": 0.9}, {"image_id": 4000, "category_id": 1, "bbox": [5, 5, 20, 20], "score": 0.9}])");
        QStringList notes;
        error.clear();
        QVector<Found> read1 = read(set, tmp + "/numbers.json", &frames, &error, &notes);
        CHECK(error.isEmpty() && read1.size() == 1 && read1[0].frame == 2 && frames == QList<int>({2, 3, 4}));
        CHECK(notes.size() == 3 && notes.join(' ').contains("1 result(s)") && notes.join(' ').contains("632"));
        // The same for a folder of text files, of which one is a stranger.
        write(tmp + "/val/000000000724.txt", "0 0.25 0.25 0.5 0.5 0.75\n");
        write(tmp + "/val/other.txt", "0 0.25 0.25 0.5 0.5 0.75\n");
        notes.clear();
        CHECK(read(set, tmp + "/val", &frames, &error, &notes).size() == 1 && frames == QList<int>({2, 3, 4}) && notes.join(' ').contains("1 file(s)"));
        // A mask in runs, as pycocotools writes it: two blocks with a gap between them.
        QByteArray mask(64 * 48, 0);
        for (int y = 10; y < 20; ++y) {
            for (int x : {5, 6, 7, 8, 15, 16, 17, 18})
                mask[y * 64 + x] = 1;
        }
        const QVector<quint32> runs = CocoRle::fromMask(mask, 64, 48);
        QJsonArray plain;
        for (quint32 run : runs)
            plain.append(int(run));
        const auto result = [](const QJsonValue &counts) {
            return QJsonDocument(QJsonArray{QJsonObject{{"image_id", 139}, {"category_id", 1}, {"score", 0.9}, {"bbox", QJsonArray{5, 10, 14, 10}},
                                                        {"segmentation", QJsonObject{{"size", QJsonArray{48, 64}}, {"counts", counts}}}}}).toJson();
        };
        for (const QJsonValue &counts : {QJsonValue(CocoRle::encodeCompressed(runs)), QJsonValue(plain)}) {
            write(tmp + "/masks.json", result(counts));
            read1 = read(set, tmp + "/masks.json", &frames, &error);
            CHECK(read1.size() == 1 && read1[0].frame == 0);
            QImage painted(64, 48, QImage::Format_Grayscale8);
            painted.fill(0);
            {
                QPainter p(&painted);
                p.setPen(Qt::NoPen);
                p.setBrush(Qt::white);
                p.drawPolygon(QPolygonF(read1.value(0).outline), Qt::OddEvenFill);
            }
            int off = 0;
            for (int y = 0; y < 48; ++y) {
                for (int x = 0; x < 64; ++x)
                    off += (qGray(painted.pixel(x, y)) > 127) != (mask.at(y * 64 + x) == 1) ? 1 : 0;
            }
            CHECK(off == 0);
        }
        write(tmp + "/masks.json", result("!broken"));
        notes.clear();
        CHECK(read(set, tmp + "/masks.json", &frames, &error, &notes).size() == 1 && notes.join(' ').contains("1 mask(s)"));
    }

    // Names that every sequence has: the folders say which one is meant.
    {
        const FrameNames names({"set00/V000/I00000.jpg", "set00/V001/I00000.jpg", "set01/V000/I00000.jpg", "set01/V000/view.2.jpg"});
        CHECK(names.find("set00/V001/I00000.jpg") == 1 && names.find("D:/other/set01/V000/I00000.JPG") == 2);
        CHECK(names.find("I00000.jpg") == FrameNames::kSeveral && names.find("V000/I00000.jpg") == FrameNames::kSeveral);
        CHECK(names.find("set00/V001/I00000.txt") == FrameNames::kNone && names.find("set00/V001/I00000.txt", true) == 1);
        CHECK(names.find("somewhere/view.2", true) == 3 && names.find("view.3", true) == FrameNames::kNone);
    }

    // ---- kept runs ------------------------------------------------------------------------
    ModelRun run;
    run.name = "a model";
    run.found = all;
    run.found[0].outline = {{1, 1}, {5, 1}, {5, 5}};
    run.frames = {0, 1, 2};
    run.known = {car, bus};
    CHECK(ModelRuns::save(project, &run) && !run.id.isEmpty());
    const QVector<ModelRun> runs = ModelRuns::list(project);
    CHECK(runs.size() == 1 && runs[0].id == run.id && runs[0].name == "a model" && runs[0].frames.size() == 3 && runs[0].found.isEmpty());
    ModelRun back = ModelRuns::load(project, run.id);
    CHECK(back.found.size() == 5 && back.found[0].outline.size() == 3 && back.found[3].labelId == bus && back.known == run.known && nearly(back.found[4].score, 0.6));
    CHECK(ModelRuns::load(project, "../../x").isEmpty() && ModelRuns::load(project, "nothing").isEmpty());
    ModelRuns::remove(project, run.id);
    CHECK(ModelRuns::list(project).isEmpty());

    // ---- least sure -------------------------------------------------------------------------
    QString why;
    CHECK(LeastSure::ofImage(project, {foundAt(0, car, 0, 0, 50, 50, 0.99)}, 0.5) < 0.01);
    CHECK(LeastSure::ofImage(project, {foundAt(0, car, 0, 0, 50, 50, 0.5)}, 0.5, &why) > 0.6 && why == "car 0.50");
    const double two = LeastSure::ofImage(project, {foundAt(0, car, 0, 0, 50, 50, 0.9), foundAt(0, bus, 1, 0, 50, 50, 0.88)}, 0.5, &why);
    CHECK(two > 0.5 && why.contains("car") && why.contains("bus"));
    plainImages(tmp + "/many", 60);
    Project many;
    CHECK(many.openFolder(tmp + "/many", &error));
    QVector<Found> doubts;
    QList<int> everything;
    for (int i = 0; i < 60; ++i) {
        everything << i;
        doubts << foundAt(i, -1, 0, 0, 50, 50, i < 20 ? 0.5 : i == 50 ? 0.55 : 0.97);
    }
    const QVector<LeastSure::Image> order = LeastSure::order(many, doubts, everything, 0.5);
    CHECK(order.size() == 60 && order[0].frame < 20);
    QSet<int> firsts;
    for (int i = 0; i < 4; ++i)
        firsts.insert(order[i].frame);
    CHECK(firsts.contains(50));   // not twenty neighbours first
    CHECK(LeastSure::order(many, doubts, everything, 0.5, [](int, int) { return 0.0; })[1].frame < 20);
}

// Random labels and results, for tests/scripts/check_scores.py to have pycocotools score.
static void writeScores(const QString &folder)
{
    using namespace DetectionScores;
    plainImages(folder + "/images", 40);
    Project project;
    QString error;
    CHECK(project.openFolder(folder + "/images", &error));
    std::mt19937 random(7);
    const auto number = [&random](double from, double to) { return std::uniform_real_distribution<double>(from, to)(random); };
    QVector<int> labels;
    for (const char *name : {"a", "b", "c"})
        labels << project.labelSchema().addClass(name, Qt::red);
    QJsonArray images, annotations, categories, results;
    QVector<Found> found;
    QList<int> frames;
    for (int i = 0; i < 3; ++i)
        categories.append(QJsonObject{{"id", i + 1}, {"name", QString(QChar('a' + i))}});
    const auto boxJson = [](const QRectF &b) { return QJsonArray{b.x(), b.y(), b.width(), b.height()}; };
    const auto ringJson = [](const QVector<QPointF> &ring) {
        QJsonArray out;
        for (const QPointF &p : ring) {
            out.append(p.x());
            out.append(p.y());
        }
        return QJsonArray{out};
    };
    const auto diamond = [](const QRectF &b) {
        return QVector<QPointF>{{b.center().x(), b.top()}, {b.right(), b.center().y()}, {b.center().x(), b.bottom()}, {b.left(), b.center().y()}};
    };
    int id = 0;
    for (int frame = 0; frame < project.frameCount(); ++frame) {
        frames << frame;
        images.append(QJsonObject{{"id", frame + 1}, {"width", 640}, {"height", 480}, {"file_name", project.frameLabel(frame)}});
        FrameAnnotations all;
        const int count = int(number(0, 9));
        for (int i = 0; i < count; ++i) {
            const double side = std::exp(number(std::log(8.0), std::log(300.0)));
            const QRectF box(std::round(number(0, 640 - side)), std::round(number(0, std::max(1.0, 480 - side))), std::round(side), std::round(side * number(0.5, 1.0)));
            const int c = int(number(0, 2.999));
            const bool crowd = number(0, 1) < 0.06;
            AnnoShape shape = AnnoShape::makeRect(box, labels[c]);
            if (crowd)
                shape.setAttribute(QLatin1String(ShapeAttribute::kCrowd), 1);
            all.addShape(shape);
            annotations.append(QJsonObject{{"id", ++id}, {"image_id", frame + 1}, {"category_id", c + 1}, {"bbox", boxJson(box)},
                                           {"area", box.width() * box.height()}, {"iscrowd", crowd ? 1 : 0}, {"segmentation", ringJson(diamond(box))}});
            for (int n = 0; n < 2; ++n) {
                if (number(0, 1) < 0.35)
                    continue;
                Found one = foundAt(frame, labels[number(0, 1) < 0.85 ? c : (c + 1) % 3], box.x() + number(-0.2, 0.2) * side, box.y() + number(-0.15, 0.15) * side,
                                    box.width() * number(0.8, 1.2), box.height() * number(0.8, 1.2), number(0.05, 1.0));
                found.append(one);
            }
        }
        for (int i = 0; i < 3; ++i)
            found.append(foundAt(frame, labels[i], number(0, 500), number(0, 400), number(10, 150), number(10, 150), number(0.0, 0.6)));
        project.setAnnotations(frame, all);
    }
    for (const Found &one : found)
        results.append(QJsonObject{{"image_id", one.frame + 1}, {"category_id", int(labels.indexOf(one.labelId)) + 1}, {"bbox", boxJson(one.box)}, {"score", one.score}});
    const Result r = compute(project, found, frames);
    QJsonObject ours{{"ap", r.ap}, {"ap50", r.ap50}, {"ap75", r.ap75}, {"small", r.small}, {"medium", r.medium}, {"large", r.large}};
    const auto write = [&folder](const QString &name, const QJsonDocument &json) {
        QFile file(folder + '/' + name);
        CHECK(file.open(QIODevice::WriteOnly) && file.write(json.toJson()) > 0);
    };
    write("labels.json", QJsonDocument(QJsonObject{{"info", QJsonObject()}, {"images", images}, {"annotations", annotations}, {"categories", categories}}));
    write("results.json", QJsonDocument(results));
    write("ours.json", QJsonDocument(ours));
}

static void testComparison(const QString &tmp)
{
    std::printf("-- two sets of labels\n");
    using namespace LabelComparison;
    plainImages(tmp + "/two", 6);
    Project mine;
    QString error;
    CHECK(mine.openFolder(tmp + "/two", &error));
    const int car = mine.labelSchema().addClass("car", Qt::red);
    const int bus = mine.labelSchema().addClass("bus", Qt::blue);
    const auto put = [](Project &project, int frame, int label, const QRectF &box) {
        FrameAnnotations all = project.annotationsAt(frame);
        all.addShape(AnnoShape::makeRect(box, label));
        project.setAnnotations(frame, all);
    };
    put(mine, 0, car, QRectF(100, 100, 100, 100));
    put(mine, 1, car, QRectF(100, 100, 100, 100));
    put(mine, 2, car, QRectF(100, 100, 100, 100));
    put(mine, 2, bus, QRectF(300, 100, 100, 100));
    put(mine, 3, bus, QRectF(300, 100, 100, 100));
    put(mine, 4, bus, QRectF(300, 100, 100, 100));

    Project theirs;
    CHECK(theirs.openFolder(tmp + "/two", &error));
    const int bus2 = theirs.labelSchema().addClass("Bus", Qt::blue);          // other numbers, other letters
    const int car2 = theirs.labelSchema().addClass("car", Qt::red);
    const int van2 = theirs.labelSchema().addClass("van", Qt::yellow);
    put(theirs, 0, car2, QRectF(100, 100, 100, 100));                         // the same
    put(theirs, 1, car2, QRectF(120, 120, 100, 100));                         // 0.47: another place
    put(theirs, 2, car2, QRectF(110, 100, 100, 100));                         // fits well enough
    put(theirs, 2, van2, QRectF(300, 100, 100, 100));                         // another class, one I do not have
    put(theirs, 3, bus2, QRectF(300, 120, 100, 100));                         // 0.67: fits badly
    const Result r = compare(mine, theirs);
    CHECK(r.images == 4 && r.onlyOne == 1 && r.same == 1 && r.classes.size() == 3);
    const auto of = [&r](const QString &name) {
        for (const ClassAgreement &one : r.classes) {
            if (one.name == name)
                return one;
        }
        return ClassAgreement();
    };
    CHECK(of("car").both == 2 && of("car").onlyMine == 1 && of("car").onlyTheirs == 1 && of("bus").both == 1 && of("bus").otherClass == 1 && of("van").otherClass == 1);
    CHECK(r.differences.size() == 4 && r.differences.first().kind == LabelMistake::Kind::OtherClass && r.differences.first().found.modelClassName == "van");
    CHECK(nearly(r.agreement, 6.0 / 10.0) && r.fits > 0.7 && r.fits < 0.95);
    // Four pairs: car-car twice, bus-bus, bus-van. Right 3/4; chance 2/4*2/4 + 2/4*1/4.
    CHECK(nearly(r.kappa, (0.75 - 0.375) / (1 - 0.375)));
    CHECK(nearly(compare(mine, mine).kappa, 1.0) && compare(mine, mine).differences.isEmpty());

    // From files: a project, and a COCO file elsewhere.
    CHECK(theirs.save(tmp + "/theirs.pproj", &error));
    Project again;
    CHECK(read(mine, tmp + "/theirs.pproj", &again, &error) && compare(mine, again).differences.size() == 4);
    QDir().mkpath(tmp + "/elsewhere");
    QFile coco(tmp + "/elsewhere/labels.json");
    CHECK(coco.open(QIODevice::WriteOnly)
          && coco.write(R"({"images": [{"id": 1, "file_name": "img000.png", "width": 640, "height": 480}, {"id": 2, "file_name": "img001.png", "width": 640, "height": 480}],
              "categories": [{"id": 1, "name": "car"}], "annotations": [{"id": 1, "image_id": 1, "category_id": 1, "bbox": [100, 100, 100, 100], "area": 10000, "iscrowd": 0}]})") > 0);
    coco.close();
    Project fromCoco;
    const bool ok = read(mine, coco.fileName(), &fromCoco, &error);
    CHECK(ok);
    if (!ok)
        std::printf("     %s\n", qPrintable(error));
    CHECK(fromCoco.resolvedShapes(0).size() == 1 && compare(mine, fromCoco).same >= 1);
    CHECK(!read(mine, tmp + "/nothing", &fromCoco, &error) && !error.isEmpty());
}

static void testExampleScoring()
{
    std::printf("-- more like this: which place, and how alike\n");
    using Detector = ExampleDetector;
    // Four directions: background, the object, its window (glass, also on the background), another.
    Detector::Seen seen;
    seen.length = 4;
    const auto place = [&seen](std::vector<float> direction, const QRectF &box) {
        float length = 0;
        for (float v : direction)
            length += v * v;
        for (float v : direction)
            seen.directions.push_back(v / std::sqrt(length));
        seen.boxes.append(box);
        ++seen.places;
    };
    place({1, 0.1f, 0, 0}, QRectF(100, 100, 100, 60));      // fits the example best, but looks like background
    place({0.2f, 1, 0, 0}, QRectF(98, 98, 96, 64));         // the object
    place({0.2f, 1, 0.1f, 0}, QRectF(300, 100, 100, 60));   // one like it
    place({0.2f, 0.9f, 0, 0.6f}, QRectF(300, 300, 90, 60)); // like it, but more like the counter-example
    for (int i = 0; i < 30; ++i)
        place({1, 0.01f * i, 0.02f * (i % 5), 0}, QRectF(10 * i, 400, 50, 50));
    Detector::Query query = Detector::queryFrom(seen, QRectF(100, 100, 100, 60), {});
    CHECK(query.direction[1] > 0.9f && query.standsOut() > 0.3f);
    query.className = "car";
    DetectorOptions options;
    options.confidenceThreshold = 0.3f;
    QVector<Detection> found = Detector::compare(seen, {query}, options);
    CHECK(found.size() == 3 && found[0].score > 0.99f && found[0].className == "car" && found[1].box == QRectF(300, 100, 100, 60));
    Detector::Query counter;
    counter.counter = true;
    counter.direction = {0.18f, 0.8f, 0, 0.57f};
    counter.background = 0.4f;
    found = Detector::compare(seen, {query, counter}, options);
    CHECK(found.size() == 2);
    // A poor example beside a good one is left out.
    Detector::Query poor = query;
    poor.background = 0.95f;
    CHECK(Detector::bestOf({query, poor}).size() == 1 && Detector::bestOf({poor}).size() == 1);

    // What was made of the examples is used again for the same ones only: not for a box with the
    // same numbers on another image, nor beside other objects.
    DetectionExample one;
    one.image = cv::Mat(20, 30, CV_8UC3, cv::Scalar(1, 2, 3));
    one.box = QRectF(5, 5, 10, 10);
    one.others = {QRectF(0, 0, 4, 4)};
    one.className = "car";
    DetectionExample elsewhere = one, beside = one, again = one;
    elsewhere.image = one.image.clone();
    beside.others = {QRectF(1, 0, 4, 4)};
    CHECK(Detector::same({one}, {again}) && !Detector::same({one}, {elsewhere}) && !Detector::same({one}, {beside}));
    CHECK(!Detector::same({one}, {}) && !Detector::same({one}, {one, one}));
}
