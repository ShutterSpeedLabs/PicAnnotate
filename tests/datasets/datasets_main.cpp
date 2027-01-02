// Every dataset type: made up small, detected, read, opened, saved, exported and read back.
#include "testpaths.h"
#include "io/takenout.h"
#include "core/project.h"
#include "io/cocorle.h"
#include "io/imageobjects.h"
#include "io/maskpaint.h"
#include "io/datasetdetector.h"
#include "io/datasetimporter.h"
#include "io/detectionscores.h"
#include "io/detectordataset.h"
#include "io/formatregistry.h"
#include "io/maskpolygons.h"
#include "io/splitplanner.h"
#include "io/customformat.h"
#include "io/datasetlayout.h"
#include "io/parquetfile.h"
#include "io/plaintree.h"
#include "io/layoutadvice.h"
#include "ai/labelmistakes.h"
#include "ai/smalltalker.h"
#include <QStandardPaths>
#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QTemporaryDir>
#include <cmath>
#include <cstdio>
#include <cstring>
static int fails = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)
static void img(const QString &p, int w = 64, int h = 48, QImage::Format f = QImage::Format_RGB32) { QDir().mkpath(QFileInfo(p).path()); QImage i(w, h, f); for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) i.setPixelColor(x, y, QColor((x * 4) % 256, (y * 5) % 256, (x * y) % 256)); i.save(p); }
static void put(const QString &p, const QByteArray &t) { QDir().mkpath(QFileInfo(p).path()); QFile f(p); if (f.open(QIODevice::WriteOnly)) f.write(t); }
struct Loaded { DatasetDetector::Result found; ImportedDataset set; IoReport read, opened; Project p; QString format; };
static std::unique_ptr<Loaded> load(const QString &dir, int which = 0, const QString &version = {})
{ QElapsedTimer clock; clock.start(); struct Slow { QElapsedTimer &c; QString d; ~Slow() { if (c.elapsed() > 1500) std::printf("   slow: %lld ms %s\n", c.elapsed(), qPrintable(d)); } } slow{clock, dir}; auto l = std::make_unique<Loaded>(); l->found = DatasetDetector::detect(dir); if (which >= l->found.sources.size()) { std::printf("   nothing found in %s\n", qPrintable(dir)); return l; }
  const auto o = DatasetDetector::optionsFor(l->found, l->found.sources[which], version); l->format = o.source.formatId; l->read = FormatRegistry::formatById(l->format)->importDataset(o, &l->set); if (l->read.ok) l->opened = DatasetImporter::apply(l->p, l->set, true, true, true); else std::printf("   %s\n", qPrintable(l->read.error)); return l; }
static int frame(const Project &p, const QString &end) { for (int i = 0; i < p.frameCount(); ++i) if (p.frameLabel(i).endsWith(end)) return i; return -1; }
static QString cls(const Project &p, const AnnoShape &s) { const LabelClass *c = p.labelSchema().findClass(s.labelId()); return c ? c->name : "?"; }
static QStringList tags(const Project &p, int f) { QStringList n; for (int id : p.annotationsAt(f).imageClasses()) n << p.imageClasses().schema.findClass(id)->name; return n; }
static bool near(const QRectF &a, const QRectF &b, double t = 0.6) { return std::abs(a.left() - b.left()) < t && std::abs(a.top() - b.top()) < t && std::abs(a.right() - b.right()) < t && std::abs(a.bottom() - b.bottom()) < t; }
static DatasetPart part(const Project &p, const QString &end) { return p.datasetSplit().frames.value(frame(p, end), DatasetPart::Train); }
static QByteArray coco(const QStringList &names, int firstAnn = 1, const QString &extra = {}) { QJsonArray im, an; int id = 0; for (const QString &n : names) { im << QJsonObject{{"id", id}, {"file_name", n}, {"width", 64}, {"height", 48}}; an << QJsonObject{{"id", firstAnn + id}, {"image_id", id}, {"category_id", 7}, {"bbox", QJsonArray{5, 6, 20, 10}}, {"iscrowd", 0}, {"track_id", 1}}; ++id; } return QJsonDocument(QJsonObject{{"images", im}, {"annotations", an}, {"categories", QJsonArray{QJsonObject{{"id", 7}, {"name", "car"}}, QJsonObject{{"id", 8}, {"name", "unused" + extra}}}}}).toJson(); }

static void testCoco(const QString &r)
{
    std::printf("-- COCO: beside, in subfolders, parts, versions\n");
    for (const char *s : {"set_thermal_train", "set_thermal_val", "set_rgb_train"}) { QStringList n; for (int i = 0; i < 6; ++i) { const QString f = QString("data/%1-%2.jpg").arg(QString(s).section('_', 1)).arg(i); n << f; img(r + "/a/" + s + "/" + f); } put(r + "/a/" + s + "/coco.json", coco(n.mid(0, 5)));  put(r + "/a/" + s + "/index.json", R"({"datasetId":"x","frames":[{"datasetFrameId":"1","annotations":[{"category":"car","box":{}}]}]})"); }
    auto l = load(r + "/a/set_thermal_val"); CHECK(l->format == "coco" && l->opened.ok && l->p.frameCount() == 5); CHECK(l->set.imageDirectory.endsWith("set_thermal_val/data")); CHECK(l->p.datasetSplit().isEmpty()); CHECK(l->p.labelSchema().classes().size() == 2);
    CHECK(near(l->p.resolvedShapes(0).value(0).boundingRect(), QRectF(5, 6, 20, 10)));
    l = load(r + "/a/set_thermal_val/data"); CHECK(l->found.scan->isPartial() && l->format == "coco" && l->p.frameCount() == 5 && l->read.shapes == 5);
    l = load(r + "/a"); CHECK(l->found.sources.size() == 3); CHECK(l->found.sources[0].name == "set_rgb" && l->found.sources[1].name == "set_thermal"); l = load(r + "/a", 1); CHECK(l->p.frameCount() == 10 && l->p.datasetSplit().count(DatasetPart::Val) == 5 && l->p.datasetSplit().val == 0.5); CHECK(part(l->p, "thermal_val-3.jpg") == DatasetPart::Val);
    CHECK(l->p.tracks().trackCount() == 2);   // both files number their tracks from 1
    // Images in another folder than the file says, and in two versions of other sizes.
    for (int i = 0; i < 6; ++i) { img(r + QString("/b/cam8/x%1.jpg").arg(i)); img(r + QString("/b/raw16/x%1.png").arg(i), 64, 48, QImage::Format_Grayscale16); img(r + QString("/b/big/x%1.jpg").arg(i), 128, 96); } QStringList n; for (int i = 0; i < 6; ++i) n << QString("thermal_8_bit/x%1.jpg").arg(i); put(r + "/b/annotations.json", coco(n));
    l = load(r + "/b"); CHECK(l->set.versions == QStringList({"big", "cam8", "raw16"}) && l->set.version == "cam8"); l = load(r + "/b", 0, "big"); CHECK(l->set.version == "big" && near(l->p.resolvedShapes(0).value(0).boundingRect(), QRectF(10, 12, 40, 20))); CHECK(l->read.toText().contains("scaled"));
    // The usual COCO folders, keypoints beside instances; same names in two folders.
    for (const char *s : {"train2017", "val2017"}) for (int i = 0; i < 3; ++i) img(r + QString("/c/%1/%2.jpg").arg(s).arg(i)); put(r + "/c/annotations/instances_train2017.json", coco({"0.jpg", "1.jpg", "2.jpg"})); put(r + "/c/annotations/instances_val2017.json", coco({"0.jpg", "1.jpg"})); put(r + "/c/annotations/person_keypoints_val2017.json", coco({"0.jpg"}));
    l = load(r + "/c"); CHECK(l->found.sources[0].name == "instances" && l->found.sources[0].files.size() == 2); CHECK(l->p.frameCount() == 5 && l->read.shapes == 5); CHECK(part(l->p, "val2017/1.jpg") == DatasetPart::Val && part(l->p, "train2017/1.jpg") == DatasetPart::Train); CHECK(l->p.resolvedShapes(frame(l->p, "train2017/1.jpg")).size() == 1);
    // Every camera has an image 1: by path in COCO, by folder in YOLO.
    { QStringList n; for (int c = 1; c < 4; ++c) for (int i = 0; i < 3; ++i) { n << QString("cam%1/%2.jpg").arg(c).arg(i); img(r + "/e/images/" + n.last()); img(r + "/f/images/train/" + n.last()); put(r + QString("/f/labels/train/cam%1/%2.txt").arg(c).arg(i), QString("%1 0.5 0.5 0.2 0.2\n").arg(c).toUtf8()); } put(r + "/e/coco.json", coco(n)); auto m = load(r + "/e"); CHECK(m->p.frameCount() == 9 && m->read.shapes == 9 && m->set.versions.isEmpty()); m = load(r + "/f"); CHECK(m->format == "yolo" && m->p.frameCount() == 9 && m->read.shapes == 9); bool right = true; for (int f = 0; f < 9; ++f) right = right && m->p.resolvedShapes(f).size() == 1 && cls(m->p, m->p.resolvedShapes(f)[0]).right(1) == m->p.frameLabel(f).section("cam", 1).left(1); CHECK(right); }
    // Save and reopen: subfolders, split and labels survive.
    QString e; CHECK(l->p.save(r + "/c/project.json", &e)); Project q; CHECK(q.load(r + "/c/project.json", &e)); CHECK(q.frameCount() == 5 && q.totalShapeCount() == 5 && q.datasetSplit().frames == l->p.datasetSplit().frames && !q.frameAt(3).isNull());
    // Not there at all.
    put(r + "/d/coco.json", coco({"gone.jpg"})); img(r + "/d/other.jpg"); l = load(r + "/d"); CHECK(!l->opened.ok || l->p.frameCount() == 0);
}

