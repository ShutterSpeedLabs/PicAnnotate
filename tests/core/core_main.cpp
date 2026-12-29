// Phase 1 regression tests for project save/load (format v4).
#include "core/annoshape.h"
#include "core/annotationcontroller.h"
#include "core/fileio.h"
#include "core/imagefoldersource.h"
#include "core/project.h"
#include "io/datasetformat.h"
#include "io/frameexporter.h"
#include "io/splitplanner.h"
#include "ai/onnxmetadata.h"
#include "io/cocorle.h"
#include "core/naturalorder.h"
#include "io/yoloformat.h"

#include <opencv2/videoio.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QTemporaryDir>
#include <QTextStream>
#include <QBuffer>
#include <QImageReader>
#include <QImageWriter>
#include <QUndoStack>
#include <cstdio>
#include <cmath>

#include <cstdio>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);               \
        }                                                                              \
    } while (0)

static void makeImage(const QString &path, int w = 40, int h = 30)
{
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(Qt::gray);
    img.save(path);
}

static int indexOfFile(const Project &p, const QString &name)
{
    for (int i = 0; i < p.frameCount(); ++i)
        if (p.frameLabel(i) == name)
            return i;
    return -1;
}

static bool hasRectOn(const Project &p, const QString &file, const QRectF &rect)
{
    const int i = indexOfFile(p, file);
    if (i < 0)
        return false;
    for (const AnnoShape &s : p.annotationsAt(i).shapes())
        if (s.type() == ShapeType::Rect && s.rect() == rect)
            return true;
    return false;
}

// Renamed in the file manager: the labels find their images by what is in them.
static void testRenamedImages(const QString &root)
{
    std::printf("-- images with other names than before\n");
    const QString src = root + "/renamed";
    QDir().mkpath(src);
    for (int i = 0; i < 6; ++i) {
        QImage image(40, 30, QImage::Format_RGB32);
        image.fill(QColor(20 + 30 * i, 80, 200 - 20 * i));
        image.save(src + QString("/p%1.png").arg(i));
    }
    QFile::copy(src + "/p5.png", src + "/p5 copy.png");
    Project p;
    QString error;
    CHECK(p.openFolder(src, &error));
    const int label = p.labelSchema().addClass("thing", Qt::red);
    for (int i = 0; i < 6; ++i)
        p.annotationsAt(indexOfFile(p, QString("p%1.png").arg(i))).addShape(AnnoShape::makeRect(QRectF(i, i, 10, 10), label));
    const QString file = root + "/renamed.json";
    CHECK(p.save(file, &error));
    QDir dir(src);
    CHECK(dir.rename("p1.png", "a new name.png") && dir.rename("p3.png", "z.png") && dir.rename("p5.png", "p5 other.png") && dir.remove("p2.png"));
    Project q;
    const ProjectLoadResult loaded = q.loadProject(file);
    CHECK(loaded.ok && hasRectOn(q, "a new name.png", QRectF(1, 1, 10, 10)) && hasRectOn(q, "z.png", QRectF(3, 3, 10, 10)) && hasRectOn(q, "p0.png", QRectF(0, 0, 10, 10)));
    CHECK(loaded.warnings.join(' ').contains("3 image(s) have other names"));
    // Of one there was a copy, which is there under its own name as before, so the new name is it.
    // The one that is gone waits.
    CHECK(hasRectOn(q, "p5 other.png", QRectF(5, 5, 10, 10)) && !hasRectOn(q, "p5 copy.png", QRectF(5, 5, 10, 10)) && q.orphanedFrameCount() == 1);
    CHECK(q.save(file, &error));
    Project again;
    CHECK(again.loadProject(file).ok && hasRectOn(again, "z.png", QRectF(3, 3, 10, 10)));
}

static void testNaturalOrderAndNameMapping(const QString &root)
{
    std::printf("-- natural order, name mapping, orphans, relink\n");
    // The same on every system and in every language.
    QStringList names{"b.png", "a10.png", "A2.png", "a1.png", "a-1.png", "a01.png", "a.png", "a1b.png", "a_1.png", "Z.png",
                      "a99999999999999999999999.png", "a100000000000000000000000.png"};
    const QStringList wanted{"a-1.png", "a.png", "a_1.png", "a01.png", "a1.png", "a1b.png", "A2.png", "a10.png",
                             "a99999999999999999999999.png", "a100000000000000000000000.png", "b.png", "Z.png"};
    for (int turn = 0; turn < 12; ++turn) {
        std::rotate(names.begin(), names.begin() + 5, names.end());
        QStringList sorted = names;
        NaturalOrder::sort(&sorted);
        CHECK(sorted == wanted);
    }
    const QString images = root + "/images";
    QDir().mkpath(images);
    for (const char *n : {"a1.png", "a2.png", "a10.png"})
        makeImage(images + "/" + n);

    Project p;
    QString error;
    CHECK(p.openFolder(images, &error));
    CHECK(p.frameLabel(0) == "a1.png");
    CHECK(p.frameLabel(1) == "a2.png");
    CHECK(p.frameLabel(2) == "a10.png");

    const QRectF r(5, 5, 10, 10);
    p.annotationsAt(1).addShape(AnnoShape::makeRect(r, 0));          // a2
    FrameAnnotations done = p.annotationsAt(2);                        // a10: done, empty
    done.markDone(true, false);
    p.setAnnotations(2, done);

    const QString projectFile = root + "/proj.json";
    CHECK(p.save(projectFile, &error));

    // Saved by name, with a relative path.
    {
        QFile f(projectFile);
        f.open(QIODevice::ReadOnly);
        const QJsonObject rootObj = QJsonDocument::fromJson(f.readAll()).object();
        CHECK(rootObj["version"].toInt() == 5);
        CHECK(rootObj["source"].toObject()["relativePath"].toString() == "images");
        CHECK(rootObj["source"].toObject()["files"].toArray().size() == 3);
        CHECK(rootObj["frames"].toObject().contains("2"));   // done-but-empty frame kept
    }
    CHECK(Project::formatVersionOf(projectFile) == 5);
    CHECK(Project::isProjectFile(projectFile));

    // A new image sorts first: every index shifts, the annotation must follow a2.
    makeImage(images + "/a0.png");
    {
        Project q;
        const ProjectLoadResult res = q.loadProject(projectFile);
        CHECK(res.ok);
        CHECK(q.frameLabel(0) == "a0.png");
        CHECK(hasRectOn(q, "a2.png", r));
        CHECK(!hasRectOn(q, "a1.png", r));
        CHECK(q.annotationsAt(indexOfFile(q, "a10.png")).status() == ReviewStatus::Completed);
        CHECK(!res.warnings.isEmpty());   // "changed position" note
        const QList<int> reviewed = q.framesWithStatus(ReviewStatus::Completed);
        CHECK(reviewed == QList<int>{indexOfFile(q, "a10.png")});

        ExportOptions opts;
        opts.emptyFrames = ExportOptions::EmptyFrames::Skip;
        CHECK(FrameExporter::framesToExport(q, opts) == QList<int>{indexOfFile(q, "a2.png")});
        opts.emptyFrames = ExportOptions::EmptyFrames::ReviewedOnly;
        CHECK(FrameExporter::framesToExport(q, opts)
              == (QList<int>{indexOfFile(q, "a2.png"), indexOfFile(q, "a10.png")}));
        opts.emptyFrames = ExportOptions::EmptyFrames::All;
        CHECK(FrameExporter::framesToExport(q, opts).size() == 4);
    }

    // Remove the annotated image: annotations are parked, not lost, and come back.
    QFile::rename(images + "/a2.png", root + "/a2.png.away");
    {
        Project q;
        const ProjectLoadResult res = q.loadProject(projectFile);
        CHECK(res.ok);
        CHECK(q.orphanedFrameCount() == 1);
        CHECK(indexOfFile(q, "a2.png") == -1);
        CHECK(q.save(projectFile, &error));
    }
    QFile::rename(root + "/a2.png.away", images + "/a2.png");
    {
        Project q;
        const ProjectLoadResult res = q.loadProject(projectFile);
        CHECK(res.ok);
        CHECK(q.orphanedFrameCount() == 0);
        CHECK(hasRectOn(q, "a2.png", r));
    }

    // Move project + images together: the relative path finds them.
    const QString moved = root + "/moved";
    QDir().mkpath(moved);
    CHECK(QDir().rename(images, moved + "/images"));
    CHECK(QFile::rename(projectFile, moved + "/proj.json"));
    {
        Project q;
        const ProjectLoadResult res = q.loadProject(moved + "/proj.json");
        CHECK(res.ok);
        CHECK(hasRectOn(q, "a2.png", r));
    }

    // Move only the images: reported as missing, then relinked by override.
    CHECK(QDir().rename(moved + "/images", root + "/elsewhere"));
    {
        Project q;
        ProjectLoadResult res = q.loadProject(moved + "/proj.json");
        CHECK(!res.ok);
        CHECK(res.sourceMissing);
        CHECK(res.sourceType == "folder");
        res = q.loadProject(moved + "/proj.json", root + "/elsewhere");
        CHECK(res.ok);
        CHECK(hasRectOn(q, "a2.png", r));
    }
}

