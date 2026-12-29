// An export read back and compared, and classes that only some of the merged datasets label.
#include "io/exportcheck.h"

static void testExportCheck(const QString &r)
{
    std::printf("-- what an export has written, class by class\n");
    for (int i = 0; i < 6; ++i)
        img(r + QString("/src/%1.jpg").arg(QChar('a' + i)), 160, 120);
    Project p;
    QString error;
    CHECK(p.openFolder(r + "/src", &error));
    const int car = p.labelSchema().addClass("car", Qt::red), road = p.labelSchema().addClass("road", Qt::gray), never = p.labelSchema().addClass("never used", Qt::blue);
    Q_UNUSED(never);
    for (int i = 0; i < 6; ++i) {
        FrameAnnotations a;
        a.setImageSize({160, 120});
        a.addShape(AnnoShape::makeRect(QRectF(10, 10, 40, 30), car));
        // One car in two pieces is one car.
        for (int piece = 0; piece < 2; ++piece) {
            AnnoShape s = AnnoShape::makePolygon({{80.0 + 30 * piece, 20}, {100.0 + 30 * piece, 20}, {100.0 + 30 * piece, 60}, {80.0 + 30 * piece, 60}}, car);
            s.setAttribute(ShapeAttribute::kObjectGroup, "1");
            a.addShape(s);
        }
        if (i % 2)
            a.addShape(AnnoShape::makePolyline({{0, 100}, {80, 90}, {159, 100}}, road));
        if (i == 5)
            a.setLeftOut(true);
        p.setAnnotations(i, a);
    }
    ExportOptions o;
    o.valSplit = 0.2;
    for (const char *id : {"yolo", "coco", "voc"}) {
        const IDatasetFormat &format = *FormatRegistry::formatById(id);
        o.outputDir = r + "/" + id;
        CHECK(format.exportDataset(p, o).ok);
        const ExportCheck::Result back = ExportCheck::look(p, format, o, false);
        const auto line = [&back](const QString &name) {
            for (const ExportCheck::Line &one : back.lines) {
                if (one.name == name)
                    return one;
            }
            return ExportCheck::Line();
        };
        std::printf("   %s: %s\n", id, qPrintable(back.text()));
        // The line becomes the box around it: another shape, and still the same object.
        CHECK(back.ok && back.images == 5 && back.lines.size() == 3 && line("car").project == 10 && line("car").written == 10);
        CHECK(line("road").project == 2 && line("road").written == 2 && line("never used").written == 0 && back.isSame() && back.text().contains("all 12 labels"));
    }
    // One label file is damaged afterwards: it shows.
    const QStringList labels = QDir(r + "/yolo/labels/train").entryList({"*.txt"}, QDir::Files);
    CHECK(!labels.isEmpty() && QFile::remove(r + "/yolo/labels/train/" + labels.first()));
    o.outputDir = r + "/yolo";
    const ExportCheck::Result less = ExportCheck::look(p, *FormatRegistry::formatById("yolo"), o, false);
    CHECK(less.ok && less.lines.first().project == 10 && less.lines.first().written == 8 && !less.isSame() && less.text().contains("fewer"));
    // Nothing there, and one that PicAnnotate cannot read.
    o.outputDir = r + "/src";
    CHECK(!ExportCheck::look(p, *FormatRegistry::formatById("yolo"), o, false).ok);

    using DatasetMerge::Source;
    Source a, b, c;
    a.name = "first";
    a.classes = QStringList{"Car", "dog"};
    a.objects = 5;
    b.name = "second";
    b.classes = QStringList{"cars", "dog", "cat"};
    b.objects = 5;
    b.rename = {{"cars", "car"}};
    c.name = "no labels";
    CHECK(DatasetMerge::labelledInPart({a, b, c}) == QStringList{"cat is not labelled in first"});
    b.rename.insert("cat", QString());       // left out
    CHECK(DatasetMerge::labelledInPart({a, b, c}).isEmpty() && DatasetMerge::labelledInPart({}).isEmpty());
}
