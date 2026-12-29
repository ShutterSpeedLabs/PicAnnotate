// Stage 2: questions made from boxes, names for training, and the dataset check.
#include "testpaths.h"
#include "core/project.h"
#include "core/questionwordings.h"
#include "io/datasetcheck.h"
#include "io/datasetdetector.h"
#include "io/datasetimporter.h"
#include "io/formatregistry.h"
#include "io/vlmdataset.h"
#include "io/vlmformat.h"
#include "io/vlmsyntax.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <cstdio>
#include <random>

static int fails = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)
static AnnoShape rect(double x, double y, double w, double h, int c) { return AnnoShape::makeRect(QRectF(x, y, w, h), c); }
static void put(Project &p, int f, const QVector<AnnoShape> &shapes, const QVector<ImageText> &texts, bool complete)
{ FrameAnnotations a; for (const AnnoShape &s : shapes) a.addShape(s); a.setTexts(texts); a.setBoxesComplete(complete); p.setAnnotations(f, a); }
static ImageText text(ImageText::Kind k, const QString &t, const QString &answer = {}, const QString &lang = "en")
{ ImageText x; x.kind = k; x.text = t; x.answer = answer; x.language = lang; return x; }
static void scene(const QString &path, quint32 seed, int shift = 0)   // a picture with something to compare
{ std::mt19937 r(seed); QImage i(320, 200, QImage::Format_RGB32); i.fill(QColor(90, 100, 110)); QPainter p(&i);
  for (int k = 0; k < 14; ++k) { const int x = int(r() % 300), y = int(r() % 180), w = 20 + int(r() % 90), h = 15 + int(r() % 60), g = int(r() % 256); p.fillRect(x + shift, y, w, h, QColor(g, g, g)); }
  p.end(); i.save(path); }

using Records = QMap<int, QVector<Vlm::Record>>;
static QList<Vlm::Record> made(const VlmDataset &d, const QString &about, DatasetPart part)
{ QList<Vlm::Record> l; for (int i = 0; i < d.frames.size(); ++i) if (d.plan.parts[i] == part) for (const auto &r : d.records[d.frames[i]]) if (r.madeAbout == about) l << r; return l; }
static QMap<QString, int> tally(const QList<Vlm::Record> &l) { QMap<QString, int> m; for (const auto &r : l) ++m[r.text]; return m; }

