// Labelling screens: their design, answers, pairs of images, and better answers.
#include "core/screens.h"
#include "io/imagepairs.h"
#include "io/screenexport.h"

#include <QJsonDocument>
#include <QTemporaryDir>

static void testScreenDesign()
{
    std::printf("-- designs of screens\n");
    for (const Screen &one : Screen::ready()) {
        const QStringList problems = one.problems();
        if (!problems.isEmpty())
            std::printf("   %s: %s\n", qPrintable(one.name), qPrintable(problems.join(' ')));
        CHECK(problems.isEmpty() && one.isValid() && Screen::fromJson(QJsonDocument::fromJson(QJsonDocument(one.toJson()).toJson()).object()) == one);
    }
    Screen screen = Screen::ready()[0];
    CHECK(screen.part("USABLE") && screen.rows() == 12);
    // Hidden until the other answer is given; then it can be asked for.
    const ScreenPart *problem = screen.part("problem");
    CHECK(problem && !Screen::shown(*problem, {}) && !Screen::shown(*problem, {{"usable", "yes"}}) && Screen::shown(*problem, {{"usable", "no"}}) && Screen::shown(*problem, {{"usable", QStringList{"no"}}}));
    CHECK(!screen.missing({}).isEmpty() && screen.missing({{"usable", "yes"}}).isEmpty());
    screen.parts[2].required = true;
    CHECK(screen.missing({{"usable", "yes"}}).isEmpty() && !screen.missing({{"usable", "no"}}).isEmpty() && screen.missing({{"usable", "no"}, {"problem", QStringList{"blurred"}}}).isEmpty());
    // Mistakes in a design.
    screen.parts[2].name = "usable";
    CHECK(!screen.problems().isEmpty());
    screen = Screen::ready()[0];
    screen.parts[1].options = QStringList{"yes"};
    CHECK(screen.problems().size() == 1);
    screen = Screen::ready()[0];
    screen.parts[2].onlyWhen = "colour = red";
    CHECK(screen.problems().size() == 1);
    screen = Screen::ready()[0];
    screen.parts[3].cells = screen.parts[1].cells;
    CHECK(screen.problems().size() == 1);
    CHECK(screen.freeName("How good is it?") == "how_good_is_it" && screen.freeName("Usable!") == "usable_2" && !screen.freeName("???").isEmpty());
    screen = Screen::ready()[0];
    const QRect place = screen.freePlace({4, 2});
    CHECK(std::none_of(screen.parts.begin(), screen.parts.end(), [&](const ScreenPart &one) { return one.cells.intersects(place); }) && place.right() < Screen::kColumns);

    ScreenBook book;
    CHECK(book.isEmpty() && book.toJson().isEmpty());
    book.setScreen(screen);
    screen.name = "other";
    book.setScreen(screen);
    CHECK(book.screens.size() == 1 && book.screen(screen.id)->name == "other");
    book.answers[screen.id]["a.png"] = {{"usable", "no"}, {"problem", QStringList{"blurred", "too dark"}}, {"quality", 4}};
    Comparison one;
    one.id = "1";
    one.image = "a.png";
    one.prompt = "What?";
    one.answers = {{"A", "m1"}, {"B", "m2"}};
    one.best = 1;
    book.comparisons = {one};
    book.pairs.replace = "_v";
    book.pairs.with = "_i";
    const ScreenBook again = ScreenBook::fromJson(QJsonDocument::fromJson(QJsonDocument(book.toJson()).toJson()).object());
    CHECK(again.comparisons == book.comparisons && again.pairs == book.pairs && again.screens == book.screens && again.answers[screen.id]["a.png"]["problem"].toStringList().size() == 2 && again.answers[screen.id]["a.png"]["quality"].toInt() == 4);
    book.removeScreen(screen.id);
    CHECK(book.screens.isEmpty() && book.answers.isEmpty());
}