static void testYolo(const QString &r)
{
    std::printf("-- YOLO: without data.yaml, names, segments, predictions\n");
    for (const char *s : {"train", "val", "test"}) for (int i = 0; i < 4; ++i) { img(r + QString("/a/images/%1/%1.x_%2.jpg").arg(s).arg(i)); if (i < 3) put(r + QString("/a/labels/%1/%1.x_%2.txt").arg(s).arg(i), "1 0.5 0.5 0.25 0.5 \n0 0.1 0.1 0.9 0.1 0.5 0.8\n2 0.5 0.5 0.1 0.1 0.77\n"); }
    put(r + "/a/readme.txt", "Hello there\n"); auto l = load(r + "/a"); CHECK(l->format == "yolo" && l->opened.ok && l->p.frameCount() == 12 && l->read.shapes == 27); CHECK(l->p.datasetSplit().count(DatasetPart::Test) == 4 && part(l->p, "val.x_3.jpg") == DatasetPart::Val); CHECK(l->read.toText().contains("class_0")); CHECK(l->read.toText().contains("3 image(s) have no label file"));
    const auto s = l->p.resolvedShapes(frame(l->p, "train.x_0.jpg")); CHECK(s.size() == 3 && near(s.value(0).rect(), QRectF(24, 12, 16, 24)) && s.value(1).type() == ShapeType::Polygon && cls(l->p, s.value(0)) == "class_1"); CHECK(s.value(2).source() == ShapeSource::Predicted && s.value(2).attributes().value("confidence").toDouble() == 0.77);
    CHECK(!l->p.annotationsAt(frame(l->p, "train.x_3.jpg")).boxesComplete() && l->p.annotationsAt(frame(l->p, "train.x_0.jpg")).boxesComplete());
    put(r + "/a/classes.txt", "tree\ncar\nbus\ndog\n"); l = load(r + "/a"); CHECK(l->p.labelSchema().classes().size() == 4 && cls(l->p, l->p.resolvedShapes(0).value(0)) == "car");
    put(r + "/a/data.yaml", "names: [t, c, b]\n"); l = load(r + "/a"); CHECK(cls(l->p, l->p.resolvedShapes(0).value(0)) == "c"); l = load(r + "/a/images/val"); CHECK(l->format == "yolo" && l->p.frameCount() == 4 && l->read.shapes == 9 && !l->read.toText().contains("not in this folder"));
    // Roboflow's order of folders, labels beside images.
    for (const char *s2 : {"train", "valid"}) for (int i = 0; i < 3; ++i) { img(r + QString("/b/%1/images/%2.jpg").arg(s2).arg(i)); put(r + QString("/b/%1/labels/%2.txt").arg(s2).arg(i), "0 0.5 0.5 0.2 0.2\n"); } l = load(r + "/b"); CHECK(l->p.frameCount() == 6 && part(l->p, "valid/images/1.jpg") == DatasetPart::Val && l->p.resolvedShapes(0).size() == 1);
    for (int i = 0; i < 3; ++i) { img(r + QString("/c/%1.jpg").arg(i)); put(r + QString("/c/%1.txt").arg(i), "0 0.5 0.5 0.2 0.2\n"); } l = load(r + "/c"); CHECK(l->format == "yolo" && l->p.frameCount() == 3);
}

static QByteArray voc(const QString &file, const QString &objects, int w = 64, int depth = 3) { return QString("<annotation><folder>x</folder><filename>%1</filename><size><width>%2</width><height>48</height><depth>%3</depth></size>%4</annotation>").arg(file).arg(w).arg(depth).arg(objects).toUtf8(); }
static void testVoc(const QString &r)
{
    std::printf("-- Pascal VOC\n"); const QString box = "<object><name>person</name><difficult>1</difficult><bndbox><xmin>5</xmin><ymin>6</ymin><xmax>25</xmax><ymax>16</ymax></bndbox><part><name>head</name><bndbox><xmin>1</xmin><ymin>1</ymin><xmax>2</xmax><ymax>2</ymax></bndbox></part></object>";
    for (int i = 0; i < 5; ++i) { img(r + QString("/a/infrared/%1/%2.jpg").arg(i < 3 ? "train" : "test").arg(i), 64, 48, QImage::Format_Grayscale8); img(r + QString("/a/visible/%1/%2.jpg").arg(i < 3 ? "train" : "test").arg(i)); put(r + QString("/a/Annotations/%1.xml").arg(i), voc(QString("%1.jpg").arg(i), box, 64, 1)); }
    auto l = load(r + "/a"); CHECK(l->format == "voc" && l->set.versions == QStringList({"infrared", "visible"}) && l->set.version == "infrared"); CHECK(l->p.frameCount() == 5 && l->read.shapes == 5 && l->p.datasetSplit().count(DatasetPart::Test) == 2); const AnnoShape s = l->p.resolvedShapes(0).value(0); CHECK(cls(l->p, s) == "person" && near(s.rect(), QRectF(5, 6, 20, 10)) && s.attributes().value("difficult").toInt() == 1 && l->p.labelSchema().classes().size() == 1);
    l = load(r + "/a", 0, "visible"); CHECK(l->set.version == "visible" && l->p.framePath(0).contains("/visible/"));
    for (int i = 0; i < 4; ++i) { img(r + QString("/b/JPEGImages/i%1.jpg").arg(i)); if (i < 3) put(r + QString("/b/Annotations/i%1.xml").arg(i), voc("image.jpg", i == 1 ? QString("<object><name>ship</name><robndbox><cx>30</cx><cy>20</cy><w>20</w><h>8</h><angle>0.5</angle></robndbox></object>") : box)); } put(r + "/b/ImageSets/Main/train.txt", "i0\ni1\n"); put(r + "/b/ImageSets/Main/val.txt", "i2\n"); put(r + "/b/ImageSets/Main/ship_val.txt", "i0 1\n");
    l = load(r + "/b"); CHECK(l->p.frameCount() == 4 && part(l->p, "i2.jpg") == DatasetPart::Val && part(l->p, "i0.jpg") == DatasetPart::Train); const AnnoShape t = l->p.resolvedShapes(frame(l->p, "i1.jpg")).value(0); CHECK(std::abs(t.rotation() - 28.6479) < 0.01 && near(t.rect(), QRectF(20, 16, 20, 8)));
}

