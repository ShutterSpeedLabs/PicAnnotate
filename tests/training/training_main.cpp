// Parts of images, every so-manieth frame, chats about clips and images, timed
// events, comparing a trained model with the labels, and running a training script.
#include "testpaths.h"

#include "ai/trainrun.h"
#include "core/annotationcontroller.h"
#include "core/project.h"
#include "io/datasetcheck.h"
#include "io/imageparts.h"
#include "io/modelanswers.h"
#include "io/vlmdataset.h"
#include "io/vlmformat.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QUndoStack>

#include <opencv2/videoio.hpp>

#include <cstdio>
#include <random>

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)

static QList<QJsonObject> rows(const QString &path)
{
    QFile file(path);
    QList<QJsonObject> list;
    if (!file.open(QIODevice::ReadOnly))
        return list;
    while (!file.atEnd()) {
        const QByteArray line = file.readLine().trimmed();
        if (!line.isEmpty())
            list << QJsonDocument::fromJson(line).object();
    }
    return list;
}

static AnnoShape box(double x, double y, double w, double h, int label) { return AnnoShape::makeRect(QRectF(x, y, w, h), label); }

static bool crowd(const AnnoShape &shape) { return shape.attributes().value(ShapeAttribute::kCrowd).toInt() == 1; }

// A street of `n` images of 1280 x 720 with cars that are large and people that are small.
static void street(Project *p, const QString &dir, int n, int *car, int *person)
{
    QDir().mkpath(dir);
    QImage image(1280, 720, QImage::Format_RGB32);
    for (int i = 0; i < n; ++i) {
        image.fill(QColor(60 + i, 90, 110));
        image.save(dir + QStringLiteral("/s%1.png").arg(i, 3, 10, QChar('0')));
    }
    QString error;
    CHECK(p->openFolder(dir, &error));
    *car = p->labelSchema().addClass("car", Qt::red);
    *person = p->labelSchema().addClass("person", Qt::green);
    std::mt19937 rng(11);
    for (int i = 0; i < n; ++i) {
        FrameAnnotations a;
        a.addShape(box(300 + int(rng() % 200), 300, 260, 160, *car));
        for (int k = 0; k < 3; ++k)
            a.addShape(box(20 + int(rng() % 1200), 100 + int(rng() % 550), 30, 60, *person));
        a.setImageSize(QSize(1280, 720));
        a.setBoxesComplete(i % 5 != 4);
        p->setAnnotations(i, a);
    }
}