static void testPairs()
{
    std::printf("-- images that belong together\n");
    QTemporaryDir folder;
    const auto picture = [&](const QString &name, int w, int h) { QDir().mkpath(QFileInfo(folder.filePath(name)).path()); QImage image(w, h, QImage::Format_RGB32); image.fill(Qt::gray); CHECK(image.save(folder.filePath(name))); };
    for (int i = 0; i < 4; ++i) {
        picture(QString("both/s%1_visible.png").arg(i), 200, 100);
        if (i < 3)
            picture(QString("both/s%1_infrared.png").arg(i), 100, 50);
        picture(QString("rgb/x%1.png").arg(i), 200, 100);
        picture(QString("ir/x%1.jpg").arg(i), 400, 300);
    }
    Project project;
    QString error;
    CHECK(project.openFolder(folder.filePath("both"), &error));
    PairRule rule;
    CHECK(!ImagePairs(project, rule).problem().isEmpty());
    rule.replace = "_visible";
    rule.with = "_infrared";
    const ImagePairs pairs(project, rule);
    const auto named = [&](const char *name) { for (int f = 0; f < project.frameCount(); ++f) if (project.frameLabel(f) == QLatin1String(name)) return f; return -1; };
    CHECK(pairs.problem().isEmpty() && pairs.count() == 6 && pairs.of(named("s0_visible.png")).frame == named("s0_infrared.png") && pairs.of(named("s0_infrared.png")).frame == named("s0_visible.png") && !pairs.of(named("s3_visible.png")).isValid());

    CHECK(project.openFolder(folder.filePath("rgb"), &error));
    const int car = project.labelSchema().addClass("car", Qt::red);
    FrameAnnotations labels;
    labels.addShape(AnnoShape::makeRect(QRectF(20, 10, 40, 20), car));
    labels.setBoxesComplete(true);
    project.setAnnotations(1, labels);
    rule = PairRule();
    rule.folder = folder.filePath("ir");
    const ImagePairs other(project, rule);
    CHECK(other.count() == 4 && other.imageOf(other.of(2)).size() == QSize(400, 300));
    CHECK(ImagePairs::transformFor(rule, {200, 100}, {400, 300}).mapRect(QRectF(20, 10, 40, 20)) == QRectF(40, 30, 80, 60));
    // Three spots, clicked on both: moved by a tenth to the right and a little larger.
    double off = 0;
    const auto there = [](const QPointF &p) { return QPointF(1.05 * p.x() + 0.1, 0.95 * p.y() - 0.02); };
    QVector<QPointF> here{{0.1, 0.1}, {0.9, 0.2}, {0.4, 0.8}, {0.7, 0.6}}, spots;
    for (const QPointF &p : here) spots << there(p);
    rule.correction = ImagePairs::correctionFrom(here, spots, &off);
    CHECK(rule.correction.size() == 6 && off < 1e-9);
    const QPointF moved = ImagePairs::transformFor(rule, {200, 100}, {400, 300}).map(QPointF(100, 50));
    CHECK(QLineF(moved, QPointF((1.05 * 0.5 + 0.1) * 400, (0.95 * 0.5 - 0.02) * 300)).length() < 1e-6);
    CHECK(ImagePairs::correctionFrom({{0.1, 0.1}, {0.5, 0.5}, {0.9, 0.9}}, {{0.1, 0.1}, {0.5, 0.5}, {0.9, 0.9}}, &off).isEmpty() && ImagePairs::correctionFrom({{0, 0}, {1, 0}}, {{0, 0}, {1, 0}}, &off).isEmpty());
    int images = 0;
    { FrameAnnotations half; half.addShape(AnnoShape::makeRect(QRectF(20, 10, 40, 20), car)); project.setAnnotations(2, half); }
    CHECK(ImagePairs::saveOther(project, rule, folder.filePath("ir.json"), &images, &error) && images == 4);
    Project second;
    CHECK(second.loadProject(folder.filePath("ir.json")).ok && second.frameCount() == 4 && second.resolvedShapes(1).size() == 1 && std::as_const(second).annotationsAt(1).boxesComplete() && second.resolvedShapes(0).isEmpty());
    // Half labelled here is half labelled there.
    CHECK(second.resolvedShapes(2).size() == 1 && !std::as_const(second).annotationsAt(2).boxesComplete());
    // In every sequence the same names: each image gets the one of its own sequence, and none
    // where that cannot be told.
    {
        QTemporaryDir many;
        for (const char *place : {"visible/set00/V000", "visible/set00/V001", "visible/loose", "lwir/set00/V000", "lwir/set00/V001"}) {
            QDir().mkpath(many.filePath(place));
            QImage image(20, 10, QImage::Format_RGB32);
            image.fill(Qt::gray);
            CHECK(image.save(many.filePath(QString(place) + "/I00000.png")));
        }
        Project sequences;
        CHECK(sequences.openImageList(many.filePath("visible"), {"set00/V000/I00000.png", "set00/V001/I00000.png", "loose/I00000.png"}, &error));
        PairRule both;
        both.folder = many.filePath("lwir");
        const ImagePairs each(sequences, both);
        CHECK(each.of(0).path.endsWith("lwir/set00/V000/I00000.png") && each.of(1).path.endsWith("lwir/set00/V001/I00000.png"));
        CHECK(!each.of(2).isValid() && each.count() == 2 && each.unclear() == 1);
    }
    // By a table.
    { QFile table(folder.filePath("pairs.csv")); CHECK(table.open(QIODevice::WriteOnly)); table.write("rgb,ir\nx0.png,x3.jpg\nx1,x2\n"); }
    rule.from = PairRule::From::Table;
    rule.table = folder.filePath("pairs.csv");
    const ImagePairs table(project, rule);
    CHECK(table.count() == 2 && table.of(0).path.endsWith("x3.jpg") && table.of(1).path.endsWith("x2.jpg"));
}

