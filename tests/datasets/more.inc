// Every format that is written: out, found again, and back. Then files as other programs
// write them, exports with changes, and an even split.
#include "io/datasetmerge.h"
#include "io/datasetrecipe.h"
#include "io/frameexporter.h"
#include "io/moreformats.h"
#include "io/splitplanner.h"

#include <QPolygonF>
#include <QSet>
#include <QtEndian>

#include <random>

static double sharedPart(const QRectF &a, const QRectF &b)
{
    const QRectF both = a.intersected(b);
    const double shared = both.isEmpty() ? 0.0 : both.width() * both.height();
    return shared / std::max(1e-9, a.width() * a.height() + b.width() * b.height() - shared);
}

// Twelve images of 160 x 120: a box, a turned box, an outline of two parts, an ellipse, a
// point, words, a hidden and a cut-off box, a crowd, and one image without anything.
static void variety(Project *p, const QString &dir)
{
    for (int i = 0; i < 12; ++i)
        img(QStringLiteral("%1/im %2.png").arg(dir).arg(i, 2, 10, QLatin1Char('0')), 160, 120);
    QString error;
    CHECK(p->openFolder(dir, &error));
    const int car = p->labelSchema().addClass("car", Qt::red), sign = p->labelSchema().addClass("traffic sign", Qt::blue);
    ImageClassSet classes;
    const int night = classes.schema.addClass("night", Qt::black);
    p->setImageClasses(classes);
    for (int f = 0; f < 11; ++f) {
        FrameAnnotations a;
        AnnoShape box = AnnoShape::makeRect(QRectF(10 + f, 20, 40, 30), car);
        if (f == 1) box.setAttribute(kOccludedAttribute, 1);
        if (f == 2) box.setAttribute(kTruncatedAttribute, true);
        if (f == 3) box.setAttribute(ShapeAttribute::kCrowd, 1);
        if (f == 4) { ShapeText words; words.kind = ShapeText::Kind::Words; words.text = "STOP, now"; box.setText(words); }
        a.addShape(box);
        AnnoShape turned = AnnoShape::makeRect(QRectF(70, 70, 40, 20), sign);
        turned.setRotation(30);
        a.addShape(turned);
        AnnoShape left = AnnoShape::makePolygon({{100, 10}, {118, 10}, {118, 40}, {100, 40}, {96, 25}}, car), right = AnnoShape::makePolygon({{130, 10}, {150, 12}, {140, 40}}, car);
        left.setAttribute(ShapeAttribute::kObjectGroup, "a");
        right.setAttribute(ShapeAttribute::kObjectGroup, "a");
        a.addShape(left);
        a.addShape(right);
        a.addShape(AnnoShape::makeEllipse(QRectF(20, 80, 30, 20), sign));
        a.addShape(AnnoShape::makeKeypoint(QPointF(80, 60), sign));
        if (f % 2) a.setImageClasses({night});
        p->setAnnotations(f, a);
    }
    FrameAnnotations empty;
    empty.setBoxesComplete(true);
    p->setAnnotations(11, empty);
}