static void testParts(const QString &root)
{
    std::printf("-- parts of images where objects are too small\n");
    Vlm::Frame frame;
    frame.imageSize = QSize(1000, 1000);
    frame.boxesComplete = true;
    frame.shapes = {box(100, 100, 300, 300, 1), box(800, 800, 6, 6, 2)};
    // 448 px: a token is 14 px, so 31 px of this image. In a half it is 16 px or so.
    CHECK(ImageParts::cutFor(frame, VlmModel::PaliGemma, 448, 1).areas.isEmpty());
    frame.shapes[1] = box(800, 800, 30, 30, 2);
    const ImageParts::Cut cut = ImageParts::cutFor(frame, VlmModel::PaliGemma, 448, 3);
    CHECK(cut.seen == QSet<int>{1} && cut.areas.size() == 1);
    CHECK(QRectF(cut.areas.value(0)).contains(QRectF(800, 800, 30, 30)) && cut.areas.value(0).width() < 700);
    frame.shapes = {box(100, 100, 300, 300, 1)};
    CHECK(ImageParts::cutFor(frame, VlmModel::PaliGemma, 448, 3).areas.isEmpty());   // nothing small: no parts

    // What a part holds: whole, mostly inside, hardly inside, outside.
    frame.shapes = {box(500, 500, 40, 40, 1), box(480, 700, 100, 50, 1), box(420, 560, 100, 50, 2), box(10, 10, 50, 50, 2)};
    ShapeText phrase;
    phrase.text = "the car on the right";
    frame.shapes[0].setText(phrase);
    const Vlm::Frame part = ImageParts::inside(frame, QRect(500, 500, 500, 500));
    CHECK(part.imageSize == QSize(500, 500) && part.boxesComplete && part.shapes.size() == 3);
    CHECK(part.shapes.value(0).rect() == QRectF(0, 0, 40, 40) && part.shapes.value(0).text().isEmpty());
    CHECK(part.shapes.value(1).rect() == QRectF(0, 200, 80, 50) && !crowd(part.shapes.value(1)));
    CHECK(part.shapes.value(2).rect() == QRectF(0, 60, 20, 50) && crowd(part.shapes.value(2)));
    // Outlines are cut along the edge.
    frame.shapes = {AnnoShape::makePolygon({{450, 500}, {650, 500}, {650, 600}, {450, 600}}, 1)};
    const Vlm::Frame outline = ImageParts::inside(frame, QRect(500, 400, 300, 300));
    CHECK(outline.shapes.size() == 1 && outline.shapes[0].type() == ShapeType::Polygon && !crowd(outline.shapes[0]));
    CHECK(outline.shapes.value(0).boundingRect() == QRectF(0, 100, 150, 100));
    // Half a word is no word.
    ShapeText words;
    words.kind = ShapeText::Kind::Words;
    words.text = "EXIT";
    frame.shapes = {box(480, 520, 100, 30, 1), box(700, 700, 60, 20, 1)};
    frame.shapes[0].setText(words);
    frame.shapes[1].setText(words);
    for (const AnnoShape &shape : ImageParts::inside(frame, QRect(500, 500, 400, 400)).shapes)
        CHECK(shape.text().isEmpty());
    CHECK(!ImageParts::inside(frame, QRect(450, 450, 500, 500)).shapes.value(0).text().isEmpty());

    // For many images, sizes and models: every object is where it was, and seen ones are large enough.
    std::mt19937 rng(5);
    int parts = 0, unlisted = 0;
    for (int round = 0; round < 300; ++round) {
        Vlm::Frame f;
        f.imageSize = QSize(200 + int(rng() % 1800), 200 + int(rng() % 1200));
        f.boxesComplete = true;
        for (int k = int(rng() % 12); k >= 0; --k) {
            const double w = 4 + rng() % 60, h = 4 + rng() % 60;
            f.shapes << box(rng() % quint32(std::max(1.0, f.imageSize.width() - w)), rng() % quint32(std::max(1.0, f.imageSize.height() - h)), w, h, 1);
        }
        const VlmModel model = VlmModels::all().at(int(rng() % quint32(VlmModels::all().size())));
        const QVector<int> sizes = VlmModels::imageSizes(model);
        const int size = sizes.at(int(rng() % quint32(sizes.size())));
        const ImageParts::Cut c = ImageParts::cutFor(f, model, size, 3);
        CHECK(c.areas.size() <= 9);
        QSet<int> found;
        for (const QRect &area : c.areas) {
            ++parts;
            CHECK(QRect(QPoint(0, 0), f.imageSize).contains(area));
            const Vlm::Frame in = ImageParts::inside(f, area);
            // One that is half outside leaves its class out of the part's lists.
            const bool listed = std::none_of(in.shapes.begin(), in.shapes.end(), crowd);
            unlisted += listed ? 0 : 1;
            for (const AnnoShape &shape : in.shapes) {
                CHECK(QRectF(QPointF(0, 0), QSizeF(area.size())).adjusted(-0.01, -0.01, 0.01, 0.01).contains(shape.rect()));
                for (int i = 0; i < f.shapes.size(); ++i) {
                    if (!crowd(shape) && shape.rect().translated(area.topLeft()) == f.shapes.at(i).rect()) {
                        const auto b = Vlm::normalisedBox(shape, in.imageSize);
                        const QSizeF tokens = VlmModels::tokensAcross(model, *b, in.imageSize, size);
                        if (listed && std::min(tokens.width(), tokens.height()) >= ImageParts::kLeastTokens - 1e-9)
                            found.insert(i);
                    }
                }
            }
        }
        CHECK(found.contains(c.seen));
    }
    std::printf("   300 made-up images gave %d parts, %d of them with an object that is half outside\n", parts, unlisted);
    CHECK(unlisted * 20 < parts);

    // The edges go between the people of a row, not through one of them.
    Vlm::Frame row;
    row.imageSize = QSize(2000, 1000);
    row.boxesComplete = true;
    for (int x = 20; x < 1960; x += 70)
        row.shapes << box(x, 600, 44, 80, 1);
    const ImageParts::Cut between = ImageParts::cutFor(row, VlmModel::Qwen, 1024, 2);
    CHECK(between.areas.size() >= 2 && between.seen.size() == row.shapes.size());
    for (const QRect &area : between.areas) {
        for (const AnnoShape &shape : ImageParts::inside(row, area).shapes)
            CHECK(!crowd(shape) && shape.rect().width() == 44 && shape.rect().height() == 80);
    }
    CHECK(ImageParts::cutFor(row, VlmModel::Qwen, 1024, 2).areas == between.areas);   // the same every time

    // Photos from the air hold hundreds of objects, and there are thousands of photos.
    Vlm::Frame many;
    many.imageSize = QSize(4000, 3000);
    many.boxesComplete = true;
    for (int i = 0; i < 800; ++i)
        many.shapes << box(rng() % 3950, rng() % 2950, 30 + rng() % 20, 30 + rng() % 20, 1 + int(rng() % 4));
    QElapsedTimer timer;
    timer.start();
    const ImageParts::Cut crowded = ImageParts::cutFor(many, VlmModel::Qwen, 4096, 3);
    std::printf("   800 objects in one image: %lld ms, %d of them large enough in %d parts\n", (long long)timer.elapsed(),
                int(crowded.seen.size()), int(crowded.areas.size()));
    CHECK(timer.elapsed() < 2000);

    // In an export, and in the check.
    Project p;
    int car, person;
    street(&p, root + "/street", 20, &car, &person);
    ExportOptions options;
    options.valSplit = 0.2;
    options.outputDir = root + "/parts_out";
    options.vlm.parts = 3;
    options.vlm.imageSize = 448;
    options.vlm.records.fromBoxes.perImage = 0;
    const IoReport report = VlmFormat(VlmModel::PaliGemma).exportDataset(p, options);
    CHECK(report.ok);
    std::printf("   %s\n", qPrintable(report.summary));
    int partRows = 0, wrongPart = 0, badPlace = 0, people = 0;
    QHash<QString, QString> splitOf;
    for (const char *split : {"train", "val"}) {
        for (const QJsonObject &row : rows(options.outputDir + "/" + split + ".jsonl")) {
            const QJsonObject about = row["about"].toObject();
            const QString name = about["name"].toString();
            if (splitOf.value(name, split) != QLatin1String(split))
                ++wrongPart;
            splitOf.insert(name, split);
            const QImage image(options.outputDir + "/" + row["image"].toString());
            const QJsonArray area = about["area"].toArray();
            CHECK(image.size() == QSize(area[2].toInt(), area[3].toInt()));
            if (!row["image"].toString().contains("_part"))
                continue;
            ++partRows;
            if (row["prefix"].toString() != "detect person")
                continue;
            // Back into the whole image, each box must be one of the labels.
            const QVector<AnnoShape> shapes = p.resolvedShapes(about["frame"].toInt() - 1);
            const QRegularExpression loc("<loc(\\d{4})><loc(\\d{4})><loc(\\d{4})><loc(\\d{4})> person");
            auto it = loc.globalMatch(row["suffix"].toString());
            while (it.hasNext()) {
                const auto m = it.next();
                const auto at = [&](int k, int side, int from) { return from + m.captured(k).toInt() / 1023.0 * side; };
                const QRectF back(QPointF(at(2, area[2].toInt(), area[0].toInt()), at(1, area[3].toInt(), area[1].toInt())),
                                  QPointF(at(4, area[2].toInt(), area[0].toInt()), at(3, area[3].toInt(), area[1].toInt())));
                bool hit = false;
                for (const AnnoShape &shape : shapes) {
                    const QRectF want = shape.rect(), both = want.intersected(back);
                    hit = hit || (shape.labelId() == person && both.width() * both.height() > 0.45 * want.width() * want.height());
                }
                ++people;
                badPlace += hit ? 0 : 1;
            }
        }
    }
    CHECK(partRows > 20 && wrongPart == 0 && people > 20 && badPlace == 0);
    CHECK(report.notes.join(' ').contains("part(s) of images"));
    CHECK(QFile::exists(options.outputDir + "/picannotate_export.json"));
    DatasetCheck::Options check;
    check.model = VlmModel::PaliGemma;
    check.imageSize = 448;
    check.exporting.valSplit = 0.2;
    const DatasetCheck::Result plain = DatasetCheck::run(p, check);
    check.exporting.vlm.parts = 3;
    const DatasetCheck::Result cutUp = DatasetCheck::run(p, check);
    CHECK(plain.ok && cutUp.ok && plain.parts == 0 && cutUp.parts > 5 && plain.images == cutUp.images);
    CHECK(plain.find("small_objects") && plain.find("small_objects")->title.contains("7"));
    const DatasetCheck::Finding *rest = cutUp.find("small_objects");
    std::printf("   check: %s / with parts: %s\n", qPrintable(plain.find("small_objects")->title), rest ? qPrintable(rest->title) : "none too small");
    for (const DatasetCheck::Finding &finding : cutUp.findings) {
        for (int frame : finding.frames)
            CHECK(frame >= 0 && frame < 20);
    }

    // Every so-manieth.
    ExportOptions few;
    few.everyNth = 4;
    few.outputDir = root + "/few";
    few.vlm.records.fromBoxes.perImage = 0;
    CHECK(VlmFormat(VlmModel::Qwen).exportDataset(p, few).ok);
    QSet<int> used;
    for (const QJsonObject &row : rows(few.outputDir + "/train.jsonl"))
        used.insert(row["about"]["frame"].toInt() - 1);
    // Image 5, 9 ... of which some are not complete and say nothing.
    for (int f : std::as_const(used))
        CHECK(f % 4 == 0);
    CHECK(used.size() >= 3 && used.size() <= 5);
    // The check does not take the images between for unlabelled ones.
    DatasetCheck::Options fewer;
    fewer.exporting = few;
    const DatasetCheck::Result sparse = DatasetCheck::run(p, fewer);
    CHECK(sparse.ok && sparse.find("passed_over") && sparse.find("passed_over")->title.startsWith("15 "));
    CHECK(!sparse.find("untouched_images") && !plain.find("passed_over"));
}