static void words()
{
    std::printf("-- names for training\n");
    LabelClass c; c.name = "ped_01"; CHECK(c.trainingName() == "ped_01"); CHECK(c.words.isEmpty() && !c.toJson().contains("words"));
    c.words.name = "person"; c.words.synonyms = {"pedestrian"}; c.words.translations["hi"] = "व्यक्ति";
    CHECK(c.trainingName() == "person" && c.trainingPlural() == "people" && c.trainingName("hi") == "व्यक्ति" && c.trainingName("fr").isEmpty());
    const LabelClass back = LabelClass::fromJson(QJsonDocument::fromJson(QJsonDocument(c.toJson()).toJson()).object()); CHECK(back.words == c.words && back.name == "ped_01");
    const char *plurals[][2] = {{"car", "cars"}, {"bus", "buses"}, {"traffic light", "traffic lights"}, {"box", "boxes"}, {"lorry", "lorries"}, {"key", "keys"}, {"knife", "knives"}, {"fire truck", "fire trucks"},
        {"vegetation", "vegetation"}, {"sheep", "sheep"}, {"cars", "cars"}, {"bench", "benches"}, {"glass", "glasses"}, {"motorcycle", "motorcycles"}, {"police officer", "police officers"}, {"other vehicle", "other vehicles"}};
    for (const auto &p : plurals) { LabelClass l; l.name = p[0]; if (l.trainingPlural() != p[1]) { ++fails; std::printf("FAIL plural %s -> %s\n", p[0], qPrintable(l.trainingPlural())); } ++checks; }
    const char *articles[][2] = {{"car", "a car"}, {"umbrella", "an umbrella"}, {"unicycle", "a unicycle"}, {"SUV", "an SUV"}, {"hourglass", "an hourglass"}, {"vegetation", "vegetation"}, {"sheep", "a sheep"}, {"cars", "cars"}, {"orange", "an orange"}, {"utility pole", "a utility pole"}, {"STOP sign", "a STOP sign"}, {"uninflated tyre", "an uninflated tyre"}};
    for (const auto &p : articles) { LabelClass l; l.name = p[0]; if (l.withArticle(l.name) != p[1]) { ++fails; std::printf("FAIL article %s -> %s\n", p[0], qPrintable(l.withArticle(l.name))); } ++checks; }
    const char *hindi[][2] = {{"कार", "कारों"}, {"बस", "बसों"}, {"व्यक्ति", "व्यक्तियों"}, {"गाड़ी", "गाड़ियों"}, {"कुत्ता", "कुत्तों"}, {"महिला", "महिलाओं"}, {"मोटरसाइकिल", "मोटरसाइकिलों"}, {"पेड़", "पेड़ों"}, {"वस्तु", "वस्तुओं"}, {"ट्रैफ़िक लाइट", "ट्रैफ़िक लाइटों"}, {"ऑटो", "ऑटो"}, {"चिड़िया", "चिड़ियों"}, {"भाई", "भाइयों"}, {"चिह्न", "चिह्नों"}};
    for (const auto &p : hindi) { LabelClass l; l.name = "x"; l.words.translations["hi"] = QString::fromUtf8(p[0]); if (l.trainingPlural("hi") != QString::fromUtf8(p[1])) { ++fails; std::printf("FAIL hindi %s -> %s\n", p[0], qPrintable(l.trainingPlural("hi"))); } ++checks; }
    { LabelClass l; l.words.translations["hi"] = "कार"; l.words.translatedPlurals["hi"] = "गाड़ियाँ"; CHECK(l.trainingPlural("hi") == "गाड़ियाँ" && LabelClass::fromJson(QJsonDocument::fromJson(QJsonDocument(l.toJson()).toJson()).object()).words == l.words && !l.words.isEmpty()); LabelClass n; CHECK(n.trainingPlural("hi").isEmpty()); }
    { LabelClass l; l.name = "vegetation"; CHECK(!l.isCountable()); l.name = "sheep"; CHECK(l.isCountable()); l.name = "cars"; CHECK(l.isCountable()); }

    QuestionWordings w; CHECK(w.isEmpty() && w.of(BoxQuestion::Count, "en").first() == "How many {classes}?");
    for (BoxQuestion q : QuestionWordings::all()) for (const QString &l : QuestionWordings::languages()) { CHECK(!QuestionWordings::builtIn(q, l).isEmpty()); for (const QString &one : QuestionWordings::builtIn(q, l)) CHECK(QuestionWordings::problemWith(q, one).isEmpty()); }
    w.set(BoxQuestion::Count, "en", {"Number of {classes}?"}); CHECK(!w.isEmpty() && QuestionWordings::fromJson(w.toJson()) == w);
    w.set(BoxQuestion::Count, "en", {}); CHECK(w.isEmpty()); CHECK(!QuestionWordings::problemWith(BoxQuestion::Count, "How many?").isEmpty());
    CHECK(!QuestionWordings::problemWith(BoxQuestion::SideYesNo, "Is {first} left of {second}?").isEmpty());
}

// 400 images of a street where cars are everywhere, buses rare, and a bicycle nearly always comes with a person.
static void street(Project &p, const QString &dir, int n, int *car, int *bus, int *person, int *bike)
{
    QDir().mkpath(dir); QImage i(64, 40, QImage::Format_RGB32); i.fill(Qt::gray);
    for (int k = 0; k < n; ++k) if (!QFile::exists(dir + QString("/a%1.png").arg(k, 4, 10, QChar('0')))) i.save(dir + QString("/a%1.png").arg(k, 4, 10, QChar('0')));
    QString e; CHECK(p.openFolder(dir, &e)); LabelSchema &s = p.labelSchema();
    *car = s.addClass("car", Qt::red); *bus = s.addClass("bus", Qt::blue); *person = s.addClass("ped_01", Qt::green); *bike = s.addClass("bicycle", Qt::cyan); s.addClass("never", Qt::black);
    ClassWords w; w.name = "person"; w.synonyms = {"pedestrian"}; w.translations["hi"] = "व्यक्ति"; s.setClassWords(*person, w);
    ClassWords h; h.translations["hi"] = "कार"; s.setClassWords(*car, h); h.translations["hi"] = "बस"; s.setClassWords(*bus, h);
    std::mt19937 r(7);
    for (int k = 0; k < n; ++k) {
        QVector<AnnoShape> v; const int cars = (r() % 10 == 0) ? 0 : 1 + int(r() % 3) * int(r() % 3);
        for (int c = 0; c < cars; ++c) v << rect(double(r() % 50), double(r() % 25), 8, 6, *car);
        if (r() % 12 == 0) v << rect(double(r() % 40), 5, 16, 12, *bus);
        const bool person_ = r() % 3 == 0; if (person_) v << rect(double(r() % 55), 12, 4, 12, *person);
        if (person_ && r() % 2) v << rect(double(r() % 50), 14, 9, 9, *bike);
        put(p, k, v, {}, k % 20 != 19);
    }
}