static void testMoreFormats(const QString &r)
{
    std::printf("-- every format out and back\n");
    CHECK(MoreFormats::maskedCrc32c(QByteArray::fromHex("0000000000000000")) != 0 && MoreFormats::maskedCrc32c("123456789") == (((0xE3069283u >> 15) | (0xE3069283u << 17)) + 0xa282ead8u));
    Project p;
    variety(&p, r + "/src");
    struct Wanted { const char *id; bool boxes, turned, outlines, ellipse, point, classes, hidden, crowd; };
    const Wanted all[] = {
        {"kitti", true, false, false, false, false, false, true, true},       {"openimages", true, false, false, false, false, false, true, true},
        {"createml", true, false, false, false, false, false, false, false},  {"vgg", true, false, true, true, true, false, false, false},
        {"vott", true, false, true, false, false, false, false, false},       {"supervisely", true, false, true, false, true, true, false, false},
        {"labelbox", true, false, true, false, true, true, false, false},     {"widerface", true, false, false, false, false, false, true, true},
        {"icdar", true, true, false, false, false, false, false, false},      {"mots", false, false, true, false, false, false, false, false},
        {"instancemasks", false, false, true, false, false, false, false, false}, {"cocopanoptic", false, false, true, false, false, false, false, false},
        {"tfrecord", true, false, false, false, false, false, false, true},   {"cvat", true, true, true, true, true, true, true, false},
        {"labelstudio", true, true, true, true, true, true, false, false},    {"bdd100k", true, false, true, false, false, true, true, true},
    };
    for (const Wanted &one : all) {
        const IDatasetFormat *format = FormatRegistry::formatById(one.id);
        CHECK(format && format->supportsExport() && format->supportsImport());
        if (!format)
            continue;
        ExportOptions options;
        options.outputDir = r + "/" + one.id;
        options.valSplit = 0.25;
        options.emptyFrames = ExportOptions::EmptyFrames::ReviewedOnly;
        const IoReport out = format->exportDataset(p, options);
        if (!out.ok) std::printf("   %s: %s\n", one.id, qPrintable(out.error));
        CHECK(out.ok && out.frames == 12);
        auto l = load(options.outputDir);
        if (l->format != one.id || l->p.frameCount() != 12) std::printf("   %s came back as %s with %d images: %s\n", one.id, qPrintable(l->format), l->p.frameCount(), qPrintable(l->read.toText().left(200)));
        CHECK(l->format == one.id && l->p.frameCount() == 12);
        if (l->p.frameCount() != 12)
            continue;
        const bool numbered = QLatin1String(one.id) == QLatin1String("mots");   // names its images anew
        CHECK(numbered || l->p.datasetSplit().count(DatasetPart::Val) == 3);
        const int f = numbered ? 0 : frame(l->p, "im 04.png");
        const QVector<AnnoShape> shapes = f >= 0 ? l->p.resolvedShapes(f) : QVector<AnnoShape>();
        const auto has = [&](const QRectF &box, double least, const std::function<bool(const AnnoShape &)> &like = {}) {
            return std::any_of(shapes.begin(), shapes.end(), [&](const AnnoShape &s) { return sharedPart(s.boundingRect(), box) > least && (!like || like(s)); });
        };
        const int shift = numbered ? 0 : 4;
        bool good = !shapes.isEmpty();
        if (one.boxes) good = good && has(QRectF(10 + shift, 20, 40, 30), 0.95);
        if (one.turned) good = good && has(QRectF(68, 61, 45, 37), 0.85);
        if (one.outlines) good = good && has(QRectF(96, 10, 22, 30), 0.8, [](const AnnoShape &s) { return s.type() == ShapeType::Polygon; }) && has(QRectF(130, 10, 20, 30), 0.75);
        if (one.ellipse) good = good && has(QRectF(20, 80, 30, 20), 0.95, [](const AnnoShape &s) { return s.type() == ShapeType::Ellipse; });
        if (one.point) good = good && std::any_of(shapes.begin(), shapes.end(), [](const AnnoShape &s) { return s.type() == ShapeType::Keypoint && QLineF(s.points()[0], QPointF(80, 60)).length() < 1; });
        if (!good) { std::printf("   %s lost something:", one.id); for (const AnnoShape &s : shapes) std::printf(" [%d %.0f %.0f %.0f %.0f]", int(s.type()), s.boundingRect().x(), s.boundingRect().y(), s.boundingRect().width(), s.boundingRect().height()); std::printf("\n"); }
        CHECK(good);
        if (one.classes) CHECK(tags(l->p, frame(l->p, "im 05.png")).contains("night") && tags(l->p, f).isEmpty());
        const auto mark = [&](const char *end, const char *attribute) {
            const QVector<AnnoShape> there = l->p.resolvedShapes(frame(l->p, end));
            return std::any_of(there.begin(), there.end(), [&](const AnnoShape &s) { return s.attributes().value(attribute).toInt() == 1 || s.attributes().value(attribute).toBool(); });
        };
        if (one.hidden) CHECK(mark("im 01.png", kOccludedAttribute) && !mark("im 02.png", kOccludedAttribute));
        if (one.crowd) CHECK(mark("im 03.png", ShapeAttribute::kCrowd));
        if (QLatin1String(one.id) == QLatin1String("icdar"))
            CHECK(std::any_of(shapes.begin(), shapes.end(), [](const AnnoShape &s) { return s.text().kind == ShapeText::Kind::Words && s.text().text == "STOP, now"; }));
        if (QLatin1String(one.id) != QLatin1String("widerface") && QLatin1String(one.id) != QLatin1String("icdar"))
            CHECK(l->p.labelSchema().findClassByName("car") && (l->p.labelSchema().findClassByName("traffic sign") || l->p.labelSchema().findClassByName("traffic_sign")
                                                               || QLatin1String(one.id) == QLatin1String("mots") || QLatin1String(one.id) == QLatin1String("instancemasks")));
        // Once more without parts into the same folder: nothing of the first time is left over.
        options.valSplit = 0;
        const QStringList before = format->filesReplacedByExport(p, options);
        CHECK(!before.isEmpty());
        options.replacePreviousExport = true;
        const IoReport second = format->exportDataset(p, options);
        if (!second.ok) std::printf("   %s a second time: %s\n", one.id, qPrintable(second.toText()));
        CHECK(second.ok);
        l = load(options.outputDir);
        if (l->p.frameCount() != 12) std::printf("   %s without parts: %s, %d images\n", one.id, qPrintable(l->format), l->p.frameCount());
        CHECK(l->format == one.id && l->p.frameCount() == 12);
    }
}

