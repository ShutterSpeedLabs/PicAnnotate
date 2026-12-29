// Stage 1: the export faults found in the review, and the marks that settle them.
#include "testpaths.h"
#include "core/annotationcontroller.h"
#include "core/project.h"
#include "io/cocoformat.h"
#include "io/datasetformat.h"
#include "io/datasetimporter.h"
#include "io/frameexporter.h"
#include "io/splitplanner.h"
#include "io/steadychance.h"
#include "io/vlmformat.h"
#include "io/vlmsyntax.h"
#include "io/yoloformat.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QUndoStack>
#include <algorithm>
#include <cstdio>
#include <numeric>
#include <random>

static int fails = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)

static void img(const QString &p, int w = 640, int h = 360)
{ QImage i(w, h, QImage::Format_RGB32); i.fill(Qt::gray); i.save(p); }
static QList<QJsonObject> jsonl(const QString &p)
{ QList<QJsonObject> o; QFile f(p); if (!f.open(QIODevice::ReadOnly)) return o;
  for (const QByteArray &l : f.readAll().split('\n')) if (!l.trimmed().isEmpty()) o << QJsonDocument::fromJson(l).object(); return o; }
static QStringList samples(const QString &dir, const QString &image)
{ QStringList out; for (const char *f : {"train", "val", "test"}) for (const QJsonObject &o : jsonl(dir + "/" + f + ".jsonl"))
    if (o["image"].toString().endsWith(image)) out << o["prefix"].toString() + " -> " + o["suffix"].toString(); return out; }
static bool has(const QStringList &l, const QString &start) { for (const QString &s : l) if (s.startsWith(start)) return true; return false; }
static QStringList labels(const QString &sample)   // "x -> <loc..> a ; <loc..> b" -> a, b
{ QStringList out; for (QString p : sample.section(" -> ", 1).split(" ; ")) out << p.remove(QRegularExpression("<[a-z]+\\d+>")).trimmed(); return out; }
static AnnoShape rect(double x, double y, double w, double h, int c) { return AnnoShape::makeRect(QRectF(x, y, w, h), c); }
static AnnoShape worded(AnnoShape s, const QString &t, ShapeText::Kind k, TextOrigin o = {}) { ShapeText x; x.text = t; x.kind = k; x.origin = o; s.setText(x); return s; }
static ImageText caption(const QString &t, TextOrigin o = {}) { ImageText c; c.text = t; c.origin = o; return c; }
static void put(Project &p, int f, const QVector<AnnoShape> &shapes, const QVector<ImageText> &texts, bool complete, ReviewStatus st = ReviewStatus::InProgress)
{ FrameAnnotations a; for (const AnnoShape &s : shapes) a.addShape(s); a.setTexts(texts); a.setStatus(st); a.setBoxesComplete(complete); p.setAnnotations(f, a); }