static QString makeVideo(const QString &root, int frames, double fps)
{
    const QString path = root + "/clip.avi";
    cv::VideoWriter out(path.toStdString(), cv::VideoWriter::fourcc('M', 'J', 'P', 'G'), fps, cv::Size(160, 120));
    for (int i = 0; i < frames; ++i)
        out.write(cv::Mat(120, 160, CV_8UC3, cv::Scalar(i % 256, 80, 160)));
    out.release();
    return path;
}

static void testTalks(const QString &root)
{
    std::printf("-- chats about clips and images, and timed events\n");
    double rate = 0;
    Vlm::TalkOptions sampling;
    CHECK(Vlm::framesOfClip(0, 100, 10, sampling, &rate) == QList<int>({0, 5, 10, 15, 20, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95, 100}) && rate == 2.0);
    sampling.mostFrames = 5;
    CHECK(Vlm::framesOfClip(0, 100, 10, sampling, &rate) == QList<int>({0, 25, 50, 75, 100}) && qFuzzyCompare(rate, 0.4));
    CHECK(Vlm::framesOfClip(7, 7, 10, sampling, &rate) == QList<int>{7});

    Project p;
    QString error;
    CHECK(p.openVideo(makeVideo(root, 400, 10), &error));
    CHECK(p.frameCount() == 400 && qAbs(p.clipRate() - 10.0) < 0.01);
    AnnotationController control(&p);
    MediaTexts media;
    Conversation clip = Conversation::aboutClip(20, 80);
    clip.turns = {{"What happens?", "A man walks."}, {"Where to?", "To the left."}, {"", "unfinished"}, {"Later", "never read"}};
    Conversation pair = Conversation::aboutImages({5, 300});
    pair.turns = {{"What changed?", "The colour."}};
    Conversation lone = Conversation::aboutImages({9});
    lone.turns = {{"What is it?", "A square."}, {"Which colour?", "Grey."}};
    Conversation draft = Conversation::aboutClip(0, 50);
    draft.turns = {{"Is it a draft?", "Yes."}};
    draft.origin = TextOrigin::fromModel("seer");
    media.conversations = {clip, pair, lone, draft};
    const auto event = [](int a, int b, const char *text) { return TimedEvent::between(a, b, QString::fromUtf8(text)); };
    media.events = {event(30, 50, "a man crosses"), event(120, 140, "a car turns"), event(150, 160, "a man crosses"), event(155, 170, "it rains"),
                    event(300, 320, "a dog barks"), event(0, 399, "the camera runs")};
    media.events[4].language = "hi";
    media.events[4].text = QStringLiteral("कुत्ता भौंकता है");
    control.setMediaTexts(media, "all");
    CHECK(p.mediaTexts() == media && control.undoStack()->count() == 1);
    control.setMediaTexts(media, "the same");
    CHECK(control.undoStack()->count() == 1);
    control.undoStack()->undo();
    CHECK(p.mediaTexts().isEmpty());
    control.undoStack()->redo();
    CHECK(p.save(root + "/media.json", &error));
    Project again;
    CHECK(again.load(root + "/media.json", &error) && again.mediaTexts() == media);

    ExportOptions options;
    options.vlm.talks.longestSeconds = 40;
    options.outputDir = root + "/talks_qwen";
    IoReport report = VlmFormat(VlmModel::Qwen).exportDataset(p, options);
    CHECK(report.ok);
    std::printf("   %s\n", qPrintable(report.summary));
    for (const QString &line : report.warnings)
        std::printf("   note: %s\n", qPrintable(line));
    CHECK(report.warnings.join(' ').contains("accepted") && report.warnings.join(' ').contains("longer than the clips")
          && report.warnings.join(' ').contains("not marked as complete"));
    QMap<QString, QList<QJsonObject>> byTask;
    for (const QJsonObject &row : rows(options.outputDir + "/train.jsonl"))
        byTask[row["task"].toString()] << row;
    CHECK(byTask["clip"].size() == 1 && byTask["images"].size() == 1 && byTask["chat"].size() == 1 && !byTask.contains("event_list"));
    const QJsonArray said = byTask["clip"].value(0)["messages"].toArray();
    CHECK(said.size() == 4);                                   // two whole questions; what comes after the unfinished one is not used
    const QJsonObject video = said[0]["content"][0].toObject();
    CHECK(video["type"].toString() == "video" && video["frames"].toArray().size() == 13 && video["rate"].toDouble() == 2.0);
    for (const QJsonValue &name : video["frames"].toArray())
        CHECK(QFile::exists(options.outputDir + "/" + name.toString()));
    CHECK(said[2]["content"].toArray().size() == 1);             // the clip is only shown once
    CHECK(byTask["images"].value(0)["messages"][0]["content"].toArray().size() == 3);
    CHECK(byTask["chat"].value(0)["messages"].toArray().size() == 4);

    // The times in the answers are those of the events, seen from the clip's start.
    int asked = 0, wrong = 0;
    const QRegularExpression spans("([\\d.]+) (?:-|से) ([\\d.]+)");
    for (const QJsonObject &row : std::as_const(byTask["event_when"])) {
        const QString question = row["messages"][0]["content"][1]["text"].toString(), answer = row["messages"][1]["content"][0]["text"].toString();
        const QJsonArray frames = row["messages"][0]["content"][0]["frames"].toArray();
        const int from = frames[0].toString().section('_', -1).section('.', 0, 0).toInt();
        const int to = from + int((frames.size() - 1) * 10 / row["messages"][0]["content"][0]["rate"].toDouble());
        auto it = spans.globalMatch(answer);
        int n = 0;
        while (it.hasNext()) {
            const auto m = it.next();
            const int a = from + qRound(m.captured(1).toDouble() * 10), b = from + qRound(m.captured(2).toDouble() * 10);
            bool hit = false;
            for (const TimedEvent &e : media.events)
                hit = hit || (question.contains(e.text) && qAbs(e.from - a) <= 1 && qAbs(e.to - b) <= 1);
            wrong += hit ? 0 : 1;
            ++n;
        }
        int whole = 0;
        for (const TimedEvent &e : media.events)
            whole += question.contains(e.text) && e.from >= from && e.to <= to ? 1 : 0;
        CHECK(n >= 1 && n >= whole - 1);
        ++asked;
    }
    CHECK(asked == 5 && wrong == 0);
    CHECK(byTask["event_what"].size() == 0);                    // "the camera runs" is always there as well
    CHECK(!rows(options.outputDir + "/messages_train.jsonl").isEmpty());
    for (const QJsonObject &row : rows(options.outputDir + "/messages_train.jsonl")) {
        const QString first = row["messages"][0]["content"].toString();
        CHECK(first.count("<video>") == row["videos"].toArray().size() && first.count("<image>") == row["images"].toArray().size());
    }

    // Complete: lists, and things that do not happen.
    media.events.removeLast();
    media.eventsComplete = true;
    media.events << event(200, 210, "a bird lands") << event(230, 240, "a light goes on") << event(370, 380, "a door shuts");
    p.setMediaTexts(media);
    for (VlmModel model : {VlmModel::Gemma4, VlmModel::InternVl, VlmModel::Qwen}) {
        options.outputDir = root + "/talks_" + VlmModels::id(model);
        options.replacePreviousExport = true;
        CHECK(VlmFormat(model).exportDataset(p, options).ok);
        int lists = 0, never = 0, what = 0, listed = 0;
        for (const QJsonObject &row : rows(options.outputDir + "/train.jsonl")) {
            const QString task = row["task"].toString(), answer = row["messages"][1]["content"][0]["text"].toString();
            never += answer.contains("does not happen") ? 1 : 0;
            what += task == "event_what" ? 1 : 0;
            if (task != "event_list")
                continue;
            ++lists;
            const QJsonDocument list = QJsonDocument::fromJson(answer.mid(7, answer.size() - 10).toUtf8());
            CHECK(list.isArray());
            for (const QJsonValue &one : list.array()) {
                ++listed;
                CHECK(QRegularExpression("^\\d\\d:\\d\\d\\.\\d\\d$").match(one["start"].toString()).hasMatch() && one["end"].toString() > one["start"].toString()
                      && !one["description"].toString().isEmpty());
            }
        }
        CHECK(lists >= 3 && listed >= lists && never >= 1 && what >= 4);
        if (model == VlmModel::InternVl) {
            const QList<QJsonObject> all = rows(options.outputDir + "/train.jsonl");
            const auto one = std::find_if(all.begin(), all.end(), [](const QJsonObject &row) { return row["task"].toString() == "event_when"; });
            CHECK(one != all.end() && (*one)["messages"][0]["content"][1]["text"].toString().startsWith("The video is "));
        }
    }
    // The same samples every time.
    VlmDataset first, second;
    CHECK(buildVlmDataset(p, options, VlmModel::Qwen, &first, &error) && buildVlmDataset(p, options, VlmModel::Qwen, &second, &error));
    CHECK(first.talks.size() == second.talks.size() && first.talks.value(3).turns == second.talks.value(3).turns);
    // Held-out ones stay held out as a whole, about as many as asked for.
    MediaTexts many;
    for (int i = 0; i < 390; i += 2) {
        Conversation c = Conversation::aboutImages({i});
        c.turns = {{"q", "a"}};
        many.conversations << c;
    }
    p.setMediaTexts(many);
    options.valSplit = 0.2;
    CHECK(buildVlmDataset(p, options, VlmModel::Qwen, &first, &error));
    int val = 0;
    for (const Vlm::Talk &talk : std::as_const(first.talks))
        val += talk.part == DatasetPart::Val ? 1 : 0;
    std::printf("   %d of %d chats held out\n", val, int(first.talks.size()));
    CHECK(first.talks.size() >= 195 && val >= 20 && val <= 60);
    // Clips that show the same frames are in one part: four pairs, far from each other. Where one
    // follows the other all the time, a stretch is held out, which touches the rest at its ends.
    options.vlm.talks.longestSeconds = 4.0;
    for (const bool dense : {false, true}) {
        MediaTexts close;
        for (int i = 0; i < (dense ? 30 : 8); ++i) {
            const int from = dense ? 3 + i * 12 : 3 + i / 2 * 100 + i % 2 * 6;
            close.events << TimedEvent::between(from, from + 4, QString("event %1").arg(i));
            close.events.last().id = QString("e%1").arg(i);      // or the parts were others each time
        }
        p.setMediaTexts(close);
        for (quint32 seed : {1u, 2u, 3u}) {
            Vlm::TalkReport told;
            const QVector<Vlm::Talk> talks = Vlm::talksOf(p, options.vlm.talks, VlmModel::Qwen, {}, 0.3, 0.0, seed, &told);
            int leaks = 0, training = 0;
            for (const Vlm::Talk &a : talks) {
                training += a.part == DatasetPart::Train ? 1 : 0;
                for (const Vlm::Talk &b : talks)
                    leaks += a.part == DatasetPart::Val && b.part == DatasetPart::Train && a.frames.first() <= b.frames.last() && b.frames.first() <= a.frames.last() ? 1 : 0;
            }
            CHECK(!talks.isEmpty() && training > 0 && training < talks.size());
            CHECK(dense ? told.sharedClips > 0 && told.sharedClips <= 15 : told.sharedClips == 0 && leaks == 0);
        }
    }
    options.vlm.talks.longestSeconds = 40.0;
    p.setMediaTexts(many);
    // Models that take one image say so.
    VlmDataset none;
    CHECK(!buildVlmDataset(p, options, VlmModel::PaliGemma, &none, &error) && error.contains("one image and one question"));

    // A folder with the frames of a video: only once its rate is known; images that go away.
    Project folder;
    int car, person;
    street(&folder, root + "/frames", 20, &car, &person);
    media = MediaTexts();
    clip = Conversation::aboutClip(2, 10);
    clip.turns = {{"q", "a"}};
    pair = Conversation::aboutImages({1, 19});
    pair.turns = {{"q", "a"}};
    media.conversations = {clip, pair};
    folder.setMediaTexts(media);
    Vlm::TalkReport why;
    CHECK(Vlm::talksOf(folder, Vlm::TalkOptions(), VlmModel::Qwen, {}, 0, 0, 0, &why).size() == 1 && why.noRate == 1);
    media.imagesPerSecond = 4;
    folder.setMediaTexts(media);
    const QVector<Vlm::Talk> talks = Vlm::talksOf(folder, Vlm::TalkOptions(), VlmModel::Qwen, {}, 0, 0, 0, &why);
    CHECK(talks.size() == 2 && talks[0].frames == QList<int>({2, 4, 6, 8, 10}) && talks[0].seconds(4) == 2.0);
    CHECK(folder.save(root + "/folder.json", &error));
    CHECK(QFile::remove(root + "/frames/s000.png") && QFile::remove(root + "/frames/s019.png"));
    Project fewer;
    CHECK(fewer.load(root + "/folder.json", &error));
    CHECK(fewer.mediaTexts().conversations.size() == 1 && fewer.mediaTexts().conversations[0].from == 1 && fewer.mediaTexts().missing.size() == 1);
    CHECK(fewer.save(root + "/folder2.json", &error));
    CHECK(folder.load(root + "/folder2.json", &error) && folder.mediaTexts().missing.size() == 1);
}

