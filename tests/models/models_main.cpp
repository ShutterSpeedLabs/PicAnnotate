// Stage 3: the same project written for every vision-language model.
#include "testpaths.h"
#include "core/project.h"
#include "io/datasetcheck.h"
#include "io/datasetdetector.h"
#include "io/datasetimporter.h"
#include "io/formatregistry.h"
#include "io/vlmdataset.h"
#include "io/vlmformat.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <cstdio>
static int fails = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)
static AnnoShape rect(double x, double y, double w, double h, int c) { return AnnoShape::makeRect(QRectF(x, y, w, h), c); }
static AnnoShape said(AnnoShape s, const QString &t, ShapeText::Kind k, const QString &lang = "en") { ShapeText x; x.text = t; x.kind = k; x.language = lang; s.setText(x); return s; }
static ImageText text(ImageText::Kind k, const QString &t, const QString &a = {}, const QString &l = "en") { ImageText x; x.kind = k; x.text = t; x.answer = a; x.language = l; return x; }
static void put(Project &p, int f, const QVector<AnnoShape> &shapes, const QVector<ImageText> &texts, bool complete) { FrameAnnotations a; for (const AnnoShape &s : shapes) a.addShape(s); a.setTexts(texts); a.setBoxesComplete(complete); p.setAnnotations(f, a); }
static QList<QJsonObject> jsonl(const QString &p) { QList<QJsonObject> o; QFile f(p); if (!f.open(QIODevice::ReadOnly)) return o; for (const QByteArray &l : f.readAll().split('\n')) if (!l.trimmed().isEmpty()) o << QJsonDocument::fromJson(l).object(); return o; }
struct S { QString task, image, ask, say; };
static QList<S> samples(const QString &dir) { QList<S> l; for (const char *n : {"train", "val", "test"}) for (const QJsonObject &o : jsonl(dir + "/" + n + ".jsonl")) { if (o.contains("prefix")) l << S{o["task"].toString(), o["image"].toString(), o["prefix"].toString(), o["suffix"].toString()}; else { const QJsonArray m = o["messages"].toArray(); const int u = m.size() - 2; l << S{o["task"].toString(), m[u]["content"][0]["image"].toString(), m[u]["content"][1]["text"].toString(), m[u + 1]["content"][0]["text"].toString()}; } } return l; }
static QString answer(const QList<S> &l, const QString &image, const QString &ask) { for (const S &s : l) if (s.image.endsWith(image) && s.ask == ask) return s.say; return "(not asked)"; }

static void make(Project &p, const QString &dir)
{
    QDir().mkpath(dir); for (int i = 0; i < 6; ++i) { QImage im(1000, 500, QImage::Format_RGB32); im.fill(QColor(60 + 20 * i, 90, 120)); QPainter q(&im); q.fillRect(100, 100, 200, 100, Qt::white); q.fillRect(600, 250, 100, 200, QColor(200, 40, 40)); q.end(); im.save(dir + QString("/p%1.png").arg(i)); }
    QString e; p.openFolder(dir, &e); LabelSchema &s = p.labelSchema(); const int car = s.addClass("car", Qt::red), bus = s.addClass("bus, \"big\" <1>", Qt::blue), who = s.addClass("person", Qt::green), sign = s.addClass("sign", Qt::yellow);
    using K = ImageText::Kind; using W = ShapeText::Kind;
    put(p, 0, {rect(100, 100, 200, 100, car), rect(600, 250, 100, 200, bus), rect(400, 300, 100, 50, car)}, {text(K::Caption, "Two cars and a bus."), text(K::Caption, "दो कारें और एक बस।", {}, "hi"), text(K::Question, "What colour is the bus?", "Red"), text(K::Question, "यह दिन है?", "हाँ", "hi"), text(K::Ocr, "STOP\nNO ENTRY")}, true);
    put(p, 1, {said(rect(100, 100, 200, 100, car), "the white car", W::Description), said(rect(600, 250, 100, 200, car), "लाल कार", W::Description, "hi")}, {}, false);
    put(p, 2, {said(rect(100, 100, 200, 100, sign), "STOP", W::Words), said(rect(600, 250, 100, 200, sign), "NO ENTRY", W::Words)}, {}, true);
    QVector<QPointF> round; for (int i = 0; i < 400; ++i) round << QPointF(500 + 200 * std::cos(i * M_PI / 200), 250 + 150 * std::sin(i * M_PI / 200));
    AnnoShape a = AnnoShape::makePolygon({{100, 100}, {300, 100}, {300, 200}, {100, 200}}, car), b = AnnoShape::makePolygon({{600, 250}, {700, 250}, {650, 450}}, car); a.setAttribute("coco_group", "1"); b.setAttribute("coco_group", "1");
    put(p, 3, {a, b, said(AnnoShape::makePolygon(round, bus), "the round bus", W::Description)}, {}, true);
    AnnoShape k = AnnoShape::makeKeypoint({500, 250}, who); put(p, 4, {k, AnnoShape::makePolygon({{0, 0}, {100, 0}, {100, 100}, {0, 100}}, sign), AnnoShape::makePolygon({{200, 0}, {300, 0}, {300, 100}, {200, 100}}, sign)}, {}, true); put(p, 5, {}, {}, true);
}