static void faults(const QString &root)
{
    std::printf("-- what each image is allowed to say\n");
    const QString src = root + "/src"; QDir().mkpath(src);
    for (int i = 0; i < 9; ++i) img(src + QString("/p%1.png").arg(i));
    Project p; QString e; CHECK(p.openFolder(src, &e));
    const int car = p.labelSchema().addClass("car", Qt::red), bus = p.labelSchema().addClass("bus", Qt::blue);
    const int text = p.labelSchema().addClass("text", Qt::green), point = p.labelSchema().addClass("nose", Qt::cyan);
    put(p, 0, {rect(10, 10, 100, 80, car), rect(210, 10, 100, 80, bus)}, {}, true);
    // 1: only a caption, marked done the way the menu does it
    { FrameAnnotations a; a.setTexts({caption("A red car waits.")}); a.markDone(true, false); CHECK(!a.boxesComplete());
      CHECK(a.status() == ReviewStatus::Completed); p.setAnnotations(1, a); }
    // 2: half finished, with a phrase
    put(p, 2, {worded(rect(30, 30, 60, 60, car), "the parked taxi", ShapeText::Kind::Description)}, {caption("Street.")}, false);
    // 3: words on two lines, tops a pixel or two apart
    { QVector<AnnoShape> s; const char *w[] = {"SPEED", "LIMIT", "50", "KM", "NO", "ENTRY"}; double tops[] = {102, 100, 101, 100, 141, 139};
      for (int i : {3, 1, 5, 0, 2, 4}) s << worded(rect(20 + (i % 4) * 100, tops[i], 80, 30, text), w[i], ShapeText::Kind::Words);
      put(p, 3, s, {}, true); }
    // 4: a phrase equal to a class, one that breaks the syntax
    put(p, 4, {worded(rect(20, 40, 80, 60, car), "Car", ShapeText::Kind::Description), worded(rect(140, 40, 80, 60, car), "car ; <parked>", ShapeText::Kind::Description), rect(260, 40, 80, 60, car)}, {}, true);
    // 5: one car outlined, one only boxed; both buses outlined
    const QVector<QPointF> tri{{300, 50}, {350, 50}, {325, 120}}, tri2{{400, 50}, {450, 50}, {425, 120}};
    put(p, 5, {rect(10, 10, 50, 50, car), AnnoShape::makePolygon({{100, 50}, {150, 50}, {125, 120}}, car), AnnoShape::makePolygon(tri, bus), AnnoShape::makePolygon(tri2, bus)}, {}, true);
    // 6: known to be empty. 7: a point, whose class has no boxes at all. 8: one bus in two parts, and a crowd of cars
    put(p, 6, {}, {}, true);
    put(p, 7, {AnnoShape::makeKeypoint({50, 50}, point), rect(1, 1, 30, 30, car)}, {}, true);
    { AnnoShape a = AnnoShape::makePolygon({{100, 100}, {150, 100}, {150, 200}, {100, 200}}, bus), b = AnnoShape::makePolygon({{200, 90}, {260, 90}, {260, 180}, {200, 180}}, bus);
      a.setAttribute("coco_group", "17"); b.setAttribute("coco_group", "17"); AnnoShape c = rect(300, 100, 200, 100, car); c.setAttribute("iscrowd", 1);
      put(p, 8, {a, b, c}, {}, true); }

    ExportOptions x; x.outputDir = root + "/pali"; x.vlm.writeTrainingScript = false; x.vlm.records.regionCaptions = false; x.vlm.records.fromBoxes.perImage = 0;
    x.vlm.maskTokenizer = [](const QImage &) { return std::optional<QVector<int>>(QVector<int>(16, 3)); };
    VlmFormat pali(VlmFormat::Model::PaliGemma);
    IoReport r = pali.exportDataset(p, x); CHECK(r.ok); const QString d = x.outputDir, note = r.toText();
    const QStringList s1 = samples(d, "p1.png"); CHECK(s1 == QStringList{"caption en -> A red car waits."});
    const QStringList s2 = samples(d, "p2.png"); CHECK(s2.size() == 2 && has(s2, "caption en") && has(s2, "detect the parked taxi -> <loc"));
    CHECK(note.contains("1 image(s) have shapes but are not marked"));
    for (const QString &s : samples(d, "p3.png")) if (s.startsWith("read text")) CHECK(labels(s) == QStringList({"SPEED", "LIMIT", "50", "KM", "NO", "ENTRY"}));
    CHECK(has(samples(d, "p3.png"), "read text"));
    const QStringList s4 = samples(d, "p4.png");
    CHECK(s4.filter("detect car ->").size() == 1); CHECK(has(s4, "detect car , (parked) -> ") && !s4.join("|").contains("<parked>"));
    CHECK(note.contains("same as a class name") && note.contains("Car"));
    const QStringList s5 = samples(d, "p5.png"); CHECK(!has(s5, "segment car") && has(s5, "segment bus")); CHECK(note.contains("1 segmentation sample(s) left out"));
    const QStringList s6 = samples(d, "p6.png"); CHECK(has(s6, "detect car ; bus ; text -> ") && s6.first().endsWith("-> ") && s6.size() == 3 && has(s6, "segment bus -> ") && s6.filter("-> <").isEmpty());
    const QStringList s7 = samples(d, "p7.png"); CHECK(!s7.join("|").contains("detect nose") && !s7.join("|").contains("; nose")); CHECK(has(s7, "keypoints nose -> nose <loc"));
    const QStringList s8 = samples(d, "p8.png"); CHECK(!has(s8, "detect car")); CHECK(has(s8, "detect bus -> "));
    for (const QString &s : s8) if (s.startsWith("detect bus") || s.startsWith("segment bus")) { CHECK(labels(s).size() == 1); CHECK(s.contains("<loc0256><loc0160><loc0568><loc0416>")); }
    CHECK(note.contains("crowd region"));

    // Gemma 4: Google's outline format, one entry per part.
    x.outputDir = root + "/gemma"; VlmFormat gemma(VlmFormat::Model::Gemma4); r = gemma.exportDataset(p, x); CHECK(r.ok);
    int seg = 0, nothing = 0; for (const QJsonObject &o : jsonl(x.outputDir + "/train.jsonl")) { const QJsonArray m = o["messages"].toArray();
        if (o["task"] != "segment") { CHECK(m.size() == 2); continue; } if (m[2]["content"][0]["text"] == "```json\n[]\n```") { ++nothing; continue; } ++seg; CHECK(m.size() == 3 && m[0]["role"] == "system");
        CHECK(m[0]["content"][0]["text"] == R"(when asked to segment objects in an image, return a JSON with the following format: [{"label": "...", "outline": [[y, x], ...]}])");
        CHECK(m[1]["content"][1]["text"] == "segment bus"); QString a = m[2]["content"][0]["text"].toString(); CHECK(a.startsWith("```json\n[{\"label\":\"bus\",\"outline\":[["));
        CHECK(QJsonDocument::fromJson(a.remove("```json").remove("```").trimmed().toUtf8()).array().size() == 2); }
    CHECK(seg == 2); CHECK(nothing > 0);

    // Clashing names stop the PaliGemma export, not the Gemma one.
    const int odd = p.labelSchema().addClass("car;", Qt::black), odd2 = p.labelSchema().addClass("car,", Qt::black);
    FrameAnnotations a = std::as_const(p).annotationsAt(0); a.addShape(rect(5, 5, 20, 20, odd)); p.setAnnotations(0, a);
    x.outputDir = root + "/odd"; r = pali.exportDataset(p, x); CHECK(r.ok && r.toText().contains("\"car;\" is written as \"car,\""));
    a.addShape(rect(5, 50, 20, 20, odd2)); p.setAnnotations(0, a); x.outputDir = root + "/odd2"; r = pali.exportDataset(p, x); CHECK(!r.ok && r.error.contains("Rename one"));
    r = gemma.exportDataset(p, x); CHECK(r.ok);
}