static void testCompare(const QString &root)
{
    std::printf("-- a trained model's answers against the labels\n");
    Project p;
    int car, person;
    street(&p, root + "/compare", 6, &car, &person);
    ClassWords words;
    words.name = "pedestrian";
    p.labelSchema().setClassWords(person, words);
    QString error;
    // Labels as answers: everything must be right. Then with known mistakes.
    const auto write = [&](const QString &path, const std::function<QJsonArray(int)> &boxesOf, bool parts = false) {
        QFile file(path);
        CHECK(file.open(QIODevice::WriteOnly));
        for (int f = 0; f < p.frameCount(); ++f) {
            QJsonObject about{{"format", "qwen"}, {"frame", f + 1}, {"name", p.frameLabel(f)}, {"area", QJsonArray{0, 0, 1280, 720}},
                              {"classes", QJsonArray{"car", "pedestrian"}}};
            file.write(QJsonDocument(QJsonObject{{"task", "detect_all"}, {"about", about}, {"right", true}, {"want", ""}, {"got", ""}, {"boxes", boxesOf(f)}})
                           .toJson(QJsonDocument::Compact) + "\n");
            if (!parts)
                continue;
            // The same objects once more, from a part that cuts some of them.
            const QRectF area(400, 200, 640, 400);
            QJsonArray in;
            for (const AnnoShape &s : p.resolvedShapes(f)) {
                const QRectF r = s.rect().intersected(area);
                if (r.width() > 2 && r.height() > 2)
                    in << QJsonObject{{"label", s.labelId() == car ? "car" : "pedestrian"},
                                      {"box", QJsonArray{(r.top() - 200) / 400, (r.left() - 400) / 640, (r.bottom() - 200) / 400, (r.right() - 400) / 640}}};
            }
            about["area"] = QJsonArray{400, 200, 640, 400};
            file.write(QJsonDocument(QJsonObject{{"task", "detect_all"}, {"about", about}, {"right", true}, {"boxes", in}}).toJson(QJsonDocument::Compact) + "\n");
        }
        file.write(R"({"task":"caption","about":{"format":"qwen","frame":2,"name":")" + p.frameLabel(1).toUtf8() + R"("},"prompt":"Describe","want":"A road","got":"A street","right":false})" "\n");
        file.write(R"({"task":"question","about":{"format":"qwen","frame":3,"name":")" + p.frameLabel(2).toUtf8() + R"("},"prompt":"Day?","want":"Yes","got":"Yes","right":true})" "\n");
        file.write(R"({"task":"question","about":{"format":"qwen","frame":3,"name":"elsewhere.png"},"prompt":"Day?","want":"Yes","got":"Yes","right":true})" "\n");
    };
    const auto asAnswer = [&](const AnnoShape &s) {
        const QRectF r = s.rect();
        return QJsonObject{{"label", s.labelId() == car ? "car" : "Pedestrian"},
                           {"box", QJsonArray{r.top() / 720, r.left() / 1280, r.bottom() / 720, r.right() / 1280}}};
    };
    const auto labels = [&](int f) { QJsonArray a; for (const AnnoShape &s : p.resolvedShapes(f)) a << asAnswer(s); return a; };
    write(root + "/right.jsonl", labels);
    ModelAnswers::Result r = ModelAnswers::compare(p, root + "/right.jsonl");
    CHECK(r.ok && r.format == "qwen" && r.images.size() == 6 && r.classes.size() == 2 && r.otherImages == 1);
    CHECK(r.classes[1].name == "pedestrian" && r.classes[1].labelled == 18 && r.classes[1].right == 18 && r.classes[1].precision() == 1.0);
    for (const ModelAnswers::Image &image : r.images)
        CHECK(image.differences() == 0 && image.right.size() == 4);
    CHECK(r.texts.size() == 2 && r.textsRight == 1 && !r.texts[0].right && r.texts[0].frame == 1);
    write(root + "/parts.jsonl", labels, true);
    r = ModelAnswers::compare(p, root + "/parts.jsonl");
    for (const ModelAnswers::Image &image : r.images)
        CHECK(image.differences() == 0);

    write(root + "/wrong.jsonl", [&](int f) {
        QJsonArray a = labels(f);
        if (f == 1)
            a.removeAt(0);                                        // the car is missed
        if (f == 2) {                                              // the car is called something else, and there is one too many
            QJsonObject o = a[0].toObject();
            o["label"] = "tram";
            a[0] = o;
            a << QJsonObject{{"label", "car"}, {"box", QJsonArray{0.8, 0.8, 0.9, 0.95}}};
        }
        return a;
    });
    r = ModelAnswers::compare(p, root + "/wrong.jsonl");
    CHECK(r.ok && r.images[0].frame == 2 && r.images[0].differences() == 2 && r.images[0].otherClass.size() == 1 && r.images[0].extra.size() == 1);
    CHECK(r.images[1].frame == 1 && r.images[1].missed == QVector<int>{0} && r.images[2].differences() == 0);
    CHECK(r.classes[0].labelled == 6 && r.classes[0].found == 5 && r.classes[0].right == 4 && r.classes.last().name == "tram");
    CHECK(r.images[0].found.at(r.images[0].extra[0]).labelId == car);
    CHECK(QRectF(1024, 576, 192, 72).toRect() == r.images[0].found.at(r.images[0].extra[0]).box.toRect());
    CHECK(!ModelAnswers::compare(p, root + "/nowhere.jsonl").ok && !ModelAnswers::compare(p, root + "/street/s000.png").ok);
    // What is one of a crowd counts neither way.
    FrameAnnotations a = std::as_const(p).annotationsAt(2);
    AnnoShape many = box(1000, 560, 260, 120, car);
    many.setAttributes({{ShapeAttribute::kCrowd, 1}});
    a.addShape(many);
    p.setAnnotations(2, a);
    r = ModelAnswers::compare(p, root + "/wrong.jsonl");
    CHECK(r.classes[0].labelled == 6 && r.classes[0].found == 4);
}