static void questions(const QString &root)
{
    std::printf("-- questions from boxes\n");
    Project p; int car, bus, person, bike; street(p, root + "/street", 400, &car, &bus, &person, &bike);
    ExportOptions x; x.valSplit = 0.25; x.vlm.records.fromBoxes.languages = {"en", "hi"};
    VlmDataset d; QString e; CHECK(buildVlmDataset(p, x, VlmModel::PaliGemma, &d, &e));
    const auto countOn = [&](int frame, const QString &name) { int n = 0; for (const AnnoShape &s : p.resolvedShapes(frame)) n += p.labelSchema().findClass(s.labelId())->trainingName() == name; return n; };

    // Every single answer against the boxes.
    const QStringList names{"car", "bus", "person", "bicycle"}; int wrong = 0, seenHindi = 0, synonyms = 0, most = 0; QSet<int> asked;
    for (int f : d.frames) {
        int here = 0; QSet<QString> once;
        for (const Vlm::Record &r : d.records[f]) {
            if (r.madeAbout.isEmpty()) continue;
            CHECK(p.annotationsAt(f).boxesComplete()); CHECK(!r.question.contains('{') && !r.question.contains("ped_01")); asked.insert(f);
            const QString q = r.question.toLower(); seenHindi += r.language == "hi"; synonyms += q.contains("pedestrian"); if (r.madeAbout != "phrase") { ++here; CHECK(!once.contains(r.question)); once.insert(r.question); }
            QString about; if (r.language == "en") { for (const QString &n : names) if (q.contains(n) || (n == "person" && (q.contains("people") || q.contains("pedestrian")))) about = n; }
            else for (auto [n, h] : {std::pair{"car", "कार"}, {"bus", "बस"}, {"person", "व्यक्ति"}}) if (q.contains(h)) about = n;
            const int n = about.isEmpty() ? -1 : countOn(f, about);
            if (r.madeAbout == "present") { const bool yes = r.text == "yes" || r.text == "हाँ"; wrong += n < 0 || yes != (n > 0); }
            if (r.madeAbout == "count") wrong += r.text.toInt() != n;
            if (r.madeAbout == "list" && r.language == "en") { QStringList want; for (const QString &c : names) if (countOn(f, c)) want << c; wrong += r.text != want.join(", "); }
            if (r.madeAbout == "place") wrong += n != 1;
            CHECK(r.language != "hi" || !q.contains("bicycle"));
        }
        most = std::max(most, here);
    }
    CHECK(wrong == 0); CHECK(seenHindi > 100); CHECK(synonyms > 5); CHECK(most <= 5 && most >= 3); std::printf("   %d images asked, %d in Hindi, up to %d each, %d questions, %d phrases\n", int(asked.size()), seenHindi, most, d.fromBoxes.questions, d.fromBoxes.phrases);
    CHECK(d.fromBoxes.unnamed.value("hi") == QStringList{"bicycle"}); CHECK(d.fromBoxes.alwaysPresent.isEmpty());

    // Balanced, in each part by itself.
    for (DatasetPart part : {DatasetPart::Train, DatasetPart::Val}) {
        QMap<QString, QPair<int, int>> yesNo;
        for (const auto &r : made(d, "present", part)) { QString c; const QString q = r.question.toLower(); for (auto [n, k] : {std::pair{"car", "car"}, {"कार", "car"}, {"bus", "bus"}, {"बस", "bus"}, {"person", "person"}, {"pedestrian", "person"}, {"व्यक्ति", "person"}, {"bicycle", "bicycle"}}) if (q.contains(n)) c = k; (r.text == "yes" || r.text == "हाँ" ? yesNo[c].first : yesNo[c].second)++; }
        CHECK(yesNo.size() == 4); for (auto it = yesNo.begin(); it != yesNo.end(); ++it) { CHECK(it->first == it->second && it->first > 0); std::printf("   %s: %s yes %d no %d\n", part == DatasetPart::Train ? "train" : "val", qPrintable(it.key()), it->first, it->second); }
        const auto side = tally(made(d, "side_yes_no", part)); int yes = 0, no = 0; for (auto it = side.begin(); it != side.end(); ++it) (it.key() == "yes" || it.key() == "हाँ" ? yes : no) += it.value(); CHECK(yes == no);
        const auto place = tally(made(d, "place", part)); QString line = "   counts:"; const auto counts = tally(made(d, "count", part)); QList<int> sizes; for (auto it = counts.begin(); it != counts.end(); ++it) { line += QString(" %1x%2").arg(it.key()).arg(it.value()); sizes << it.value(); }
        std::sort(sizes.begin(), sizes.end()); CHECK(sizes.size() >= 3 && sizes.last() == sizes[sizes.size() - 2]); line += "; sides " + QString::number(yes) + "/" + QString::number(no) + "; places:"; for (auto it = place.begin(); it != place.end(); ++it) line += QString(" %1 x%2").arg(it.key()).arg(it.value()); std::printf("%s\n", qPrintable(line));
    }
    // The absent questions prefer what one would expect: a bicycle where there is a person.
    { int with = 0, all = 0; for (int f : d.frames) for (const auto &r : d.records[f]) if (r.madeAbout == "present" && r.text == "no" && r.question.contains("bicycle")) { ++all; with += countOn(f, "person") > 0; } CHECK(all > 0 && with >= all / 2); std::printf("   \"no bicycle\" asked %d times, %d beside a person\n", all, with); }

    // The same again with the same seed, something else with another.
    { VlmDataset again; buildVlmDataset(p, x, VlmModel::PaliGemma, &again, &e); QStringList a, b; for (int f : d.frames) for (const auto &r : d.records[f]) a << r.question + r.text; for (int f : again.frames) for (const auto &r : again.records[f]) b << r.question + r.text; CHECK(a == b);
      ExportOptions y = x; y.splitSeed = 9; VlmDataset other; buildVlmDataset(p, y, VlmModel::PaliGemma, &other, &e); b.clear(); for (int f : other.frames) for (const auto &r : other.records[f]) b << r.question + r.text; CHECK(a != b); }

    // A project that keeps its split keeps its questions, whatever seed the window offers for a new one.
    { const auto all = [&](const ExportOptions &o) { VlmDataset v; buildVlmDataset(p, o, VlmModel::PaliGemma, &v, &e); QStringList l; for (int f : v.frames) for (const auto &r : v.records[f]) l << r.question + r.text + r.phrase + r.classes.join(','); p.setDatasetSplit(v.plan.record); return l; };
      const QStringList first = all(x); ExportOptions y = x; y.splitSeed = 1; CHECK(all(y) == first); y.splitSeed = 77; CHECK(all(y) == first); y.newSplit = true; CHECK(all(y) != first); p.setDatasetSplit({}); }
    for (int f : d.frames) for (const auto &r : d.records[f]) if (r.madeAbout == "count" && r.language == "hi") CHECK(r.question.contains("ों "));

    // Left and right, checked against the boxes; phrases pick the outermost one.
    int sideWrong = 0, sides = 0, phraseWrong = 0, phrases = 0;
    for (int f : d.frames) for (const auto &r : d.records[f]) {
        if (r.madeAbout == "phrase") { ++phrases; const Vlm::Box b = r.objects.first().box; const bool left = r.phrase.contains("left"); const QString cls = r.phrase.section(' ', r.phrase.contains("most") ? 2 : 1, r.phrase.contains("most") ? -1 : -4);
            int n = 0; for (const AnnoShape &s : p.resolvedShapes(f)) { if (p.labelSchema().findClass(s.labelId())->trainingName() != cls) continue; ++n; const double lo = s.boundingRect().left() / 64, hi = s.boundingRect().right() / 64; if (std::abs(lo - b.xmin) < 1e-9 && std::abs(hi - b.xmax) < 1e-9) continue; phraseWrong += left ? lo < b.xmax : hi > b.xmin; }
            phraseWrong += n < 2 || (n == 2) == r.phrase.contains("most"); }
        if (!r.madeAbout.startsWith("side") || r.language != "en") continue;
        ++sides; QString q = r.question.toLower(); q.replace("pedestrian", "person"); QList<QPair<int, QString>> at; for (const QString &c : names) if (q.contains("the " + c)) at << qMakePair(q.indexOf("the " + c), c); std::sort(at.begin(), at.end()); if (at.size() != 2) { ++sideWrong; continue; }
        if (q.startsWith("on which side")) std::swap(at[0], at[1]);
        const auto middle = [&](const QString &c) { for (const AnnoShape &s : p.resolvedShapes(f)) if (p.labelSchema().findClass(s.labelId())->trainingName() == c) return s.boundingRect().center().x(); return -1.0; };
        const bool left = middle(at[0].second) < middle(at[1].second); if (countOn(f, at[0].second) != 1 || countOn(f, at[1].second) != 1) ++sideWrong;
        if (r.madeAbout == "side") sideWrong += r.text != (left ? "left" : "right"); else sideWrong += (r.text == "yes") != (q.contains("left") == left); }
    CHECK(sides > 20 && sideWrong == 0); CHECK(phrases > 20 && phraseWrong == 0); std::printf("   %d left/right questions, %d phrases checked\n", sides, phrases);

    // Somebody's own question is not asked a second time.
    { FrameAnnotations a = p.annotationsAt(0); QVector<ImageText> t; for (const QString &w : QuestionWordings::builtIn(BoxQuestion::Present, "en")) for (const QString &n : {"a car", "a bus", "a person", "a bicycle", "a pedestrian"}) t << text(ImageText::Kind::Question, QString(w).replace("{a}", n), "mine"); a.setTexts(t); p.setAnnotations(0, a);
      VlmDataset o; buildVlmDataset(p, x, VlmModel::PaliGemma, &o, &e); for (const auto &r : o.records[0]) if (r.madeAbout == "present") CHECK(r.language == "hi"); a.setTexts({}); p.setAnnotations(0, a); }

    // Own wordings; and off means off.
    { QuestionWordings w; w.set(BoxQuestion::Present, "en", {"{class}?"}); p.setQuestionWordings(w); VlmDataset o; buildVlmDataset(p, x, VlmModel::PaliGemma, &o, &e); for (const auto &r : made(o, "present", DatasetPart::Train)) if (r.language == "en") CHECK(r.question.endsWith("?") && r.question.count(' ') == 0);
      CHECK(p.save(root + "/s.picannotate", &e)); Project q; CHECK(q.load(root + "/s.picannotate", &e)); CHECK(q.questionWordings() == w); CHECK(q.labelSchema().findClassByName("ped_01")->words.translations["hi"] == "व्यक्ति"); p.setQuestionWordings({});
      ExportOptions y = x; y.vlm.records.fromBoxes.perImage = 0; VlmDataset none; buildVlmDataset(p, y, VlmModel::PaliGemma, &none, &e); for (int f : none.frames) for (const auto &r : none.records[f]) CHECK(r.madeAbout.isEmpty()); CHECK(none.fromBoxes.questions == 0); }

    // Two classes with one name in training are one class there.
    { ClassWords w; w.name = "vehicle"; const ClassWords carWas = p.labelSchema().findClass(car)->words, busWas = p.labelSchema().findClass(bus)->words; p.labelSchema().setClassWords(car, w); p.labelSchema().setClassWords(bus, w);
      VlmDataset o; buildVlmDataset(p, x, VlmModel::PaliGemma, &o, &e); CHECK(o.classes.boxed == QStringList({"vehicle", "person", "bicycle"})); int bad = 0, n = 0; for (int f : o.frames) for (const auto &r : o.records[f]) if (r.madeAbout == "count" && r.question.contains("vehicles")) { ++n; bad += r.text.toInt() != countOn(f, "vehicle"); } CHECK(n > 0 && bad == 0);
      ExportOptions y = x; y.outputDir = root + "/merged"; y.vlm.writeTrainingScript = false; const IoReport r = VlmFormat(VlmFormat::Model::PaliGemma).exportDataset(p, y); CHECK(r.ok); p.labelSchema().setClassWords(car, carWas); p.labelSchema().setClassWords(bus, busWas); }

    // Written for both models.
    for (auto model : {VlmFormat::Model::PaliGemma, VlmFormat::Model::Gemma4}) {
        const bool pali = model == VlmFormat::Model::PaliGemma; ExportOptions y = x; y.outputDir = root + (pali ? "/pali" : "/gemma"); const IoReport r = VlmFormat(model).exportDataset(p, y); CHECK(r.ok); CHECK(r.toText().contains("made from the boxes") && r.toText().contains("Hindi")); CHECK(r.summary.contains("to train on") && r.notes.join(" ").contains("made from the boxes") && !r.warnings.join(" ").contains("made from"));
        QFile f(y.outputDir + "/train.jsonl"); CHECK(f.open(QIODevice::ReadOnly)); QMap<QString, int> tasks; QString shown; for (const QByteArray &l : f.readAll().split('\n')) { if (l.isEmpty()) continue; const QJsonObject o = QJsonDocument::fromJson(l).object(); const QString t = o["task"].toString(); if (!tasks[t]++ && t.startsWith("question")) shown += "   " + (pali ? o["prefix"].toString() + " -> " + o["suffix"].toString() : t) + "\n"; }
        for (const char *t : {"detect_all", "detect_class", "question_present", "question_count", "question_list", "question_side", "question_side_yes_no", "question_place", "refer"}) CHECK(tasks[t] > 0); if (pali) std::printf("%s", qPrintable(shown)); }

    // One class alone, on every image exactly once: nothing worth asking.
    { Project one; QString er; one.openFolder(root + "/street", &er); const int c = one.labelSchema().addClass("dog", Qt::red); for (int k = 0; k < 60; ++k) put(one, k, {rect(20, 10, 10, 10, c)}, {}, true); VlmDataset o; buildVlmDataset(one, x, VlmModel::PaliGemma, &o, &er); for (const char *k : {"present", "count", "list", "side", "place"}) CHECK(made(o, k, DatasetPart::Train).isEmpty()); CHECK(o.fromBoxes.alwaysPresent == QStringList{"dog"}); }
}