static void oneClass(const QString &root)
{
    std::printf("-- one class, drafts, detection formats\n");
    const QString src = root + "/src"; QDir().mkpath(src); for (int i = 0; i < 4; ++i) img(src + QString("/%1.png").arg(QChar('a' + i)));
    Project p; QString e; CHECK(p.openFolder(src, &e)); const int car = p.labelSchema().addClass("car", Qt::red);
    const TextOrigin draft = TextOrigin::fromModel("some model"); CHECK(draft.isDraft() && draft.date.isValid());
    put(p, 0, {rect(1, 1, 50, 50, car)}, {caption("Mine."), caption("Draft.", draft)}, true);
    put(p, 1, {worded(rect(1, 1, 50, 50, car), "STOP", ShapeText::Kind::Words), worded(rect(60, 1, 50, 50, car), "GO", ShapeText::Kind::Words, draft)}, {}, true);
    put(p, 2, {}, {caption("Only text.")}, false, ReviewStatus::Completed);
    ExportOptions x; x.outputDir = root + "/o"; VlmFormat pali(VlmFormat::Model::PaliGemma); IoReport r = pali.exportDataset(p, x); CHECK(r.ok);
    const QStringList a = samples(x.outputDir, "a.png"); CHECK(a.filter("detect car").size() == 1); CHECK(has(a, "caption en -> Mine.") && !has(a, "caption en -> Draft."));
    CHECK(!has(samples(x.outputDir, "b.png"), "read text")); CHECK(r.toText().contains("2 text(s) written by a model")); CHECK(r.toText().contains("nothing to score"));
    CHECK(QFile::exists(x.outputDir + "/vlm_scoring.py") && QFile::exists(x.outputDir + "/train_paligemma.py"));
    x.vlm.records.unreviewedText = true; x.outputDir = root + "/o2"; r = pali.exportDataset(p, x); CHECK(has(samples(x.outputDir, "a.png"), "caption en -> Draft.") && has(samples(x.outputDir, "b.png"), "read text"));
    // Nothing certain at all: a clear refusal.
    Project q; CHECK(q.openFolder(src, &e)); const int c2 = q.labelSchema().addClass("car", Qt::red); put(q, 0, {rect(1, 1, 5, 5, c2)}, {}, false);
    x.outputDir = root + "/none"; r = pali.exportDataset(q, x); CHECK(!r.ok && r.error.contains("boxes complete")); CHECK(!QDir(x.outputDir).exists());

    // A captioned image is not a background image for YOLO or COCO.
    for (const auto empty : {ExportOptions::EmptyFrames::Skip, ExportOptions::EmptyFrames::ReviewedOnly}) {
        ExportOptions y; y.emptyFrames = empty; y.outputDir = root + QString("/y%1").arg(int(empty)); YoloFormat yolo; CHECK(yolo.exportDataset(p, y).ok);
        CHECK(!QFile::exists(y.outputDir + "/labels/train/c.txt") && QFile::exists(y.outputDir + "/labels/train/a.txt"));
        y.outputDir += "coco"; CocoFormat coco; CHECK(coco.exportDataset(p, y).ok); CHECK(!QFile::exists(y.outputDir + "/images/c.png"));
    }
    FrameAnnotations none; none.markDone(true, false); CHECK(none.boxesComplete()); p.setAnnotations(3, none);
    ExportOptions y; y.emptyFrames = ExportOptions::EmptyFrames::ReviewedOnly; y.outputDir = root + "/y9"; YoloFormat yolo; CHECK(yolo.exportDataset(p, y).ok); CHECK(QFile::exists(y.outputDir + "/labels/train/d.txt"));
}