static void testLegacyV3Migration(const QString &root)
{
    std::printf("-- format 3 migration and backup\n");
    const QString images = root + "/legacy";
    QDir().mkpath(images);
    for (const char *n : {"b1.png", "b2.png", "b10.png"})
        makeImage(images + "/" + n);

    // v3 indices refer to QDir::Name order: b1, b10, b2. Index 2 is b2.
    AnnoShape shape = AnnoShape::makeRect(QRectF(1, 2, 3, 4), 0);
    QJsonObject frame;
    frame["status"] = "in_progress";
    frame["shapes"] = QJsonArray{shape.toJson()};
    QJsonObject frames;
    frames["2"] = frame;

    // A v3 track with a keyframe on index 1 (b10).
    QJsonObject keyframe;
    keyframe["frame"] = 1;
    keyframe["shape"] = AnnoShape::makeRect(QRectF(7, 7, 2, 2), 0).toJson();
    QJsonObject track;
    track["id"] = 0;
    track["labelId"] = 0;
    track["type"] = "rect";
    track["keyframes"] = QJsonArray{keyframe};

    QJsonObject source;
    source["type"] = "folder";
    source["path"] = images;
    QJsonObject rootObj;
    rootObj["version"] = 3;
    rootObj["source"] = source;
    rootObj["frames"] = frames;
    rootObj["labels"] = QJsonObject();
    rootObj["tracks"] = QJsonArray{track};

    const QString file = root + "/legacy.json";
    QFile f(file);
    f.open(QIODevice::WriteOnly);
    f.write(QJsonDocument(rootObj).toJson());
    f.close();
    CHECK(Project::formatVersionOf(file) == 3);

    Project p;
    const ProjectLoadResult res = p.loadProject(file);
    CHECK(res.ok);
    CHECK(res.formatVersion == 3);
    // New natural order is b1, b2, b10.
    CHECK(p.frameLabel(1) == "b2.png");
    CHECK(hasRectOn(p, "b2.png", QRectF(1, 2, 3, 4)));
    const AnnoTrack *t = p.tracks().track(0);
    CHECK(t && t->hasKeyframeAt(indexOfFile(p, "b10.png")));
    CHECK(!res.warnings.isEmpty());

    QString error;
    CHECK(p.save(file, &error));
    CHECK(QFile::exists(file + ".v3.bak"));
    CHECK(Project::formatVersionOf(file) == 5);
    CHECK(Project::formatVersionOf(file + ".v3.bak") == 3);

    // Saving again must not overwrite the original backup.
    CHECK(p.save(file, &error));
    CHECK(Project::formatVersionOf(file + ".v3.bak") == 3);
}

static void testExplicitList(const QString &root)
{
    std::printf("-- explicit file list keeps order and membership\n");
    const QString images = root + "/listed";
    QDir().mkpath(images);
    for (const char *n : {"c1.png", "c2.png", "c3.png"})
        makeImage(images + "/" + n);

    Project p;
    QString error;
    CHECK(p.openImageList(images, {"c3.png", "c1.png"}, &error));
    p.annotationsAt(0).addShape(AnnoShape::makeRect(QRectF(0, 0, 4, 4), 0));   // c3
    CHECK(p.save(root + "/listed.json", &error));

    Project q;
    const ProjectLoadResult res = q.loadProject(root + "/listed.json");
    CHECK(res.ok);
    CHECK(q.frameCount() == 2);
    CHECK(q.frameLabel(0) == "c3.png");
    CHECK(hasRectOn(q, "c3.png", QRectF(0, 0, 4, 4)));
}


// A JPEG whose pixels are stored 80x40 with an EXIF Orientation=6 tag (rotate
// 90 degrees clockwise to display), as phone cameras write them. Qt's own writer
// rotates pixels instead of tagging, so the APP1 segment is spliced in by hand.
static bool writeExifRotatedJpeg(const QString &path)
{
    QImage img(80, 40, QImage::Format_RGB32);
    img.fill(Qt::red);
    QByteArray jpeg;
    {
        QBuffer buffer(&jpeg);
        buffer.open(QIODevice::WriteOnly);
        if (!img.save(&buffer, "JPEG"))
            return false;
    }
    static const unsigned char app1[] = {
        0xFF, 0xE1, 0x00, 0x22,                         // APP1, length 34
        'E', 'x', 'i', 'f', 0x00, 0x00,                 // Exif header
        0x49, 0x49, 0x2A, 0x00, 0x08, 0x00, 0x00, 0x00, // TIFF, little endian, IFD at 8
        0x01, 0x00,                                     // one entry
        0x12, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, // Orientation, SHORT, count 1
        0x06, 0x00, 0x00, 0x00,                         // value 6
        0x00, 0x00, 0x00, 0x00};                        // no next IFD
    jpeg.insert(2, reinterpret_cast<const char *>(app1), sizeof(app1));
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(jpeg) == jpeg.size();
}

static void testExifOrientation(const QString &root)
{
    std::printf("-- EXIF orientation (B4)\n");
    QDir().mkpath(root);
    const QString path = root + "/rot.jpg";
    CHECK(writeExifRotatedJpeg(path));

    QImageReader raw(path);
    std::printf("   header size %dx%d, transformation %d, QImage %dx%d\n", raw.size().width(),
                raw.size().height(), int(raw.transformation()), QImage(path).width(),
                QImage(path).height());
    CHECK(FileIO::readImage(path).size() == QSize(40, 80));
    CHECK(FileIO::imageSize(path) == QSize(40, 80));

    ImageFolderSource src;
    QString error;
    CHECK(src.openFolder(root, &error));
    CHECK(src.frameSize(0) == QSize(40, 80));
    CHECK(src.frameAt(0).size() == QSize(40, 80));
}

static void testUnicodePath(const QString &root)
{
    std::printf("-- non-ASCII paths (B7)\n");
    const QString dir = root + QString::fromUtf8("/\xe6\x95\xb0\xe6\x8d\xae_\xe0\xa4\xa1\xe0\xa5\x87\xe0\xa4\x9f\xe0\xa4\xbe");
    QDir().mkpath(dir);
    const QString file = dir + "/clip.bin";
    QFile f(file);
    CHECK(f.open(QIODevice::WriteOnly));
    f.write("hello");
    f.close();
    const std::string narrow = FileIO::narrowPath(file);
    bool ascii = true;
    for (unsigned char c : narrow)
        if (c > 0x7f)
            ascii = false;
    if (ascii) {
        FILE *fp = std::fopen(narrow.c_str(), "rb");
        CHECK(fp != nullptr);
        if (fp)
            std::fclose(fp);
        std::printf("   short path used: %s\n", narrow.c_str());
    } else {
        std::printf("   no 8.3 name on this volume; UTF-8 path returned (FFmpeg-only)\n");
    }
#ifdef Q_OS_WIN
    CHECK(FileIO::narrowPath("C:/plain/path.mp4") == std::string("C:\\plain\\path.mp4"));
#else
    CHECK(FileIO::narrowPath("/plain/path.mp4") == std::string("/plain/path.mp4"));
#endif
}

