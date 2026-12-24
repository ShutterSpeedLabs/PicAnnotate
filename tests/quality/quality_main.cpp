// Tags, searching, the quality check, statistics and the map of a dataset.
#include "core/annotationcontroller.h"
#include "core/datasetchange.h"
#include "core/framequery.h"
#include "core/framesearch.h"
#include "core/project.h"
#include "core/tsne.h"
#include "io/datasetimporter.h"
#include "io/datasetstatistics.h"
#include "io/frameexporter.h"
#include "io/datasetformat.h"
#include "io/imagelikeness.h"
#include "io/qualitycheck.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUndoStack>

#include <cmath>
#include <cstdio>
#include <random>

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

// A picture with edges, another one for every seed.
static QImage scene(int seed, QSize size = QSize(320, 240), bool colour = true)
{
    std::mt19937 random(static_cast<unsigned>(seed) * 7919u + 13u);
    QImage image(size, QImage::Format_RGB32);
    image.fill(QColor(60, 90, 120));
    QPainter p(&image);
    p.setPen(Qt::NoPen);
    for (int i = 0; i < 40; ++i) {
        const int a = int(random() % 200) + 30;
        p.setBrush(colour ? QColor(a, int(random() % 256), int(random() % 256)) : QColor(a, a, a));
        p.drawRect(int(random() % unsigned(size.width())), int(random() % unsigned(size.height())), 10 + int(random() % 60), 10 + int(random() % 60));
    }
    p.end();
    return colour ? image : image.convertToFormat(QImage::Format_Grayscale8);
}