static int neighbours(const Project &p, const SplitPlan &s, DatasetPart part, int *count)
{ int beside = 0; *count = 0; for (int i = 0; i < s.parts.size(); ++i) if (s.parts[i] == part) { ++*count; const QString stem = p.frameLabel(i).section('_', 0, 0);
    for (int j : {i - 1, i + 1}) if (j >= 0 && j < s.parts.size() && s.parts[j] == DatasetPart::Train && p.frameLabel(j).section('_', 0, 0) == stem) { ++beside; break; } } return beside; }

// Roboflow makes several changed copies of a photograph: one that trains gives the others away.
static void copiesTogether(const QString &root)
{
    std::printf("-- changed copies of one photograph stay together\n");
    const auto all = [](const Project &p) { QList<int> f; for (int i = 0; i < p.frameCount(); ++i) f << i; return f; };
    const auto photoOf = [](const Project &p, int frame) { return p.frameLabel(frame).section(".rf.", 0, 0); };
    const auto divided = [&](const Project &p, const SplitPlan &plan) {
        QMap<QString, QSet<int>> parts;
        for (int i = 0; i < p.frameCount(); ++i)
            parts[photoOf(p, i)] << int(plan.parts.at(i));
        return int(std::count_if(parts.cbegin(), parts.cend(), [](const QSet<int> &one) { return one.size() > 1; }));
    };
    QString e;
    ExportOptions o;
    o.valSplit = 0.2;
    // By name, by number as a camera names them, and so few that a part gets more than was asked for.
    for (const auto &[kind, photos] : {std::pair("car", 30), std::pair("IMG_", 30), std::pair("car", 3)}) {
        const QString folder = root + QString("/%1%2").arg(kind).arg(photos);
        QDir().mkpath(folder);
        const bool numbered = QString(kind).endsWith('_');
        for (int i = 0; i < photos * 3; ++i) {
            const QString name = numbered ? QString::number(100 + i / 3) : QString("%1%2x").arg(QChar('a' + i / 3 % 26)).arg(QChar('a' + i / 78));
            img(folder + QString("/%1%2_jpg.rf.%3.jpg").arg(kind, name).arg(quint32(i + 1) * 2654435761u, 8, 16, QChar('0')), 8, 8);
        }
        Project p;
        CHECK(p.openFolder(folder, &e) && p.frameCount() == photos * 3);
        const SplitPlan plan = planSplit(p, all(p), o);
        const int val = int(plan.parts.count(DatasetPart::Val));
        std::printf("   %d copies of %d photographs: %d val\n", int(p.frameCount()), photos, val);
        CHECK(divided(p, plan) == 0 && val >= 3 && val <= photos * 3 / 2 && val % 3 == 0 && !plan.notes.join(' ').contains("changed copies"));

        // Divided earlier, before this was known: every image keeps its part, and that is said.
        DatasetSplit old;
        old.val = 0.2;
        for (int i = 0; i < p.frameCount(); ++i)
            old.frames.insert(i, i % 5 == 0 ? DatasetPart::Val : DatasetPart::Train);
        p.setDatasetSplit(old);
        const SplitPlan again = planSplit(p, all(p), o);
        CHECK(again.record == old && again.notes.join(' ').contains("changed copies"));
        ExportOptions fresh = o;
        fresh.newSplit = true;
        CHECK(divided(p, planSplit(p, all(p), fresh)) == 0);
    }
}

