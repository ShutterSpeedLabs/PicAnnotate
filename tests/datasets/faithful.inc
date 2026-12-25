// What an export must never touch, and what must come back as it was.
#include "io/iogeometry.h"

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

static void testFaithful(const QString &r)
{
    testSequencesKeepOriginals(r + "/seq");
    testObjectsInPieces(r + "/pieces");
}