static void testImportUndo(const QString &root)
{
    std::printf("-- bulk change undo (B5)\n");
    const QString images = root + "/imp";
    QDir().mkpath(images);
    makeImage(images + "/x1.png");
    Project p;
    QString error;
    CHECK(p.openFolder(images, &error));
    AnnotationController controller(&p);
    p.annotationsAt(0).addShape(AnnoShape::makeRect(QRectF(0, 0, 2, 2), 0));

    const ProjectAnnotationState before = p.annotationState();
    p.clearAllAnnotations();   // what a replacing import does
    p.annotationsAt(0).addShape(AnnoShape::makeRect(QRectF(9, 9, 3, 3), 0));
    controller.recordProjectStateChange(before, p.annotationState(), "Import");
    CHECK(hasRectOn(p, "x1.png", QRectF(9, 9, 3, 3)));      // first redo is a no-op
    CHECK(!controller.undoStack()->isClean());
    controller.undoStack()->undo();
    CHECK(hasRectOn(p, "x1.png", QRectF(0, 0, 2, 2)));
    CHECK(!hasRectOn(p, "x1.png", QRectF(9, 9, 3, 3)));
    controller.undoStack()->redo();
    CHECK(hasRectOn(p, "x1.png", QRectF(9, 9, 3, 3)));
}

static void testDeleteInterpolated(const QString &root)
{
    std::printf("-- delete on interpolated track frame (B6)\n");
    const QString images = root + "/trk";
    QDir().mkpath(images);
    for (int i = 0; i < 10; ++i)
        makeImage(images + QString("/f%1.png").arg(i));
    Project p;
    QString error;
    CHECK(p.openFolder(images, &error));
    AnnotationController controller(&p);
    const int id = controller.startTrack(0, AnnoShape::makeRect(QRectF(0, 0, 10, 10), 0), ShapeType::Rect);
    controller.setTrackKeyframe(id, 8, AnnoShape::makeRect(QRectF(80, 0, 10, 10), 0));
    CHECK(p.tracks().track(id)->keyframeCount() == 2);

    // Frame 4 is interpolated; the track is shape index 0 there.
    CHECK(p.resolvedShapes(4).size() == 1);
    controller.deleteShape(4, 0);
    const AnnoTrack *t = p.tracks().track(id);
    CHECK(t && t->hasKeyframeAt(8));                // later keyframe survives
    CHECK(p.resolvedShapes(4).isEmpty());           // hidden here
    CHECK(p.resolvedShapes(6).isEmpty());           // ... until the next keyframe
    CHECK(p.resolvedShapes(8).size() == 1);         // and back at it
    controller.undoStack()->undo();
    CHECK(p.resolvedShapes(4).size() == 1);
}

// ---- B14: class names from ONNX metadata -----------------------------------

static QByteArray pbVarint(quint64 v)
{
    QByteArray out;
    do {
        uchar b = v & 0x7f;
        v >>= 7;
        if (v)
            b |= 0x80;
        out.append(char(b));
    } while (v);
    return out;
}

static QByteArray pbBytes(int field, const QByteArray &payload)
{
    return pbVarint(quint64(field) << 3 | 2) + pbVarint(quint64(payload.size())) + payload;
}

static void testOnnxMetadata(const QString &root)
{
    std::printf("-- ONNX metadata class names (B14)\n");
    QDir().mkpath(root);

    // ir_version, a "graph" full of junk (with bytes that look like tags), an
    // opset, then the metadata entries Ultralytics writes.
    QByteArray model;
    model += pbVarint(1 << 3 | 0) + pbVarint(9);
    model += pbBytes(7, QByteArray(70000, char(0x72)));
    model += pbVarint(5 << 3 | 0) + pbVarint(300);
    model += pbVarint(99 << 3 | 1) + QByteArray(8, '\0');   // unknown fixed64
    model += pbBytes(14, pbBytes(1, "names") +
                             pbBytes(2, "{0: 'crack', 1: \"insulator's cap\", 3: 'bird\\'s nest'}"));
    model += pbBytes(14, pbBytes(1, "imgsz") + pbBytes(2, "[480, 640]"));
    model += pbBytes(14, pbBytes(1, "task") + pbBytes(2, "segment"));

    const QString path = root + "/m.onnx";
    QFile f(path);
    CHECK(f.open(QIODevice::WriteOnly) && f.write(model) == model.size());
    f.close();

    QString error;
    const QHash<QString, QString> meta = OnnxMetadata::read(path, &error);
    CHECK(error.isEmpty());
    CHECK(meta.value("task") == "segment");
    const QStringList names = OnnxMetadata::classNames(meta);
    CHECK(names.size() == 4);
    CHECK(names.value(0) == "crack");
    CHECK(names.value(1) == "insulator's cap");
    CHECK(names.value(2) == "class 2");
    CHECK(names.value(3) == "bird's nest");
    CHECK(OnnxMetadata::inputSize(meta) == QSize(640, 480));

    // A truncated file reports an error instead of reading past the end.
    QFile t(root + "/bad.onnx");
    CHECK(t.open(QIODevice::WriteOnly));
    t.write(model.left(500));
    t.close();
    QString badError;
    OnnxMetadata::read(root + "/bad.onnx", &badError);
    CHECK(!badError.isEmpty());

    // No names entry at all.
    CHECK(OnnxMetadata::classNames({}).isEmpty());
}

// ---- B18 / B21 / B15 / B16 ------------------------------------------------

static void makeImages(const QString &dir, const QStringList &names, QSize size = QSize(100, 50))
{
    QDir().mkpath(dir);
    for (const QString &name : names) {
        QImage img(size, QImage::Format_RGB32);
        img.fill(Qt::gray);
        img.save(dir + "/" + name);
    }
}

static void testSplits(const QString &root)
{
    std::printf("-- seeded train/val/test split (B18)\n");
    QStringList names;
    for (int i = 0; i < 100; ++i)
        names << QString("img%1.png").arg(i, 3, 10, QChar('0'));
    makeImages(root, names, QSize(8, 8));

    Project project;
    QString error;
    CHECK(project.openFolder(root, &error));
    QList<int> frames;
    for (int i = 0; i < 100; ++i)
        frames << i;

    ExportOptions options;
    options.valSplit = 0.2;
    options.testSplit = 0.1;
    const QVector<FrameExporter::Split> a = planSplit(project, frames, options).parts;
    CHECK(a.count(FrameExporter::Split::Val) == 20);
    CHECK(a.count(FrameExporter::Split::Test) == 10);
    CHECK(a.count(FrameExporter::Split::Train) == 70);
    CHECK(planSplit(project, frames, options).parts == a);   // reproducible
    options.splitSeed = 7;
    CHECK(planSplit(project, frames, options).parts != a);   // seed matters

    // The old stride rule turned any fraction above 1/3 into one half.
    ExportOptions forty;
    forty.valSplit = 0.4;
    CHECK(planSplit(project, frames, forty).parts.count(FrameExporter::Split::Val) == 40);

    // Tiny exports keep at least one training frame.
    ExportOptions heavy;
    heavy.valSplit = 0.5;
    heavy.testSplit = 0.5;
    const QVector<FrameExporter::Split> two =
        planSplit(project, {0, 1}, heavy).parts;
    CHECK(two.count(FrameExporter::Split::Train) >= 1);

    FrameExporter::NameAllocator alloc;
    CHECK(alloc.claim("train", "a.jpg") == "a.jpg");
    CHECK(alloc.claim("train", "a.png") == "a_1.png");
    CHECK(alloc.claim("train", "A.bmp") == "A_2.bmp");
    CHECK(alloc.claim("val", "a.png") == "a.png");
    CHECK(alloc.renamedCount() == 2);
}