static QImage smeared(const QImage &image, int by)
{
    const QImage small = image.scaled(image.size() / by, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return small.scaled(image.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

static void testSorting(const QString &root)
{
    std::printf("-- tags, fields and left-out marks\n");
    QDir().mkpath(root + "/images");
    for (int i = 0; i < 6; ++i)
        scene(i).save(QString("%1/images/img%2.png").arg(root).arg(i));
    Project p;
    QString error;
    CHECK(p.openFolder(root + "/images", &error));
    AnnotationController edits(&p);
    const int car = p.labelSchema().addClass("car", Qt::red);
    FrameAnnotations one;
    one.setTags({"  night ", "Trip 1", "NIGHT", "", "a  b"});
    CHECK(one.tags() == QStringList({"a b", "night", "Trip 1"}));
    CHECK(one.hasTag("trip 1") && !one.hasTag("trip"));
    CHECK(!one.hasContent() && one.isWorthKeeping());
    one.setLeftOut(true, "blurred");
    one.addShape(AnnoShape::makeRect(QRectF(10, 10, 50, 40), car));
    edits.setFrameAnnotations(1, one, "test");
    FrameAnnotations two;
    two.setFields({{"temperature", 21.5}, {"by hand", true}});
    CHECK(two.hasContent());
    edits.setFrameAnnotations(2, two, "test");
    FrameAnnotations three;
    three.addShape(AnnoShape::makeRect(QRectF(10, 10, 50, 40), car));
    edits.setFrameAnnotations(3, three, "test");
    ImageClassSet classes;
    ClassField temperature;
    temperature.name = "temperature";
    temperature.kind = ClassField::Kind::Number;
    classes.fields = {temperature};
    CHECK(!classes.isEmpty() && classes.field("Temperature") && !classes.field("place"));
    p.setImageClasses(classes);
    ProjectNotes notes;
    notes.setSearch("Small cars", "car(width < 20)");
    notes.setSearch("small cars", "car(width < 30)");
    notes.setSearch("gone", "car");
    notes.setSearch("Gone", " ");
    CHECK(notes.searches.size() == 1 && notes.searches.first().second == "car(width < 30)");
    notes.settled = {"blurred|img1.png|"};
    p.setNotes(notes);

    CHECK(p.save(root + "/p.json", &error));
    CHECK(Project::formatVersionOf(root + "/p.json") == 5);
    Project back;
    CHECK(back.loadProject(root + "/p.json").ok);
    const Project &b = back;
    CHECK(b.annotationsAt(1).tags() == one.tags() && b.annotationsAt(1).isLeftOut() && b.annotationsAt(1).leftOutWhy() == "blurred");
    CHECK(b.annotationsAt(2).fields().value("temperature").toDouble() == 21.5 && b.annotationsAt(2).fields().value("by hand").toBool());
    CHECK(!b.annotationsAt(3).isLeftOut() && b.imageClasses().fields == classes.fields && b.notes() == notes);
    CHECK(back.openFolder(root + "/images", &error) && b.notes().isEmpty());

    // What is left out is in no export, but stays in the project.
    ExportOptions options;
    CHECK(FrameExporter::framesToExport(p, options) == QList<int>{3});
    options.emptyFrames = ExportOptions::EmptyFrames::All;
    CHECK(FrameExporter::framesToExport(p, options) == QList<int>({0, 2, 3, 4, 5}));
    CHECK(!FrameSearch::isWaitingForReview(p, 1, false) && FrameSearch::isWaitingForReview(p, 3, false));

    // Clearing the labels does not sort the image anew.
    edits.clearFrame(1);
    CHECK(std::as_const(p).annotationsAt(1).shapes().isEmpty() && std::as_const(p).annotationsAt(1).isLeftOut()
          && std::as_const(p).annotationsAt(1).tags().size() == 3);
    edits.undoStack()->undo();
    CHECK(std::as_const(p).annotationsAt(1).shapes().size() == 1);
}

static QStringList namesOf(const Project &p, const QList<int> &frames)
{
    QStringList names;
    for (int frame : frames)
        names << QString::number(frame);
    Q_UNUSED(p);
    return names;
}

static void testSearch(const QString &root)
{
    std::printf("-- searching\n");
    QDir().mkpath(root + "/images");
    for (int i = 0; i < 8; ++i)
        scene(i).save(QString("%1/images/clip_%2.png").arg(root).arg(i));
    Project p;
    QString error;
    CHECK(p.openFolder(root + "/images", &error));
    LabelSchema schema;
    const int car = schema.addClass("car", Qt::red);
    const int person = schema.addClass("person", Qt::green);
    const int light = schema.addClass("traffic light", Qt::yellow);
    ClassField colour;
    colour.name = "colour";
    colour.choices = {"red", "blue"};
    ClassField wheels;
    wheels.name = "wheels";
    wheels.kind = ClassField::Kind::Number;
    ClassField damaged;
    damaged.name = "damaged";
    damaged.kind = ClassField::Kind::YesNo;
    schema.setClassFields(car, {colour, wheels, damaged});
    p.setLabelSchema(schema);
    ImageClassSet classes;
    const int night = classes.schema.addClass("night", Qt::blue);
    ClassField place;
    place.name = "place";
    place.kind = ClassField::Kind::Text;
    classes.fields = {place};
    p.setImageClasses(classes);

    const auto box = [](double w, double h, int label, const QVariantMap &values = {}) {
        AnnoShape shape = AnnoShape::makeRect(QRectF(20, 20, w, h), label);
        shape.setAttributes(values);
        return shape;
    };
    FrameAnnotations f0;   // three cars, one of them small and red
    f0.addShape(box(10, 8, car, {{"colour", "red"}, {"wheels", 3}}));
    f0.addShape(box(100, 50, car, {{"colour", "blue"}, {"wheels", 4}, {"damaged", true}}));
    f0.addShape(box(90, 50, car, {{"confidence", 0.4}}));
    p.setAnnotations(0, f0);
    FrameAnnotations f1;   // a big red car and a person
    f1.addShape(box(100, 50, car, {{"colour", "red"}}));
    f1.addShape(box(20, 60, person));
    f1.setImageClasses({night});
    f1.setStatus(ReviewStatus::NeedsFix);
    p.setAnnotations(1, f1);
    FrameAnnotations f2;
    f2.addShape(AnnoShape::makePolygon({{1, 1}, {30, 1}, {15, 40}}, light));
    f2.setTags({"trip 1"});
    f2.setFields({{"place", "Pune"}});
    p.setAnnotations(2, f2);
    FrameAnnotations f3;
    f3.setTags({"trip 2"});
    f3.setLeftOut(true);
    p.setAnnotations(3, f3);
    FrameAnnotations f4;
    f4.setTexts({ImageText{}});
    ImageText caption;
    caption.text = "A red car waits";
    f4.setTexts({caption});
    f4.setStatus(ReviewStatus::Completed);
    p.setAnnotations(4, f4);
    DatasetSplit split;
    split.val = 0.2;
    split.frames = {{0, DatasetPart::Train}, {1, DatasetPart::Val}};
    p.setDatasetSplit(split);

    FrameQuery::Context context;
    context.predictions = [](int frame) { return frame == 5 ? 2 : 0; };
    context.findings = [](int frame) { return frame == 6 ? QSet<QString>{"blurred"} : frame == 7 ? QSet<QString>{"dark_images"} : QSet<QString>(); };
    context.like = {{"a street at night", {1, 6}}};
    const auto find = [&](const QString &text) {
        QString why;
        const std::optional<FrameQuery> query = FrameQuery::read(text, p, &why);
        if (!query)
            return QStringLiteral("? ") + why;
        return namesOf(p, query->frames(p, context)).join(' ');
    };
    CHECK(find("") == "0 1 2 3 4 5 6 7");
    CHECK(find("car") == "0 1");
    CHECK(find("Car >= 3") == "0");
    CHECK(find("car >= 1 and not person") == "0");
    CHECK(find("car(width < 20, colour = red)") == "0");
    CHECK(find("car(width > 20 colour = red)") == "1");
    CHECK(find("car(colour != red) = 2") == "0");          // one is blue, one says nothing
    CHECK(find("\"traffic light\" or person") == "1 2");
    CHECK(find("(car or person) not night") == "0");
    CHECK(find("not (car or \"traffic light\")") == "3 4 5 6 7");
    CHECK(find("wheels >= 4") == "0" && find("wheels = 3") == "0" && find("damaged = yes") == "0" && find("damaged=no").isEmpty());
    CHECK(find("place = pune") == "2" && find("place != Pune") == "0 1 3 4 5 6 7");
    CHECK(find("tag = \"trip 1\"") == "2" && find("tag = trip*") == "2 3" && find("tag = trip").isEmpty());
    CHECK(find("image = night") == "1" && find("night") == "1");
    CHECK(find("part = val") == "1" && find("part = none") == "2 3 4 5 6 7");
    CHECK(find("state = needs fixing") == "1" && find("state = \"needs fixing\"") == "1" && find("state=done") == "4");
    CHECK(find("state = \"in progress\"") == "0 2" && find("state = not started") == "3 5 6 7");
    CHECK(find("left_out = yes") == "3" && find("objects = 0 left_out=no") == "4 5 6 7");
    CHECK(find("name = clip_1*") == "1" && find("name: _4") == "4");
    CHECK(find("text = \"red car\"") == "4");
    CHECK(find("type = polygon") == "2" && find("score < 0.5") == "0" && find("source = hand") == "0 1 2");
    CHECK(find("predictions > 0") == "5" && find("finding = any") == "6 7" && find("finding = dark") == "7");
    CHECK(find("like = \"a street at night\" car") == "1");
    CHECK(find("image_width = 320") == "0 1 2 3 4 5 6 7" && find("share > 5") == "0 1");
    CHECK(find("any >= 2") == "0 1" && find("object(height > 55)") == "1");
    // What is wrong is said so that it can be put right.
    CHECK(find("truck").startsWith("? There is no class \"truck\"") && find("colr = red").contains("no field \"colr\""));
    CHECK(find("car >=").startsWith("? ") && find("(car").contains("bracket") && find("car)").contains("too much") && find("\"car").contains("quotation"));
    CHECK(find("width < big").contains("no number") && find("state = finished").contains("one of") && find("car and").contains("too early"));
    CHECK(find("part < val").contains("Only ="));

    QString why;
    const std::optional<FrameQuery> small = FrameQuery::read("car width < 95", p, &why);
    CHECK((small && small->objects(p, context) == QVector<QPair<int, int>>({{0, 0}, {0, 2}})));
    CHECK(FrameQuery::read("person or car >= 3", p, &why)->objects(p, context).size() == 4);
    CHECK(FrameQuery().objects(p, context).size() == 6 && FrameQuery().objects(p, context, 2).size() == 2);
    CHECK(FrameQuery::read("like = \"a  dog\" finding = any", p, &why)->likePhrases() == QStringList{"a dog"});
    CHECK(FrameQuery::read("finding = any", p, &why)->asksForFindings() && !small->asksForFindings());
    CHECK(FrameQuery::quoted("car") == "car" && FrameQuery::quoted("traffic light") == "\"traffic light\"" && FrameQuery::quoted("not") == "\"not\"");
    for (const LabelClass &label : schema.classes())
        CHECK(FrameQuery::read(FrameQuery::quoted(label.name), p, &why).has_value());
    CHECK(FrameQuery::help().size() > 15);
}

// A camera that stands still, and somebody who walks by: nobody has labelled it yet.
static void testMovedObjects(const QString &root)
{
    std::printf("-- the same place with somebody walking by\n");
    QDir().mkpath(root);
    const auto moment = [](int walker, int noise) {
        QImage image = scene(300).scaled(640, 480);
        QPainter p(&image);
        if (walker >= 0)
            p.fillRect(QRect(walker, 220, 46, 130), QColor(250, 250, 250));
        for (int i = 0; i < 3000; ++i) {
            const int grey = (i * 37 + noise * 101) % 256;
            image.setPixelColor((i * 193 + noise * 7) % 640, (i * 71 + noise * 13) % 480, QColor(grey, grey, grey));
        }
        return image;
    };
    CHECK(moment(80, 1).save(root + "/a.png") && moment(80, 2).save(root + "/b.png") && moment(480, 3).save(root + "/c.png"));
    const auto a = ImageLikeness::ofFile(root + "/a.png"), b = ImageLikeness::ofFile(root + "/b.png"), c = ImageLikeness::ofFile(root + "/c.png");
    CHECK(ImageLikeness::nearlySame(a, b) && !ImageLikeness::somethingMoved(a, b) && ImageLikeness::somethingMoved(a, c));
    Project p;
    QString error;
    CHECK(p.openFolder(root, &error));
    const auto alike = [&p] {
        QualityCheck::Options options;
        QStringList names;
        for (const QualityCheck::Finding &finding : QualityCheck::run(p, options).findings) {
            if (finding.id == QLatin1String("near_copies"))
                for (const QualityCheck::Item &item : finding.items)
                    names << p.frameLabel(item.frame);
        }
        return names;
    };
    CHECK(alike() == QStringList{"b.png"});
}

static void testQualityOfImages(const QString &root)
{
    std::printf("-- quality of the images\n");
    const QString folder = root + "/images";
    QDir().mkpath(folder);
    const auto file = [&](const char *name) { return folder + '/' + QLatin1String(name); };
    // Twenty good ones, and one of everything that can be wrong.
    for (int i = 0; i < 20; ++i)
        CHECK(scene(100 + i).save(QString("%1/a%2.png").arg(folder).arg(i, 2, 10, QChar('0'))));
    CHECK(smeared(scene(200), 12).save(file("b_blurred.png")));
    QImage dark = scene(201);
    { QPainter p(&dark); p.fillRect(dark.rect(), QColor(0, 0, 0, 235)); }
    CHECK(dark.save(file("b_dark.png")));
    QImage bright = scene(202);
    { QPainter p(&bright); p.fillRect(bright.rect(), QColor(255, 255, 255, 245)); }
    CHECK(bright.save(file("b_bright.png")));
    QImage foggy = scene(203);
    { QPainter p(&foggy); p.fillRect(foggy.rect(), QColor(128, 128, 128, 240)); }
    CHECK(foggy.save(file("b_foggy.png")));
    QImage empty(320, 240, QImage::Format_RGB32);
    empty.fill(QColor(90, 90, 90));
    CHECK(empty.save(file("b_empty.png")));
    CHECK(scene(204, QSize(40, 30)).save(file("b_tiny.png")));
    CHECK(scene(205, QSize(240, 320)).save(file("b_upright.png")));
    CHECK(QFile::copy(file("a03.png"), file("c_copy.png")));
    CHECK(QFile::copy(file("a04.png"), file("c_other_labels.png")));
    QImage near = scene(105);
    near.setPixelColor(5, 5, Qt::white);
    CHECK(near.save(file("c_near.jpg"), "JPG", 90));
    CHECK(scene(206, QSize(320, 240), false).save(file("d_grey.png")));
    { QFile broken(file("e_broken.png")); CHECK(broken.open(QIODevice::WriteOnly) && broken.write("no image at all") > 0); }
    CHECK(scene(207).save(file("e_cut.jpg"), "JPG", 92));
    { QFile cut(file("e_cut.jpg")); CHECK(cut.resize(cut.size() * 2 / 3)); }

    Project p;
    QString error;
    CHECK(p.openFolder(folder, &error));
    const int car = p.labelSchema().addClass("car", Qt::red);
    const auto frameOf = [&p](const QString &name) { return int(p.fileNames().indexOf(name)); };
    const auto label = [&](const QString &name, const QRectF &box) {
        FrameAnnotations frame;
        frame.addShape(AnnoShape::makeRect(box, car));
        p.setAnnotations(frameOf(name), frame);
    };
    label("a04.png", QRectF(10, 10, 50, 50));
    label("c_other_labels.png", QRectF(110, 100, 50, 50));

    int asked = 0;
    QualityCheck::Options options;
    options.labels = false;
    options.progress = [&asked](int, int) { ++asked; return true; };
    const QualityCheck::Result result = QualityCheck::run(p, options);
    CHECK(result.finished && result.images == p.frameCount() && asked > 0);
    const auto names = [&](const char *id) {
        QStringList out;
        if (const QualityCheck::Finding *finding = result.find(QLatin1String(id))) {
            for (int frame : finding->frames())
                out << p.frameLabel(frame);
        }
        out.sort();
        return out.join(' ');
    };
    for (const auto &[id, wanted] : std::initializer_list<std::pair<const char *, const char *>>{
             {"unreadable", "e_broken.png"}, {"cut_off", "e_cut.jpg"}, {"blurred", "b_blurred.png"}, {"dark_images", "b_dark.png"},
             {"bright_images", "b_bright.png"}, {"low_contrast", "b_foggy.png"}, {"empty_images", "b_empty.png"}, {"tiny_images", "b_tiny.png"},
             {"odd_size", "b_upright.png"}, {"copies", "c_copy.png"}, {"contradicting_copies", "c_other_labels.png"},
             {"near_copies", "c_near.jpg"}}) {
        CHECK(names(id) == wanted);
        if (names(id) != wanted)
            std::printf("     %s: %s\n", id, qPrintable(names(id)));
    }
    CHECK(names("mixed_colour").contains("d_grey.png") && !names("mixed_colour").contains("a0"));
    CHECK(result.findings.first().level == QualityCheck::Level::Problem && result.find("copies")->items.first().other == frameOf("a03.png"));
    CHECK(result.byFrame().value(frameOf("b_dark.png")).contains("dark_images"));
    CHECK(result.byFrame().value(frameOf("a07.png")).isEmpty());

    // Measured once: the second time nothing is read. A changed file is read again.
    CHECK(QualityCheck::Cache::save(p, result.measures));
    QHash<int, QualityCheck::Measures> known = QualityCheck::Cache::load(p);
    CHECK(known.size() == p.frameCount());
    CHECK(known.value(3).blur == result.measures.value(3).blur && known.value(3).like.tones == result.measures.value(3).like.tones
          && known.value(3).content == result.measures.value(3).content && known.value(3).size == QSize(320, 240));
    CHECK(QFile::remove(file("a00.png")) && scene(300, QSize(330, 240)).save(file("a00.png")));
    CHECK(QualityCheck::Cache::load(p).size() == p.frameCount() - 1);

    // What is left out, or was found right, is not reported again.
    FrameAnnotations out;
    out.setLeftOut(true, "blurred");
    p.setAnnotations(frameOf("b_blurred.png"), out);
    ProjectNotes notes;
    notes.settled.insert(QualityCheck::keyOf(p, "dark_images", result.find("dark_images")->items.first()));
    p.setNotes(notes);
    const QualityCheck::Result again = QualityCheck::run(p, options, known);
    CHECK(!again.find("blurred") && !again.find("dark_images") && again.find("bright_images"));

    // Stopped, it says so and keeps what it has.
    options.progress = [](int, int) { return false; };
    CHECK(!QualityCheck::run(p, options).finished);

    // Images that are all soft or dark are usual here, and none is singled out.
    const QString soft = root + "/soft";
    QDir().mkpath(soft);
    for (int i = 0; i < 20; ++i) {
        QImage image = smeared(scene(400 + i, QSize(320, 240), false), 3);
        { QPainter painter(&image); painter.fillRect(image.rect(), QColor(0, 0, 0, 200)); }
        CHECK(image.save(QString("%1/s%2.png").arg(soft).arg(i)));
    }
    Project thermal;
    CHECK(thermal.openFolder(soft, &error));
    options.progress = nullptr;
    const QualityCheck::Result usual = QualityCheck::run(thermal, options);
    CHECK(usual.finished);
    for (const QualityCheck::Finding &finding : usual.findings) {
        CHECK(finding.items.isEmpty());
        if (!finding.items.isEmpty())
            std::printf("     %s: %s\n", qPrintable(finding.id), qPrintable(finding.items.first().note));
    }

    // 16 bits are measured in full.
    QImage deep(320, 240, QImage::Format_Grayscale16);
    for (int y = 0; y < 240; ++y) {
        for (int x = 0; x < 320; ++x)
            reinterpret_cast<quint16 *>(deep.scanLine(y))[x] = quint16(20000 + 100 * ((x / 20 + y / 20) % 2) * 100);
    }
    const QualityCheck::Measures m = QualityCheck::measureImage(deep);
    CHECK(m.readable && std::fabs(m.contrast() - 10000.0 / 257.0) < 1.0 && !m.colour);
    CHECK(QualityCheck::measureImage(scene(1)).blur < 0.45f && QualityCheck::measureImage(smeared(scene(1), 10)).blur > QualityCheck::measureImage(scene(1)).blur + 0.2f);
}

static void testQualityOfLabels(const QString &root)
{
    std::printf("-- quality of the labels\n");
    QDir().mkpath(root + "/images");
    for (int i = 0; i < 60; ++i)
        scene(i).save(QString("%1/images/i%2.png").arg(root).arg(i, 2, 10, QChar('0')));
    Project p;
    QString error;
    CHECK(p.openFolder(root + "/images", &error));
    LabelSchema schema;
    const int car = schema.addClass("car", Qt::red);
    const int bus = schema.addClass("bus", Qt::green);
    ClassField colour;
    colour.name = "colour";
    colour.choices = {"red"};
    schema.setClassFields(car, {colour});
    p.setLabelSchema(schema);
    for (int i = 0; i < 50; ++i) {
        FrameAnnotations frame;
        AnnoShape shape = AnnoShape::makeRect(QRectF(40 + i % 7, 50 + i % 5, 60 + i % 9, 40 + i % 6), car);
        if (i != 11)
            shape.setAttributes({{"colour", "red"}});
        frame.addShape(shape);
        p.setAnnotations(i, frame);
    }
    const auto put = [&](int frame, AnnoShape shape) {
        if (shape.labelId() == car)
            shape.setAttributes({{"colour", "red"}});
        p.annotationsAt(frame).addShape(shape);
    };
    put(1, AnnoShape::makeRect(QRectF(300, 100, 60, 40), car));                       // beyond the image
    put(2, AnnoShape::makeRect(QRectF(100, 100, 40, 0.2), car));                      // no height
    put(3, AnnoShape::makeRect(QRectF(150, 100, 3, 20), bus));                        // tiny
    put(4, AnnoShape::makeRect(QRectF(44, 54, 64, 44), car));                         // the same again
    put(5, AnnoShape::makeRect(p.annotationsAt(5).shapes().first().rect(), bus));     // two classes
    put(6, AnnoShape::makePolygon({{10, 10}, {80, 80}, {80, 10}, {10, 80}}, bus));    // crosses itself
    put(7, AnnoShape::makePolygon({{10, 100}, {80, 180}}, bus));                      // no outline
    put(8, AnnoShape::makeRect(QRectF(5, 5, 300, 225), car));                         // far larger
    put(9, AnnoShape::makeRect(QRectF(10, 150, 270, 11), car));                       // far wider
    FrameAnnotations nothing;
    nothing.setBoxesComplete(true);
    p.setAnnotations(55, nothing);

    QualityCheck::Options options;
    options.images = false;
    const QualityCheck::Result result = QualityCheck::run(p, options);
    CHECK(result.finished && result.images == 0 && result.labels == 59);
    const auto frames = [&](const char *id) {
        const QualityCheck::Finding *finding = result.find(QLatin1String(id));
        return finding ? finding->frames() : QList<int>();
    };
    CHECK(frames("outside_image") == QList<int>{1});
    CHECK(frames("no_size") == QList<int>{2});
    CHECK(frames("tiny_labels") == QList<int>{3});
    CHECK(frames("doubled_labels") == QList<int>{4} && !result.find("doubled_labels")->items.first().otherShape.isEmpty());
    CHECK(frames("two_classes") == QList<int>{5});
    CHECK(frames("crossed_outlines") == QList<int>{6} && frames("unfinished_outlines") == QList<int>{7});
    CHECK(frames("odd_label_size") == QList<int>{8});
    CHECK(frames("odd_label_shape") == QList<int>{9});
    CHECK(frames("empty_fields") == QList<int>{11});
    CHECK(frames("unlabelled") == QList<int>({50, 51, 52, 53, 54, 56, 57, 58, 59}));
    CHECK(result.find("few_examples") && result.find("few_examples")->detail.contains("bus (4)"));
    CHECK(!result.find("not_in_validation") && !result.find("imbalance"));

    DatasetSplit split;
    split.val = 0.1;
    for (int i = 0; i < 50; ++i)
        split.frames.insert(i, i >= 45 ? DatasetPart::Val : DatasetPart::Train);
    p.setDatasetSplit(split);
    const QualityCheck::Result parted = QualityCheck::run(p, options);
    CHECK(parted.find("not_in_validation") && parted.find("not_in_validation")->detail.startsWith("bus"));

    CHECK(QualityCheck::crossesItself({{0, 0}, {10, 10}, {10, 0}, {0, 10}}) && !QualityCheck::crossesItself({{0, 0}, {10, 0}, {10, 10}, {0, 10}}));

    // Tracks: one that jumps over to something else, one that is there for a moment.
    for (int i = 0; i < 60; ++i)
        p.setAnnotations(i, FrameAnnotations());
    const auto track = [&](int id, int from, int to, const std::function<QRectF(int)> &at) {
        AnnoTrack one(id, car, ShapeType::Rect);
        for (int f = from; f <= to; ++f)
            one.setKeyframe(f, AnnoShape::makeRect(at(f), car));
        p.tracks().insertTrack(one);
    };
    track(1, 0, 40, [](int f) { return QRectF(10 + f, 50, 20, 20); });
    track(2, 0, 40, [](int f) { return QRectF(f < 20 ? 10 + f : 200 + f, 100, 20, 20); });
    track(3, 0, 40, [](int f) { return QRectF(10 + 30 * std::abs(8 - f % 16), 150, 6, 6); });   // small, always fast, to and fro
    track(4, 10, 10, [](int) { return QRectF(100, 10, 20, 20); });
    AnnoTrack ended(4, car, ShapeType::Rect);
    ended.setKeyframe(10, AnnoShape::makeRect(QRectF(100, 10, 20, 20), car));
    ended.setKeyframe(11, AnnoShape::makeRect(QRectF(100, 10, 20, 20), car), true);
    p.tracks().removeTrack(4);
    p.tracks().insertTrack(ended);
    const QualityCheck::Result tracked = QualityCheck::run(p, options);
    const QualityCheck::Finding *jumps = tracked.find("track_jumps");
    CHECK(jumps && jumps->items.size() == 1 && jumps->items.first().frame == 20 && jumps->items.first().shape == "track:2");
    const QualityCheck::Finding *brief = tracked.find("short_tracks");
    CHECK(brief && brief->items.size() == 1 && brief->items.first().shape == "track:4");
}

static void testStatistics(const QString &root)
{
    std::printf("-- statistics\n");
    QDir().mkpath(root + "/images");
    for (int i = 0; i < 6; ++i)
        scene(i).save(QString("%1/images/i%2.png").arg(root).arg(i));
    Project p;
    QString error;
    CHECK(p.openFolder(root + "/images", &error));
    LabelSchema schema;
    const int car = schema.addClass("car", Qt::red);
    const int person = schema.addClass("person, small", Qt::green);
    schema.addClass("never", Qt::blue);
    ClassField damaged;
    damaged.name = "damaged";
    damaged.kind = ClassField::Kind::YesNo;
    schema.setClassFields(car, {damaged});
    p.setLabelSchema(schema);
    FrameAnnotations a;
    AnnoShape first = AnnoShape::makeRect(QRectF(0, 0, 160, 120), car);
    first.setAttributes({{"damaged", true}});
    a.addShape(first);
    a.addShape(AnnoShape::makeRect(QRectF(160, 120, 20, 20), car));
    a.addShape(AnnoShape::makeRect(QRectF(10, 10, 10, 60), person));
    a.setTags({"one"});
    p.setAnnotations(0, a);
    FrameAnnotations b;
    b.addShape(AnnoShape::makeRect(QRectF(0, 0, 100, 20), car));
    p.setAnnotations(1, b);
    FrameAnnotations out = b;
    out.setLeftOut(true);
    p.setAnnotations(2, out);
    FrameAnnotations nothing;
    nothing.markDone(true, false);
    p.setAnnotations(3, nothing);

    const DatasetStatistics::Result r = DatasetStatistics::compute(p);
    CHECK(r.finished && r.images == 5 && r.leftOut == 1 && r.labelled == 2 && r.empty == 1 && r.objects == 4 && r.tracks == 0 && !r.hasParts);
    CHECK(r.classes.size() == 2 && r.classes.first().labelId == car && r.classes.first().objects == 3 && r.classes.first().frames == QVector<int>({0, 1}));
    const DatasetStatistics::ClassStatistics *cars = r.of(car);
    CHECK(cars->typicalWidth == 100.0 && cars->typicalHeight == 20.0);
    CHECK(cars->heat.at(0) == 2 && cars->heat.at(DatasetStatistics::kHeat * DatasetStatistics::kHeat - 1) == 0);
    CHECK(cars->fields.value("damaged").size() == 2 && cars->fields.value("damaged").first().name == "(empty)" && cars->fields.value("damaged").first().count == 2);
    const DatasetStatistics::Chart *objects = r.chart("class_objects");
    CHECK(objects && objects->bars.size() == 3 && objects->bars.first().count == 3 && objects->bars.last().name == "never" && objects->bars.last().count == 0);
    const DatasetStatistics::Chart *sizes = r.chart("object_sizes");
    CHECK(sizes && sizes->total() == 4 && sizes->bars.at(2).count == 2 && sizes->bars.at(2).frames == QVector<int>{0});   // 20 x 20 and 10 x 60
    CHECK(r.chart("objects_per_image")->total() == 3 && r.chart("objects_per_image")->bars.first().frames == QVector<int>{3});
    CHECK(r.chart("object_shapes")->total() == 4 && r.chart("tags")->bars.first().count == 1 && !r.chart("parts") && !r.chart("track_lengths"));
    CHECK((r.together == QVector<QVector<int>>({{2, 1}, {1, 1}})));
    CHECK(DatasetStatistics::compute(p, {1, 2}, true).objects == 2 && DatasetStatistics::compute(p, {1, 2}).objects == 1);
    const QByteArray csv = DatasetStatistics::toCsv(r);
    CHECK(csv.contains("\ncar,3,2,0,0,0,0,100.0,20.0,") && csv.contains("\"person, small\",1,1"));
    CHECK(!DatasetStatistics::compute(p, {}, false, [](int, int) { return false; }).finished);
}

static void testMap()
{
    std::printf("-- the map\n");
    // Three clouds in sixty dimensions have to be three clouds on the map.
    std::mt19937 random(5);
    const auto noise = [&random] { return float(int(random() % 2001) - 1000) / 1000.0f; };
    const int each = 120, length = 60;
    std::vector<float> values;
    for (int cloud = 0; cloud < 3; ++cloud) {
        for (int i = 0; i < each; ++i) {
            for (int k = 0; k < length; ++k)
                values.push_back((k / 20 == cloud ? 4.0f : 0.0f) + noise());
        }
    }
    const std::vector<float> fewer = Tsne::mainDirections(values, 3 * each, length, 10);
    CHECK(fewer.size() == size_t(3 * each) * 10);
    Tsne::Options options;
    options.steps = 300;
    QElapsedTimer clock;
    clock.start();
    const QVector<QPointF> map = Tsne::layOut(fewer, 3 * each, 10, options);
    CHECK(map.size() == 3 * each);
    int right = 0;
    for (int i = 0; i < map.size(); ++i) {
        CHECK(map.at(i).x() >= 0.0 && map.at(i).x() <= 1.0 && map.at(i).y() >= 0.0 && map.at(i).y() <= 1.0);
        int closest = -1;
        double least = 1e9;
        for (int j = 0; j < map.size(); ++j) {
            const QPointF d = map.at(i) - map.at(j);
            if (j != i && d.x() * d.x() + d.y() * d.y() < least) {
                least = d.x() * d.x() + d.y() * d.y();
                closest = j;
            }
        }
        right += closest / each == i / each ? 1 : 0;
    }
    CHECK(right == map.size());
    CHECK(Tsne::layOut(fewer, 3 * each, 10, options) == map);
    std::printf("   %d points, %d steps, twice: %lld ms\n", int(map.size()), options.steps, clock.elapsed());
    CHECK(Tsne::layOut({1.0f, 2.0f}, 1, 2, {}).size() == 1 && Tsne::layOut({}, 0, 2, {}).isEmpty());
    CHECK(Tsne::layOut({1, 1, 1, 1, 1, 1, 5, 5}, 4, 2, {}).size() == 4);   // the same point three times
}

#include "shapes.inc"
#include "scores.inc"

// Real datasets, only read: what does the check say about them? By hand.
static void look(const QString &folder, int most)
{
    Project p;
    QString error;
    if (!p.openFolder(folder, &error)) {
        std::printf("%s\n", qPrintable(error));
        return;
    }
    if (p.frameCount() > most) {
        QStringList files;
        for (int i = 0; i < most; ++i)
            files << p.frameLabel(int(qint64(i) * p.frameCount() / most));
        Project part;
        if (part.openImageList(p.sourceDirectory(), files, &error))
            p = std::move(part);
    }
    QElapsedTimer clock;
    clock.start();
    QualityCheck::Options options;
    options.labels = false;
    const QualityCheck::Result result = QualityCheck::run(p, options);
    std::printf("== %s: %d images, %.1f s\n", qPrintable(folder), result.images, double(clock.elapsed()) / 1000.0);
    for (const QualityCheck::Finding &finding : result.findings) {
        std::printf("   %-16s %5d  %s\n", qPrintable(finding.id), int(finding.items.size()), qPrintable(finding.title));
        for (const QualityCheck::Item &item : finding.items.mid(0, 3))
            std::printf("        %s: %s\n", qPrintable(p.frameLabel(item.frame)), qPrintable(item.note));
    }
}

#include "screens.inc"

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("PicAnnotateTest"));
    QCoreApplication::setApplicationName(QStringLiteral("quality"));
    QStandardPaths::setTestModeEnabled(true);
    const QStringList arguments = app.arguments();
    if (arguments.value(1) == QLatin1String("look")) {
        for (const QString &folder : arguments.mid(2))
            look(folder, 600);
        return 0;
    }
    if (arguments.value(1) == QLatin1String("scores")) {
        writeScores(arguments.value(2));
        return g_failures == 0 ? 0 : 1;
    }
    QTemporaryDir tmp;
    if (!tmp.isValid())
        return 2;
    testSorting(tmp.path() + "/t1");
    testSearch(tmp.path() + "/t2");
    testQualityOfImages(tmp.path() + "/t3");
    testMovedObjects(tmp.path() + "/t3b");
    testQualityOfLabels(tmp.path() + "/t4");
    testStatistics(tmp.path() + "/t5");
    testMap();
    testKindsOfShapes(tmp.path() + "/t6");
    testCutting();
    testTracksAndGroups();
    testBulkChanges(tmp.path() + "/t7");
    testScores(tmp.path() + "/t8");
    testComparison(tmp.path() + "/t9");
    testExampleScoring();
    testScreenDesign();
    testPairs();
    testBetterAnswers();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