static void shapesText(const QString &root)
{
    std::printf("-- phrases by box, outlines by phrase\n");
    QDir().mkpath(root + "/ph"); for (int i = 0; i < 3; ++i) scene(root + QString("/ph/p%1.png").arg(i), 50 + i);
    Project p; QString e; p.openFolder(root + "/ph", &e); const int cup = p.labelSchema().addClass("cup", Qt::red), dog = p.labelSchema().addClass("dog", Qt::blue);
    AnnoShape s = AnnoShape::makePolygon({{32, 20}, {160, 20}, {160, 100}, {32, 100}}, cup); ShapeText t; t.text = "the red cup"; s.setText(t); AnnoShape h = rect(200, 20, 60, 60, cup); t.text = "लाल कप"; t.language = "hi"; h.setText(t);
    put(p, 0, {s, h}, {}, false); put(p, 1, {AnnoShape::makePolygon({{10, 10}, {60, 10}, {60, 60}}, dog)}, {}, true); put(p, 2, {}, {}, true);
    ExportOptions x; x.vlm.maskTokenizer = [](const QImage &) { return std::optional<QVector<int>>(QVector<int>(16, 5)); }; x.vlm.writeTrainingScript = false;
    for (auto model : {VlmFormat::Model::PaliGemma, VlmFormat::Model::Gemma4}) {
        const bool pali = model == VlmFormat::Model::PaliGemma; x.outputDir = root + (pali ? "/ph_p" : "/ph_g"); CHECK(VlmFormat(model).exportDataset(p, x).ok); QFile f(x.outputDir + "/train.jsonl"); CHECK(f.open(QIODevice::ReadOnly)); const QString all = QString::fromUtf8(f.readAll());
        if (pali) { CHECK(all.contains(R"("prefix":"caption <loc0102><loc0102><loc0512><loc0512>","suffix":"the red cup")")); CHECK(all.contains(R"("prefix":"segment the red cup","suffix":"<loc0102><loc0102><loc0512><loc0512><seg005>)")); CHECK(all.contains(R"("prefix":"caption hi <loc)")); CHECK(all.contains(R"("prefix":"segment cup","suffix":"")")); CHECK(!all.contains("segment लाल")); }
        else { CHECK(all.contains("What is in the box [100,100,500,500]? Its numbers are [ymin, xmin, ymax, xmax] from 0 to 1000.")); CHECK(all.contains("Answer in Hindi.")); CHECK(all.contains("segment the red cup")); CHECK(all.contains("\"task\":\"region_caption\"") && all.contains("\"task\":\"refer_segment\"")); } }
    x.vlm.records.regionCaptions = false; x.outputDir = root + "/ph_n"; CHECK(VlmFormat(VlmFormat::Model::PaliGemma).exportDataset(p, x).ok); QFile f(x.outputDir + "/train.jsonl"); f.open(QIODevice::ReadOnly); CHECK(!f.readAll().contains("\"caption"));
}