// What data.yaml says about training, validation and test, as the first viewer of 2024 followed it.
static void testStatedParts(const QString &r)
{
    std::printf("-- YOLO: data.yaml says which images are for what\n");
    const auto count = [](const Project &p, DatasetPart part) { return p.datasetSplit().count(part); };
    // Roboflow: folders beside the file, written as if they were one level up. Other kinds of images.
    const char *kinds[] = {"jpg", "png", "bmp"};
    for (const char *s : {"train", "valid", "test"})
        for (int i = 0; i < 3; ++i) {
            img(r + QString("/a/%1/images/%2.%3").arg(s).arg(i).arg(kinds[i]));
            put(r + QString("/a/%1/labels/%2.txt").arg(s).arg(i), "1 0.5 0.5 0.25 0.5\n");
        }
    put(r + "/a/data.yaml", "train: ../train/images\nval: ../valid/images\ntest: ../test/images\n\nnc: 2\nnames: ['car', 'person']\n");
    auto l = load(r + "/a");
    CHECK(l->format == "yolo" && l->opened.ok && l->p.frameCount() == 9 && l->read.shapes == 9);
    CHECK(count(l->p, DatasetPart::Train) == 3 && count(l->p, DatasetPart::Val) == 3 && count(l->p, DatasetPart::Test) == 3);
    CHECK(cls(l->p, l->p.resolvedShapes(0).value(0)) == "person" && near(l->p.resolvedShapes(0).value(0).rect(), QRectF(24, 12, 16, 24)));
    // Folders whose names say nothing, a file called after the dataset, the path of another computer.
    for (int b = 1; b < 5; ++b)
        for (int i = 0; i < 3; ++i) {
            img(r + QString("/b/images/batch%1/%2.jpg").arg(b).arg(i));
            if (b != 2 || i > 0)
                put(r + QString("/b/labels/batch%1/%2.txt").arg(b).arg(i), "0 0.5 0.5 0.25 0.5\n");
        }
    put(r + "/b/thermal7.yaml", "path: /content/thermal7\ntrain:  # two of them\n  - images/batch1\n  - images/batch4\nval: images/batch2\ntest: images/batch3  # 3 images\nnames:\n  0: drone\n  1: bird\n");
    l = load(r + "/b");
    CHECK(l->p.frameCount() == 12 && cls(l->p, l->p.resolvedShapes(frame(l->p, "batch1/0.jpg")).value(0)) == "drone" && l->p.labelSchema().classes().size() == 2);
    CHECK(count(l->p, DatasetPart::Train) == 6 && count(l->p, DatasetPart::Val) == 3 && count(l->p, DatasetPart::Test) == 3);
    CHECK(part(l->p, "batch2/0.jpg") == DatasetPart::Val && part(l->p, "batch3/1.jpg") == DatasetPart::Test && part(l->p, "batch4/1.jpg") == DatasetPart::Train);
    // Lists of images in one folder.
    for (int i = 0; i < 6; ++i) {
        img(r + QString("/c/images/%1.jpg").arg(i));
        put(r + QString("/c/labels/%1.txt").arg(i), "0 0.5 0.5 0.25 0.5\n");
    }
    put(r + "/c/train.txt", "./images/0.jpg\n./images/1.jpg\n./images/2.jpg\n./images/3.jpg\n");
    put(r + "/c/val.txt", "images/4.jpg\nimages/5.jpg\n");
    put(r + "/c/data.yaml", "train: train.txt\nval: val.txt\nnames: [drone]\n");
    l = load(r + "/c");
    CHECK(l->p.frameCount() == 6 && count(l->p, DatasetPart::Train) == 4 && count(l->p, DatasetPart::Val) == 2);
    CHECK(frame(l->p, "3.jpg") >= 0 && part(l->p, "3.jpg") == DatasetPart::Train && part(l->p, "4.jpg") == DatasetPart::Val && part(l->p, "5.jpg") == DatasetPart::Val);
    // The same images for both, and a file that is about something else, divide nothing.
    put(r + "/c/data.yaml", "train: images\nval: images\nnames: [drone]\n");
    put(r + "/c/a.yaml", "services:\n  web: 1\n");
    l = load(r + "/c");
    CHECK(l->p.frameCount() == 6 && l->p.datasetSplit().isEmpty() && cls(l->p, l->p.resolvedShapes(0).value(0)) == "drone");
    // Folders with the usual names need no file.
    CHECK(QFile::remove(r + "/a/data.yaml"));
    l = load(r + "/a");
    CHECK(count(l->p, DatasetPart::Test) == 3 && l->read.toText().contains("class_1"));
}