static void testJsonKinds(const QString &r)
{
    std::printf("-- BDD100K, LabelMe, Label Studio, CVAT\n");
    for (int i = 0; i < 3; ++i) img(r + QString("/bdd/images/100k/%1/b%2.jpg").arg(i < 2 ? "train" : "val").arg(i));
    const auto bdd = [](const QString &n) { return QJsonObject{{"name", n}, {"attributes", QJsonObject{{"weather", "rainy"}, {"scene", "undefined"}, {"timeofday", "night"}}}, {"labels", QJsonArray{QJsonObject{{"id", 1}, {"category", "car"}, {"attributes", QJsonObject{{"occluded", true}, {"truncated", false}, {"trafficLightColor", "none"}}}, {"box2d", QJsonObject{{"x1", 5}, {"y1", 6}, {"x2", 25}, {"y2", 16}}}}, QJsonObject{{"id", 2}, {"category", "lane"}, {"poly2d", QJsonArray{QJsonObject{{"vertices", QJsonArray{QJsonArray{0, 0}, QJsonArray{10, 0}, QJsonArray{20, 10}, QJsonArray{20, 20}}}, {"types", "LCCC"}, {"closed", false}}}}}, QJsonObject{{"id", 3}, {"category", "truck"}, {"poly2d", QJsonArray{QJsonObject{{"vertices", QJsonArray{QJsonArray{1, 1}, QJsonArray{9, 2}, QJsonArray{5, 9}}}, {"types", "LLL"}, {"closed", true}}, QJsonObject{{"vertices", QJsonArray{QJsonArray{30, 1}, QJsonArray{39, 2}, QJsonArray{35, 9}}}, {"types", "LLL"}, {"closed", true}}}}}}}}; };
    put(r + "/bdd/labels/det_train.json", QJsonDocument(QJsonArray{bdd("b0.jpg"), bdd("b1.jpg"), bdd("missing.jpg")}).toJson()); put(r + "/bdd/labels/det_val.json", QJsonDocument(QJsonObject{{"frames", QJsonArray{bdd("b2.jpg")}}}).toJson());
    auto l = load(r + "/bdd"); CHECK(l->format == "bdd100k" && l->p.frameCount() == 3 && l->set.missingImages == 1); CHECK(l->p.datasetSplit().count(DatasetPart::Val) == 1); { const auto s = l->p.resolvedShapes(0); CHECK(s.size() == 4 && s[0].attributes().keys() == QStringList{"occluded"} && s[1].type() == ShapeType::Polyline && s[1].points().size() == 9 && s[1].points().last() == QPointF(20, 20)); CHECK(s[2].attributes().value("coco_group") == s[3].attributes().value("coco_group") && s[2].attributes().contains("coco_group")); CHECK(tags(l->p, 0) == QStringList({"rainy", "night"}) || tags(l->p, 0) == QStringList({"night", "rainy"})); CHECK(!l->p.imageClasses().onlyOne); }

    QImage m(10, 6, QImage::Format_Grayscale8); m.fill(255); QByteArray png; { QBuffer b(&png); b.open(QIODevice::WriteOnly); m.save(&b, "PNG"); }
    for (int i = 0; i < 3; ++i) { img(r + QString("/lm/p%1.jpg").arg(i)); if (i < 2) put(r + QString("/lm/p%1.json").arg(i), QJsonDocument(QJsonObject{{"version", "5.4.1"}, {"flags", QJsonObject{{"night", i == 0}, {"rain", false}}}, {"imagePath", QString("p%1.jpg").arg(i)}, {"imageWidth", 64}, {"imageHeight", 48}, {"shapes", QJsonArray{
        QJsonObject{{"label", "a"}, {"shape_type", "rectangle"}, {"points", QJsonArray{QJsonArray{25, 16}, QJsonArray{5, 6}}}, {"description", "the left one"}}, QJsonObject{{"label", "a"}, {"shape_type", "polygon"}, {"group_id", 4}, {"points", QJsonArray{QJsonArray{1, 1}, QJsonArray{9, 1}, QJsonArray{9, 9}, QJsonArray{1, 9}}}}, QJsonObject{{"label", "l"}, {"shape_type", "linestrip"}, {"points", QJsonArray{QJsonArray{1, 1}, QJsonArray{9, 1}, QJsonArray{9, 9}}}}, QJsonObject{{"label", "p"}, {"shape_type", "point"}, {"points", QJsonArray{QJsonArray{3, 4}}}}, QJsonObject{{"label", "c"}, {"shape_type", "circle"}, {"points", QJsonArray{QJsonArray{30, 20}, QJsonArray{30, 30}}}},
        QJsonObject{{"label", "m"}, {"shape_type", "mask"}, {"points", QJsonArray{QJsonArray{20, 10}, QJsonArray{30, 16}}}, {"mask", QString::fromLatin1(png.toBase64())}}, QJsonObject{{"label", "r"}, {"shape_type", "rotation"}, {"points", QJsonArray{QJsonArray{20, 10}, QJsonArray{40, 10}, QJsonArray{40, 20}, QJsonArray{20, 20}}}}}}}).toJson()); }
    l = load(r + "/lm"); CHECK(l->format == "labelme" && l->p.frameCount() == 3 && l->read.shapes == 14); { const auto s = l->p.resolvedShapes(0); CHECK(near(s[0].rect(), QRectF(5, 6, 20, 10)) && s[0].text().text == "the left one"); CHECK(s[1].type() == ShapeType::Polygon && s[1].attributes().contains("coco_group") && s[2].type() == ShapeType::Polyline && s[3].type() == ShapeType::Keypoint); CHECK(near(s[4].boundingRect(), QRectF(20, 10, 20, 20)) && near(s[5].boundingRect(), QRectF(20, 10, 10, 6)) && near(s[6].rect(), QRectF(20, 10, 20, 10))); CHECK(tags(l->p, 0) == QStringList{"night"} && tags(l->p, 1).isEmpty() && l->p.imageClasses().schema.classes().size() == 2); }

    for (int i = 0; i < 2; ++i) img(r + QString("/ls/pics/k%1.jpg").arg(i)); const QJsonArray res{QJsonObject{{"type", "rectanglelabels"}, {"original_width", 64}, {"original_height", 48}, {"value", QJsonObject{{"x", 25}, {"y", 25}, {"width", 50}, {"height", 25}, {"rotation", 0}, {"rectanglelabels", QJsonArray{"car"}}}}}, QJsonObject{{"type", "polygonlabels"}, {"original_width", 64}, {"original_height", 48}, {"value", QJsonObject{{"points", QJsonArray{QJsonArray{0, 0}, QJsonArray{50, 0}, QJsonArray{25, 50}}}, {"polygonlabels", QJsonArray{"roof"}}}}}, QJsonObject{{"type", "choices"}, {"value", QJsonObject{{"choices", QJsonArray{"night"}}}}}, QJsonObject{{"type", "textarea"}, {"value", QJsonObject{{"text", QJsonArray{"A street."}}}}}};
    put(r + "/ls/export.json", QJsonDocument(QJsonArray{QJsonObject{{"id", 1}, {"data", QJsonObject{{"image", "/data/upload/1/0f3a9c1e-k0.jpg"}}}, {"annotations", QJsonArray{QJsonObject{{"was_cancelled", false}, {"result", res}}}}}, QJsonObject{{"id", 2}, {"data", QJsonObject{{"image", "/data/local-files/?d=pics%2Fk1.jpg"}}}, {"annotations", QJsonArray()}, {"predictions", QJsonArray{QJsonObject{{"result", res}}}}}}).toJson());
    l = load(r + "/ls"); CHECK(l->format == "labelstudio" && l->p.frameCount() == 2 && l->read.shapes == 4); { const int a = frame(l->p, "k0.jpg"), b = frame(l->p, "k1.jpg"); CHECK(near(l->p.resolvedShapes(a)[0].rect(), QRectF(16, 12, 32, 12)) && l->p.resolvedShapes(a)[1].type() == ShapeType::Polygon && tags(l->p, a) == QStringList{"night"}); CHECK(std::as_const(l->p).annotationsAt(a).texts().value(0).text == "A street." && !std::as_const(l->p).annotationsAt(a).texts().value(0).origin.isDraft() && std::as_const(l->p).annotationsAt(b).texts().value(0).origin.isDraft()); CHECK(l->p.resolvedShapes(b)[0].source() == ShapeSource::Predicted); }
    img(r + "/lsm/k0.jpg"); put(r + "/lsm/min.json", R"([{"id":1,"image":"/data/upload/1/0f3a9c1e-k0.jpg","label":[{"x":25,"y":25,"width":50,"height":25,"rotation":0,"rectanglelabels":["car"],"original_width":64,"original_height":48}],"weather":"rain","annotation_id":3,"annotator":1,"lead_time":2.5}])"); l = load(r + "/lsm"); CHECK(l->format == "labelstudio" && l->read.shapes == 1 && tags(l->p, 0) == QStringList{"rain"} && near(l->p.resolvedShapes(0).value(0).rect(), QRectF(16, 12, 32, 12)));

    for (int i = 0; i < 2; ++i) img(r + QString("/cv/images/c%1.jpg").arg(i)); put(r + "/cv/annotations.xml", R"(<?xml version="1.0"?><annotations><version>1.1</version><meta><task><name>job</name><labels><label><name>car</name><type>any</type></label><label><name>person</name><type>skeleton</type><sublabels><label><name>head</name></label></sublabels></label><label><name>night</name><type>tag</type></label></labels></task></meta>
<image id="0" name="c0.jpg" width="64" height="48" subset="Train"><box label="car" occluded="1" xtl="5" ytl="6" xbr="25" ybr="16" rotation="30"><attribute name="colour">red</attribute></box><polygon label="car" points="1,1;9,1;5,9"/><polyline label="car" points="1,1;9,1"/><points label="car" points="3,4;5,6"/><mask label="car" rle="0,4,2,6" left="10" top="20" width="4" height="3"/><cuboid label="car" xtl1="1"/><skeleton label="person"><points label="head" outside="0" occluded="0" points="7,8"/><points label="foot" outside="1" occluded="0" points="0,0"/></skeleton><tag label="night" source="manual"/></image><image id="1" name="c1.jpg" width="64" height="48" subset="Validation"/></annotations>)");
    l = load(r + "/cv"); CHECK(l->format == "cvat" && l->p.frameCount() == 2 && l->read.shapes == 7); { const auto s = l->p.resolvedShapes(0); CHECK(s[0].rotation() == 30 && s[0].attributes().value("colour") == "red" && s[0].attributes().value("occluded").toInt() == 1); CHECK(near(s[5].boundingRect(), QRectF(10, 20, 4, 3))); CHECK(s[6].type() == ShapeType::Skeleton && s[6].visibilityFlags() == QVector<int>({2, 0}) && l->p.labelSchema().templateForClass(s[6].labelId()).pointNames == QStringList({"head", "foot"})); CHECK(tags(l->p, 0) == QStringList{"night"} && part(l->p, "c1.jpg") == DatasetPart::Val && l->read.toText().contains("cuboids")); CHECK(l->p.labelSchema().findClassByName("head") == nullptr); }
    for (int i = 0; i < 12; ++i) img(r + QString("/cvv/images/frame_%1.PNG").arg(i, 6, 10, QChar('0'))); QString tr; for (int f : {0, 1, 2, 6, 7}) tr += QString("<box frame=\"%1\" outside=\"0\" occluded=\"0\" xtl=\"%2\" ytl=\"1\" xbr=\"%3\" ybr=\"9\"/>").arg(f).arg(f + 1).arg(f + 9); tr.replace("<box frame=\"6\"", "<box frame=\"3\" outside=\"1\" xtl=\"3\" ytl=\"1\" xbr=\"9\" ybr=\"9\"/><box frame=\"6\"");
    put(r + "/cvv/annotations.xml", ("<annotations><meta><original_size><width>64</width><height>48</height></original_size></meta><track id=\"0\" label=\"car\">" + tr + "</track><track id=\"1\" label=\"bus\"><box frame=\"4\" outside=\"0\" xtl=\"3\" ytl=\"1\" xbr=\"9\" ybr=\"9\"/></track></annotations>").toUtf8()); l = load(r + "/cvv"); CHECK(l->format == "cvat" && l->p.frameCount() == 12 && l->p.tracks().trackCount() == 2); QString on; for (int f = 0; f < 12; ++f) on += QString::number(l->p.resolvedShapes(f).size()); CHECK(on == "111010110000"); if (on != "111010110000") std::printf("   %s\n", qPrintable(on));
}