static void formats(const QString &root)
{
    Project p; make(p, root + "/src"); ExportOptions x; x.vlm.records.fromBoxes.perImage = 0; x.vlm.maskTokenizer = [](const QImage &) { return std::optional<QVector<int>>(QVector<int>(16, 7)); };
    QMap<VlmModel, QList<S>> all; QMap<VlmModel, IoReport> reports;
    for (VlmModel m : VlmModels::all()) { x.outputDir = root + "/" + VlmModels::id(m); VlmFormat f(m); CHECK(f.id() == VlmModels::id(m) && FormatRegistry::formatById(f.id()) && VlmModels::fromId(f.id()) == m); reports[m] = f.exportDataset(p, x); CHECK(reports[m].ok); all[m] = samples(x.outputDir);
        CHECK(QFile::exists(x.outputDir + "/README.md") && QFile::exists(x.outputDir + "/requirements.txt") && QFile::exists(x.outputDir + "/vlm_scoring.py") && !QDir(x.outputDir).entryList({"train_*.py"}).isEmpty()); CHECK(QFile::exists(x.outputDir + "/vlm_chat_training.py") == VlmModels::isChat(m)); CHECK(QFile::exists(x.outputDir + "/messages_train.jsonl") == VlmFormat::hasOtherTrainers(m) && QFile::exists(x.outputDir + "/dataset_info.json") == VlmFormat::hasOtherTrainers(m)); }

    std::printf("-- qwen\n"); { const auto &l = all[VlmModel::Qwen]; const QString note = reports[VlmModel::Qwen].toText();
        CHECK(answer(l, "p0.png", "Locate every instance that belongs to the following categories: \"car, bus 'big' <1>, sign\". Report bbox coordinates in JSON format.") == "```json\n[\n\t{\"bbox_2d\": [100, 200, 300, 400], \"label\": \"car\"},\n\t{\"bbox_2d\": [600, 500, 700, 900], \"label\": \"bus 'big' <1>\"},\n\t{\"bbox_2d\": [400, 600, 500, 700], \"label\": \"car\"}\n]\n```");
        CHECK(answer(l, "p5.png", "Locate every instance that belongs to the following categories: \"car\". Report bbox coordinates in JSON format.") != "x"); bool empty = false; for (const S &s : l) empty = empty || (s.image.endsWith("p5.png") && s.say == "```json\n[]\n```"); CHECK(empty);
        CHECK(answer(l, "p1.png", "Locate the white car, output its bbox coordinates using JSON format.") == "```json\n[\n\t{\"bbox_2d\": [100, 200, 300, 400], \"label\": \"the white car\"}\n]\n```"); CHECK(answer(l, "p1.png", "Locate लाल कार, output its bbox coordinates using JSON format.").contains("लाल कार"));
        CHECK(answer(l, "p1.png", "What is in this region of the image: {\"bbox_2d\": [100, 200, 300, 400]}?") == "the white car"); CHECK(answer(l, "p1.png", "What is in this region of the image: {\"bbox_2d\": [600, 500, 700, 900]}? Answer in Hindi.") == "लाल कार");
        CHECK(answer(l, "p2.png", "Spotting all the text in the image with line-level, and output in JSON format as [{'bbox_2d': [x1, y1, x2, y2], 'text_content': 'text'}, ...].") == "```json\n[\n\t{\"bbox_2d\": [100, 200, 300, 400], \"text_content\": \"STOP\"},\n\t{\"bbox_2d\": [600, 500, 700, 900], \"text_content\": \"NO ENTRY\"}\n]\n```");
        CHECK(answer(l, "p0.png", "Describe this image.") == "Two cars and a bus." && answer(l, "p0.png", "Describe this image in Hindi.") == "दो कारें और एक बस।" && answer(l, "p0.png", "यह दिन है?") == "हाँ" && answer(l, "p0.png", "Read all the text in the image.") == "STOP\nNO ENTRY");
        for (const S &s : l) { CHECK(!s.task.contains("segment")); if (s.say.startsWith("```json")) { QJsonParseError e; const QString body = s.say.mid(8, s.say.size() - 12); QJsonDocument::fromJson(body.toUtf8(), &e); CHECK(e.error == QJsonParseError::NoError); } }
        bool points = false; for (const S &s : l) if (s.task == "keypoints") { points = true; CHECK(s.say == "```json\n[\n\t{\"label\": \"person\", \"keypoints\": [{\"point_2d\": [500, 500], \"label\": \"person\"}]}\n]\n```"); } CHECK(points); CHECK(note.contains("outline sample(s) left out: Qwen") && note.contains("is written as \"bus 'big' <1>\"")); }

    std::printf("-- internvl\n"); { const auto &l = all[VlmModel::InternVl];
        CHECK(answer(l, "p0.png", "Please detect and label all objects in the following image and mark their positions. Categories: car, bus, \"big\" (1), sign.") == "<ref>car</ref><box>[[100, 200, 300, 400], [400, 600, 500, 700]]</box>\n<ref>bus, \"big\" (1)</ref><box>[[600, 500, 700, 900]]</box>");
        CHECK(answer(l, "p1.png", "Please provide the bounding box coordinate of the region this sentence describes: <ref>the white car</ref>") == "<ref>the white car</ref><box>[[100, 200, 300, 400]]</box>"); CHECK(answer(l, "p1.png", "Please provide a short description for this region: <box>[[100, 200, 300, 400]]</box>") == "the white car");
        CHECK(answer(l, "p2.png", "Please read all the text in the image and mark its positions.") == "<ref>STOP</ref><box>[[100, 200, 300, 400]]</box>\n<ref>NO ENTRY</ref><box>[[600, 500, 700, 900]]</box>"); bool none = false; for (const S &s : l) { none = none || s.say == "None"; CHECK(!s.task.contains("segment") && s.task != "keypoints"); } CHECK(none); CHECK(reports[VlmModel::InternVl].toText().contains("keypoint sample(s) left out: InternVL")); }

    std::printf("-- florence\n"); { const auto &l = all[VlmModel::Florence2];
        CHECK(answer(l, "p0.png", "<OD>") == "car<loc_100><loc_200><loc_300><loc_400><loc_400><loc_600><loc_500><loc_700>bus, \"big\" (1)<loc_600><loc_500><loc_700><loc_900>"); CHECK(answer(l, "p0.png", "<OPEN_VOCABULARY_DETECTION>car") == "car<loc_100><loc_200><loc_300><loc_400><loc_400><loc_600><loc_500><loc_700>"); CHECK(answer(l, "p5.png", "<OD>") == "");
        CHECK(answer(l, "p1.png", "<CAPTION_TO_PHRASE_GROUNDING>the white car") == "the white car<loc_100><loc_200><loc_300><loc_400>"); CHECK(answer(l, "p1.png", "<REGION_TO_DESCRIPTION><loc_100><loc_200><loc_300><loc_400>") == "the white car<loc_100><loc_200><loc_300><loc_400>");
        CHECK(answer(l, "p2.png", "<OCR_WITH_REGION>") == "STOP<loc_100><loc_200><loc_300><loc_200><loc_300><loc_400><loc_100><loc_400>NO ENTRY<loc_600><loc_500><loc_700><loc_500><loc_700><loc_900><loc_600><loc_900>"); CHECK(answer(l, "p0.png", "<VQA>What colour is the bus?") == "Red" && answer(l, "p0.png", "<CAPTION>") == "Two cars and a bus." && answer(l, "p0.png", "<OCR>") == "STOP\nNO ENTRY");
        CHECK(answer(l, "p3.png", "<REFERRING_EXPRESSION_SEGMENTATION>car") == "<loc_100><loc_200><loc_300><loc_200><loc_300><loc_400><loc_100><loc_400><sep><loc_600><loc_500><loc_700><loc_500><loc_650><loc_900>"); CHECK(answer(l, "p4.png", "<REFERRING_EXPRESSION_SEGMENTATION>sign") == "<poly><loc_0><loc_0><loc_100><loc_0><loc_100><loc_200><loc_0><loc_200></poly><poly><loc_200><loc_0><loc_300><loc_0><loc_300><loc_200><loc_200><loc_200></poly>");
        const QString round = answer(l, "p3.png", "<REFERRING_EXPRESSION_SEGMENTATION>the round bus"); const int corners = int(round.count("<loc_")) / 2; std::printf("   a circle of 400 points becomes %d\n", corners); CHECK(corners >= 16 && corners <= 60);
        for (const S &s : l) { CHECK(s.task != "keypoints"); for (QChar c : s.ask + s.say) CHECK(c.unicode() < 0x900); } const QString note = reports[VlmModel::Florence2].toText(); CHECK(note.contains("4 sample(s) in other languages left out: Florence-2") || note.contains("sample(s) in other languages left out: Florence-2")); }

    std::printf("-- for the other trainers\n"); for (VlmModel m : {VlmModel::Qwen, VlmModel::InternVl}) { const QString d = root + "/" + VlmModels::id(m); const auto a = jsonl(d + "/train.jsonl"), b = jsonl(d + "/messages_train.jsonl"); CHECK(a.size() == b.size() && !a.isEmpty()); for (int i = 0; i < a.size(); ++i) { const QJsonArray u = a[i]["messages"].toArray(), v = b[i]["messages"].toArray(); CHECK(v[0]["content"].toString() == "<image>" + u[0]["content"][1]["text"].toString() && v[1]["content"] == u[1]["content"][0]["text"]); CHECK(b[i]["images"].toArray().size() == 1 && b[i]["images"][0] == u[0]["content"][0]["image"] && QFile::exists(d + "/" + b[i]["images"][0].toString())); }
        QFile f(d + "/dataset_info.json"); CHECK(f.open(QIODevice::ReadOnly)); const QJsonObject info = QJsonDocument::fromJson(f.readAll()).object(); CHECK(info["picannotate_train"]["file_name"] == "messages_train.jsonl" && info.size() == 1 + int(QFile::exists(d + "/val.jsonl"))); f.close();
        x.outputDir = d; VlmFormat w(m); CHECK(w.filesReplacedByExport(p, x).filter("messages_train").size() == 1 && w.filesReplacedByExport(p, x).filter("dataset_info").size() == 1); x.vlm.otherTrainers = false; x.replacePreviousExport = true; CHECK(w.exportDataset(p, x).ok && !QFile::exists(d + "/messages_train.jsonl")); x.vlm.otherTrainers = true;
        QFile own(d + "/dataset_info.json"); CHECK(own.open(QIODevice::WriteOnly)); own.write("{\"mine\": {}}"); own.close(); CHECK(w.filesReplacedByExport(p, x).filter("dataset_info").isEmpty()); const IoReport r = w.exportDataset(p, x); CHECK(r.ok && r.toText().contains("was left as it is")); CHECK(own.open(QIODevice::ReadOnly) && own.readAll() == "{\"mine\": {}}"); own.close(); own.remove(); CHECK(w.exportDataset(p, x).ok); x.replacePreviousExport = false; }

    std::printf("-- questions in Hindi, for a model that knows none\n"); { ClassWords w; w.translations["hi"] = "कार"; p.labelSchema().setClassWords(p.labelSchema().findClassByName("car")->id, w); ExportOptions y; y.vlm.records.fromBoxes.languages = {"hi"}; VlmDataset d; QString e; CHECK(buildVlmDataset(p, y, VlmModel::Florence2, &d, &e)); for (int f : d.frames) for (const auto &r : d.records[f]) CHECK(r.language == "en"); }
    std::printf("-- image tiles and sizes\n"); for (auto [w, h, n] : {std::tuple{640, 512, 12}, {640, 512, 6}, {1920, 1080, 12}, {1920, 1080, 6}, {500, 1000, 6}, {300, 300, 12}, {3000, 3000, 12}, {1280, 720, 4}}) { const QSizeF t = VlmModels::tokensAcross(VlmModel::InternVl, {0, 0, 1, 1}, QSize(w, h), n); std::printf("TILES %d %d %d %d %d\n", w, h, n, int(t.width() / 16), int(t.height() / 16)); }
    { const QSizeF q = VlmModels::tokensAcross(VlmModel::Qwen, {0, 0, 1, 1}, QSize(640, 512), 1024); CHECK(std::abs(q.width() * q.height() - 1024) < 1 && std::abs(q.width() / q.height() - 1.25) < .01); const QSizeF f = VlmModels::tokensAcross(VlmModel::Florence2, {0, 0, .5, 1}, QSize(640, 512), 768); CHECK(f == QSizeF(24, 12)); for (VlmModel m : VlmModels::all()) CHECK(VlmModels::imageSizes(m).contains(VlmModels::defaultImageSize(m)) && !VlmModels::name(m).isEmpty()); }

    std::printf("-- the check, for each model\n"); for (VlmModel m : VlmModels::all()) { DatasetCheck::Options o; o.model = m; o.exporting = x; o.exporting.vlm.records.fromBoxes.languages = {"en", "hi"}; o.exporting.vlm.records.fromBoxes.perImage = 5; const auto r = DatasetCheck::run(p, o); CHECK(r.ok && !r.samples.isEmpty()); CHECK((r.find("no_outlines") != nullptr) == !VlmModels::canDo(m, Vlm::Task::Segment)); CHECK((r.find("no_keypoints") != nullptr) == !VlmModels::canDo(m, Vlm::Task::Keypoints)); CHECK((r.find("other_languages") != nullptr) == (m == VlmModel::Florence2)); CHECK(!r.find("small_objects") || r.find("small_objects")->title.contains(VlmModels::imageSizeText(m, VlmModels::defaultImageSize(m)))); for (const auto &s : r.samples) CHECK(!s.examples.isEmpty()); }
    { Project c; c.openFolder(root + "/src", new QString); const int id = c.labelSchema().addClass("ant", Qt::red); QVector<AnnoShape> many; for (int i = 0; i < 300; ++i) many << rect((i % 30) * 30, (i / 30) * 40, 20, 20, id); put(c, 0, many, {}, true); DatasetCheck::Options o; o.model = VlmModel::Qwen; CHECK(DatasetCheck::run(c, o).find("crowded_answers")); o.model = VlmModel::Florence2; const auto r = DatasetCheck::run(c, o); CHECK(r.find("long_answers") && r.find("long_answers")->level == DatasetCheck::Level::Problem); o.model = VlmModel::InternVl; const auto i = DatasetCheck::run(c, o); CHECK(!i.find("long_answers") && !i.find("crowded_answers")); }
}