static void testOthersFiles(const QString &r)
{
    std::printf("-- as other programs write them\n");
    for (int i = 0; i < 3; ++i) img(r + QString("/kitti/training/image_2/00000%1.png").arg(i));
    for (int i = 0; i < 3; ++i) put(r + QString("/kitti/training/label_2/00000%1.txt").arg(i), "Car 0.70 2 1.55 5.0 6.0 25.0 16.0 1.57 1.65 3.35 4.43 1.65 5.20 2.25\nDontCare -1 -1 -10 30.0 5.0 40.0 15.0 -1 -1 -1 -1000 -1000 -1000 -10\n");
    auto l = load(r + "/kitti"); CHECK(l->format == "kitti" && l->p.frameCount() == 3 && l->p.resolvedShapes(0).size() == 2);
    { const AnnoShape s = l->p.resolvedShapes(0).value(0); CHECK(near(s.rect(), QRectF(5, 6, 20, 10)) && s.attributes().value(kTruncatedAttribute).toBool() && s.attributes().value(kOccludedAttribute).toInt() == 1); CHECK(l->p.resolvedShapes(0).value(1).attributes().value(ShapeAttribute::kCrowd).toInt() == 1); }

    for (int i = 0; i < 2; ++i) img(r + QString("/oi/train/abc%1.jpg").arg(i));
    put(r + "/oi/class-descriptions-boxable.csv", "/m/0k4j,Car\n/m/01g317,Person\n");
    put(r + "/oi/train-annotations-bbox.csv", "ImageID,Source,LabelName,Confidence,XMin,XMax,YMin,YMax,IsOccluded,IsTruncated,IsGroupOf,IsDepiction,IsInside\nabc0,xclick,/m/0k4j,1,0.25,0.5,0.25,0.75,0,1,0,0,0\nabc1,xclick,/m/01g317,1,0,1,0,1,1,0,1,0,0\n");
    l = load(r + "/oi"); CHECK(l->format == "openimages" && l->p.frameCount() == 2 && cls(l->p, l->p.resolvedShapes(0).value(0)) == "Car" && near(l->p.resolvedShapes(0).value(0).rect(), QRectF(16, 12, 16, 24)) && l->p.resolvedShapes(1).value(0).attributes().value(ShapeAttribute::kCrowd).toInt() == 1);

    // VIA's first version with numbered regions, and a whole project of its second.
    img(r + "/via/a.jpg"); img(r + "/via/b.jpg");
    put(r + "/via/via_region_data.json", R"({"a.jpg1234": {"fileref": "", "size": 1234, "filename": "a.jpg", "base64_img_data": "", "file_attributes": {}, "regions": {"0": {"shape_attributes": {"name": "polygon", "all_points_x": [5, 20, 10], "all_points_y": [5, 5, 20]}, "region_attributes": {"balloon": "red one"}}}}, "b.jpg99": {"filename": "b.jpg", "size": 99, "regions": {"0": {"shape_attributes": {"name": "circle", "cx": 20, "cy": 20, "r": 8}, "region_attributes": {"type": "ball"}}}, "file_attributes": {}}})");
    l = load(r + "/via"); CHECK(l->format == "vgg" && l->p.frameCount() == 2 && cls(l->p, l->p.resolvedShapes(0).value(0)) == "red one" && l->p.resolvedShapes(1).value(0).type() == ShapeType::Ellipse && near(l->p.resolvedShapes(1).value(0).rect(), QRectF(12, 12, 16, 16)));

    // Supervisely paints: a PNG, packed, in Base64.
    QImage stamp(10, 6, QImage::Format_ARGB32); stamp.fill(qRgba(255, 255, 255, 255)); QByteArray png; { QBuffer b(&png); b.open(QIODevice::WriteOnly); stamp.save(&b, "PNG"); }
    img(r + "/sly/ds1/img/x.png"); put(r + "/sly/meta.json", R"({"classes": [{"title": "leaf", "shape": "bitmap", "color": "#00FF00"}], "tags": []})");
    put(r + "/sly/ds1/ann/x.png.json", QJsonDocument(QJsonObject{{"description", ""}, {"tags", QJsonArray{QJsonObject{{"name", "wet"}, {"value", QJsonValue()}}}}, {"size", QJsonObject{{"height", 48}, {"width", 64}}}, {"objects", QJsonArray{QJsonObject{{"classTitle", "leaf"}, {"bitmap", QJsonObject{{"origin", QJsonArray{20, 30}}, {"data", QString::fromLatin1(qCompress(png).mid(4).toBase64())}}}}}}}).toJson());
    l = load(r + "/sly"); CHECK(l->format == "supervisely" && l->p.resolvedShapes(0).size() == 1 && near(l->p.resolvedShapes(0).value(0).boundingRect(), QRectF(20, 30, 10, 6), 1.1) && tags(l->p, 0) == QStringList{"wet"});

    img(r + "/lb/c.jpg"); put(r + "/lb/export.ndjson", R"({"data_row": {"id": "1", "external_id": "c.jpg", "row_data": "https://x/c.jpg"}, "media_attributes": {"height": 48, "width": 64}, "projects": {"p": {"labels": [{"annotations": {"objects": [{"name": "cat", "annotation_kind": "ImageBoundingBox", "bounding_box": {"top": 6, "left": 5, "height": 10, "width": 20}}], "classifications": [{"name": "light", "radio_answer": {"name": "day"}}]}}]}}})" "\n");
    l = load(r + "/lb"); CHECK(l->format == "labelbox" && near(l->p.resolvedShapes(0).value(0).rect(), QRectF(5, 6, 20, 10)) && tags(l->p, 0) == QStringList{"day"});

    img(r + "/ic/images/img_1.jpg"); img(r + "/ic/images/img_2.jpg");
    put(r + "/ic/gt/gt_img_1.txt", QByteArray("\xEF\xBB\xBF") + "5,6,25,6,25,16,5,16,Genaxis Theatre\r\n30,6,40,6,40,16,30,16,###\r\n"); put(r + "/ic/gt/gt_img_2.txt", QString::fromUtf8("5,6,25,8,25,18,5,16,Hindi,नमस्ते\n").toUtf8());
    l = load(r + "/ic"); CHECK(l->format == "icdar" && l->p.resolvedShapes(0).size() == 2 && l->p.resolvedShapes(0)[0].text().text == "Genaxis Theatre" && l->p.resolvedShapes(0)[1].attributes().value(ShapeAttribute::kCrowd).toInt() == 1);
    CHECK(l->p.resolvedShapes(1).value(0).text().language == "hi" && l->p.resolvedShapes(1).value(0).text().text == QString::fromUtf8("नमस्ते"));
}

#include "ownimages.inc"
#include "carried.inc"

static void testRecipes(const QString &r)
{
    testOwnImages(r + "/own");
    testTurnedPhotos(r + "/turned");
    testCarried(r + "/carried");
    std::printf("-- images and labels changed together\n");
    using namespace DatasetTransform;
    const QSizeF size(100, 80);
    const auto box = [](const std::optional<AnnoShape> &s) { return s ? s->boundingRect() : QRectF(); };
    const AnnoShape rect = AnnoShape::makeRect(QRectF(10, 20, 30, 10), 0);
    CHECK(near(box(moved(rect, QTransform::fromScale(2, 2), QSizeF(200, 160), 0.3)), QRectF(20, 40, 60, 20), 0.01));
    CHECK(near(box(moved(rect, QTransform(-1, 0, 0, 1, 100, 0), size, 0.3)), QRectF(60, 20, 30, 10), 0.01));             // mirrored
    CHECK(near(box(moved(rect, QTransform(0, 1, -1, 0, 80, 0), QSizeF(80, 100), 0.3)), QRectF(50, 10, 10, 30), 0.01));    // a quarter turn
    auto cut = moved(rect, QTransform::fromTranslate(-25, 0), size, 0.3);
    CHECK(near(box(cut), QRectF(0, 20, 15, 10), 0.01) && cut->attributes().value(kTruncatedAttribute).toBool());
    CHECK(!moved(rect, QTransform::fromTranslate(-33, 0), size, 0.3) && moved(rect, QTransform::fromTranslate(-33, 0), size, 0.1));
    AnnoShape turned = rect; turned.setRotation(30);
    auto mirrored = moved(turned, QTransform(-1, 0, 0, 1, 100, 0), size, 0.3);
    CHECK(mirrored && mirrored->isRotated());
    if (mirrored) {   // corner by corner the mirror image
        const QPolygonF wanted = QTransform(-1, 0, 0, 1, 100, 0).map(QPolygonF(turned.rotatedRectCorners()));
        double off = 0; for (const QPointF &c : mirrored->rotatedRectCorners()) { double best = 1e9; for (const QPointF &w : wanted) best = std::min(best, QLineF(c, w).length()); off = std::max(off, best); }
        CHECK(off < 0.01);
    }
    QTransform about; about.translate(50, 40); about.rotate(20); about.translate(-50, -40);
    CHECK(std::abs(moved(turned, about, size, 0.3)->rotation() - 50) < 0.01);
    CHECK(moved(turned, QTransform::fromScale(2, 1), QSizeF(200, 80), 0.3)->type() == ShapeType::Polygon);
    const AnnoShape corner = AnnoShape::makePolygon({{80, 60}, {120, 60}, {120, 100}, {80, 100}}, 0);
    CHECK(!moved(corner, QTransform(), size, 0.3) && near(box(moved(corner, QTransform(), size, 0.2)), QRectF(80, 60, 20, 20), 0.01));
    const auto line = moved(AnnoShape::makePolyline({{-20, 10}, {50, 10}, {50, 200}}, 0), QTransform(), size, 0.3);
    CHECK(line && line->points().size() == 3 && line->points().first() == QPointF(0, 10) && line->points().last() == QPointF(50, 80));
    const auto body = moved(AnnoShape::makeSkeleton({{10, 10}, {30, 10}, {150, 10}}, 0, {2, 1, 2}), QTransform(-1, 0, 0, 1, 100, 0), size, 0.3, {0, 1});
    CHECK(body && body->points()[0] == QPointF(70, 10) && body->points()[1] == QPointF(90, 10) && body->visibilityFlags() == QVector<int>({1, 2, 0}));   // left and right have changed places

    Project p; variety(&p, r + "/src");
    DatasetRecipe recipe;
    CHECK(recipe.isEmpty() && samplesOf(p, 0, DatasetPart::Train, recipe).size() == 1);
    recipe.fit = DatasetRecipe::Fit::Pad; recipe.size = QSize(320, 320);
    auto samples = samplesOf(p, 0, DatasetPart::Train, recipe);
    CHECK(samples[0].image.size() == QSize(320, 320) && samples[0].image.pixelColor(5, 5) == QColor(114, 114, 114) && near(samples[0].shapes[0].rect(), QRectF(20, 80, 80, 60), 0.01));
    recipe.fit = DatasetRecipe::Fit::Crop; samples = samplesOf(p, 0, DatasetPart::Train, recipe);
    CHECK(near(samples[0].shapes[0].rect(), QRectF(0, 53.3, 80, 80), 0.7));   // 120 high becomes 320; 53 are cut off at each side
    recipe = DatasetRecipe(); recipe.columns = 2; recipe.rows = 1; recipe.overlap = 0;
    samples = samplesOf(p, 0, DatasetPart::Train, recipe);
    CHECK(samples.size() == 2 && samples[0].image.size() == QSize(80, 120) && samples[1].what.contains("2"));
    recipe = DatasetRecipe(); recipe.copies = 3; recipe.turn = 10; recipe.brightness = 0.3; recipe.noise = 0.2; recipe.blur = 1; recipe.holes = 1; recipe.crop = 0.2; recipe.colour = 0.3;
    samples = samplesOf(p, 0, DatasetPart::Train, recipe);
    CHECK(samples.size() == 4 && samples[1].isCopy && samples[1].image.size() == QSize(160, 120) && samples[1].image != samples[2].image && samples[1].shapes.value(0).id() != samples[0].shapes.value(0).id());
    CHECK(samplesOf(p, 0, DatasetPart::Val, recipe).size() == 1);          // nothing is made of what is held out
    CHECK(samplesOf(p, 0, DatasetPart::Train, recipe)[2].image == samples[2].image);   // the same every time
    // Labels stay on their pixels: a white box on black, found again by its brightness.
    { Project q; QDir().mkpath(r + "/white"); QImage white(200, 160, QImage::Format_RGB32); white.fill(Qt::black); { QPainter paint(&white); paint.fillRect(60, 50, 50, 40, Qt::white); } white.save(r + "/white/w.png"); QString e; q.openFolder(r + "/white", &e); q.labelSchema().addClass("w", Qt::red);
      FrameAnnotations a; a.addShape(AnnoShape::makePolygon({{60, 50}, {110, 50}, {110, 90}, {60, 90}}, q.labelSchema().classes()[0].id)); q.setAnnotations(0, a);
      DatasetRecipe turn; turn.copies = 8; turn.turn = 40; turn.shear = 10; turn.crop = 0.3; turn.quarterTurns = turn.upsideDown = true; turn.fit = DatasetRecipe::Fit::Pad; turn.size = QSize(150, 150);
      int checked = 0; double worst = 1;
      for (const Sample &s : samplesOf(q, 0, DatasetPart::Train, turn)) { if (s.shapes.isEmpty()) continue; QImage label(s.image.size(), QImage::Format_Grayscale8); label.fill(0); { QPainter paint(&label); paint.setPen(Qt::NoPen); paint.setBrush(Qt::white); paint.drawPolygon(QPolygonF(s.shapes[0].points())); } int both = 0, any = 0; for (int y = 0; y < label.height(); ++y) for (int x = 0; x < label.width(); ++x) { const bool l = qGray(label.pixel(x, y)) > 127, w = qGray(s.image.pixel(x, y)) > 185; both += l && w; any += l || w; } worst = std::min(worst, double(both) / std::max(1, any)); ++checked; }
      std::printf("     labels cover their pixels by at least %.3f in %d samples\n", worst, checked); CHECK(checked >= 7 && worst > 0.93); }
    recipe.mosaic = 1; recipe.copies = 2; samples = samplesOf(p, 0, DatasetPart::Train, recipe, {0, 1, 2, 3, 4});
    CHECK(samples.size() == 3 && samples[1].what.contains("four") && samples[1].shapes.size() > 6);
    CHECK(DatasetRecipe::fromJson(recipe.toJson()).toJson() == recipe.toJson() && DatasetRecipe::fromJson({}).isEmpty());

    // The whole way, into YOLO: joined, resized, more of them, and nothing left behind.
    recipe = DatasetRecipe(); recipe.rename = {{"traffic sign", "car"}}; recipe.fit = DatasetRecipe::Fit::Stretch; recipe.size = QSize(64, 64); recipe.copies = 2;
    ExportOptions options; options.outputDir = r + "/out"; options.valSplit = 0.25;
    IoReport out = exportWith(*FormatRegistry::formatById("yolo"), p, options, recipe);
    const int held = out.split ? out.split->count(DatasetPart::Val) : 0;
    CHECK(out.ok && out.split && out.split->frames.size() == 11 && held >= 2 && held <= 3 && out.frames == held + 3 * (11 - held));
    std::printf("     %s%d images, %d of the project divided, %d to check with\n", qPrintable(out.error), out.frames, out.split ? int(out.split->frames.size()) : -1, out.split ? out.split->count(DatasetPart::Val) : -1);
    CHECK(QDir(r + "/out").entryList(QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot).filter("being-made").isEmpty());
    auto l = load(r + "/out"); CHECK(l->p.frameCount() == out.frames && l->p.labelSchema().classes().size() == 1 && l->p.frameSize(0) == QSize(64, 64) && l->p.datasetSplit().count(DatasetPart::Val) == held);
    recipe.leaveOut = {"car", "traffic sign"}; out = exportWith(*FormatRegistry::formatById("yolo"), p, options, recipe); CHECK(!out.ok && !out.error.isEmpty());
    CHECK(p.frameCount() == 12 && p.labelSchema().classes().size() == 2 && !QImage(r + "/src/im 00.png").isNull());
}

static void testEvenSplit(const QString &r)
{
    std::printf("-- a split that keeps the classes even\n");
    for (int i = 0; i < 60; ++i) img(QStringLiteral("%1/%2x.png").arg(r).arg(QChar('a' + i % 26) + QString::number(i * 37 % 101)), 16, 12);
    Project p; QString e; CHECK(p.openFolder(r, &e));
    const int common = p.labelSchema().addClass("common", Qt::red), rare = p.labelSchema().addClass("rare", Qt::blue);
    for (int f = 0; f < p.frameCount(); ++f) { FrameAnnotations a; a.addShape(AnnoShape::makeRect(QRectF(1, 1, 5, 5), common)); if (f < 5) a.addShape(AnnoShape::makeRect(QRectF(8, 1, 5, 5), rare)); p.setAnnotations(f, a); }
    QList<int> frames; for (int f = 0; f < p.frameCount(); ++f) frames << f;
    int without = 0;
    for (quint32 seed = 0; seed < 12; ++seed) {
        ExportOptions options; options.valSplit = 0.2; options.splitSeed = seed;
        const auto rares = [&](const SplitPlan &plan) { int n = 0; for (int f = 0; f < 5; ++f) n += plan.parts[f] == DatasetPart::Val ? 1 : 0; return n; };
        const SplitPlan even = planSplit(p, frames, options); CHECK(rares(even) == 1 && even.parts.count(DatasetPart::Val) == 12);
        options.keepClassShares = false; without += rares(planSplit(p, frames, options)) != 1 ? 1 : 0;
    }
    std::printf("     by chance alone %d of 12 would have been uneven\n", without);
}

static void testMerge(const QString &r)
{
    std::printf("-- several datasets into one\n");
    using namespace DatasetMerge;
    // Two projects and a YOLO folder. im 00 of the second is a copy of the first's, a little darker.
    const auto speckled = [](const QString &path, int seed, double light) {
        std::mt19937 random(seed * 7919u + 11u); QImage image(160, 120, QImage::Format_RGB32); image.fill(QColor(90, 100, 110));
        { QPainter p(&image); for (int k = 0; k < 25; ++k) p.fillRect(int(random() % 150), int(random() % 110), 8 + int(random() % 30), 8 + int(random() % 30), QColor::fromRgb(random() | 0xff000000u)); }
        for (int y = 0; y < 120; ++y) for (int x = 0; x < 160; ++x) { const QColor c = image.pixelColor(x, y); image.setPixelColor(x, y, QColor::fromRgbF(c.redF() * light, c.greenF() * light, c.blueF() * light)); }
        QDir().mkpath(QFileInfo(path).path()); CHECK(image.save(path));
    };
    for (int i = 0; i < 3; ++i) { speckled(r + QString("/a/im%1.png").arg(i), i, 1.0); speckled(r + QString("/b/im%1.png").arg(i), i == 0 ? 0 : i + 10, i == 0 ? 0.8 : 1.0); speckled(r + QString("/c/images/im%1.png").arg(i), i + 20, 1.0); }
    QString error;
    Project a, b;
    CHECK(a.openFolder(r + "/a", &error) && b.openFolder(r + "/b", &error));
    const int car = a.labelSchema().addClass("car", Qt::red), dog = a.labelSchema().addClass("dog", Qt::blue);
    ClassField colour{"colour", ClassField::Kind::Choice, {"red"}, false, {}}; a.labelSchema().setClassFields(car, {colour});
    const int cars = b.labelSchema().addClass("Cars", Qt::green), cat = b.labelSchema().addClass("cat", Qt::black);
    ClassField doors{"doors", ClassField::Kind::Number, {}, false, {}}; b.labelSchema().setClassFields(cars, {doors});
    { FrameAnnotations f; f.setImageSize({160, 120}); f.addShape(AnnoShape::makeRect(QRectF(10, 10, 40, 30), car)); AnnoShape x = AnnoShape::makeRect(QRectF(90, 10, 20, 20), dog), y = AnnoShape::makeRect(QRectF(120, 10, 20, 20), dog); x.setAttribute(ShapeAttribute::kObjectGroup, "1"); y.setAttribute(ShapeAttribute::kObjectGroup, "1"); f.addShape(x); f.addShape(y); f.setTags({"rain"}); f.setFields({{"place", "Pune"}}); f.setStatus(ReviewStatus::Checked); f.setLinks({{f.shapes()[1].id(), f.shapes()[2].id(), "beside"}}); a.setAnnotations(0, f); FrameAnnotations out; out.setLeftOut(true, "blurred"); a.setAnnotations(2, out); }
    { FrameAnnotations f; f.setImageSize({160, 120}); f.addShape(AnnoShape::makeRect(QRectF(11, 10, 40, 30), cars)); f.addShape(AnnoShape::makeRect(QRectF(60, 60, 30, 30), cat)); b.setAnnotations(0, f);
      FrameAnnotations g; g.setImageSize({160, 120}); AnnoShape x = AnnoShape::makeRect(QRectF(90, 10, 20, 20), cat); x.setAttribute(ShapeAttribute::kObjectGroup, "1"); g.addShape(x); b.setAnnotations(1, g); }
    { DatasetSplit split; split.val = 0.3; split.frames = {{0, DatasetPart::Train}, {1, DatasetPart::Val}, {2, DatasetPart::Train}}; a.setDatasetSplit(split); }
    CHECK(a.save(r + "/a.json", &error) && b.save(r + "/b.json", &error));
    put(r + "/c/labels/im1.txt", "0 0.5 0.5 0.25 0.5\n"); put(r + "/c/labels/im2.txt", "1 0.5 0.5 0.25 0.5\n"); put(r + "/c/data.yaml", "names: [CAR, boat]\n");
    QVector<Source> sources(3);
    CHECK(look(r + "/a.json", &sources[0], &error) && look(r + "/b.json", &sources[1], &error) && look(r + "/c", &sources[2], &error));
    CHECK(sources[0].images == 3 && sources[0].objects == 3 && sources[2].images == 3 && sources[2].objects == 2);
    Source nothing; CHECK(!look(r + "/nowhere", &nothing, &error) && !error.isEmpty());
    suggestNames(&sources);
    CHECK(sources[1].rename["Cars"] == "car" && sources[2].rename["CAR"] == "car" && sources[2].rename["boat"] == "boat" && sources[1].rename["cat"] == "cat");
    sources[2].rename["boat"] = "";
    Project out; Options options;
    const auto named = [](const Project &p, const char *name) { for (int i = 0; i < p.frameCount(); ++i) if (QFileInfo(p.frameLabel(i)).fileName() == QLatin1String(name)) return i; return -1; };
    Result result = merge(sources, r + "/one", options, &out);
    if (!result.ok) std::printf("   %s\n", qPrintable(result.error));
    CHECK(result.ok && result.images == 8 && result.doubled == 1 && result.objects == 6 && out.frameCount() == 8 && QDir(r + "/one/images").entryList(QDir::Files).size() == 8);
    CHECK(out.labelSchema().classes().size() == 3 && out.labelSchema().findClassByName("car")->fields.size() == 2 && !out.labelSchema().findClassByName("boat"));
    const int first = named(out, "im0.png"), clash = named(out, "b_im1.png");
    CHECK(first >= 0 && clash >= 0 && named(out, "c_im1.png") >= 0);
    CHECK(out.resolvedShapes(first).size() == 4);          // the car once, the cat taken over
    { const FrameAnnotations &kept = std::as_const(out).annotationsAt(first); CHECK(kept.hasTag("rain") && kept.fields().value("place").toString() == "Pune" && kept.status() == ReviewStatus::Checked && kept.links().size() == 1 && std::as_const(out).annotationsAt(named(out, "im2.png")).isLeftOut()); }
    CHECK(out.resolvedShapes(clash).size() == 1 && out.resolvedShapes(clash)[0].attributes().value(ShapeAttribute::kObjectGroup) != out.resolvedShapes(first)[1].attributes().value(ShapeAttribute::kObjectGroup));
    CHECK(out.datasetSplit().frames.value(named(out, "im1.png")) == DatasetPart::Val && result.notes.size() == 2);
    CHECK(!merge(sources, r + "/one", options, &out).ok);  // not into what is there already
    options.doubles = Doubles::KeepFirst; options.onlyLabelled = true; options.link = true; Project few;
    result = merge(sources, r + "/two", options, &few); CHECK(result.ok && result.images == 4 && few.resolvedShapes(named(few, "im0.png")).size() == 3);
    options.doubles = Doubles::Keep; options.onlyLabelled = false; Project all;
    result = merge(sources, r + "/three", options, &all); CHECK(result.ok && result.images == 9 && result.doubled == 0);
    int stopAt = 4; options.progress = [&stopAt](const QString &, int, int) { return --stopAt > 0; }; Project stopped;
    result = merge(sources, r + "/four", options, &stopped); CHECK(!result.ok && result.error.isEmpty());
}