static QImage index(int w, int h, const QVector<QRgb> &table) { QImage i(w, h, QImage::Format_Indexed8); i.setColorTable(table); i.fill(0); return i; }
static void box(QImage &i, const QRect &r, int v) { for (int y = r.top(); y <= r.bottom(); ++y) for (int x = r.left(); x <= r.right(); ++x) i.scanLine(y)[x] = uchar(v); }
static double iou(const QVector<AnnoShape> &shapes, const QImage &want, int value) { QImage got(want.size(), QImage::Format_Grayscale8); got.fill(0); QPainter p(&got); p.setPen(Qt::NoPen); p.setBrush(Qt::white); for (const AnnoShape &s : shapes) p.drawPolygon(QPolygonF(s.points())); p.end(); int in = 0, un = 0; for (int y = 0; y < want.height(); ++y) for (int x = 0; x < want.width(); ++x) { const bool a = got.constScanLine(y)[x] > 0, b = want.constScanLine(y)[x] == value; in += a && b; un += a || b; } return un ? double(in) / un : 1; }
static void testMasks(const QString &r)
{
    std::printf("-- mask pictures\n"); QVector<QRgb> t(256, qRgb(0, 0, 0)); t[1] = qRgb(128, 0, 0); t[2] = qRgb(0, 128, 0); t[15] = qRgb(192, 128, 128); t[255] = qRgb(224, 224, 192); QImage one = index(64, 48, t); box(one, QRect(4, 4, 40, 30), 1); box(one, QRect(10, 10, 8, 8), 0); box(one, QRect(25, 12, 6, 6), 2); box(one, QRect(50, 30, 10, 10), 15); box(one, QRect(49, 30, 1, 10), 255);
    for (int i = 0; i < 4; ++i) { img(r + QString("/voc/JPEGImages/m%1.jpg").arg(i)); if (i < 3) { QDir().mkpath(r + "/voc/SegmentationClass"); one.save(r + QString("/voc/SegmentationClass/m%1.png").arg(i)); } }
    auto l = load(r + "/voc"); CHECK(l->format == "masks" && l->p.frameCount() == 4); CHECK(l->p.labelSchema().classes().size() == 20); QMap<QString, QVector<AnnoShape>> by; for (const AnnoShape &s : l->p.resolvedShapes(0)) by[cls(l->p, s)] << s; CHECK(by.keys() == QStringList({"aeroplane", "bicycle", "person"})); CHECK(iou(by["aeroplane"], one, 1) == 1.0 && iou(by["bicycle"], one, 2) == 1.0 && iou(by["person"], one, 15) == 1.0); CHECK(by["aeroplane"].size() == 1);   // its two holes kept in one outline
    // Cityscapes names, numbers, and its extra pictures.
    QImage ids(64, 48, QImage::Format_Grayscale8); ids.fill(7); box(ids, QRect(5, 5, 20, 10), 26); box(ids, QRect(40, 5, 10, 10), 0); for (int i = 0; i < 2; ++i) { const QString s = QString("aachen_%1_000019").arg(i, 6, 10, QChar('0')); img(r + "/cs/leftImg8bit/train/aachen/" + s + "_leftImg8bit.png"); QDir().mkpath(r + "/cs/gtFine/train/aachen"); ids.save(r + "/cs/gtFine/train/aachen/" + s + "_gtFine_labelIds.png"); ids.save(r + "/cs/gtFine/train/aachen/" + s + "_gtFine_instanceIds.png"); }
    l = load(r + "/cs"); CHECK(l->format == "masks" && l->p.frameCount() == 2 && l->found.sources[0].name.contains("labelIds")); by.clear(); for (const AnnoShape &s : l->p.resolvedShapes(0)) by[cls(l->p, s)] << s; CHECK(by.keys() == QStringList({"car", "road"}) && iou(by["road"], ids, 7) == 1.0);
    // Black and white; and colours with a list of what they mean.
    QImage bw(64, 48, QImage::Format_Grayscale8); bw.fill(0); box(bw, QRect(8, 8, 20, 20), 255); QImage rgb(64, 48, QImage::Format_RGB32); rgb.fill(qRgb(0, 0, 0)); for (int y = 5; y < 20; ++y) for (int x = 5; x < 30; ++x) rgb.setPixel(x, y, qRgb(64, 0, 128)); for (int i = 0; i < 3; ++i) { img(r + QString("/bw/images/z%1.jpg").arg(i)); QDir().mkpath(r + "/bw/masks"); bw.save(r + QString("/bw/masks/z%1_mask.png").arg(i)); img(r + QString("/rgb/images/z%1.jpg").arg(i)); QDir().mkpath(r + "/rgb/masks"); rgb.save(r + QString("/rgb/masks/z%1.png").arg(i)); } put(r + "/rgb/class_dict.csv", "name,r,g,b\nCar,64,0,128\nVoid,0,0,0\n");
    l = load(r + "/bw"); CHECK(l->read.shapes == 3 && cls(l->p, l->p.resolvedShapes(0).value(0)) == "object" && near(l->p.resolvedShapes(0).value(0).boundingRect(), QRectF(8, 8, 20, 20))); l = load(r + "/rgb"); CHECK(l->read.shapes == 3 && cls(l->p, l->p.resolvedShapes(0).value(0)) == "Car" && l->p.labelSchema().classes().size() == 1);
}