static void testStableClassIds()
{
    {   // Ellipses may be drawn where outlines may, also in projects from before there were any.
        LabelClass label;
        label.name = "car";
        label.allowedTypes = RectShapeFlag | PolygonShapeFlag;
        QJsonObject stored = label.toJson();
        CHECK(!LabelClass::fromJson(stored).allows(ShapeType::Ellipse));     // somebody took them out
        stored.remove("noEllipse");
        CHECK(LabelClass::fromJson(stored).allows(ShapeType::Ellipse));
        stored["allowedTypes"] = int(RectShapeFlag);
        CHECK(!LabelClass::fromJson(stored).allows(ShapeType::Ellipse));
    }
    std::printf("-- stable class export ids (B21)\n");
    LabelSchema schema;
    const int a = schema.addClass("A", Qt::red);
    const int b = schema.addClass("B", Qt::green);
    const int c = schema.addClass("C", Qt::blue);
    CHECK(schema.exportIndex(a) == 0 && schema.exportIndex(b) == 1 && schema.exportIndex(c) == 2);

    const LabelClass removed = *schema.findClass(b);
    CHECK(schema.removeClass(b));
    const int d = schema.addClass("D", Qt::white);
    CHECK(schema.exportIndex(c) == 2);   // unchanged by the removal
    CHECK(schema.exportIndex(d) == 3);   // the freed index is not reused
    CHECK(schema.exportClassNames() == QStringList({"A", "unused_1", "C", "D"}));
    CHECK(schema.exportClassCount() == 4);

    // Undoing the removal puts B back with its old index.
    CHECK(schema.insertClassAt(1, removed));
    CHECK(schema.exportIndex(b) == 1);

    // Survives save/load, including the "never reuse" counter.
    CHECK(schema.removeClass(d));
    LabelSchema loaded = LabelSchema::fromJsonObject(schema.toJsonObject());
    CHECK(loaded.exportIndex(b) == 1);
    const int e = loaded.addClass("E", Qt::black);
    CHECK(loaded.exportIndex(e) == 4);

    // Projects from before export indices: list position, as exports used then.
    QJsonArray legacy;
    legacy.append(QJsonObject{{"id", 5}, {"name", "x"}, {"color", "#ff0000"}});
    legacy.append(QJsonObject{{"id", 2}, {"name", "y"}, {"color", "#00ff00"}});
    const LabelSchema old = LabelSchema::fromJson(legacy);
    CHECK(old.exportIndex(5) == 0);
    CHECK(old.exportIndex(2) == 1);
}

static QString readText(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return QString();
    return QString::fromUtf8(f.readAll());
}

static void testYoloExport(const QString &root)
{
    std::printf("-- YOLO export stems, cleanup, quoting, flip_idx (B15)\n");
    const QString src = root + "/src";
    makeImages(src, {"a.jpg", "a.png", "b.png"});

    Project project;
    QString error;
    CHECK(project.openFolder(src, &error));
    QUndoStack stack;
    AnnotationController controller(&project, &stack);
    const int no = project.labelSchema().addClass("no", Qt::red);
    const int colon = project.labelSchema().addClass("a: b # c", Qt::green);
    const int quote = project.labelSchema().addClass("it's", Qt::blue);
    for (int frame = 0; frame < project.frameCount(); ++frame) {
        FrameAnnotations fa;
        fa.addShape(AnnoShape::makeRect(QRectF(10, 10, 20, 20), no));
        fa.addShape(AnnoShape::makeRect(QRectF(40, 10, 20, 20), colon));
        fa.addShape(AnnoShape::makeRect(QRectF(60, 10, 20, 20), quote));
        project.setAnnotations(frame, fa);
    }

    const QString out = root + "/out";
    // An earlier export's leftovers, which must not survive.
    QDir().mkpath(out + "/labels/train");
    QDir().mkpath(out + "/labels/val");
    QDir().mkpath(out + "/images/train");
    QFile::copy(src + "/b.png", out + "/images/train/old.png");
    { QFile f(out + "/labels/train/old.txt"); f.open(QIODevice::WriteOnly); f.write("0 0.5 0.5 0.1 0.1\n"); }
    { QFile f(out + "/labels/val/stale.txt"); f.open(QIODevice::WriteOnly); f.write("1 0.5 0.5 0.1 0.1\n"); }
    { QFile f(out + "/labels/train.cache"); f.open(QIODevice::WriteOnly); f.write("x"); }

    YoloFormat yolo;
    ExportOptions options;
    options.outputDir = out;
    options.task = DatasetTask::Detection;
    const QStringList leftovers = yolo.filesReplacedByExport(project, options);
    CHECK(leftovers.size() == 4);
    options.replacePreviousExport = true;

    const IoReport report = yolo.exportDataset(project, options);
    CHECK(report.ok);
    CHECK(!QFile::exists(out + "/labels/train/old.txt"));
    CHECK(!QFile::exists(out + "/labels/val/stale.txt"));
    CHECK(!QFile::exists(out + "/labels/train.cache"));
    CHECK(!QFile::exists(out + "/images/train/old.png"));
    // a.jpg and a.png no longer write the same a.txt.
    const QStringList labels = QDir(out + "/labels/train").entryList({"*.txt"}, QDir::Files, QDir::Name);
    CHECK(labels.size() == 3);
    CHECK(QFile::exists(out + "/images/train/a_1.png") || QFile::exists(out + "/images/train/a_1.jpg"));

    const QString yaml = readText(out + "/data.yaml");
    CHECK(yaml.contains("0: 'no'"));
    CHECK(yaml.contains("1: 'a: b # c'"));
    CHECK(yaml.contains("2: 'it''s'"));

    // Reading our own data.yaml back gives the same names.
    ImportOptions importOptions;
    importOptions.path = out;
    ImportedDataset imported;
    const IoReport back = yolo.importDataset(importOptions, &imported);
    CHECK(back.ok);
    CHECK(imported.schema.findClassByName("no") != nullptr);
    CHECK(imported.schema.findClassByName("a: b # c") != nullptr);
    CHECK(imported.schema.findClassByName("it's") != nullptr);

    // A removed class leaves its index behind instead of shifting the others.
    project.labelSchema().removeClass(colon);
    for (int frame = 0; frame < project.frameCount(); ++frame) {
        FrameAnnotations fa = project.annotationsAt(frame);
        for (int i = fa.shapes().size() - 1; i >= 0; --i) {
            if (fa.shapes().at(i).labelId() == colon)
                fa.removeShapeAt(i);
        }
        project.setAnnotations(frame, fa);
    }
    options.replacePreviousExport = true;
    CHECK(yolo.exportDataset(project, options).ok);
    const QString yaml2 = readText(out + "/data.yaml");
    CHECK(yaml2.contains("nc: 3"));
    CHECK(yaml2.contains("1: 'unused_1'"));
    CHECK(readText(out + "/labels/train/b.txt").contains("\n2 ") || readText(out + "/labels/train/b.txt").startsWith("2 "));

    // flip_idx from point names.
    const QVector<int> coco = YoloFormat::flipIndices(KeypointTemplate::coco17().pointNames);
    CHECK(coco == QVector<int>({0, 2, 1, 4, 3, 6, 5, 8, 7, 10, 9, 12, 11, 14, 13, 16, 15}));
    CHECK(YoloFormat::flipIndices({"head", "wingL", "wingR", "tail"}) == QVector<int>({0, 2, 1, 3}));
    CHECK(YoloFormat::flipIndices({"l_hand", "r_hand", "leg"}) == QVector<int>({1, 0, 2}));
    CHECK(YoloFormat::flipIndices({"a", "b", "c"}).isEmpty());
}

static void testCocoRle()
{
    std::printf("-- COCO RLE (B16)\n");
    // 4x3 mask, row-major.
    const int w = 4, h = 3;
    QByteArray mask(w * h, '\0');
    mask[0 * w + 1] = 1;
    mask[1 * w + 1] = 1;
    mask[1 * w + 2] = 1;
    mask[2 * w + 3] = 1;
    const QVector<quint32> runs = CocoRle::fromMask(mask, w, h);
    quint32 total = 0;
    for (quint32 r : runs)
        total += r;
    CHECK(total == quint32(w * h));

    bool ok = false;
    CHECK(CocoRle::toMask(runs, w, h, &ok) == mask && ok);

    const QString compressed = CocoRle::encodeCompressed(runs);
    CHECK(CocoRle::decodeCounts(QJsonValue(compressed), &ok) == runs && ok);

    QJsonArray plain;
    for (quint32 r : runs)
        plain.append(double(r));
    CHECK(CocoRle::decodeCounts(plain, &ok) == runs && ok);

    // A known pycocotools string: 1x10 mask with pixels 3..5 set -> runs 3,3,4.
    CHECK(CocoRle::decodeCounts(QJsonValue(QString("334")), &ok) == QVector<quint32>({3, 3, 4}));

    // Large deltas, including negative ones, survive the 5-bit packing.
    const QVector<quint32> big{100000, 3, 5, 70000, 1, 2};
    CHECK(CocoRle::decodeCounts(QJsonValue(CocoRle::encodeCompressed(big)), &ok) == big && ok);

    CHECK(!CocoRle::toMask({5}, w, h, &ok).size() && !ok);   // wrong total
}