// The same samples on every computer. The numbers were worked out by hand from the rules.
static void steadyChance()
{
    std::printf("-- chance that is the same everywhere\n");
    std::mt19937 random(7);
    QList<quint32> numbers;
    for (int i = 0; i < 8; ++i)
        numbers << SteadyChance::below(random, 100);
    CHECK(numbers == QList<quint32>({7, 22, 77, 31, 43, 97, 72, 45}));
    const auto shuffled = [](int count) {
        QVector<int> list(count);
        std::iota(list.begin(), list.end(), 0);
        std::mt19937 own(7);
        SteadyChance::shuffle(&list, own);
        return list;
    };
    CHECK(shuffled(9) == QVector<int>({3, 0, 7, 2, 8, 4, 5, 1, 6}) && shuffled(10) == QVector<int>({2, 7, 6, 8, 1, 5, 3, 0, 4, 9}));
    CHECK(shuffled(0).isEmpty() && shuffled(1) == QVector<int>({0}));
#ifdef __GLIBCXX__
    // Nothing changed where GCC's library was used all along.
    for (int count : {2, 3, 50, 1001, 70000}) {
        QVector<int> list(count);
        std::iota(list.begin(), list.end(), 0);
        std::mt19937 own(7);
        std::shuffle(list.begin(), list.end(), own);
        CHECK(shuffled(count) == list);
    }
#endif
}