static void testRun(const QString &root)
{
    std::printf("-- running a training script\n");
    CHECK(TrainRun::explain("torch.OutOfMemoryError: CUDA out of memory. Tried").contains("memory"));
    // What a full card says on Windows.
    CHECK(TrainRun::explain("RuntimeError: CUDA driver error: device not ready").contains("memory"));
    CHECK(TrainRun::explain("RuntimeError: !handles_.at(i) INTERNAL ASSERT FAILED at \"C:\\c10\\cuda\\CUDACachingAllocator.cpp\":582").contains("memory"));
    CHECK(TrainRun::explain("ModuleNotFoundError: No module named 'peft'").contains("\"peft\""));
    CHECK(TrainRun::explain("OSError: You are trying to access a gated repo.").contains("Hugging Face"));
    CHECK(TrainRun::explain("a\nb\nValueError: odd").contains("odd") && !TrainRun::explain("").isEmpty());
    const QString python = qEnvironmentVariable("PYTHON");
    if (python.isEmpty()) {
        std::printf("   running left out: PYTHON names no interpreter\n");
        return;
    }
    const QString folder = root + QStringLiteral("/run data");
    QDir().mkpath(folder);
    const auto put = [](const QString &path, const QByteArray &text) { QFile f(path); CHECK(f.open(QIODevice::WriteOnly)); f.write(text); };
    put(folder + "/train.jsonl", "{}\n");
    put(folder + "/train_qwen.py", R"(
import argparse, json, os, sys, time
p = argparse.ArgumentParser(); [p.add_argument(a) for a in ("--data", "--output", "--mode")]
p.add_argument("--progress", action="store_true"); p.add_argument("--resume", action="store_true"); a = p.parse_args()
say = lambda **k: print("@@" + json.dumps(k), flush=True)
print("Namaste \u0928\u092e\u0938\u094d\u0924\u0947", flush=True); say(event="begin", model="m", training=7, held_out=3, gpu="Card", gpu_gb=32)
if a.mode == "oom": print("CUDA out of memory", file=sys.stderr); sys.exit(1)
say(event="training", step=0, steps=400)
for i in range(1, 401):
    time.sleep(0.02)
    if i % 5 == 0: say(event="step", step=i, steps=400, loss=3.0 / i, lr=1e-4, gpu_gb=11.5, seconds=i * 0.02)
    if i == 60 and a.mode == "die": os._exit(3)
    if i == 60 and a.mode == "quick": break
    if os.path.exists(os.path.join(a.output, "STOP")):
        os.makedirs(os.path.join(a.output, "checkpoint-%d" % i), exist_ok=True); say(event="saved", step=i); say(event="stopped"); sys.exit(0)
for i in range(1, 4): say(event="scoring", done=i, total=3)
say(event="answers", path=os.path.join(a.output, "answers_val.jsonl"))
say(event="done", scores=[{"task": "detect_all", "samples": 2, "unread": 1, "precision": 0.5, "recall": 0.25, "overlap": 0.8}, {"task": "caption", "samples": 1, "unread": 0, "exact": 1.0}])
)");
    QString script;
    CHECK(TrainRun::modelIn(folder, &script) == VlmModel::Qwen && script.endsWith("train_qwen.py") && !TrainRun::modelIn(root, nullptr));
    TrainRun::Setup setup{python, script, folder + "/qwen-lora", {"--mode", "quick"}};
    const auto wait = [](TrainRun &run, const std::function<bool()> &until, int ms = 25000) {
        QElapsedTimer t;
        t.start();
        while (!until() && t.elapsed() < ms)
            QTest::qWait(50);
        return until();
    };
    QString error;
    {
        TrainRun run;
        CHECK(run.state() == TrainRun::State::Nothing && !run.attach(folder + "/qwen-lora"));
        CHECK(run.start(setup, &error) && run.isActive());
        CHECK(!run.start(setup, &error) && !error.isEmpty());
        CHECK(wait(run, [&] { return !run.isActive(); }) && run.state() == TrainRun::State::Done);
        const TrainRun::Progress &p = run.progress();
        CHECK(p.model == "m" && p.trainingSamples == 7 && p.gpu == "Card" && p.steps == 400 && p.loss.size() == 12 && p.gpuUsedGb == 11.5);
        CHECK(p.scores.size() == 2 && p.scores[0].text.contains("0.25") && p.scores[0].text.contains("1 could not") && p.answersPath.endsWith(".jsonl"));
        CHECK(qAbs(p.secondsPerStep - 0.02) < 1e-6 && run.log().contains(QStringLiteral("नमस्ते")) && !run.log().contains("@@"));
        // Another window finds what became of it.
        TrainRun later;
        CHECK(later.attach(folder + "/qwen-lora") && later.state() == TrainRun::State::Done && later.progress().scores.size() == 2);
    }
    {
        setup.arguments = {"--mode", "long"};
        auto run = std::make_unique<TrainRun>();
        CHECK(run->start(setup, &error) && wait(*run, [&] { return run->progress().loss.size() >= 3; }));
        run.reset();                                              // PicAnnotate is closed; the training goes on
        TrainRun found;
        CHECK(found.attach(folder + "/qwen-lora") && found.state() == TrainRun::State::Training);
        const int step = found.progress().step;
        CHECK(wait(found, [&] { return found.progress().step > step; }));
        TrainRun other;
        CHECK(!other.start(setup, &error) && error.contains("in this folder"));
        CHECK(!TrainRun::canContinue(folder + "/qwen-lora"));
        found.askToStop();
        CHECK(found.state() == TrainRun::State::Stopping);
        CHECK(wait(found, [&] { return !found.isActive(); }) && found.state() == TrainRun::State::Stopped && TrainRun::canContinue(folder + "/qwen-lora"));
    }
    {
        TrainRun run;
        setup.arguments = {"--mode", "oom"};
        CHECK(run.start(setup, &error) && wait(run, [&] { return !run.isActive(); }) && run.state() == TrainRun::State::Failed && run.error().contains("memory"));
        setup.arguments = {"--mode", "die"};
        CHECK(run.start(setup, &error) && wait(run, [&] { return !run.isActive(); }) && run.state() == TrainRun::State::Failed);
        setup.arguments = {"--mode", "long"};
        CHECK(run.start(setup, &error) && wait(run, [&] { return run.state() == TrainRun::State::Training; }));
        run.kill();
        CHECK(wait(run, [&] { return !run.isActive(); }) && run.state() == TrainRun::State::Stopped);
        setup.python = root + "/no-python";
        CHECK(!run.start(setup, &error) && error.contains("no-python"));
    }
    bool told = false;
    TrainRun::examine(python, qApp, [&](const QJsonObject &found) {
        told = true;
        CHECK(found.contains("python") && found.contains("missing"));
        std::printf("   that Python: %s\n", QJsonDocument(found).toJson(QJsonDocument::Compact).constData());
    });
    TrainRun dummy;
    CHECK(wait(dummy, [&] { return told; }, 90000));
    told = false;
    TrainRun::examine(root + "/no-python", qApp, [&](const QJsonObject &found) { told = true; CHECK(found.contains("error")); });
    CHECK(wait(dummy, [&] { return told; }));
}