static void show(const DatasetCheck::Result &r)
{ for (const auto &f : r.findings) std::printf("   [%s] %s: %s\n        %s (%d images, %d pairs)\n", f.level == DatasetCheck::Level::Problem ? "problem" : f.level == DatasetCheck::Level::Advice ? "advice" : "note", qPrintable(f.id), qPrintable(f.title), qPrintable(f.detail.left(260)), int(f.frames.size()), int(f.pairs.size())); }

static void check(const QString &root)
{
    std::printf("-- the check\n"); const QString dir = root + "/chk"; QDir().mkpath(dir);
    for (int i = 0; i < 60; ++i) scene(dir + QString("/x%1.png").arg(i, 3, 10, QChar('0')), 1000 + i);
    scene(dir + "/x059.png", 1003, 1);            // the last one is image 3 again, a pixel along
    QFile::remove(dir + "/x010.png"); QFile::copy(dir + "/x011.png", dir + "/x010.png");
    Project p; QString e; CHECK(p.openFolder(dir, &e)); const int car = p.labelSchema().addClass("car", Qt::red), tl = p.labelSchema().addClass("traffic_light", Qt::blue), dog = p.labelSchema().addClass("dog", Qt::green); p.labelSchema().addClass("ship", Qt::black);
    using K = ImageText::Kind; DatasetSplit split; split.val = 0.1; split.seed = 1;
    for (int i = 0; i < 60; ++i) {
        QVector<AnnoShape> v{rect(20 + i, 30, 80, 60, car)}; QVector<ImageText> t{text(K::Caption, i < 4 ? "A street." : QString("A car at place %1.").arg(i)), text(K::Question, "Is it day?", i == 7 ? "no" : "yes")};
        if (i % 2) v << rect(200, 60, 10, 14, tl); if (i == 20) v << rect(21 + i, 30, 80, 60, car); if (i == 21) v << rect(100, 100, 2, 30, car); if (i == 22) v << rect(280, 100, 80, 30, car);
        if (i == 23) t << text(K::Caption, "A dog and a car."); if (i == 24) t << text(K::Caption, "A car, no dog."); if (i == 25) t << text(K::Question, "is it day?", "no"); if (i == 26) { ImageText d = text(K::Caption, "Draft."); d.origin = TextOrigin::fromModel("m"); t << d; } if (i == 27) t << text(K::Caption, "एक कार।", {}, "hi");
        if (i == 57) v << rect(150, 100, 60, 60, dog); put(p, i, v, t, i != 30); split.frames[i] = i >= 54 ? DatasetPart::Val : DatasetPart::Train; }
    p.setDatasetSplit(split);
    DatasetCheck::Options o; o.exporting.valSplit = 0.1; o.imageSize = 224; int calls = 0; o.exporting.progress = [&](int, int) { ++calls; return true; };
    QElapsedTimer timer; timer.start(); auto r = DatasetCheck::run(p, o); CHECK(r.ok); show(r); std::printf("   %lld ms, %d images\n", timer.elapsed(), r.images);
    const auto on = [&](const char *id, const QList<int> &frames) { const auto *f = r.find(id); return f && f->frames == frames; };
    CHECK(r.images == 60); CHECK(on("double_boxes", {20})); CHECK(r.find("double_boxes")->shapes == (QMap<int, QVector<int>>{{20, {1}}})); CHECK(r.find("tiny_boxes")->shapes[21] == QVector<int>{2} && r.find("small_objects")->shapes[1] == QVector<int>{1}); CHECK(on("tiny_boxes", {21})); CHECK(on("outside_boxes", {22})); CHECK(on("caption_without_box", {23})); CHECK(on("two_answers", {25})); CHECK(on("drafts", {26})); CHECK(on("boxes_not_complete", {30}));
    CHECK(on("class_not_in_training", {57})); CHECK(r.find("class_not_in_training")->detail.contains("dog")); CHECK(r.find("code_names") && r.find("code_names")->detail.startsWith("traffic_light")); CHECK(r.find("unused_classes") && r.find("unused_classes")->detail.contains("ship")); CHECK(r.find("yes_no_balance") && r.find("one_answer"));
    CHECK(on("same_caption", {0, 1, 2, 3})); CHECK(r.find("few_images") && r.find("few_held_out") && !r.find("nothing_held_out")); CHECK(r.find("no_caption_hi")); CHECK(r.find("rare_classes")->detail.contains("traffic_light")); CHECK(r.find("small_objects")->level == DatasetCheck::Level::Problem);
    CHECK(on("shared_images", {59}) && r.find("shared_images")->pairs == (QVector<QPair<int, int>>{{3, 59}})); CHECK(on("repeated_images", {11})); CHECK(r.findings.first().level == DatasetCheck::Level::Problem && r.findings.last().level == DatasetCheck::Level::Note);
    CHECK(calls > 0); CHECK(!r.samples.isEmpty()); for (const auto &s : r.samples) CHECK(!s.examples.isEmpty() && !s.examples.first().prompt.isEmpty());
    { const DatasetSplit moved = DatasetCheck::withPairsInTraining(r.split, r.find("shared_images")->pairs); CHECK(moved.frames[59] == DatasetPart::Train && moved.frames[58] == DatasetPart::Val); p.setDatasetSplit(moved); auto again = DatasetCheck::run(p, o); CHECK(!again.find("shared_images")); p.setDatasetSplit(split); }
    { Project m; m.openFolder(dir, &e); const int c = m.labelSchema().addClass("cat", Qt::red); for (int i = 0; i < 4; ++i) put(m, i, {AnnoShape::makePolygon({{20, 20}, {150, 20}, {90, 120}}, c)}, {}, true); DatasetCheck::Options q; q.compareImages = false; CHECK(DatasetCheck::run(m, q).find("no_mask_encoder")); q.imageSize = 0; q.model = VlmFormat::Model::Gemma4; CHECK(!DatasetCheck::run(m, q).find("no_mask_encoder")); q.model = VlmFormat::Model::PaliGemma; q.exporting.vlm.maskTokenizer = [](const QImage &) { return std::optional<QVector<int>>(QVector<int>(16, 5)); }; const auto z = DatasetCheck::run(m, q); CHECK(!z.find("no_mask_encoder") && z.find("untouched_images") && z.find("untouched_images")->frames.size() == 56); }
    o.imageSize = 896; r = DatasetCheck::run(p, o); CHECK(!r.find("small_objects") || r.find("small_objects")->level == DatasetCheck::Level::Note);
    o.model = VlmFormat::Model::Gemma4; o.imageSize = 70; r = DatasetCheck::run(p, o); CHECK(r.ok && r.find("small_objects") && r.find("small_objects")->title.contains("70 image tokens"));
    o.imageSize = 0; o.exporting.valSplit = 0; p.setDatasetSplit({}); r = DatasetCheck::run(p, o); CHECK(r.find("nothing_held_out")); o.exporting.progress = [](int, int) { return false; }; r = DatasetCheck::run(p, o); CHECK(!r.ok && r.error.contains("cancelled"));
    { Project empty; CHECK(!DatasetCheck::run(empty, o).ok); Project bare; bare.openFolder(dir, &e); CHECK(!DatasetCheck::run(bare, o).ok); }
}