static void splits(const QString &root)
{
    copiesTogether(root + "/copies"); steadyChance();
    std::printf("-- splits\n");
    const auto folder = [&](const QString &name, int clips, int frames) { const QString d = root + "/" + name; QDir().mkpath(d);
        for (int v = 0; v < clips; ++v) for (int i = 0; i < frames; ++i) img(d + QString("/clip%1_%2.png").arg(v, 2, 10, QChar('0')).arg(i * 10, 6, 10, QChar('0')), 8, 8); return d; };
    const auto all = [](const Project &p) { QList<int> f; for (int i = 0; i < p.frameCount(); ++i) f << i; return f; };
    QString e; ExportOptions o; o.valSplit = 0.2; int n = 0;

    // Two clips: they must be shared, in long runs, and the plan says so.
    const QString two = folder("two", 2, 100); Project p; CHECK(p.openFolder(two, &e)); SplitPlan a = planSplit(p, all(p), o);
    const int beside = neighbours(p, a, DatasetPart::Val, &n); std::printf("   2 clips of 100: %d val, %d beside a training image\n", n, beside);
    CHECK(n == 40 && beside <= 4); CHECK(a.notes.join(' ').contains("had to be shared")); CHECK(planSplit(p, all(p), o).parts == a.parts);

    // Ten clips: whole clips are held out.
    Project t; CHECK(t.openFolder(folder("ten", 10, 20), &e)); ExportOptions ot = o; ot.testSplit = 0.1; const SplitPlan w = planSplit(t, all(t), ot);
    CHECK(neighbours(t, w, DatasetPart::Val, &n) == 0 && n == 40); CHECK(neighbours(t, w, DatasetPart::Test, &n) == 0 && n == 20); CHECK(w.notes.isEmpty());

    // Adding an image moves nothing, once the split is stored; also through a save.
    p.setDatasetSplit(a.record); QHash<QString, DatasetPart> was; for (int i = 0; i < 200; ++i) was[p.frameLabel(i)] = a.parts[i];
    CHECK(p.save(root + "/two.json", &e)); img(two + "/aaa_new.png", 8, 8); for (int i = 0; i < 100; ++i) img(two + QString("/clip07_%1.png").arg(i * 10, 6, 10, QChar('0')), 8, 8);
    Project q; CHECK(q.load(root + "/two.json", &e)); CHECK(q.frameCount() == 301); CHECK(q.datasetSplit().frames.size() == 200 && q.datasetSplit().val == 0.2);
    const SplitPlan b = planSplit(q, all(q), o); int moved = 0, val = 0; for (int i = 0; i < 301; ++i) { val += b.parts[i] == DatasetPart::Val; if (was.contains(q.frameLabel(i))) moved += was[q.frameLabel(i)] != b.parts[i]; }
    std::printf("   101 images added: %d moved, %d val of 301\n", moved, val); CHECK(moved == 0 && val >= 30 && val <= 90);
    // A new clip stays whole: that matters more than the exact fraction.
    { QSet<int> seen; for (int i = 0; i < 301; ++i) if (q.frameLabel(i).startsWith("clip07")) seen << int(b.parts[i]); CHECK(seen.size() == 1); } CHECK(!b.notes.join(' ').contains("changed between"));

    // Other fractions move as few as needed, and it is reported; a fresh split differs.
    q.setDatasetSplit(b.record); ExportOptions less = o; less.valSplit = 0.1; const SplitPlan c = planSplit(q, all(q), less); int nowVal = 0, gained = 0;
    for (int i = 0; i < 301; ++i) { nowVal += c.parts[i] == DatasetPart::Val; gained += c.parts[i] == DatasetPart::Val && b.parts[i] != DatasetPart::Val; }
    std::printf("   20%% to 10%%: %d val, %d new in val\n", nowVal, gained); CHECK(nowVal >= 15 && nowVal <= 40 && gained == 0); CHECK(c.notes.join(' ').contains("changed between"));
    ExportOptions more = o; more.valSplit = 0.4; const SplitPlan m = planSplit(q, all(q), more); int kept = 0; nowVal = 0; for (int i = 0; i < 301; ++i) { nowVal += m.parts[i] == DatasetPart::Val; kept += m.parts[i] == DatasetPart::Val && b.parts[i] == DatasetPart::Val; }
    std::printf("   20%% to 40%%: %d val, %d of %d kept\n", nowVal, kept, val); CHECK(kept == val && nowVal >= 90 && nowVal <= 150);
    ExportOptions fresh = o; fresh.newSplit = true; CHECK(planSplit(q, all(q), fresh).parts != b.parts);
    ExportOptions none; const SplitPlan z = planSplit(q, all(q), none); CHECK(z.parts.count(DatasetPart::Train) == 301 && z.record == q.datasetSplit() && z.notes.join(' ').contains("held out"));

    // FLIR's names: the frame number stands in the middle, and what follows is random.
    { const QString fl = root + "/flir"; QDir().mkpath(fl); for (int v = 0; v < 10; ++v) for (int i = 0; i < 10; ++i) img(fl + QString("/video-AHgt%1Q-frame-%2-%3xK.jpg").arg(v).arg(i * 15, 6, 10, QChar('0')).arg(quint32(i * 7919 + v) * 2654435761u, 8, 36), 8, 8); Project fp; CHECK(fp.openFolder(fl, &e)); const SplitPlan s = planSplit(fp, all(fp), o); QMap<QString, QSet<int>> per; for (int i = 0; i < fp.frameCount(); ++i) per[fp.frameLabel(i).section('-', 1, 1)] << int(s.parts[i]); bool whole = per.size() == 10; for (const QSet<int> &x : per) whole = whole && x.size() == 1; CHECK(whole && s.parts.count(DatasetPart::Val) == 20); }
    // Unnumbered photos: exact counts. Frames between stored ones join their neighbours.
    const QString ph = root + "/photos"; QDir().mkpath(ph); for (int i = 0; i < 50; ++i) img(ph + QString("/%1%2x.png").arg(QChar('a' + i % 26)).arg(QChar('a' + i / 26)), 8, 8);
    Project u; CHECK(u.openFolder(ph, &e)); const SplitPlan f = planSplit(u, all(u), o); CHECK(f.parts.count(DatasetPart::Val) == 10 && f.notes.isEmpty());
    QList<int> even; for (int i = 0; i < 100; i += 2) even << i; Project v; CHECK(v.openFolder(two, &e)); QList<int> base; for (int i = 1; i < 101; i += 2) base << i;
    const SplitPlan h = planSplit(v, base, o); v.setDatasetSplit(h.record); QList<int> full; for (int i = 1; i < 101; ++i) full << i; const SplitPlan g = planSplit(v, full, o); int alone = 0;
    for (int i = 1; i + 1 < full.size(); ++i) alone += g.parts[i] != g.parts[i - 1] && g.parts[i] != g.parts[i + 1]; CHECK(alone == 0);
    // Tiny exports, and the speed on 20,000 photos.
    { const QString big = root + "/big"; QDir().mkpath(big); QStringList names; for (int i = 0; i < 20000; ++i) { const QString n = QString("%1_%2x.png").arg(quint32(i) * 2654435761u, 8, 16, QChar('0')).arg(i); QFile fl(big + "/" + n); if (fl.open(QIODevice::WriteOnly)) fl.write("x"); }
      Project h2; CHECK(h2.openFolder(big, &e)); QElapsedTimer clock; clock.start(); const SplitPlan sp = planSplit(h2, all(h2), o); std::printf("   20,000 images planned in %lld ms\n", clock.elapsed()); CHECK(sp.parts.count(DatasetPart::Val) == 4000 && clock.elapsed() < 2000); }
    const SplitPlan tiny = planSplit(u, {0, 1}, [] { ExportOptions x; x.valSplit = 0.5; x.testSplit = 0.5; return x; }()); CHECK(tiny.parts.contains(DatasetPart::Train));
}