#include "detectors.inc"

// Small datasets of every kind of sample for tests/scripts/try_training.py.
static void makeData(const QString &root)
{
    Project p;
    int car, person;
    street(&p, root + "/images", 16, &car, &person);
    MediaTexts media;
    media.imagesPerSecond = 2;
    media.eventsComplete = true;
    media.events = {TimedEvent::between(2, 4, "a car stops"), TimedEvent::between(8, 9, "a light goes on"), TimedEvent::between(12, 14, "a car stops")};
    Conversation clip = Conversation::aboutClip(1, 7);
    clip.turns = {{"What happens?", "A car stops."}, {"And then?", "It stands still."}};
    Conversation images = Conversation::aboutImages({0, 6, 12});
    images.turns = {{"What is on all of them?", "A red car."}};
    media.conversations = {clip, images};
    p.setMediaTexts(media);
    for (int f = 0; f < 16; ++f) {
        FrameAnnotations a = std::as_const(p).annotationsAt(f);
        ImageText caption;
        caption.text = "A street with a car";
        a.setTexts({caption});
        p.setAnnotations(f, a);
    }
    for (VlmModel model : VlmModels::all()) {
        ExportOptions options;
        options.outputDir = root + "/" + VlmModels::id(model);
        options.valSplit = 0.25;
        options.vlm.parts = 2;
        options.vlm.records.fromBoxes.perImage = 1;
        const IoReport report = VlmFormat(model).exportDataset(p, options);
        std::printf("%s: %s\n", qPrintable(VlmModels::id(model)), qPrintable(report.ok ? report.summary : report.error));
        CHECK(report.ok);
    }
}

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("PicAnnotateTest");
    QCoreApplication::setApplicationName("training");
    QStandardPaths::setTestModeEnabled(true);   // models that are taken in go elsewhere
    QSettings().clear();
    QTemporaryDir dir;
    const QStringList wanted = app.arguments().mid(1);
    if (wanted.value(0) == QLatin1String("data")) {
        makeData(wanted.value(1));
        return g_failures ? 1 : 0;
    }
    const auto want = [&](const char *name) { return wanted.isEmpty() || wanted.contains(QLatin1String(name)); };
    if (want("parts")) testParts(dir.path());
    if (want("talks")) testTalks(dir.path());
    if (want("compare")) testCompare(dir.path());
    if (want("run")) testRun(dir.path());
    if (want("dataset")) testDetectorDataset(dir.path());
    if (want("trained")) testTrainedModels(dir.path());
    if (want("classes")) testClassTraining(dir.path());
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