static int real(const QString &dir, const QString &out, int take)
{
    const auto r = DatasetDetector::detect(dir); ImportedDataset d; const auto o = DatasetDetector::optionsFor(r, r.sources[0], {}); if (!FormatRegistry::formatById(o.source.formatId)->importDataset(o, &d).ok) return 1; Project p; DatasetImporter::apply(p, d, true, true, true);
    for (int f = 0; f < p.frameCount(); ++f) if (f % (p.frameCount() / take)) p.setAnnotations(f, {});   // a slice, spread over the set
    for (VlmModel m : VlmModels::all()) { ExportOptions x; x.outputDir = out + "/" + VlmModels::id(m); x.valSplit = 0.2; const IoReport rep = VlmFormat(m).exportDataset(p, x); std::printf("%s: %s\n", qPrintable(VlmModels::name(m)), qPrintable(rep.ok ? rep.summary : rep.error)); DatasetCheck::Options c; c.model = m; c.compareImages = false; for (int size : VlmModels::imageSizes(m)) { c.imageSize = size; const auto res = DatasetCheck::run(p, c); std::printf("   %s: %s\n", qPrintable(VlmModels::imageSizeText(m, size)), res.find("small_objects") ? qPrintable(res.find("small_objects")->title) : "nothing too small"); } }
    return 0;
}

int main(int c, char **v)
{
    QCoreApplication app(c, v); if (c > 3 && QByteArray(v[1]) == "real") return real(v[2], v[3], c > 4 ? atoi(v[4]) : 40);
    const QString root = TestPaths::folder(QString::fromLocal8Bit(c > 1 ? v[1] : "")); QDir(root).removeRecursively(); QDir().mkpath(root); formats(root); std::printf("%d checks, %d failures\n", checks, fails); return fails ? 1 : 0;
}