static void testBetterAnswers()
{
    std::printf("-- better answers, in and out\n");
    QTemporaryDir folder;
    for (int i = 0; i < 10; ++i) {
        QImage image(64, 48, QImage::Format_RGB32);
        image.fill(QColor(20 * i, 90, 200));
        QDir().mkpath(folder.filePath("src"));
        CHECK(image.save(folder.filePath(QString("src/p%1.png").arg(i))));
    }
    Project project;
    QString error;
    CHECK(project.openFolder(folder.filePath("src"), &error));
    const auto file = [&](const QString &name, const QByteArray &text) { QFile f(folder.filePath(name)); CHECK(f.open(QIODevice::WriteOnly)); f.write(text); return f.fileName(); };
    int missing = 0;
    QVector<Comparison> read = ScreenExport::readComparisons(project, file("a.csv", "image,question,gemini,qwen\np0.png,\"What, exactly?\",\"A \"\"red\"\"\nthing\",Blue\nsomewhere/p1.png,Where?,Left,Right\nzz.png,Who?,a,b\np2.png,One?,only,\n"), &missing, &error);
    CHECK(read.size() == 2 && missing == 1 && read[0].prompt == "What, exactly?" && read[0].answers[0].text == "A \"red\"\nthing" && read[0].answers[0].from == "gemini" && read[1].image == "p1.png" && !read[0].isDecided());
    read = ScreenExport::readComparisons(project, file("b.jsonl", R"({"images": ["x/p3.png"], "prompt": [{"role": "user", "content": [{"type": "image"}, {"type": "text", "text": "Colour?"}]}], "chosen": [{"role": "assistant", "content": [{"type": "text", "text": "Teal"}]}], "rejected": [{"role": "assistant", "content": "Red"}]})" "\n"), &missing, &error);
    CHECK(read.size() == 1 && read[0].prompt == "Colour?" && read[0].best == 0 && read[0].answers[1].text == "Red" && missing == 0);
    read = ScreenExport::readComparisons(project, file("c.json", R"([{"image": "p4.png", "prompt": "Q", "answers": ["a", {"text": "b", "from": "m"}, "c"]}])"), &missing, &error);
    CHECK(read.size() == 1 && read[0].answers.size() == 3 && read[0].answers[1].from == "m");
    CHECK(ScreenExport::readComparisons(project, file("d.csv", "a,b\n1,2\n"), &missing, &error).isEmpty() && !error.isEmpty());

    ScreenBook &book = project.screens();
    for (int i = 0; i < 10; ++i) {
        Comparison one;
        one.id = QString::number(i);
        one.image = QString("p%1.png").arg(i);
        one.prompt = "What is it?";
        one.answers = {{QString("good %1").arg(i), "m1"}, {"bad", "m2"}, {"worse", "m3"}};
        one.best = 0;
        book.comparisons.append(one);
    }
    book.comparisons[7].best = -1; book.comparisons[7].equal = true;
    book.comparisons[8].best = -1; book.comparisons[8].allBad = true;
    book.comparisons[9].best = -1;
    ScreenExport::TrlOptions options;
    options.folder = folder.filePath("trl");
    options.validation = 0.2;
    const IoReport report = ScreenExport::saveForTrl(project, options);
    CHECK(report.ok && report.shapes == 14 && report.frames == 7 && report.notes.size() == 3);
    int lines = 0, held = 0;
    QSet<QString> trained, checked;
    for (const char *name : {"train.jsonl", "validation.jsonl"}) {
        QFile f(options.folder + '/' + name);
        CHECK(f.open(QIODevice::ReadOnly));
        for (const QByteArray &line : f.readAll().split('\n')) {
            if (line.isEmpty()) continue;
            const QJsonObject row = QJsonDocument::fromJson(line).object();
            const QString image = row["images"].toArray().at(0).toString();
            CHECK(QFile::exists(options.folder + '/' + image) && row["prompt"].toArray().at(0)["content"].toArray().size() == 2 && row["chosen"].toArray().at(0)["content"].toArray().at(0)["text"].toString().startsWith("good"));
            (name[0] == 't' ? trained : checked).insert(image);
            ++(name[0] == 't' ? lines : held);
        }
    }
    CHECK(lines + held == 14 && held == 2 && !trained.intersects(checked));
    Screen screen = Screen::ready()[0];
    book.setScreen(screen);
    CHECK(!ScreenExport::saveAnswers(project, screen, folder.filePath("none.csv")).ok);
    book.answers[screen.id]["p2.png"] = {{"usable", "no"}, {"problem", QStringList{"blurred", "too dark"}}, {"remarks", "=cmd, \"x\""}};
    book.answers[screen.id]["p1.png"] = {{"usable", "yes"}};
    CHECK(ScreenExport::saveAnswers(project, screen, folder.filePath("a1.csv")).ok && ScreenExport::saveAnswers(project, screen, folder.filePath("a1.jsonl")).frames == 2);
    { QFile f(folder.filePath("a1.csv")); CHECK(f.open(QIODevice::ReadOnly)); const QByteArray all = f.readAll(); CHECK(all.startsWith("image,usable,problem,quality,remarks\np1.png,yes,,,\np2.png,no,blurred; too dark,,\"'=cmd, \"\"x\"\"\"\n")); }
}