// ---- P2 + minor: track coverage, rotation, source, occlusion ---------------

static void testTrackCoverage(const QString &root)
{
    std::printf("-- track coverage from keyframes, rotation wrap, source, occlusion (P2)\n");
    const QString images = root + "/cov";
    QDir().mkpath(images);
    for (int i = 0; i < 30; ++i)
        makeImage(images + QString("/f%1.png").arg(i));
    Project p;
    QString error;
    CHECK(p.openFolder(images, &error));
    AnnotationController controller(&p);

    AnnoShape a = AnnoShape::makeRect(QRectF(0, 0, 10, 10), 0);
    a.setRotation(350.0);
    const int id = controller.startTrack(0, a, ShapeType::Rect);
    AnnoShape b = AnnoShape::makeRect(QRectF(100, 0, 10, 10), 0);
    b.setRotation(10.0);
    controller.setTrackKeyframe(id, 10, b);
    AnnoShape c = AnnoShape::makeRect(QRectF(0, 0, 10, 10), 0);
    c.setSource(ShapeSource::Tracked);
    controller.setTrackKeyframe(id, 20, c);
    controller.setTrackKeyframe(id, 25, b);
    controller.setTrackOutside(id, 20, true);   // gone on 20..24, back on 25

    const AnnoTrack *t = p.tracks().track(id);
    CHECK(t != nullptr);
    if (!t)
        return;

    // Coverage from intervals must agree with probing every frame.
    int probed = 0;
    bool agrees = true;
    for (int f = -2; f < 32; ++f) {
        const bool live = t->shapeAt(f).has_value();
        probed += live ? 1 : 0;
        agrees = agrees && live == t->isLiveAt(f);
    }
    CHECK(agrees);
    CHECK(t->liveFrameCount() == probed);
    CHECK(probed == 21);                                   // 0..19 and 25
    CHECK(p.tracks().coveredFrames().size() == probed);
    CHECK(p.totalShapeCount() == probed);
    CHECK(t->liveRuns().size() == 2);

    // 350 -> 10 turns through 0: halfway is 360 (== 0), not 180.
    const double mid = t->shapeAt(5)->rotation();
    CHECK(std::abs(std::remainder(mid, 360.0)) < 1e-6);

    // A tracked keyframe stays tracked. One that is edited, or that a person says something about,
    // such as that the object is back, becomes manual: tracking does not write over it.
    CHECK(t->shapeAt(20).has_value() == false);            // outside
    controller.setTrackOutside(id, 20, false);
    t = p.tracks().track(id);
    CHECK(t->shapeAt(20)->source() == ShapeSource::Manual);
    AnnoShape byTracking = *t->shapeAt(12);
    byTracking.setSource(ShapeSource::Tracked);
    const int steps = controller.undoStack()->count();
    controller.changeKeyframes({{id, {{12, TrackKeyframe{byTracking, false, false}}, {20, std::nullopt}, {999, std::nullopt}}}, {12345, {{1, std::nullopt}}}}, "several");
    t = p.tracks().track(id);
    CHECK(t->keyframe(12).shape.source() == ShapeSource::Tracked && !t->hasKeyframeAt(20) && controller.undoStack()->count() == steps + 1);
    controller.changeKeyframes({{id, {{999, std::nullopt}}}}, "nothing");
    CHECK(controller.undoStack()->count() == steps + 1);
    controller.undoStack()->undo();
    t = p.tracks().track(id);
    CHECK(!t->hasKeyframeAt(12) && t->hasKeyframeAt(20) && t->shapeAt(20)->source() == ShapeSource::Manual);
    controller.editShape(20, 0, *t->shapeAt(20));
    t = p.tracks().track(id);
    CHECK(t->shapeAt(20)->source() == ShapeSource::Manual);
    CHECK(t->shapeAt(15)->source() == ShapeSource::Interpolated);

    // Occlusion shows as an attribute from its keyframe up to the next.
    controller.setTrackOccluded(id, 10, true);
    t = p.tracks().track(id);
    CHECK(t->shapeAt(10)->attributes().value(kOccludedAttribute).toBool());
    CHECK(t->shapeAt(15)->attributes().value(kOccludedAttribute).toBool());
    CHECK(!t->shapeAt(5)->attributes().contains(kOccludedAttribute));
    CHECK(!t->shapeAt(20)->attributes().contains(kOccludedAttribute));

    // Label usage and removal only walk stored frames: no entries appear for
    // the 30 untouched images.
    p.annotationsAt(3).addShape(AnnoShape::makeRect(QRectF(1, 1, 5, 5), 0));
    const int storedBefore = p.storedFrames().size();
    const AnnotationController::LabelUsage usage = controller.labelUsage(0);
    CHECK(usage.frames == 1 && usage.frameShapes == 1 && usage.tracks == 1);
    CHECK(p.storedFrames().size() == storedBefore);
}

// ---- VLM: image and shape text in the project ------------------------------

static void testImageText(const QString &root)
{
    std::printf("-- VLM: captions, Q&A, OCR and shape text survive save and load\n");
    const QString images = root + "/txt";
    QDir().mkpath(images);
    for (int i = 0; i < 3; ++i)
        makeImage(images + QString("/t%1.png").arg(i));
    Project p;
    QString error;
    CHECK(p.openFolder(images, &error));
    const int cls = p.labelSchema().addClass("sign", Qt::red);

    // Frame 0: text only, no shapes.
    FrameAnnotations textOnly;
    ImageText caption;
    caption.text = QStringLiteral("A road sign in the rain");
    ImageText qa;
    qa.kind = ImageText::Kind::Question;
    qa.text = QStringLiteral("\u0915\u093f\u0924\u0928\u0947 \u0938\u093e\u0907\u0928 \u0939\u0948\u0902?");
    qa.answer = QStringLiteral("\u090f\u0915");
    qa.language = QStringLiteral("hi");
    ImageText ocr;
    ocr.kind = ImageText::Kind::Ocr;
    ocr.text = QStringLiteral("STOP\nNo entry");
    textOnly.setTexts({caption, qa, ocr});
    p.setAnnotations(0, textOnly);
    CHECK(p.hasAnnotations(0));
    CHECK(p.annotatedFrameIndices().contains(0));

    // Frame 1: a box with words in it.
    AnnoShape box = AnnoShape::makeRect(QRectF(5, 5, 20, 10), cls);
    ShapeText words;
    words.kind = ShapeText::Kind::Words;
    words.text = QStringLiteral("STOP");
    box.setText(words);
    FrameAnnotations withBox;
    withBox.addShape(box);
    p.setAnnotations(1, withBox);

    const QString path = root + "/text.pannot";
    CHECK(p.save(path, &error));
    Project back;
    CHECK(back.load(path, &error));
    const QVector<ImageText> texts = std::as_const(back).annotationsAt(0).texts();
    CHECK(texts.size() == 3);
    CHECK(texts.size() == 3 && texts.at(0) == caption && texts.at(1) == qa && texts.at(2) == ocr);
    const QVector<AnnoShape> shapes = std::as_const(back).annotationsAt(1).shapes();
    CHECK(shapes.size() == 1 && shapes.first().text() == words);

    // Text is not empty content: an empty question (no answer) is.
    ImageText unanswered;
    unanswered.kind = ImageText::Kind::Question;
    unanswered.text = QStringLiteral("why?");
    CHECK(unanswered.isEmpty());
    CHECK(!caption.isEmpty());
    CHECK(languageDisplayName(QStringLiteral("hi")) == QStringLiteral("Hindi"));
    CHECK(languageDisplayName(QStringLiteral("xx-custom")) == QStringLiteral("xx-custom"));
}

// ---- VLM: records, PaliGemma / Gemma 4 syntax, export ----------------------

#include "io/vlmformat.h"
#include "io/vlmrecords.h"
#include "io/vlmsyntax.h"