static int real(const QString &dir, int which)
{
    const auto r = DatasetDetector::detect(dir); if (r.sources.isEmpty()) return 1; ImportedDataset d; const auto o = DatasetDetector::optionsFor(r, r.sources[which], {}); const IoReport rep = FormatRegistry::formatById(o.source.formatId)->importDataset(o, &d); if (!rep.ok) return 1;
    Project p; DatasetImporter::apply(p, d, true, true, true); std::printf("== %s: %d frames, split %d\n", qPrintable(dir), p.frameCount(), int(p.datasetSplit().frames.size()));
    QElapsedTimer t; t.start(); DatasetCheck::Options c; c.exporting.valSplit = p.datasetSplit().isEmpty() ? 0.1 : p.datasetSplit().val; c.exporting.testSplit = p.datasetSplit().test; c.compareImages = !qEnvironmentVariableIsSet("NOIMAGES");
    VlmDataset v; QString e; buildVlmDataset(p, c.exporting, VlmModel::PaliGemma, &v, &e); std::printf("   samples built in %lld ms: %d questions, %d phrases\n", t.restart(), v.fromBoxes.questions, v.fromBoxes.phrases);
    for (const char *k : {"present", "count", "list", "side_yes_no", "side", "place"}) { const auto m = tally(made(v, k, DatasetPart::Train)); QString l = QString("   %1:").arg(k); int n = 0; for (auto it = m.begin(); it != m.end() && n < 16; ++it, ++n) l += QString(" %1=%2").arg(it.key()).arg(it.value()); std::printf("%s\n", qPrintable(l)); }
    const auto res = DatasetCheck::run(p, c); std::printf("   checked in %lld ms\n", t.elapsed()); show(res);
    for (const auto &s : res.samples) std::printf("   %s: %d/%d/%d  e.g. %s -> %s\n", qPrintable(s.task), s.train, s.val, s.test, qPrintable(s.examples.first().prompt.left(90)), qPrintable(s.examples.first().answer.left(90)));
    if (const auto *f = res.find("shared_images")) for (int i = 0; i < f->pairs.size() && i < 6; ++i) std::printf("   pair %s | %s\n", qPrintable(p.framePath(f->pairs[i].first)), qPrintable(p.framePath(f->pairs[i].second)));
    return 0;
}

int main(int c, char **v)
{
    QCoreApplication app(c, v); if (c > 2 && QByteArray(v[1]) == "real") return real(QString::fromLocal8Bit(v[2]), c > 3 ? QByteArray(v[3]).toInt() : 0);
    const QString root = TestPaths::folder(QString::fromLocal8Bit(c > 1 ? v[1] : "")); QDir(root).removeRecursively(); QDir().mkpath(root);
    words(); questions(root); shapesText(root); check(root); std::printf("%d checks, %d failures\n", checks, fails); return fails ? 1 : 0;
}