static void testClasses(const QString &r)
{
    std::printf("-- classification folders, images only\n"); for (const char *s : {"train", "val"}) for (const char *c : {"dog", "cat", "test"}) for (int i = 0; i < 3; ++i) img(r + QString("/a/%1/%2/%3.jpg").arg(s, c).arg(i)); auto l = load(r + "/a"); CHECK(l->format == "classification" || l->format == "images"); l.reset();
    for (const char *s : {"train", "val"}) for (const char *c : {"dog", "cat"}) for (int i = 0; i < 3; ++i) img(r + QString("/b/%1/%2/%3.jpg").arg(s, c).arg(i)); l = load(r + "/b"); CHECK(l->format == "classification" && l->p.frameCount() == 12 && l->p.imageClasses().onlyOne && l->p.imageClasses().schema.classes().size() == 2 && l->p.imageClasses().schema.classes()[0].name == "cat"); CHECK(tags(l->p, frame(l->p, "val/dog/1.jpg")) == QStringList{"dog"} && part(l->p, "val/dog/1.jpg") == DatasetPart::Val && part(l->p, "train/dog/1.jpg") == DatasetPart::Train);
    for (int v = 0; v < 12; ++v) for (int i = 0; i < 2; ++i) img(r + QString("/seq/clip_%1/%2.jpg").arg(v, 3, 10, QChar('0')).arg(i)); l = load(r + "/seq"); CHECK(l->format == "images" && l->p.frameCount() == 24 && !l->found.hasLabels()); for (int i = 0; i < 25; ++i) { img(r + QString("/pair/cam8/%1.jpg").arg(i)); img(r + QString("/pair/raw/%1.jpg").arg(i)); } l = load(r + "/pair"); CHECK(l->format == "images" && l->p.frameCount() == 25 && l->set.versions == QStringList({"cam8", "raw", "*"})); l = load(r + "/pair", 0, "*"); CHECK(l->p.frameCount() == 50);
    img(r + "/top/x.jpg"); img(r + "/top/sub/y.jpg"); l = load(r + "/top"); CHECK(!l->found.hasLabels() && l->p.frameCount() == 1); l = load(r + "/top", 1); CHECK(l->p.frameCount() == 2); CHECK(DatasetDetector::detect(r + "/none").sources.isEmpty());
}