static QVector<Vlm::Record> recordsOfTask(const QVector<Vlm::Record> &records, Vlm::Task task)
{
    QVector<Vlm::Record> out;
    for (const Vlm::Record &r : records)
        if (r.task == task)
            out.append(r);
    return out;
}

static QList<QJsonObject> readJsonl(const QString &path)
{
    QList<QJsonObject> out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    for (const QByteArray &line : f.readAll().split('\n')) {
        if (!line.trimmed().isEmpty())
            out.append(QJsonDocument::fromJson(line).object());
    }
    return out;
}

static void testVlmSyntaxAndRecords()
{
    std::printf("-- VLM: PaliGemma and Gemma 4 syntax, record building\n");
    CHECK(PaliGemmaSyntax::loc(0.0) == "<loc0000>");
    CHECK(PaliGemmaSyntax::loc(1.0) == "<loc1023>");
    CHECK(PaliGemmaSyntax::loc(0.5) == "<loc0512>");
    Vlm::Box box{0.1, 0.2, 0.3, 0.4};   // ymin, xmin, ymax, xmax
    CHECK(PaliGemmaSyntax::boxTokens(box) == "<loc0102><loc0205><loc0307><loc0409>");   // round(v * 1023)
    CHECK(Gemma4Syntax::grid(0.5) == 500 && Gemma4Syntax::grid(1.2) == 1000);

    LabelSchema schema;
    const int car = schema.addClass("car", Qt::red);
    const int bus = schema.addClass("bus", Qt::blue);
    const int person = schema.addClass("person", Qt::green);
    const QSize size(1000, 500);

    QVector<AnnoShape> shapes;
    shapes << AnnoShape::makeRect(QRectF(600, 100, 100, 50), car)
           << AnnoShape::makeRect(QRectF(100, 50, 100, 50), car)
           << AnnoShape::makeRect(QRectF(300, 300, 200, 100), car)
           << AnnoShape::makePolygon({{10, 10}, {110, 10}, {60, 110}}, bus);
    AnnoShape sign = AnnoShape::makeRect(QRectF(800, 400, 100, 50), car);
    ShapeText words;
    words.kind = ShapeText::Kind::Words;
    words.text = "STOP";
    sign.setText(words);
    shapes << sign;
    AnnoShape left = AnnoShape::makeRect(QRectF(0, 200, 50, 50), car);
    ShapeText phrase;
    phrase.text = "the car on the left";
    left.setText(phrase);
    shapes << left;

    QVector<ImageText> texts;
    ImageText caption;
    caption.text = "A busy street";
    ImageText question;
    question.kind = ImageText::Kind::Question;
    question.text = "How many buses?";
    question.answer = "Two";
    question.language = "en";
    texts << caption << question;

    std::mt19937 rng(1);
    const Vlm::DatasetClasses classes{{"car", "bus", "person"}, {"bus"}};
    const QVector<Vlm::Record> records =
        Vlm::recordsForFrame({shapes, texts, size, true}, schema, classes, Vlm::Options(), rng);

    const QVector<Vlm::Record> all = recordsOfTask(records, Vlm::Task::DetectAll);
    CHECK(all.size() == 1);
    if (all.size() == 1) {
        CHECK(all.first().objects.size() == 6);
        CHECK(PaliGemmaSyntax::prefix(all.first()) == "detect car ; bus ; person");
        // Sorted top to bottom: the polygon's box (y 10) comes first.
        CHECK(all.first().objects.first().label == "bus");
        CHECK(Gemma4Syntax::prompt(all.first()) == "Detect car, bus and person. Output only JSON.");
        const QString answer = Gemma4Syntax::answer(all.first());
        CHECK(answer.startsWith("```json\n[{\"box_2d\":[20,10,220,110],\"label\":\"bus\"}"));
    }
    const QVector<Vlm::Record> perClass = recordsOfTask(records, Vlm::Task::DetectClass);
    CHECK(perClass.size() == 3);   // car, bus, and one absent class (person) as a negative
    bool personEmpty = false;
    for (const Vlm::Record &r : perClass)
        if (r.classes == QStringList{"person"})
            personEmpty = r.objects.isEmpty() && PaliGemmaSyntax::suffix(r).value_or("x").isEmpty();
    CHECK(personEmpty);

    const QVector<Vlm::Record> seg = recordsOfTask(records, Vlm::Task::Segment);
    CHECK(seg.size() == 1 && seg.first().classes == QStringList{"bus"});
    if (seg.size() == 1) {
        CHECK(!PaliGemmaSyntax::suffix(seg.first()).has_value());   // no seg codes, no sample
        QVector<int> codes;
        for (int i = 0; i < 16; ++i)
            codes << i * 8;
        const std::optional<QString> withCodes = PaliGemmaSyntax::suffix(seg.first(), {codes});
        CHECK(withCodes && withCodes->contains("<seg000><seg008>") && withCodes->endsWith("<seg120> bus"));
        CHECK(Gemma4Syntax::answer(seg.first()).contains("\"outline\":[[20,10],[20,110],[220,60]]"));
    }

    const QVector<Vlm::Record> caps = recordsOfTask(records, Vlm::Task::Caption);
    CHECK(caps.size() == 1 && PaliGemmaSyntax::prefix(caps.first()) == "caption en");
    const QVector<Vlm::Record> qas = recordsOfTask(records, Vlm::Task::Question);
    CHECK(qas.size() == 1 && PaliGemmaSyntax::prefix(qas.first()) == "answer en How many buses?");
    CHECK(qas.size() == 1 && PaliGemmaSyntax::suffix(qas.first()) == QString("Two"));

    const QVector<Vlm::Record> refer = recordsOfTask(records, Vlm::Task::Refer);
    CHECK(refer.size() == 1 && PaliGemmaSyntax::prefix(refer.first()) == "detect the car on the left");
    const QVector<Vlm::Record> words2 = recordsOfTask(records, Vlm::Task::RegionText);
    CHECK(words2.size() == 1 && PaliGemmaSyntax::suffix(words2.first()).value_or("").endsWith(" STOP"));
    CHECK(words2.size() == 1 && Gemma4Syntax::answer(words2.first()).contains("\"text\":\"STOP\""));

    // Keypoints: named, occluded marked, unlabelled left out.
    LabelSchema poseSchema;
    const int human = poseSchema.addClass("human", Qt::yellow);
    KeypointTemplate tmpl;
    tmpl.id = "face3";
    tmpl.pointNames = {"nose", "left_eye", "right_eye"};
    poseSchema.addKeypointTemplate(tmpl);
    poseSchema.setClassKeypointTemplate(human, "face3");
    AnnoShape skeleton = AnnoShape::makeSkeleton({{100, 100}, {90, 90}, {110, 90}}, human);
    skeleton.setVisibilityAt(1, PointVisibility::Occluded);
    skeleton.setVisibilityAt(2, PointVisibility::NotLabeled);
    const QVector<Vlm::Record> pose = recordsOfTask(
        Vlm::recordsForFrame({{skeleton}, {}, QSize(200, 200), true}, poseSchema, {{"human"}, {}},
                             Vlm::Options(), rng),
        Vlm::Task::Keypoints);
    CHECK(pose.size() == 1 && pose.first().objects.size() == 1);
    if (pose.size() == 1 && pose.first().objects.size() == 1) {
        const Vlm::Object &o = pose.first().objects.first();
        CHECK(o.points.size() == 2 && o.points.at(1).name == "left_eye" && o.points.at(1).occluded);
        const QString pg = PaliGemmaSyntax::suffix(pose.first()).value_or("");
        CHECK(pg.contains(" nose") && pg.contains(" left_eye occluded") && !pg.contains("right_eye"));
        CHECK(Gemma4Syntax::answer(pose.first()).contains("\"name\":\"left_eye\",\"occluded\":true")
              || Gemma4Syntax::answer(pose.first()).contains("\"occluded\":true"));
    }

    // Negatives: only a frame marked done says "nothing here".
    CHECK(recordsOfTask(Vlm::recordsForFrame({{}, {}, size, true}, schema, classes, Vlm::Options(), rng),
                        Vlm::Task::DetectAll).size() == 1);
    CHECK(recordsOfTask(Vlm::recordsForFrame({{}, {}, size, false}, schema, classes, Vlm::Options(), rng),
                        Vlm::Task::DetectAll).isEmpty());

    // The 64x64 mask crop follows the outline: a polygon over the box's left half.
    const QImage crop = Vlm::maskCrop64({{{0.0, 0.0}, {0.5, 0.0}, {0.5, 1.0}, {0.0, 1.0}}},
                                        Vlm::Box{0.0, 0.0, 1.0, 1.0}, QSize(200, 100));
    CHECK(crop.size() == QSize(64, 64) && crop.format() == QImage::Format_Grayscale8);
    CHECK(qGray(crop.pixel(10, 32)) == 255 && qGray(crop.pixel(54, 32)) == 0);
    Q_UNUSED(person);
}