static void marks(const QString &root)
{
    std::printf("-- marks: saving, old projects, undo, import\n");
    const QString src = root + "/src"; QDir().mkpath(src); for (int i = 0; i < 5; ++i) img(src + QString("/m%1.png").arg(i));
    Project p; QString e; CHECK(p.openFolder(src, &e)); const int car = p.labelSchema().addClass("car", Qt::red); const TextOrigin draft = TextOrigin::fromModel("claude  code\n");
    put(p, 0, {worded(rect(1, 1, 50, 50, car), "taxi", ShapeText::Kind::Description, draft)}, {caption("Draft.", draft), caption("Mine.")}, true);
    put(p, 1, {}, {}, true, ReviewStatus::Unlabeled); put(p, 2, {}, {caption("t")}, false, ReviewStatus::Completed);
    CHECK(p.save(root + "/m.json", &e)); Project q; CHECK(q.load(root + "/m.json", &e)); const Project &c = q;
    CHECK(c.annotationsAt(0).boxesComplete() && c.annotationsAt(1).boxesComplete() && !c.annotationsAt(2).boxesComplete()); CHECK(q.framesWithBoxesComplete() == QList<int>({0, 1}));
    CHECK(c.annotationsAt(0).texts() == std::as_const(p).annotationsAt(0).texts()); CHECK(c.annotationsAt(0).texts().first().origin.model == "claude code"); CHECK(c.annotationsAt(0).shapes().first().text().origin == draft);
    { QFile f(root + "/m.json"); CHECK(f.open(QIODevice::ReadOnly)); const QByteArray j = f.readAll(); CHECK(Project::formatVersionOf(root + "/m.json") == 5); CHECK(j.count("\"by\":\"model\"") == 2); }

    // A project from before these marks existed.
    { QFile f(root + "/m.json"); CHECK(f.open(QIODevice::ReadOnly)); QJsonObject o = QJsonDocument::fromJson(f.readAll()).object(), fr = o["frames"].toObject();
      for (const QString &k : fr.keys()) { QJsonObject x = fr[k].toObject(); x.remove("boxesComplete"); x["status"] = k == "3" ? "in_progress" : "completed"; fr[k] = x; } o["frames"] = fr;
      QFile g(root + "/old.json"); CHECK(g.open(QIODevice::WriteOnly)); g.write(QJsonDocument(o).toJson()); }
    Project old; CHECK(old.load(root + "/old.json", &e)); CHECK(old.framesWithBoxesComplete() == QList<int>({0, 1}));

    AnnotationController ctl(&p); put(p, 3, {rect(1, 1, 9, 9, car)}, {}, false); CHECK(ctl.markAllBoxesComplete() == 1); CHECK(p.framesWithBoxesComplete() == QList<int>({0, 1, 3})); ctl.undoStack()->undo(); CHECK(p.framesWithBoxesComplete() == QList<int>({0, 1})); ctl.undoStack()->redo(); CHECK(p.framesWithBoxesComplete() == QList<int>({0, 1, 3})); CHECK(ctl.markAllBoxesComplete() == 0);
    FrameAnnotations u = std::as_const(p).annotationsAt(3); u.markDone(true, false); CHECK(u.boxesComplete()); u.markDone(false, false); CHECK(!u.boxesComplete() && u.status() == ReviewStatus::InProgress);
    FrameAnnotations t; t.setTexts({caption("x")}); t.markDone(true, true); CHECK(t.boxesComplete());   // shapes from a track

    // Imported datasets count as complete, unless the project knew other classes.
    ExportOptions y; y.outputDir = root + "/coco"; CocoFormat coco; CHECK(coco.exportDataset(p, y).ok); ImportOptions io; io.path = root + "/coco"; ImportedDataset ds; if (!coco.importDataset(io, &ds).ok) { io.path = root + "/coco/annotations/" + QDir(root + "/coco/annotations").entryList(QDir::Files).value(0); CHECK(coco.importDataset(io, &ds).ok); }
    Project n; CHECK(n.openFolder(src, &e)); IoReport r = DatasetImporter::apply(n, ds, false); CHECK(r.ok && r.toText().contains("boxes complete")); CHECK(n.framesWithBoxesComplete() == QList<int>({0, 3}));
    Project k; CHECK(k.openFolder(src, &e)); const int other = k.labelSchema().addClass("tree", Qt::green); put(k, 4, {rect(1, 1, 9, 9, other)}, {}, false); r = DatasetImporter::apply(k, ds, false); CHECK(r.ok && k.framesWithBoxesComplete().isEmpty());
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv); QTemporaryDir tmp; CHECK(!TestPaths::isFolderForTests("") && !TestPaths::isFolderForTests(" ") && !TestPaths::isFolderForTests("/") && !TestPaths::isFolderForTests(QDir::rootPath()) && TestPaths::isFolderForTests(tmp.path())); const QString keep = TestPaths::folder(argc > 1 ? QString::fromLocal8Bit(argv[1]) : tmp.path());
    faults(keep + "/f"); oneClass(keep + "/o"); splits(keep + "/s"); marks(keep + "/m");
    std::printf("%d checks, %d failures\n", checks, fails); return fails ? 1 : 0;
}