static void testExports(const QString &r)
{
    std::printf("-- exports read back\n"); const QString src = r + "/src"; for (int i = 0; i < 10; ++i) img(src + QString("/%1.jpg").arg(QChar('a' + i))); Project p; QString e; p.openFolder(src, &e); const int car = p.labelSchema().addClass("car", Qt::red), road = p.labelSchema().addClass("road", Qt::gray), dog = p.labelSchema().addClass("dog", Qt::red); ImageClassSet ic; ic.onlyOne = true; const int night = ic.schema.ensureClass("night"), day = ic.schema.ensureClass("day/bright"); p.setImageClasses(ic);
    const QVector<QPointF> roadRing{{2, 2}, {60, 2}, {60, 46}, {2, 46}}, carRing{{10, 10}, {30, 10}, {20, 30}};
    for (int i = 0; i < 10; ++i) { FrameAnnotations a; a.addShape(AnnoShape::makePolygon(carRing, car)); AnnoShape rd = AnnoShape::makePolygon({{2, 2}, {60, 2}, {61, 46}, {2, 45}}, road); a.addShape(rd); if (i % 2) { AnnoShape b = AnnoShape::makeRect(QRectF(40, 20, 12, 10), dog); b.setAttribute("truncated", 1); a.addShape(b); } a.setImageClasses({i % 3 ? day : night}); ImageText c; c.text = "x"; if (i == 0) a.setTexts({c}); p.setAnnotations(i, a); }
    ExportOptions o; o.valSplit = 0.2; const auto out = [&](const char *id) { o.outputDir = r + "/out_" + id; const IDatasetFormat *f = FormatRegistry::formatById(id); o.task = f->supportedTasks().contains(DatasetTask::Detection) ? DatasetTask::Detection : *f->supportedTasks().constBegin(); const IoReport rep = f->exportDataset(p, o); if (!rep.ok) std::printf("   %s: %s\n", id, qPrintable(rep.error)); CHECK(rep.ok); return rep; };
    IoReport rep = out("voc"); auto l = load(o.outputDir); CHECK(l->format == "voc" && l->p.frameCount() == 10 && l->read.shapes == 25 && l->p.datasetSplit().count(DatasetPart::Val) == 2); CHECK(rep.toText().contains("upright box")); { const auto s = l->p.resolvedShapes(frame(l->p, "b.jpg")); CHECK(near(s.value(0).rect(), QRectF(10, 10, 20, 20)) && s.value(2).attributes().value("truncated").toInt() == 1); }
    rep = out("labelme"); l = load(o.outputDir); CHECK(l->format == "labelme" && l->p.frameCount() == 10 && l->read.shapes == 25 && l->p.datasetSplit().count(DatasetPart::Val) == 2 && tags(l->p, frame(l->p, "/a.jpg")) == QStringList{"night"}); CHECK(rep.toText().contains("1 caption")); { const auto s = l->p.resolvedShapes(frame(l->p, "b.jpg")); CHECK(s.value(0).points() == carRing && s.value(2).type() == ShapeType::Rect); }
    rep = out("masks"); QImage m(o.outputDir + "/masks/train/b.png"); if (m.isNull()) m = QImage(o.outputDir + "/masks/val/b.png"); CHECK(m.format() == QImage::Format_Indexed8 && m.pixelIndex(20, 15) == 1 && m.pixelIndex(5, 5) == 2 && m.pixelIndex(0, 0) == 0); CHECK(m.pixelIndex(45, 25) == 2); CHECK(rep.toText().contains("only a box")); l = load(o.outputDir); CHECK(l->format == "masks" && l->p.frameCount() == 10); QMap<QString, QVector<AnnoShape>> by; for (const AnnoShape &s : l->p.resolvedShapes(frame(l->p, "b.jpg"))) by[cls(l->p, s)] << s; CHECK(by.contains("car") && by.contains("road") && iou(by["car"], m, 1) > 0.97 && iou(by["road"], m, 2) > 0.97);
    rep = out("classification"); CHECK(QFile::exists(o.outputDir + "/train/day_bright/b.jpg") || QFile::exists(o.outputDir + "/val/day_bright/b.jpg")); CHECK(QFile::exists(o.outputDir + "/labels.csv")); l = load(o.outputDir); CHECK(l->format == "classification" && l->p.frameCount() == 10 && tags(l->p, frame(l->p, "night/a.jpg")) == QStringList{"night"});
    CHECK(!FormatRegistry::formatById("classification")->filesReplacedByExport(p, o).isEmpty());
    ic = p.imageClasses(); ic.onlyOne = false; p.setImageClasses(ic); FrameAnnotations a = std::as_const(p).annotationsAt(0); a.setImageClasses({night, day}); p.setAnnotations(0, a); o.replacePreviousExport = true; rep = out("classification"); CHECK(rep.toText().contains("more than one class") && QDir(o.outputDir + "/train/night").entryList(QDir::Files).isEmpty()); { QFile f(o.outputDir + "/labels.csv"); CHECK(f.open(QIODevice::ReadOnly)); const QString t = f.readAll(); CHECK(t.startsWith("filename,split,night,day/bright\n") && t.contains("a.jpg,") && t.contains(",1,1\n")); }
    Project none; none.openFolder(src, &e); CHECK(!FormatRegistry::formatById("classification")->exportDataset(none, o).ok);
    // Image classes in the project file, and COCO/YOLO unaffected by them.
    CHECK(p.save(r + "/p.json", &e)); Project q; CHECK(q.load(r + "/p.json", &e)); CHECK(tags(q, 0).size() == 2 && !q.imageClasses().onlyOne); FrameAnnotations only; only.setImageClasses({night}); only.markDone(true, false); CHECK(!only.boxesComplete());
    o.replacePreviousExport = false; Project t2; t2.openFolder(src, &e); t2.setImageClasses(ic); FrameAnnotations w; w.setImageClasses({night}); t2.setAnnotations(0, w); const int c2 = t2.labelSchema().addClass("car", Qt::red); FrameAnnotations w1; w1.addShape(AnnoShape::makeRect(QRectF(1, 1, 9, 9), c2)); t2.setAnnotations(1, w1); o.outputDir = r + "/y"; o.task = DatasetTask::Detection; CHECK(FormatRegistry::formatById("yolo")->exportDataset(t2, o).ok && !QFile::exists(o.outputDir + "/labels/train/a.txt"));
}