static void testVlmExport(const QString &root)
{
    std::printf("-- VLM: PaliGemma and Gemma 4 exports end to end\n");
    const QString src = root + "/src";
    QDir().mkpath(src);
    for (int i = 0; i < 6; ++i)
        makeImage(src + QString("/v%1.png").arg(i), 200, 100);
    Project project;
    QString error;
    CHECK(project.openFolder(src, &error));
    const int car = project.labelSchema().addClass("car", Qt::red);
    for (int f = 0; f < 4; ++f) {
        FrameAnnotations fa;
        // Outlined cars on two frames, boxed ones on the others: a frame with
        // both has no complete answer to "segment car".
        if (f > 1)
            fa.addShape(AnnoShape::makeRect(QRectF(10 + f, 10, 50, 40), car));
        fa.addShape(AnnoShape::makePolygon({{100, 10}, {150, 10}, {125, 60}}, car));
        fa.setBoxesComplete(true);
        if (f == 0) {
            ImageText caption;
            caption.text = "\u0938\u0921\u093c\u0915 \u092a\u0930 \u090f\u0915 \u0915\u093e\u0930";
            caption.language = "hi";
            fa.setTexts({caption});
        }
        project.setAnnotations(f, fa);
    }
    FrameAnnotations done;   // frame 4: marked done, nothing on it
    done.markDone(true, false);
    project.setAnnotations(4, done);

    ExportOptions options;
    options.outputDir = root + "/pali";
    options.valSplit = 0.2;
    options.splitSeed = 7;
    options.vlm.writeTrainingScript = false;
    options.vlm.maskTokenizer = [](const QImage &mask) -> std::optional<QVector<int>> {
        if (mask.size() != QSize(64, 64))
            return std::nullopt;
        QVector<int> codes;
        for (int i = 0; i < 16; ++i)
            codes << i;
        return codes;
    };
    VlmFormat pali(VlmFormat::Model::PaliGemma);
    const IoReport report = pali.exportDataset(project, options);
    CHECK(report.ok);
    if (!report.ok)
        std::printf("   %s\n", qPrintable(report.toText()));
    const QList<QJsonObject> train = readJsonl(options.outputDir + "/train.jsonl");
    const QList<QJsonObject> val = readJsonl(options.outputDir + "/val.jsonl");
    std::printf("   PaliGemma: %d train, %d val samples\n", int(train.size()), int(val.size()));
    CHECK(!train.isEmpty() && !val.isEmpty());
    bool hindiCaption = false, emptyNegative = false, segment = false, imagesExist = true;
    for (const QJsonObject &o : train + val) {
        CHECK(o.contains("image") && o.contains("prefix") && o.contains("suffix"));
        imagesExist = imagesExist && QFileInfo::exists(options.outputDir + "/" + o["image"].toString());
        hindiCaption = hindiCaption || (o["prefix"].toString() == "caption hi"
                                        && o["suffix"].toString().startsWith("\u0938\u0921\u093c\u0915"));
        emptyNegative = emptyNegative || (o["prefix"].toString() == "detect car"
                                          && o["suffix"].toString().isEmpty());
        segment = segment || (o["prefix"].toString() == "segment car"
                              && o["suffix"].toString().contains("<seg015> car"));
    }
    CHECK(imagesExist && hindiCaption && emptyNegative && segment);

    // Gemma 4: chat messages.
    options.outputDir = root + "/gemma";
    VlmFormat gemma(VlmFormat::Model::Gemma4);
    const IoReport greport = gemma.exportDataset(project, options);
    CHECK(greport.ok);
    const QList<QJsonObject> gtrain = readJsonl(options.outputDir + "/train.jsonl");
    CHECK(!gtrain.isEmpty());
    if (!gtrain.isEmpty()) {
        const QJsonArray messages = gtrain.first()["messages"].toArray();
        CHECK(messages.size() == 2);
        const QJsonArray userContent = messages.at(0).toObject()["content"].toArray();
        CHECK(messages.at(0).toObject()["role"].toString() == "user"
              && userContent.at(0).toObject()["type"].toString() == "image"
              && userContent.at(1).toObject()["type"].toString() == "text");
        CHECK(messages.at(1).toObject()["role"].toString() == "assistant");
        CHECK(gtrain.first().contains("task"));
    }

    // Without the mask encoder, PaliGemma segmentation is skipped and says so.
    options.outputDir = root + "/pali_noseg";
    options.vlm.maskTokenizer = nullptr;
    const IoReport noSeg = pali.exportDataset(project, options);
    CHECK(noSeg.ok && noSeg.toText().contains("mask encoder"));
}

static void writeText(const QString &path, const QByteArray &text)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    f.open(QIODevice::WriteOnly | QIODevice::Truncate);
    f.write(text);
}

