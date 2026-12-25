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

static void testFaithful(const QString &r)
{
    testSequencesKeepOriginals(r + "/seq");
}