// Tracks as MOTChallenge has them, and turned boxes as DOTA has them.
static void testMotAndDota(const QString &r)
{
    std::printf("-- MOT, DOTA, CVAT's attributes\n");
    // Two sequences that both count their objects from 1; one has names, a gap and boxes that do not count.
    for (int i = 1; i <= 8; ++i) {
        img(r + QString("/mot/train/S-01/img1/%1.jpg").arg(i, 6, 10, QChar('0')));
        img(r + QString("/mot/train/S-02/img1/%1.jpg").arg(i, 6, 10, QChar('0')));
    }
    put(r + "/mot/train/S-01/seqinfo.ini", "[Sequence]\nname=S-01\nimDir=img1\nframeRate=30\nseqLength=8\nimWidth=64\nimHeight=48\nimExt=.jpg\n");
    put(r + "/mot/train/S-01/gt/labels.txt", "forklift\npallet\n");
    put(r + "/mot/train/S-01/gt/gt.txt", "1,1,5,6,20,10,1,1,1\n2,1,6,6,20,10,1,1,0.4\n3,1,7,6,20,10,1,1,0\n6,1,10,6,20,10,1,1,1\n4,2,30,20,8,8,1,2,1\n4,3,1,1,5,5,0,1,1\nnonsense\n");
    put(r + "/mot/train/S-02/gt/gt.txt", "1,1,5,6,20,10,1,1,1\n2,1,5,6,20,10,1,1,1\n2,2,5,6,20,10,1,3,1\n");
    put(r + "/mot/train/S-02/det/det.txt", "1,-1,5,6,20,10,0.9,-1,-1,-1\n");
    auto l = load(r + "/mot");
    CHECK(l->format == "mot" && l->opened.ok && l->p.frameCount() == 16 && l->read.shapes == 8);
    CHECK(l->p.tracks().trackCount() == 4 && l->read.toText().contains("not to be scored") && l->read.toText().contains("1 line(s)"));
    {
        QString on;
        for (int f = 0; f < 8; ++f)
            on += QString::number(l->p.resolvedShapes(frame(l->p, QString("S-01/img1/%1.jpg").arg(f + 1, 6, 10, QChar('0')))).size());
        CHECK(on == "11110100");   // away on frame 4, where another object is, and on frame 5, which has no row at all
        const auto s = l->p.resolvedShapes(frame(l->p, "S-01/img1/000002.jpg"));
        CHECK(s.size() == 1 && cls(l->p, s.value(0)) == "forklift" && near(s.value(0).rect(), QRectF(6, 6, 20, 10)));
        QStringList names;
        for (const AnnoShape &one : l->p.resolvedShapes(frame(l->p, "S-02/img1/000002.jpg")))
            names << cls(l->p, one);
        names.sort();
        CHECK(names == QStringList({"car", "pedestrian"}));
    }

    // A folder of frames with a track, written and read back; loose shapes stay out.
    const QString src = r + "/clip one";
    for (int i = 0; i < 6; ++i)
        img(src + QString("/shot%1.png").arg(i));
    Project p;
    QString e;
    p.openFolder(src, &e);
    const int car = p.labelSchema().addClass("small car", Qt::red), dog = p.labelSchema().addClass("dog", Qt::blue);
    ExportOptions o;
    o.outputDir = r + "/out_mot";
    const IDatasetFormat *mot = FormatRegistry::formatById("mot");
    CHECK(!mot->exportDataset(p, o).ok);   // no tracks
    const int id = p.tracks().createTrack(dog, ShapeType::Rect);
    p.tracks().track(id)->setKeyframe(1, AnnoShape::makeRect(QRectF(4, 4, 10, 10), dog));
    p.tracks().track(id)->setKeyframe(4, AnnoShape::makeRect(QRectF(34, 4, 10, 10), dog), false, true);
    FrameAnnotations a;
    a.addShape(AnnoShape::makeRect(QRectF(1, 1, 9, 9), car));
    p.setAnnotations(0, a);
    o.valSplit = 0.5;
    const IoReport rep = mot->exportDataset(p, o);
    CHECK(rep.ok && rep.tracks == 1 && rep.shapes == 4 && !rep.split && rep.toText().contains("no track") && rep.toText().contains("not divided"));
    if (!rep.ok)
        std::printf("   %s\n", qPrintable(rep.error));
    const auto read = [](const QString &path) { QFile f(path); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); };
    CHECK(read(o.outputDir + "/clip_one/gt/gt.txt").startsWith("2,1,4,4,10,10,1,2,1\n3,1,14,4,10,10,1,2,1\n"));
    CHECK(read(o.outputDir + "/clip_one/gt/gt.txt").endsWith("5,1,34,4,10,10,1,2,0\n"));
    CHECK(read(o.outputDir + "/clip_one/gt/labels.txt") == "small car\ndog\n");
    CHECK(read(o.outputDir + "/clip_one/seqinfo.ini").contains("seqLength=6\nimWidth=64\nimHeight=48\nimExt=.png"));
    CHECK(QDir(o.outputDir + "/clip_one/img1").entryList(QDir::Files) == QStringList({"000001.png", "000002.png", "000003.png", "000004.png", "000005.png", "000006.png"}));
    l = load(o.outputDir);
    CHECK(l->format == "mot" && l->p.frameCount() == 6 && l->p.tracks().trackCount() == 1 && l->read.shapes == 4);
    CHECK(near(l->p.resolvedShapes(2).value(0).rect(), QRectF(14, 4, 10, 10)) && l->p.resolvedShapes(0).isEmpty() && l->p.resolvedShapes(5).isEmpty());
    CHECK(!mot->filesReplacedByExport(p, o).isEmpty());
    o.replacePreviousExport = true;
    CHECK(mot->exportDataset(p, o).ok && QDir(o.outputDir + "/clip_one/img1").entryList(QDir::Files).size() == 6);
    // Its own images under other names must never be touched.
    CHECK(QDir(src).entryList(QDir::Files).size() == 6);

    // DOTA: a header, a turned box, an upright one, a hard one, corners the other way round.
    for (const char *s : {"train", "val"}) {
        for (int i = 0; i < 3; ++i) {
            img(r + QString("/dota/%1/images/P%2%3.png").arg(s).arg(s[0]).arg(i));
            put(r + QString("/dota/%1/labelTxt/P%2%3.txt").arg(s).arg(s[0]).arg(i),
                i == 2 ? "" : "imagesource:GoogleEarth\ngsd:0.146\n30 10 40 20 30 30 20 20 plane 0\n5 5 15 5 15 12 5 12 small-vehicle 1\nbroken line\n");
        }
    }
    l = load(r + "/dota");
    CHECK(l->format == "dota" && l->opened.ok && l->p.frameCount() == 6 && l->read.shapes == 8 && l->read.toText().contains("4 line(s)"));
    CHECK(l->p.datasetSplit().count(DatasetPart::Val) == 3);
    {
        const auto s = l->p.resolvedShapes(frame(l->p, "Pt0.png"));
        CHECK(s.size() == 2 && s[0].isRotated() && std::abs(s[0].rotation() - 45.0) < 0.5 && std::abs(s[0].rect().width() - 14.14) < 0.1);
        CHECK(cls(l->p, s[1]) == "small-vehicle" && s[1].attributes().value("difficult").toInt() == 1 && near(s[1].rect(), QRectF(5, 5, 10, 7)));
        // Out again: the same corners in the same order.
        ExportOptions d;
        d.outputDir = r + "/out_dota";
        const IoReport out = FormatRegistry::formatById("dota")->exportDataset(l->p, d);
        CHECK(out.ok && read(d.outputDir + "/labelTxt/Pt0.txt") == "30.0 10.0 40.0 20.0 30.0 30.0 20.0 20.0 plane 0\n5.0 5.0 15.0 5.0 15.0 12.0 5.0 12.0 small-vehicle 1\n");
        std::printf("%s", read(d.outputDir + "/labelTxt/Pt0.txt").constData());
    }
    // Every angle comes back.
    Project turned;
    turned.openFolder(src, &e);
    const int thing = turned.labelSchema().addClass("small car", Qt::red);
    const QVector<double> angles{0, 10, 44, 46, 90, 135, 180, 200, 269, 300, 359, -30};
    FrameAnnotations many;
    for (double angle : angles) {
        AnnoShape s = AnnoShape::makeRect(QRectF(22, 19, 20, 10), thing);
        s.setRotation(angle);
        many.addShape(s);
    }
    many.addShape(AnnoShape::makePolygon({{10, 10}, {30, 10}, {20, 30}}, thing));
    turned.setAnnotations(0, many);
    ExportOptions d;
    d.outputDir = r + "/out_turned";
    d.valSplit = 0.0;
    const IoReport out = FormatRegistry::formatById("dota")->exportDataset(turned, d);
    CHECK(out.ok && out.shapes == 13 && out.toText().contains("small-car") && out.toText().contains("smallest turned box"));
    l = load(d.outputDir);
    CHECK(l->format == "dota" && l->read.shapes == 13);
    int same = 0;
    const auto back = l->p.resolvedShapes(0);
    for (int i = 0; i < angles.size(); ++i) {
        const double off = std::remainder(back.value(i).rotation() - angles.at(i), 360.0);
        const bool right = std::abs(off) < 0.5 && std::abs(back.value(i).rect().width() - 20.0) < 0.2 && std::abs(back.value(i).rect().height() - 10.0) < 0.2;
        if (!right)
            std::printf("   %.0f came back as %.1f, %.1f x %.1f\n", angles.at(i), back.value(i).rotation(), back.value(i).rect().width(), back.value(i).rect().height());
        same += right ? 1 : 0;
    }
    CHECK(same == angles.size());

    // What CVAT calls attributes are the fields of a class here.
    img(r + "/cvat/c.jpg");
    img(r + "/cvat/d.jpg");
    put(r + "/cvat/annotations.xml", R"(<annotations><meta><task><labels><label><name>car</name><attributes>
<attribute><name>colour</name><mutable>False</mutable><input_type>select</input_type><default_value>red</default_value><values>red
blue</values></attribute>
<attribute><name>braking</name><mutable>True</mutable><input_type>checkbox</input_type><values>false</values></attribute>
<attribute><name>wheels</name><mutable>False</mutable><input_type>number</input_type><values>1
10
1</values></attribute></attributes></label><label><name>dog</name><attributes></attributes></label></labels></task></meta>
<image id="0" name="c.jpg" width="64" height="48"><box label="car" xtl="1" ytl="2" xbr="11" ybr="12"><attribute name="colour">blue</attribute><attribute name="braking">true</attribute><attribute name="wheels">4</attribute></box></image></annotations>)");
    l = load(r + "/cvat");
    const LabelClass *label = l->p.labelSchema().findClassByName("car");
    CHECK(l->format == "cvat" && label && label->fields.size() == 3 && l->p.labelSchema().findClassByName("dog")->fields.isEmpty());
    if (label && label->fields.size() == 3) {
        CHECK(label->fields[0] == (ClassField{"colour", ClassField::Kind::Choice, {"red", "blue"}, false}));
        CHECK(label->fields[1] == (ClassField{"braking", ClassField::Kind::YesNo, {}, true}) && label->fields[2].kind == ClassField::Kind::Number);
        const QVariantMap values = l->p.resolvedShapes(0).value(0).attributes();
        CHECK(values.value("colour") == "blue" && values.value("braking") == true && values.value("wheels") == 4.0);
        CHECK(label->emptyFields(l->p.resolvedShapes(0).value(0)).isEmpty());
    }
}