static void testBoxShapedPolygons(const QString &root)
{
    std::printf("-- boxes stored as 4-corner polygons (hourglass fix)\n");
    using P = QPointF;
    const QRectF want(10, 5, 50, 35);
    // Crossed order (TL, TR, BL, BR) is what drew the hourglass.
    CHECK(AnnoShape::rectFromCorners({P(10, 5), P(60, 5), P(10, 40), P(60, 40)}) == want);
    CHECK(AnnoShape::rectFromCorners({P(10, 5), P(60, 5), P(60, 40), P(10, 40)}) == want);
    CHECK(AnnoShape::rectFromCorners({P(60, 40), P(10, 40), P(10, 5), P(60, 5)}) == want);
    CHECK(AnnoShape::rectFromCorners({P(10, 5), P(10, 40), P(60, 40), P(60, 5), P(10, 5)}) == want);
    CHECK(AnnoShape::rectFromCorners({P(10.2, 5), P(60, 4.8), P(10, 40.3), P(59.9, 40)}).has_value());
    CHECK(!AnnoShape::rectFromCorners({P(35, 5), P(60, 22), P(35, 40), P(10, 22)}));       // diamond
    CHECK(!AnnoShape::rectFromCorners({P(20, 5), P(50, 5), P(60, 40), P(10, 40)}));        // trapezoid
    CHECK(!AnnoShape::rectFromCorners({P(10, 5), P(10, 5), P(60, 40), P(60, 40)}));        // two corners twice
    CHECK(!AnnoShape::rectFromCorners({P(10, 5), P(60, 5), P(60, 40)}));                   // triangle
    CHECK(!AnnoShape::rectFromCorners({P(10, 5), P(60, 5), P(60, 5), P(10, 5)}));          // no height
    CHECK(!AnnoShape::rectFromCorners({P(10, 5), P(60, 5), P(60, 40), P(10, 40), P(30, 60)}));

    AnnoShape crossed = AnnoShape::makePolygon({P(10, 5), P(60, 5), P(10, 40), P(60, 40)}, 3);
    crossed.setAttribute("occluded", true);
    ShapeText note;
    note.text = "a person crossing";
    crossed.setText(note);
    const std::optional<AnnoShape> box = crossed.asBoxIfRectangular();
    CHECK(box && box->type() == ShapeType::Rect && box->rect() == want);
    CHECK(box && box->id() == crossed.id() && box->labelId() == 3);
    CHECK(box && box->attributes().value("occluded").toBool());
    CHECK(box && box->text().text == "a person crossing");
    CHECK(!AnnoShape::makePolygon({P(1, 1), P(9, 1), P(5, 8)}, 0).asBoxIfRectangular());
    CHECK(!AnnoShape::makeRect(want, 0).asBoxIfRectangular());

    // YOLO segment rows that are a box's corners.
    const QString yolo = root + "/yolo";
    QDir().mkpath(yolo + "/images/train");
    makeImage(yolo + "/images/train/y1.png", 100, 50);
    writeText(yolo + "/data.yaml", "path: .\ntrain: images/train\nval: images/train\nnames:\n  0: person\n");
    writeText(yolo + "/labels/train/y1.txt",
              "0 0.1 0.1 0.6 0.1 0.1 0.8 0.6 0.8\n0 0.7 0.2 0.9 0.2 0.8 0.8\n");
    ImportOptions yoloOptions;
    yoloOptions.path = yolo;
    ImportedDataset yoloImported;
    const IoReport yoloReport = YoloFormat().importDataset(yoloOptions, &yoloImported);
    CHECK(yoloReport.ok);
    const QVector<AnnoShape> yoloShapes = yoloImported.byFileName.value("y1.png").shapes();
    CHECK(yoloShapes.size() == 2);
    CHECK(yoloShapes.size() == 2 && yoloShapes.at(0).type() == ShapeType::Rect
          && yoloShapes.at(0).rect() == QRectF(10, 5, 50, 35));
    CHECK(yoloShapes.size() == 2 && yoloShapes.at(1).type() == ShapeType::Polygon);
    CHECK(yoloReport.warnings.join(" ").contains("four corners"));

    // Repair for a project already holding them: one undo step, all frames.
    const QString folder = root + "/proj";
    QDir().mkpath(folder);
    makeImage(folder + "/a.png", 100, 50);
    makeImage(folder + "/b.png", 100, 50);
    Project project;
    QString error;
    CHECK(project.openFolder(folder, &error));
    AnnotationController controller(&project);
    FrameAnnotations a;
    a.addShape(AnnoShape::makePolygon({P(10, 5), P(60, 5), P(10, 40), P(60, 40)}, 0));
    a.addShape(AnnoShape::makePolygon({P(1, 1), P(9, 1), P(5, 8)}, 0));
    project.setAnnotations(0, a);
    FrameAnnotations b;
    b.addShape(AnnoShape::makePolygon({P(0, 0), P(20, 0), P(20, 10), P(0, 10)}, 0));
    project.setAnnotations(1, b);
    const int stepsBefore = controller.undoStack()->count();
    CHECK(controller.convertBoxPolygonsToRects() == 2);
    CHECK(controller.undoStack()->count() == stepsBefore + 1);
    CHECK(project.annotationsAt(0).shapes().at(0).type() == ShapeType::Rect);
    CHECK(project.annotationsAt(0).shapes().at(1).type() == ShapeType::Polygon);
    CHECK(project.annotationsAt(1).shapes().at(0).type() == ShapeType::Rect);
    CHECK(project.annotationsAt(1).shapes().at(0).rect() == QRectF(0, 0, 20, 10));
    controller.undoStack()->undo();
    CHECK(project.annotationsAt(0).shapes().at(0).type() == ShapeType::Polygon);
    CHECK(project.annotationsAt(1).shapes().at(0).type() == ShapeType::Polygon);
    controller.undoStack()->redo();
    CHECK(project.annotationsAt(1).shapes().at(0).type() == ShapeType::Rect);
    // Nothing left to convert: no new undo step, and the last edit stays undoable.
    const int stepsAfter = controller.undoStack()->count();
    const int indexAfter = controller.undoStack()->index();
    CHECK(controller.convertBoxPolygonsToRects() == 0);
    CHECK(controller.undoStack()->count() == stepsAfter);
    CHECK(controller.undoStack()->index() == indexAfter);
    CHECK(project.annotationsAt(0).shapes().at(0).type() == ShapeType::Rect);
}

static void testVideoWithAnnotations(const QString &root)
{
    std::printf("-- a video with its annotation file: only a project of a video is taken\n");
    QDir().mkpath(root + "/images");
    makeImage(root + "/images/a.png");
    const QString video = root + "/clip.avi", file = root + "/clip.json";
    {
        cv::VideoWriter out(FileIO::narrowPath(video), cv::VideoWriter::fourcc('M', 'J', 'P', 'G'), 10.0, cv::Size(160, 120));
        for (int i = 0; i < 12; ++i)
            out.write(cv::Mat(120, 160, CV_8UC3, cv::Scalar(i * 10, 80, 160)));
    }
    const auto write = [](const QString &path, const QJsonObject &json) {
        QFile out(path);
        CHECK(out.open(QIODevice::WriteOnly) && out.write(QJsonDocument(json).toJson()) > 0);
    };
    const auto read = [](const QString &path) {
        QFile in(path);
        CHECK(in.open(QIODevice::ReadOnly));
        return QJsonDocument::fromJson(in.readAll()).object();
    };

    QString error;
    Project p;
    CHECK(p.openVideo(video, &error));
    const int car = p.labelSchema().addClass("car", Qt::red);
    p.annotationsAt(3).addShape(AnnoShape::makeRect(QRectF(10, 10, 20, 20), car));
    ProjectSnapshot snapshot = p.snapshot(file);
    Prediction found;
    found.box = QRectF(30, 30, 20, 20);
    found.points = {found.box.topLeft(), found.box.bottomRight()};
    found.score = 0.5f;
    found.modelClassName = "car";
    snapshot.predictions.frames.insert(5, {found});
    CHECK(Project::writeSnapshot(snapshot, file, &error));

    Project q;
    const ProjectLoadResult opened = q.openDataset(video, file);
    CHECK(opened.ok && q.resolvedShapes(3).size() == 1);
    CHECK(opened.predictions.frames.value(5).size() == 1);       // they are saved again with it

    // Labels of another type, images, and a file of a newer version; what is open stays.
    write(root + "/coco.json", {{"images", QJsonArray()}, {"annotations", QJsonArray()}, {"categories", QJsonArray()}});
    const ProjectLoadResult coco = q.openDataset(video, root + "/coco.json");
    CHECK(!coco.ok && coco.error.contains("Import Dataset"));
    Project images;
    CHECK(images.openFolder(root + "/images", &error) && images.save(root + "/images.json", &error));
    const ProjectLoadResult ofImages = q.openDataset(video, root + "/images.json");
    CHECK(!ofImages.ok && ofImages.error.contains("Open Project"));
    QJsonObject newer = read(file);
    newer["version"] = Project::currentFormatVersion() + 1;
    write(root + "/newer.json", newer);
    const ProjectLoadResult tooNew = q.openDataset(video, root + "/newer.json");
    CHECK(!tooNew.ok && tooNew.error.contains("newer version"));
    CHECK(q.resolvedShapes(3).size() == 1);
}
#include "labels.inc"

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp;
    if (!tmp.isValid())
        return 2;

    testNaturalOrderAndNameMapping(tmp.path() + "/t1");
    testRenamedImages(tmp.path() + "/t1");
    testLegacyV3Migration(tmp.path() + "/t2");
    testExplicitList(tmp.path() + "/t3");
    testExifOrientation(tmp.path() + "/t4");
    testUnicodePath(tmp.path() + "/t5");
    testImportUndo(tmp.path() + "/t6");
    testDeleteInterpolated(tmp.path() + "/t7");
    testOnnxMetadata(tmp.path() + "/t8");
    testSplits(tmp.path() + "/t9");
    testStableClassIds();
    testYoloExport(tmp.path() + "/t10");
    testCocoRle();
    testTrackCoverage(tmp.path() + "/t11");
    testImageText(tmp.path() + "/t12");
    testVlmSyntaxAndRecords();
    testVlmExport(tmp.path() + "/t13");
    testBoxShapedPolygons(tmp.path() + "/t14");
    testVideoWithAnnotations(tmp.path() + "/t15");
    testJoinAndSwapWithGaps();
    testUndoKeepsClasses(tmp.path() + "/t15");
    testClassEditsUndone();
    testHiddenStaysHidden(tmp.path() + "/t16");
    testTrackedBoxKeepsValues();
    testLinksFollowTracks(tmp.path() + "/t17");
    testOldTracksWithGaps(tmp.path() + "/t18");
    testSizesOnTwoThreads(tmp.path() + "/t19");
    testClassNumbersAreNotReused(tmp.path() + "/t20");
    testMissingImagesKeepEverything(tmp.path() + "/t21");

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