#include "more.inc"
#include "public.inc"
#include "faithful.inc"
#include "layouts.inc"
#include "customs.inc"
#include "training.inc"
#include "found.inc"
#include "cycle.inc"
#include "exportback.inc"
#include "nuimages.inc"

int main(int c, char **v) { std::setvbuf(stdout, nullptr, _IONBF, 0); QCoreApplication app(c, v); QTemporaryDir t; if (c > 2 && !std::strcmp(v[1], "look")) { for (int i = 2; i < c; ++i) { QElapsedTimer clock; clock.start(); const QString d = QString::fromLocal8Bit(v[i]); const auto found = DatasetDetector::detect(d, [&](int, int) { return clock.elapsed() < 40000; }); std::printf("== %s: %lld ms, %d images\n", qPrintable(d), clock.elapsed(), found.scan ? found.scan->imageCount() : -1); for (const auto &s : found.sources) std::printf("   %s %s, %d files, %d; %s\n", qPrintable(s.formatId), qPrintable(s.name), s.labelFileCount, s.confidence, s.custom ? QJsonDocument(s.custom->toJson()).toJson(QJsonDocument::Compact).constData() : ""); if (found.scan && !found.hasLabels()) if (const auto say = CustomFormats::suggest(*found.scan)) { std::printf("   best guess: %.2f found, %.2f fit, %d objects, %s\n", say->imagesFound, say->boxesFit, say->objects, qPrintable(say->format.missing())); for (const auto &f : say->fields.mid(0, 25)) std::printf("      %s: %s\n", qPrintable(f.path.join("/")), qPrintable(f.examples.join(" | ").left(120))); } } return 0; } if (c > 3 && !std::strcmp(v[1], "cycle")) { for (int i = 3; i < c; ++i) cycle(QString::fromLocal8Bit(v[2]), QString::fromLocal8Bit(v[i])); return 0; } if (c > 2 && !std::strcmp(v[1], "open")) { for (int i = 2; i < c; ++i) sayOpened(QString::fromLocal8Bit(v[i])); return 0; } if (c > 4 && !std::strcmp(v[1], "write")) { /* write FORMAT OUT SOURCE */ auto d = load(QString::fromLocal8Bit(v[4])); ExportOptions o; o.outputDir = QString::fromLocal8Bit(v[3]); o.emptyFrames = ExportOptions::EmptyFrames::All; const IoReport report = FormatRegistry::formatById(v[2])->exportDataset(d->p, o); std::printf("%s: %d tracks; %s: %d shapes, %d tracks. %s %s %s\n", qPrintable(d->format), d->p.tracks().trackCount(), v[2], report.shapes, report.tracks, qPrintable(report.error), qPrintable(report.warnings.join(' ')), qPrintable(report.notes.join(' '))); return report.ok ? 0 : 1; } if (c > 1 && !std::strcmp(v[1], "back")) { testExportCheck(t.path()); std::printf("%d checks, %d failures\n", checks, fails); return fails ? 1 : 0; } if (c > 1 && !std::strcmp(v[1], "nuimages")) { testNuImages(t.path()); std::printf("%d checks, %d failures\n", checks, fails); return fails ? 1 : 0; } if (c > 1 && !std::strcmp(v[1], "found")) { testFoundInPublic(t.path()); std::printf("%d checks, %d failures\n", checks, fails); return fails ? 1 : 0; } if (c > 1 && !std::strcmp(v[1], "customs")) { testCustoms(t.path() + "/z"); testCustomMore(t.path() + "/zz"); testParquet(t.path() + "/zp"); testPlainTree(); testTrainingFormats(c > 2 ? QString::fromLocal8Bit(v[2]) : t.path() + "/zt"); testTracksInPieces(t.path() + "/zi"); std::printf("%d checks, %d failures\n", checks, fails); return fails ? 1 : 0; } const QString r = TestPaths::folder(c > 1 ? QString::fromLocal8Bit(v[1]) : t.path()); testCustoms(r + "/z"); testCustomMore(r + "/zz"); testParquet(r + "/zp"); testPlainTree(); testTrainingFormats(r + "/zt"); testTracksInPieces(r + "/zi"); testCoco(r + "/coco_"); testYolo(r + "/yolo_"); testLayouts(r + "/layouts_"); testAdvice(); testConfigurations(r + "/conf_"); testTalker(); testVoc(r + "/voc_"); testJsonKinds(r + "/j"); testMasks(r + "/m"); testClasses(r + "/k"); testExports(r + "/x"); testMotAndDota(r + "/t"); testMoreFormats(r + "/n"); testOthersFiles(r + "/o"); testStatedParts(r + "/y"); testRecipes(r + "/p"); testEvenSplit(r + "/q"); testMerge(r + "/s"); testPublicDatasets(r + "/u"); testFaithful(r + "/g"); testFoundInPublic(r + "/h"); testExportCheck(r + "/v"); testNuImages(r + "/w"); std::printf("%d checks, %d failures\n", checks, fails); return fails ? 1 : 0; }
