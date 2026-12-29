// The models that are not built in: D-FINE, finding by text, SAM 2.1, and what the app
// makes of them. The models are looked for in the app's folders and in PICANNOTATE_MODELS;
// checks whose model is not there are left out, and said so.
#include "testpaths.h"
#include "ai/autoannotator.h"
#include "ai/autotrackrun.h"
#include "ai/detrdetector.h"
#include "ai/rfdetrdetector.h"
#include "ai/exampledetector.h"
#include "ai/modelmanager.h"
#include "ai/onnxpatch.h"
#include "ai/onnxsession.h"
#include "ai/outlinerun.h"
#include "ai/predictioncontroller.h"
#include "ai/predictionstore.h"
#include "ai/samsegmenter.h"
#include "ai/textdetector.h"
#include "ai/wordpieces.h"
#include "core/annotationcontroller.h"
#include "core/project.h"
#include "trackers/detectionlinker.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QUndoStack>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <random>

static int g_checks = 0, g_failures = 0;
#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                \
        }                                                                              \
    } while (0)

static double iou(const QRectF &a, const QRectF &b)
{
    const QRectF both = a & b;
    const double shared = both.isValid() ? both.width() * both.height() : 0.0;
    return shared / (a.width() * a.height() + b.width() * b.height() - shared);
}

static bool isHere(const QString &id)
{
    QString why;
    if (ModelManager::instance().isUsable(id, &why))
        return true;
    std::printf("   left out: %s\n", qPrintable(why));
    return false;
}

// The first of these that is here, from small to large: a workstation has the large ones.
static QString firstHere(const QStringList &ids)
{
    for (const QString &id : ids) {
        if (ModelManager::instance().isUsable(id))
            return id;
    }
    return isHere(ids.first()) ? ids.first() : QString();
}

static QString detectorHere() { return firstHere({"dfine-s", "dfine-m", "dfine-x"}); }
static QString samHere() { return firstHere({"sam2.1-tiny-encoder", "sam2.1-base-plus-encoder", "sam2.1-large-encoder"}); }

// A table with a red ball and a green book-like box, and where they are.
static cv::Mat table(QRectF *ball, QRectF *box)
{
    cv::Mat image(600, 900, CV_8UC3, cv::Scalar(150, 170, 190));
    cv::rectangle(image, cv::Rect(0, 380, 900, 220), cv::Scalar(70, 100, 140), cv::FILLED);
    cv::circle(image, {250, 340}, 90, cv::Scalar(40, 30, 200), cv::FILLED, cv::LINE_AA);
    cv::circle(image, {220, 305}, 18, cv::Scalar(150, 140, 240), cv::FILLED, cv::LINE_AA);
    cv::rectangle(image, cv::Rect(560, 260, 200, 170), cv::Scalar(60, 150, 50), cv::FILLED);
    *ball = QRectF(160, 250, 180, 180);
    *box = QRectF(560, 260, 200, 170);
    return image;
}

static void testWordPieces()
{
    std::printf("-- splitting words as BERT does\n");
    QTemporaryDir folder;
    QFile file(folder.filePath("vocab.txt"));
    CHECK(file.open(QIODevice::WriteOnly));
    file.write("[PAD]\n[UNK]\n[CLS]\n[SEP]\n.\n,\nyellow\nhelmet\n##s\nfork\n##lift\ncafe\n\xe4\xb8\xad\n-\nt\n##v\n?\n");
    file.close();
    WordPieces words;
    QString error;
    CHECK(words.load(file.fileName(), &error));
    using Ids = QVector<qint64>;
    CHECK(words.encode("Yellow  HELMETS") == Ids({6, 7, 8}));
    CHECK(words.encode("forklift") == Ids({9, 10}));
    CHECK(words.encode(QString::fromUtf8("Caf\xc3\xa9")) == Ids({11}));                   // accents do not count
    CHECK(words.encode(QString::fromUtf8("\xe4\xb8\xad\xe4\xb8\xad")) == Ids({12, 12}));  // each sign is a word
    CHECK(words.encode("tv-fork") == Ids({14, 15, 13, 9}));
    CHECK(words.encode("yellowish, helmet") == Ids({1, 5, 7}));                           // an unknown word is one
    CHECK(words.encode("  ").isEmpty());
    CHECK(!words.load(folder.filePath("none.txt"), &error) && !error.isEmpty());

    CHECK(words.load(file.fileName(), &error));
    CHECK(TextDetector::phrasesFrom(" forklift, Yellow  helmet;forklift.\n tv ,,") == QStringList({"forklift", "Yellow helmet", "tv"}));
    int next = 0;
    const auto q = TextDetector::question(words, {"forklift", "", "yellow helmets."}, &next, false);
    CHECK(next == 3);
    CHECK(q.ids == std::vector<qint64>({2, 9, 10, 4, 6, 7, 8, 4, 3}));
    CHECK(q.positions == std::vector<qint64>({0, 0, 1, 2, 0, 1, 2, 3, 0}));
    CHECK(q.phrases == QVector<int>({0, 2}));
    CHECK((q.pieces == QVector<QPair<int, int>>{{1, 3}, {4, 7}}));
    // Words see their own phrase, full stop included, and nothing else.
    const auto sees = [&q](int a, int b) { return q.mask.at(size_t(a) * q.ids.size() + b) != 0; };
    CHECK(sees(1, 3) && sees(3, 1) && !sees(1, 4) && !sees(4, 3) && sees(4, 7) && !sees(0, 1) && sees(0, 0) && sees(8, 8));
    next = 0;
    CHECK(TextDetector::question(words, {"fork", "tv"}, &next, true).phrases.size() == 1 && next == 1);
    // More than fits goes into the next question.
    QStringList many;
    for (int i = 0; i < 100; ++i)
        many << "yellow helmets";
    next = 0;
    const auto first = TextDetector::question(words, many, &next, false);
    CHECK(first.ids.size() <= 256 && next == 63);
}

static void testPatch()
{
    std::printf("-- turning a value inside a model into an input\n");
    // b = a + (-a < a ? 1 : 0)
    const QByteArray model = QByteArray::fromBase64(
        "CAgSEHBpY2Fubm90YXRlLXRlc3Q6pAEKDwoBYRIFbWludXMiA05lZwojCgVtaW51cwoBYRIKd29ya2VkL291dBoFbWFrZXIiBExlc3MKJQoKd29y"
        "a2VkL291dBIGbnVtYmVyIgRDYXN0KgkKAnRvGAGgAQIKEwoGbnVtYmVyCgFhEgFiIgNBZGQSBHRpbnlaFAoBYRIPCg0IARIJCgIIAQoDEgFuYhQK"
        "AWISDwoNCAESCQoCCAEKAxIBbkIECgAQEQ==");
    QTemporaryDir folder;
    QFile file(folder.filePath("tiny.onnx"));
    CHECK(file.open(QIODevice::WriteOnly) && file.write(model) == model.size());
    file.close();
    OnnxSession session;
    QString error;
    CHECK(session.load(file.fileName(), ExecutionProvider::Cpu, &error));
    QVector<Tensor> out;
    CHECK(session.run({{"a", Tensor::fromFloats({1, 3}, {-2, 0, 5})}}, {"b"}, &out, &error));
    CHECK(!out.isEmpty() && out.first().f32 == std::vector<float>({-2, 0, 6}));

    const auto patch = [](const QString &value) {
        return [value](const QByteArray &bytes, QString *why) {
            return OnnxPatch::withInputs(bytes, {{value, OnnxPatch::Bool, "given", {"1", "n"}}}, why);
        };
    };
    OnnxSession patched;
    patched.setPatch(patch("worked/out"));
    CHECK(patched.load(file.fileName(), ExecutionProvider::Cpu, &error));
    if (!patched.isLoaded())
        std::printf("   %s\n", qPrintable(error));
    CHECK(patched.inputNames() == QStringList({"a", "given"}) || patched.inputNames() == QStringList({"given", "a"}));
    CHECK(patched.run({{"a", Tensor::fromFloats({1, 3}, {-2, 0, 5})}, {"given", Tensor::fromInt64s({1, 3}, {1, 1, 0})}},
                      {"b"}, &out, &error));
    CHECK(!out.isEmpty() && out.first().f32 == std::vector<float>({-1, 1, 5}));

    OnnxSession wrong;
    wrong.setPatch(patch("not there"));
    CHECK(!wrong.load(file.fileName(), ExecutionProvider::Cpu, &error) && error.contains("not there"));
    QString why;
    CHECK(OnnxPatch::withInputs(model.left(model.size() / 2), {{"worked/out", OnnxPatch::Bool, "given", {}}}, &why).isEmpty());
    CHECK(OnnxPatch::withInputs("not a model at all", {{"x", OnnxPatch::Bool, "given", {}}}, &why).isEmpty());
}

// The check that keeps a bad graphics driver's numbers out.
static void testSameResults()
{
    std::printf("-- comparing the card with the processor\n");
    constexpr float kNone = -std::numeric_limits<float>::infinity();
    const auto one = [](std::vector<float> values) { return QVector<Tensor>{Tensor::fromFloats({1, qint64(values.size())}, std::move(values))}; };
    CHECK(OnnxSession::sameResults(one({1, 2, 100}), one({1.5f, 2, 99})));
    CHECK(!OnnxSession::sameResults(one({1, 2, 100}), one({1, 2, 90})));
    CHECK(!OnnxSession::sameResults(one({1, 2}), one({1, 2, 3})) && !OnnxSession::sameResults(one({1}), {}));
    // With places that are not used, as Grounding DINO has them.
    CHECK(OnnxSession::sameResults(one({1, 2, kNone}), one({1, 2.01f, kNone})));
    CHECK(!OnnxSession::sameResults(one({1, 2, kNone}), one({1, 0, kNone})));
    CHECK(!OnnxSession::sameResults(one({1, 2, kNone}), one({1, 2, 0})) && !OnnxSession::sameResults(one({1, 2, 0}), one({1, 2, kNone})));
    CHECK(!OnnxSession::sameResults(one({1, std::numeric_limits<float>::quiet_NaN()}), one({1, 2})));
    CHECK(!OnnxSession::sameResults({Tensor::fromInt64s({1}, {3})}, {Tensor::fromInt64s({1}, {4})}));

    // Lists of candidates: another order is the same, another place or class is not.
    std::mt19937 random(3);
    std::uniform_real_distribution<float> number(0.1f, 0.9f);
    constexpr int kCount = 40, kClasses = 6;
    std::vector<float> logits, boxes;
    for (int i = 0; i < kCount; ++i) {
        for (int c = 0; c < kClasses; ++c)
            logits.push_back(c == 5 ? kNone : i < 8 && c == i % 5 ? 2.0f + 0.001f * float(i % 2) : -4.0f);
        for (int k = 0; k < 4; ++k)
            boxes.push_back(number(random));
    }
    const auto as = [&](const std::vector<float> &l, const std::vector<float> &b) {
        return OnnxSession::sameObjects(Tensor::fromFloats({1, kCount, kClasses}, logits), Tensor::fromFloats({1, kCount, 4}, boxes),
                                        Tensor::fromFloats({1, kCount, kClasses}, l), Tensor::fromFloats({1, kCount, 4}, b));
    };
    CHECK(as(logits, boxes));
    std::vector<float> swappedLogits = logits, swappedBoxes = boxes;
    for (int i = 0; i + 1 < kCount; i += 2) {
        std::swap_ranges(swappedLogits.begin() + i * kClasses, swappedLogits.begin() + (i + 1) * kClasses, swappedLogits.begin() + (i + 1) * kClasses);
        std::swap_ranges(swappedBoxes.begin() + i * 4, swappedBoxes.begin() + (i + 1) * 4, swappedBoxes.begin() + (i + 1) * 4);
    }
    CHECK(as(swappedLogits, swappedBoxes));
    CHECK(!OnnxSession::sameResults({Tensor::fromFloats({1, kCount, 4}, boxes)}, {Tensor::fromFloats({1, kCount, 4}, swappedBoxes)}));
    std::vector<float> moved = boxes;
    for (float &value : moved)
        value += 0.05f;
    CHECK(!as(logits, moved));
    std::vector<float> otherClass = logits;
    for (int i = 0; i < 8; ++i)
        std::swap(otherClass[size_t(i * kClasses + i % 5)], otherClass[size_t(i * kClasses + (i + 1) % 5)]);
    CHECK(!as(otherClass, boxes));
    std::vector<float> unsure(logits.size(), -5.0f);
    CHECK(!as(unsure, boxes));
    std::vector<float> broken = logits;
    broken[3] = std::numeric_limits<float>::quiet_NaN();
    CHECK(!as(broken, boxes));
}

static void testSam2(ExecutionProvider provider = ExecutionProvider::Cpu)
{
    const QString encoder = samHere();
    std::printf("-- %s (%s)\n", qPrintable(encoder), qPrintable(executionProviderDisplayName(provider)));
    if (encoder.isEmpty())
        return;
    ModelManager &manager = ModelManager::instance();
    const QString decoder = manager.registry().model(encoder)->companionId;
    CHECK(manager.isUsable(decoder));
    SamSegmenter::Config config{encoder, manager.localPath(encoder), decoder, manager.localPath(decoder), provider};
    SamSegmenter sam;
    QString error;
    CHECK(sam.load(config, &error));
    if (!sam.isReady()) {
        std::printf("   %s\n", qPrintable(error));
        return;
    }
    CHECK(sam.isSam2());
    QRectF ball, box;
    const cv::Mat image = table(&ball, &box);
    QElapsedTimer time;
    time.start();
    CHECK(sam.setImage(image, &error));
    const qint64 encode = time.restart();
    // Every way to ask for the ball.
    const QVector<QPair<const char *, SamSegmenter::Prompt>> ways{
        {"a box", {{}, {}, ball}}, {"a click", {{ball.center()}, {}, {}}}, {"a box and a click", {{ball.center()}, {}, ball}},
        {"a click and one beside it", {{ball.center()}, {box.center()}, {}}}};
    for (const auto &[name, prompt] : ways) {
        const auto found = sam.segment(prompt, SamSegmenter::kFineTolerance, &error);
        std::printf("   %s: overlap %.3f, %d points\n", name, found ? iou(found->box, ball) : 0.0, found ? int(found->polygon.size()) : 0);
        CHECK(found && iou(found->box, ball) > 0.93 && found->score > 0.8f && found->polygon.size() < 60);
    }
    std::printf("   encode %lld ms, %lld ms for four masks\n", encode, time.elapsed());
    CHECK(sam.activeProvider() == provider);
    const auto outline = sam.outlineOf(box, &error);
    CHECK(outline && iou(outline->box, box) > 0.93);
    CHECK(!sam.outlineOf(QRectF(-50, -50, 40, 40), &error));          // outside the image
    CHECK(!sam.outlineOf(QRectF(300, 100, 1, 1), &error));

    // Halves of two kinds are noticed.
    if (isHere("mobile-sam-decoder")) {
        config.decoderPath = manager.localPath("mobile-sam-decoder");
        CHECK(!sam.load(config, &error) && !error.isEmpty() && !sam.isReady());
    }
}

// The ready RF-DETR models, which want the picture less ImageNet's mean.
static void testReadyRfDetr(ExecutionProvider provider = ExecutionProvider::Cpu)
{
    const QString id = firstHere({"rfdetr-nano", "rfdetr-small", "rfdetr-medium"});
    std::printf("-- %s (%s)\n", qPrintable(id), qPrintable(executionProviderDisplayName(provider)));
    if (id.isEmpty())
        return;
    const ModelManager &manager = ModelManager::instance();
    const ModelSpec spec = *manager.registry().model(id);
    const std::unique_ptr<Detector> detector = Detector::forModel(spec);
    CHECK(dynamic_cast<RfDetrDetector *>(detector.get()));
    QString error;
    detector->setProvider(provider);
    CHECK(detector->load(spec, manager.localPath(spec.id), manager.registry().classNamesFor(spec), &error));
    QRectF ball, box;
    DetectorOptions options;
    options.confidenceThreshold = 0.3f;
    const cv::Mat picture = table(&ball, &box);
    const auto drawn = detector->detect(picture, options, &error);
    CHECK(error.isEmpty() && detector->activeProvider() == provider);
    for (const Detection &d : drawn)
        std::printf("     on the drawing: %s %.2f, at %.2f\n", qPrintable(d.className), d.score, iou(d.box, ball));
    CHECK(std::any_of(drawn.cbegin(), drawn.cend(), [&](const Detection &d) { return iou(d.box, ball) > 0.8; }));
    // As if it wanted the plain picture, undone beforehand.
    cv::Mat plain;
    picture.convertTo(plain, CV_32FC3, 1.0 / 255.0);
    cv::multiply(plain, cv::Scalar(0.225, 0.224, 0.229), plain);
    cv::add(plain, cv::Scalar(0.406, 0.456, 0.485), plain);
    plain.convertTo(plain, CV_8UC3, 255.0);
    float best = 0, other = 0;
    options.confidenceThreshold = 0.02f;
    for (const Detection &d : detector->detect(picture, options, &error)) if (iou(d.box, ball) > 0.7) best = std::max(best, d.score);
    for (const Detection &d : detector->detect(plain, options, &error)) if (iou(d.box, ball) > 0.7) other = std::max(other, d.score);
    std::printf("     the ball: %.2f as it is read, %.2f without ImageNet's mean\n", best, other);
    // A drawing does not tell which is right: tests/heavy/ready_rfdetr.py asks the original.
    CHECK(best > 0.5f);
}

static void testDfine(ExecutionProvider provider = ExecutionProvider::Cpu)
{
    const QString id = detectorHere();
    std::printf("-- %s (%s)\n", qPrintable(id), qPrintable(executionProviderDisplayName(provider)));
    if (id.isEmpty())
        return;
    const ModelManager &manager = ModelManager::instance();
    const ModelSpec spec = *manager.registry().model(id);
    CHECK(spec.family == "detr");
    const std::unique_ptr<Detector> detector = Detector::forModel(spec);
    CHECK(dynamic_cast<DetrDetector *>(detector.get()));
    QString error;
    detector->setProvider(provider);
    CHECK(detector->load(spec, manager.localPath(spec.id), manager.registry().classNamesFor(spec), &error));
    QRectF ball, box;
    DetectorOptions options;
    options.confidenceThreshold = 0.3f;
    const auto drawn = detector->detect(table(&ball, &box), options, &error);
    CHECK(error.isEmpty() && detector->activeProvider() == provider);
    QElapsedTimer time;
    time.start();
    for (int i = 0; i < 5; ++i)
        detector->detect(table(&ball, &box), options, &error);
    std::printf("   %lld ms/frame\n", time.elapsed() / 5);
    for (const Detection &d : drawn)
        std::printf("   on the drawing: %s %.2f\n", qPrintable(d.className), d.score);
    CHECK(std::any_of(drawn.cbegin(), drawn.cend(), [&](const Detection &d) { return iou(d.box, ball) > 0.8; }));
    CHECK(detector->detect(cv::Mat(), options, &error).isEmpty() && !error.isEmpty());

    // A photo of a street at night with cars, people and traffic lights.
    const QString photo = TestPaths::flir() + "/images_rgb_val/data/video-Chrih8BX8fbZLmsoX-frame-002063-MsxQ4m4fBdeDuTeCg.jpg";
    if (!QFile::exists(photo))
        return;
    error.clear();
    const auto street = detector->detect(cv::imread(photo.toStdString()), options, &error);
    const auto count = [&street](const char *name) {
        return std::count_if(street.cbegin(), street.cend(), [name](const Detection &d) { return d.className == name; });
    };
    std::printf("   on the street: %d cars, %d people, %d traffic lights\n", int(count("car")), int(count("person")), int(count("traffic light")));
    CHECK(count("car") >= 4 && count("person") >= 2 && count("traffic light") >= 2);
    options.classFilter = {0};
    const auto people = detector->detect(cv::imread(photo.toStdString()), options, &error);
    CHECK(!people.isEmpty() && std::all_of(people.cbegin(), people.cend(), [](const Detection &d) { return d.className == "person"; }));
}

static QString textModel(ExecutionProvider provider)
{
    // The light one is made for the processor.
    if (provider != ExecutionProvider::Cpu)
        return isHere("grounding-dino-tiny") ? "grounding-dino-tiny" : QString();
    for (const char *id : {"grounding-dino-tiny-int8", "grounding-dino-tiny"}) {
        if (isHere(id))
            return id;
    }
    return QString();
}

static void testFindByText(ExecutionProvider provider = ExecutionProvider::Cpu)
{
    std::printf("-- finding by text (%s)\n", qPrintable(executionProviderDisplayName(provider)));
    const QString id = textModel(provider);
    if (id.isEmpty())
        return;
    const ModelManager &manager = ModelManager::instance();
    const ModelSpec spec = *manager.registry().model(id);
    TextDetector detector;
    QString error;
    QElapsedTimer time;
    time.start();
    detector.setProvider(provider);
    CHECK(detector.load(spec, manager.localPath(id), {}, &error));
    CHECK(detector.takesSeveralPhrases());
    std::printf("   %s loaded in %lld ms\n", qPrintable(id), time.restart());
    QRectF ball, box;
    const cv::Mat image = table(&ball, &box);
    DetectorOptions options;
    options.confidenceThreshold = 0.25f;
    options.phrases = QStringList{"giraffe", "green box", "red ball"};
    const auto best = [](const QVector<Detection> &found, const QString &name) {
        for (const Detection &d : found) {   // sorted by score
            if (d.className == name)
                return d;
        }
        return Detection();
    };
    const auto together = detector.detect(image, options, &error);
    CHECK(error.isEmpty());
    for (const Detection &d : together)
        std::printf("   %s %.2f\n", qPrintable(d.className), d.score);
    std::printf("   three phrases in %lld ms\n", time.restart());
    CHECK(detector.activeProvider() == provider);
    // The second and third phrase are the ones that came out wrong without the repair.
    CHECK(iou(best(together, "red ball").box, ball) > 0.8 && iou(best(together, "green box").box, box) > 0.8);
    CHECK(best(together, "red ball").classIndex == 2);
    CHECK(best(together, "giraffe").score < 0.4f);
    // Asked alone it is as sure as in company.
    options.phrases = QStringList{"red ball"};
    const auto alone = detector.detect(image, options, &error);
    std::printf("   red ball alone %.2f, in company %.2f\n", best(alone, "red ball").score, best(together, "red ball").score);
    CHECK(std::abs(best(alone, "red ball").score - best(together, "red ball").score) < 0.12f);
    options.phrases.clear();
    CHECK(detector.detect(image, options, &error).isEmpty() && !error.isEmpty());
}

// Waits for `signal`, at most five minutes.
template <typename Sender, typename Signal>
static bool waitFor(Sender *sender, Signal signal)
{
    QEventLoop loop;
    bool came = false;
    QObject::connect(sender, signal, &loop, [&] { came = true; loop.quit(); });
    QTimer::singleShot(300000, &loop, &QEventLoop::quit);
    loop.exec();
    return came;
}

// The runs over many images, as the window starts them.
static void testRuns()
{
    std::printf("-- runs over a folder\n");
    if (detectorHere().isEmpty() || samHere().isEmpty())
        return;
    ModelManager &manager = ModelManager::instance();
    manager.use(detectorHere());
    manager.use(samHere());   // both halves
    CHECK(manager.selectedModelId(ModelTask::SamDecoder) == manager.registry().model(samHere())->companionId);
    QTemporaryDir folder;
    QRectF ball, box;
    const cv::Mat image = table(&ball, &box);
    for (int i = 0; i < 4; ++i)
        cv::imwrite(folder.filePath(QString("picture_%1.png").arg(i)).toStdString(), image);
    QFile broken(folder.filePath("picture_1b.png"));
    CHECK(broken.open(QIODevice::WriteOnly) && broken.write("no picture") > 0);
    broken.close();
    Project project;
    QString error;
    CHECK(project.openFolder(folder.path(), &error));
    const int frames = project.frameCount();
    PredictionStore store;
    AutoAnnotator annotator(&project, &store);
    annotator.detectorOptions().confidenceThreshold = 0.3f;
    QList<int> all;
    for (int i = 0; i < frames; ++i)
        all << i;
    int last = 0, processed = -1;
    QString problem;
    QObject::connect(&annotator, &AutoAnnotator::progress, [&](int done, int, int) { CHECK(done == last + 1); last = done; });
    QObject::connect(&annotator, &AutoAnnotator::finished, [&](int done, int, const QString &why) { processed = done; problem = why; });
    CHECK(annotator.runOnFrames(all, &error));
    CHECK(waitFor(&annotator, &AutoAnnotator::finished));
    CHECK(processed == frames - 1 && problem.isEmpty() && annotator.warning().contains("1 image(s)"));   // the broken one is told apart
    int filled = 0;
    for (int f : all)
        filled += store.allPredictions(f).isEmpty() ? 0 : 1;
    CHECK(filled == 4);   // all but the broken one
    CHECK(!store.allPredictions(0).isEmpty() && !store.allPredictions(0).first().hasPolygon());

    // The same with outlines, and stopped after the first image.
    annotator.setMakesOutlines(true);
    last = 0;
    CHECK(annotator.runOnFrames(all, &error));
    const auto stopper = QObject::connect(&annotator, &AutoAnnotator::progress, [&] { annotator.cancel(); });
    CHECK(waitFor(&annotator, &AutoAnnotator::finished));
    QObject::disconnect(stopper);
    CHECK(processed == 1 && !problem.isEmpty());
    const QVector<Prediction> outlined = store.allPredictions(0);
    CHECK(std::any_of(outlined.cbegin(), outlined.cend(),
                      [&](const Prediction &p) { return p.hasPolygon() && p.points.size() > 8 && iou(p.box, ball) > 0.8; }));
    annotator.setMakesOutlines(false);
    annotator.setTask(ModelTask::TextDetection);
    CHECK(!annotator.runOnFrame(0, &error) && !error.isEmpty());   // nothing asked for

    // Boxes that are there become outlines.
    LabelSchema &schema = project.labelSchema();
    const int ballClass = schema.addClass("ball", Qt::red);
    const int boxClass = schema.addClass("box", Qt::green);
    const int onlyBoxes = schema.addClass("only boxes", Qt::blue, RectShapeFlag);
    AnnotationController annotations(&project);
    AnnoShape first = AnnoShape::makeRect(ball, ballClass);
    first.setAttribute("colour", "red");
    AnnoShape locked = AnnoShape::makeRect(box, boxClass);
    locked.setLocked(true);
    for (const AnnoShape &shape : {first, AnnoShape::makeRect(box, boxClass), locked, AnnoShape::makeRect(ball, onlyBoxes),
                                   AnnoShape::makeRect(QRectF(20, 20, 60, 500), ballClass)}) {
        annotations.addShape(0, shape);
    }
    annotations.addShape(3, AnnoShape::makeRect(box, boxClass));
    CHECK(OutlineRun::boxesFor(project, {all, {}, {}}).value(0).size() == 3);
    CHECK(OutlineRun::boxesFor(project, {all, {ballClass}, {}}).size() == 1);
    CHECK(OutlineRun::boxesFor(project, {{0}, {}, {first.id()}}).value(0) == QStringList{first.id()});
    OutlineRun run(&project, &annotations);
    int turned = -1, left = -1;
    QObject::connect(&run, &OutlineRun::finished, [&](int o, int l, const QString &why) { turned = o; left = l; problem = why; });
    CHECK(!run.start({{1}, {}, {}}, &error) && !error.isEmpty());
    const int steps = annotations.undoStack()->count();
    CHECK(run.start({all, {}, {}}, &error));
    CHECK(waitFor(&run, &OutlineRun::finished));
    std::printf("   %d boxes became outlines, %d stayed\n", turned, left);
    CHECK(problem.isEmpty() && turned >= 3 && turned + left == 4);
    const auto &shapes = std::as_const(project).annotationsAt(0).shapes();
    CHECK(shapes.size() == 5 && shapes.at(0).type() == ShapeType::Polygon && shapes.at(0).id() == first.id());
    CHECK(shapes.at(0).attributes().value("colour") == "red" && shapes.at(0).labelId() == ballClass);
    CHECK(iou(shapes.at(0).boundingRect(), ball) > 0.9);
    CHECK(shapes.at(2).type() == ShapeType::Rect && shapes.at(3).type() == ShapeType::Rect);
    CHECK(annotations.undoStack()->count() == steps + 1);
    annotations.undoStack()->undo();
    CHECK(std::as_const(project).annotationsAt(0).shapes().at(0).type() == ShapeType::Rect);
    CHECK(std::as_const(project).annotationsAt(3).shapes().at(0).type() == ShapeType::Rect);
}

static void testAssign()
{
    std::printf("-- pairing\n");
    std::mt19937 random(7);
    std::uniform_real_distribution<double> number(0.0, 1.5);
    int same = 0;
    for (int round = 0; round < 300; ++round) {
        const int rows = 1 + int(random() % 4), columns = 1 + int(random() % 5);
        QVector<QVector<double>> costs(rows, QVector<double>(columns));
        for (auto &row : costs)
            for (double &cost : row)
                cost = number(random);
        // Every way to pair, by trying: not pairing costs 1 for each row.
        double best = 1e9;
        const std::function<void(int, int, double)> tryRow = [&](int row, int used, double sum) {
            if (row == rows) {
                best = std::min(best, sum);
                return;
            }
            tryRow(row + 1, used, sum + 1.0);
            for (int c = 0; c < columns; ++c) {
                if (!(used & (1 << c)) && costs[row][c] < 1.0)
                    tryRow(row + 1, used | (1 << c), sum + costs[row][c]);
            }
        };
        tryRow(0, 0, 0.0);
        const auto pairs = DetectionLinker::assign(costs, 1.0);
        double sum = rows - pairs.size();
        QSet<int> r, c;
        for (const auto &[a, b] : pairs) {
            sum += costs[a][b];
            r.insert(a);
            c.insert(b);
        }
        same += std::abs(sum - best) < 1e-9 && r.size() == pairs.size() && c.size() == pairs.size() ? 1 : 0;
    }
    CHECK(same == 300);
    CHECK(DetectionLinker::assign({}, 1.0).isEmpty());
}

static void testLinking()
{
    std::printf("-- linking boxes into objects\n");
    std::mt19937 random(11);
    std::normal_distribution<double> tremble(0.0, 1.5);
    std::uniform_real_distribution<double> anywhere(0.0, 1.0);
    // Two cars that cross, a person who walks behind something and is hardly seen, one who
    // is gone for a while, and one who comes closer out of the dark.
    const auto where = [](int who, int frame) {
        const double t = frame;
        switch (who) {
        case 0: return QRectF(50 + 6 * t, 300, 120, 70);
        case 1: return QRectF(800 - 6 * t, 330, 130, 75);
        case 2: return QRectF(400 + 40 * std::sin(t / 25.0), 100 + 0.5 * t, 40, 100);
        case 3: return QRectF(150 + 3 * t, 500, 45, 110);
        default: return QRectF(700 - 1.5 * t, 480 - 0.4 * t, 30 + 0.4 * t, 70 + 0.9 * t);
        }
    };
    QMap<int, QVector<DetectionLinker::Box>> frames;
    for (int frame = 0; frame < 120; ++frame) {
        for (int who = 0; who < 5; ++who) {
            float score = float(0.8 + 0.1 * anywhere(random));
            if (who == 2 && frame >= 40 && frame < 55)
                score = 0.2f;
            if (who == 3 && frame >= 60 && frame < 76)
                continue;
            if (who == 4)
                score = frame < 20 ? 0.02f : frame < 30 ? 0.3f : score;
            QRectF rect = where(who, frame);
            rect.adjust(tremble(random), tremble(random), tremble(random), tremble(random));
            // The detector takes the second car for a truck now and then.
            frames[frame].append({rect, score, who > 1 ? "person" : who == 1 && frame % 9 == 0 ? "truck" : "car"});
        }
        if (anywhere(random) < 0.4)   // mistakes, here and there
            frames[frame].append({QRectF(1000 * anywhere(random), 50 * anywhere(random), 60, 60), 0.75f, "dog"});
        std::shuffle(frames[frame].begin(), frames[frame].end(), random);
    }
    DetectionLinker::Options options;
    const auto objects = DetectionLinker::link(frames, options);
    std::printf("   %d objects\n", int(objects.size()));
    CHECK(objects.size() == 5);
    QSet<int> seen;
    for (const auto &object : objects) {
        int who = -1;
        for (int i = 0; i < 5; ++i) {
            const bool allHis = std::all_of(object.steps.cbegin(), object.steps.cend(),
                                            [&](const DetectionLinker::Step &s) { return iou(s.rect, where(i, s.frame)) > 0.6; });
            who = allHis ? i : who;
        }
        CHECK(who >= 0 && !seen.contains(who));   // one person's boxes only, and each person once
        seen.insert(who);
        const int first = object.steps.first().frame, last = object.steps.last().frame, count = int(object.steps.size());
        const auto keys = DetectionLinker::keyframes(object, 0.08, 8);
        std::printf("   %d (%s): frames %d to %d, %d boxes, %d keyframes\n", who, qPrintable(object.className), first + 1, last + 1,
                    count, int(keys.size()));
        CHECK(last == 119 && object.className == (who > 1 ? "person" : "car"));
        CHECK(who == 4 ? first <= 22 && first >= 19 : first == 0);
        if (who == 2)
            CHECK(count == 120);   // hardly seen, and still followed
        CHECK(keys.size() <= 12 && keys.first().frame == first && keys.last().frame == last);
        const auto gone = std::count_if(keys.cbegin(), keys.cend(), [](const DetectionLinker::Keyframe &k) { return k.gone; });
        CHECK(gone == (who == 3 ? 1 : 0));
        // What a track makes of the keyframes is close to where it was.
        double worst = 1.0;
        for (int k = 0; k + 1 < keys.size(); ++k) {
            for (int frame = keys.at(k).frame; frame <= keys.at(k + 1).frame && !keys.at(k).gone; ++frame) {
                if (keys.at(k + 1).gone && frame == keys.at(k + 1).frame)
                    continue;
                const double part = double(frame - keys.at(k).frame) / (keys.at(k + 1).frame - keys.at(k).frame);
                const QRectF a = keys.at(k).rect, b = keys.at(k + 1).rect;
                const QRectF between(a.x() + (b.x() - a.x()) * part, a.y() + (b.y() - a.y()) * part,
                                     a.width() + (b.width() - a.width()) * part, a.height() + (b.height() - a.height()) * part);
                worst = std::min(worst, iou(between, where(who, frame)));
            }
        }
        CHECK(worst > 0.7);
    }
    CHECK(DetectionLinker::link({}, options).isEmpty());
    // Frames before the first and between are without boxes: a frame may be missing.
    QMap<int, QVector<DetectionLinker::Box>> few{{100, {{QRectF(0, 0, 50, 50), 0.9f, "car"}}}, {101, {{QRectF(1, 0, 50, 50), 0.9f, "car"}}},
                                                 {104, {{QRectF(4, 0, 50, 50), 0.9f, "car"}}}};
    options.leastBoxes = 2;
    const auto one = DetectionLinker::link(few, options);
    CHECK(one.size() == 1 && one.first().steps.size() == 3);
}

// From pictures to tracks in a project.
static void testAutoTracks()
{
    std::printf("-- tracks from a folder of frames\n");
    if (detectorHere().isEmpty())
        return;
    ModelManager::instance().use(detectorHere());
    QTemporaryDir folder;
    QRectF ball, box;
    const cv::Mat image = table(&ball, &box);
    for (int i = 0; i < 12; ++i) {
        const cv::Mat move = (cv::Mat_<double>(2, 3) << 1, 0, 12.0 * i, 0, 1, 0);
        cv::Mat moved;
        cv::warpAffine(image, moved, move, image.size(), cv::INTER_LINEAR, cv::BORDER_REPLICATE);
        cv::imwrite(folder.filePath(QString("frame_%1.png").arg(i, 2, 10, QChar('0'))).toStdString(), moved);
    }
    Project project;
    QString error;
    CHECK(project.openFolder(folder.path(), &error));
    AnnotationController annotations(&project);
    PredictionStore store;
    PredictionController predictions(&project, &annotations, &store);
    AutoTrackRun run(&project, &annotations, &predictions);
    int tracks = -1, known = -1;
    QString problem;
    QObject::connect(&run, &AutoTrackRun::finished, [&](int t, int k, const QString &why) { tracks = t; known = k; problem = why; });
    AutoTrackRun::Settings settings;
    settings.to = 0;
    CHECK(!run.start(settings, &error) && !error.isEmpty());
    settings.to = 11;
    settings.score = 0.35f;
    CHECK(run.start(settings, &error));
    CHECK(waitFor(&run, &AutoTrackRun::finished));
    std::printf("   %d tracks%s%s\n", tracks, problem.isEmpty() ? "" : ": ", qPrintable(problem));
    CHECK(tracks >= 1 && known == 0 && project.tracks().trackCount() == tracks);
    CHECK(store.isEmpty());   // what is on the screen stays as it was
    bool follows = false;
    for (const AnnoTrack &track : project.tracks().tracks()) {
        const auto early = track.shapeAt(1), late = track.shapeAt(10);
        follows = follows || (early && late && iou(early->boundingRect(), ball.translated(12, 0)) > 0.8
                              && iou(late->boundingRect(), ball.translated(120, 0)) > 0.8);
        std::printf("   %s, %d keyframes\n", qPrintable(project.labelSchema().findClass(track.labelId())->name), track.keyframeCount());
    }
    CHECK(follows);
    // Once more: they are known.
    CHECK(run.start(settings, &error));
    CHECK(waitFor(&run, &AutoTrackRun::finished));
    CHECK(tracks == 0 && known >= 1);
    annotations.undoStack()->undo();
    CHECK(project.tracks().isEmpty() && project.labelSchema().classes().isEmpty());
    // Only what is asked for.
    settings.onlyClasses = QStringList{"giraffe"};
    CHECK(run.start(settings, &error));
    CHECK(waitFor(&run, &AutoTrackRun::finished));
    CHECK(tracks == 0 && known == 0 && project.tracks().isEmpty());

    // As suggestions, from every third frame: boxes on all of them, under the user's name.
    settings.onlyClasses.clear();
    settings.every = 3;
    settings.suggestTo = &store;
    CHECK(run.start(settings, &error));
    CHECK(waitFor(&run, &AutoTrackRun::finished));
    CHECK(tracks >= 1 && project.tracks().isEmpty() && project.totalShapeCount() == 0 && !annotations.undoStack()->canUndo());
    Prediction moving;
    for (const Prediction &one : store.allPredictions(5)) {
        if (iou(one.box, ball.translated(60, 0)) > 0.75)
            moving = one;
    }
    CHECK(!moving.track.isEmpty());
    int together = 0;
    for (int frame : store.frames()) {
        for (const Prediction &one : store.allPredictions(frame))
            together += one.track == moving.track;
    }
    CHECK(together >= 11);
    // Kept in a project file with their name.
    CHECK(Prediction::fromJson(moving.toJson()).track == moving.track);
    // One accepted is the whole track; undo takes it back. Rejected goes the whole one as well.
    const int all = store.totalCount();
    CHECK(predictions.acceptOne(5, moving.id) && project.tracks().trackCount() == 1 && store.totalCount() == all - together);
    CHECK(project.tracks().tracks().first().shapeAt(4) && iou(project.tracks().tracks().first().shapeAt(4)->boundingRect(), ball.translated(48, 0)) > 0.7);
    annotations.undoStack()->undo();
    CHECK(project.tracks().isEmpty());
    store.clearAll();
    CHECK(run.start(settings, &error) && waitFor(&run, &AutoTrackRun::finished));
    const int again = predictions.acceptAll();
    CHECK(again == tracks && project.tracks().trackCount() == tracks && store.isEmpty());
    annotations.undoStack()->undo();
    CHECK(project.tracks().isEmpty());
    CHECK(run.start(settings, &error) && waitFor(&run, &AutoTrackRun::finished));
    predictions.rejectFrame(5);
    CHECK(store.allPredictions(6).size() <= store.allPredictions(5).size() + 1 && store.allPredictions(5).isEmpty());
}

// How good found tracks are, against the ones that people made for FLIR's videos. By name
// only, "flirtracks": it takes a minute or two.
static void testFlirTracks()
{
    std::printf("-- tracks of FLIR's videos\n");
    const QString root = TestPaths::flir() + "/video_rgb_test";
    QFile file(root + "/coco.json");
    if (detectorHere().isEmpty() || !file.open(QIODevice::ReadOnly))
        return;
    const QJsonObject coco = QJsonDocument::fromJson(file.readAll()).object();
    QMap<int, QString> names;
    for (const QJsonValue &c : coco["categories"].toArray())
        names.insert(c["id"].toInt(), c["name"].toString());
    ModelManager::instance().use(detectorHere());
    for (const char *video : {"FkqCGijjAKpABetZZ", "RMxN6a4CcCeLGu4tA", "dvZBYnphN2BwdMKBc", "YnfPeH8i2uBWmsSd2"}) {
        QMap<QString, int> images;   // sorted by name, which is by time
        for (const QJsonValue &i : coco["images"].toArray()) {
            if (i["file_name"].toString().contains(video))
                images.insert(QFileInfo(i["file_name"].toString()).fileName(), i["id"].toInt());
        }
        const QStringList files = images.keys().mid(0, 60);
        struct Truth { int track; QRectF rect; };
        QMap<int, QVector<Truth>> truth;
        QSet<int> tracks;
        for (const QJsonValue &a : coco["annotations"].toArray()) {
            const int frame = int(files.indexOf(images.key(a["image_id"].toInt(-1))));
            const QJsonArray b = a["bbox"].toArray();
            const QString name = names.value(a["category_id"].toInt());
            if (frame < 0 || !QStringList({"person", "car", "truck", "bus", "bike", "motor"}).contains(name) || std::min(b[2].toDouble(), b[3].toDouble()) < 12)
                continue;
            truth[frame].append({a["track_id"].toInt(), QRectF(b[0].toDouble(), b[1].toDouble(), b[2].toDouble(), b[3].toDouble())});
            tracks.insert(a["track_id"].toInt());
        }
        Project project;
        QString error;
        CHECK(project.openImageList(root + "/data", files, &error));
        AnnotationController annotations(&project);
        PredictionStore store;
        PredictionController predictions(&project, &annotations, &store);
        AutoTrackRun run(&project, &annotations, &predictions);
        AutoTrackRun::Settings settings;
        settings.to = int(files.size()) - 1;
        settings.onlyClasses = QStringList{"person", "car", "truck", "bus", "bicycle", "motorcycle"};
        QElapsedTimer time;
        time.start();
        CHECK(run.start(settings, &error));
        CHECK(waitFor(&run, &AutoTrackRun::finished));
        int hits = 0, all = 0, extra = 0, switches = 0, keyframes = 0;
        QHash<int, int> last;
        for (int frame = 0; frame < files.size(); ++frame) {
            const QVector<AnnoShape> found = std::as_const(project).resolvedShapes(frame);
            QSet<int> used;
            for (const Truth &t : truth.value(frame)) {
                ++all;
                int best = -1;
                double most = 0.5;
                for (int i = 0; i < found.size(); ++i) {
                    const double fits = iou(found.at(i).boundingRect(), t.rect);
                    if (!used.contains(i) && fits > most) {
                        most = fits;
                        best = i;
                    }
                }
                if (best < 0)
                    continue;
                used.insert(best);
                ++hits;
                const int track = found.at(best).trackId();
                switches += last.contains(t.track) && last.value(t.track) != track ? 1 : 0;
                last.insert(t.track, track);
            }
            extra += int(found.size() - used.size());
        }
        for (const AnnoTrack &track : project.tracks().tracks())
            keyframes += track.keyframeCount();
        std::printf("   %s: %d frames in %lld s, %d true tracks, %d found with %d keyframes; %.0f%% of %d boxes found, %d others, %d changes of track\n",
                    video, int(files.size()), time.elapsed() / 1000, int(tracks.size()), project.tracks().trackCount(), keyframes,
                    100.0 * hits / std::max(1, all), all, extra, switches);
        // All four are told. D-FINE S finds next to nothing on the last two, as the guide
        // says; what is checked there is only that tracks do not jump between objects.
        const bool isWeak = QLatin1String(video) == QLatin1String("dvZBYnphN2BwdMKBc") || QLatin1String(video) == QLatin1String("YnfPeH8i2uBWmsSd2");
        CHECK(switches * 20 < all && (isWeak || hits > 0.5 * all));
    }
}

#include "following.inc"
#include "livetrack.inc"
#include "partwise.inc"

// More of what is shown, with OWLv2.
static void testAlike()
{
    std::printf("-- more like this one\n");
    const QString id = firstHere({"owlv2-base-int8", "owlv2-base"});
    if (id.isEmpty())
        return;
    // Four red balls and three green boxes on a table, and one ball on a second image.
    cv::Mat image(700, 1000, CV_8UC3, cv::Scalar(150, 170, 190));
    cv::rectangle(image, cv::Rect(0, 350, 1000, 350), cv::Scalar(70, 100, 140), cv::FILLED);
    cv::Mat second = image.clone();
    QVector<QRectF> balls, boxes;
    const auto ball = [](cv::Mat &on, int x, int y, int r) {
        cv::circle(on, {x, y}, r, cv::Scalar(40, 30, 200), cv::FILLED, cv::LINE_AA);
        cv::circle(on, {x - r / 3, y - r / 3}, r / 5, cv::Scalar(150, 140, 240), cv::FILLED, cv::LINE_AA);
        return QRectF(x - r, y - r, 2 * r, 2 * r);
    };
    for (const auto &[x, y, r] : {std::tuple(150, 330, 80), std::tuple(420, 520, 70), std::tuple(700, 300, 60), std::tuple(880, 560, 75)})
        balls.append(ball(image, x, y, r));
    for (const cv::Rect &box : {cv::Rect(270, 240, 110, 140), cv::Rect(560, 480, 130, 110), cv::Rect(100, 520, 120, 100)}) {
        cv::rectangle(image, box, cv::Scalar(60, 150, 50), cv::FILLED);
        cv::rectangle(image, box, cv::Scalar(30, 90, 25), 4);
        boxes.append(QRectF(box.x, box.y, box.width, box.height));
    }
    const QRectF alone = ball(second, 500, 400, 85);

    const ModelManager &manager = ModelManager::instance();
    ExampleDetector detector;
    QString error;
    QElapsedTimer timer;
    timer.start();
    CHECK(detector.load(*manager.registry().model(id), manager.localPath(id), {}, &error));
    std::printf("   loaded in %.1f s %s\n", timer.elapsed() / 1000.0, qPrintable(error));
    DetectorOptions options;
    options.confidenceThreshold = 0.35f;
    CHECK(detector.detect(image, options, &error).isEmpty() && error.contains("example"));
    DetectionExample example;
    example.image = image;
    example.box = balls[0];
    example.className = "ball";
    options.examples = {example};
    timer.restart();
    error.clear();
    const auto count = [](const QVector<Detection> &found, const QVector<QRectF> &wanted) {
        int hits = 0;
        for (const QRectF &box : wanted)
            hits += std::any_of(found.begin(), found.end(), [&box](const Detection &one) { return iou(one.box, box) > 0.6; }) ? 1 : 0;
        return hits;
    };
    QVector<Detection> found = detector.detect(image, options, &error);
    std::printf("   %d found in %.1f s: %d of 4 balls, %d of 3 boxes. %s\n", int(found.size()), timer.elapsed() / 1000.0, count(found, balls), count(found, boxes),
                qPrintable(detector.warning()));
    for (const Detection &one : found.mid(0, 8))
        std::printf("     %.2f at %.0f %.0f, %.0f x %.0f\n", double(one.score), one.box.x(), one.box.y(), one.box.width(), one.box.height());
    CHECK(error.isEmpty() && count(found, balls) == 4 && count(found, boxes) == 0 && !found.isEmpty() && found[0].score > 0.95f && found[0].className == "ball");
    options.confidenceThreshold = 0.05f;
    found = detector.detect(second, options, &error);
    for (const Detection &one : found.mid(0, 5))
        std::printf("     alone on another image: %.2f at %.0f %.0f, %.0f x %.0f, right by %.2f\n", double(one.score), one.box.x(), one.box.y(), one.box.width(), one.box.height(), iou(one.box, alone));
    CHECK(!found.isEmpty() && iou(found[0].box, alone) > 0.6);
    // Boxes are no balls even when the bar is low, once that is said.
    DetectionExample counter = example;
    counter.box = boxes[0];
    counter.counter = true;
    options.examples = {example, counter};
    options.confidenceThreshold = 0.1f;
    found = detector.detect(image, options, &error);
    CHECK(count(found, balls) == 4 && count(found, boxes) == 0);

    // As the app does it: what is labelled already is not found again.
    QTemporaryDir folder;
    CHECK(cv::imwrite(folder.filePath("a.png").toStdString(), image) && cv::imwrite(folder.filePath("b.png").toStdString(), second));
    Project project;
    CHECK(project.openFolder(folder.path(), &error));
    FrameAnnotations labelled;
    labelled.addShape(AnnoShape::makeRect(balls[0], project.labelSchema().addClass("ball", Qt::red)));
    project.setAnnotations(0, labelled);
    PredictionStore store;
    AutoAnnotator annotator(&project, &store);
    annotator.setTask(ModelTask::ExampleDetection);
    CHECK(!annotator.runOnFrames({0, 1}, &error) && error.contains("example"));
    annotator.detectorOptions().examples = {example};
    annotator.detectorOptions().confidenceThreshold = 0.2f;
    QEventLoop loop;
    QString problem = "not run";
    QObject::connect(&annotator, &AutoAnnotator::finished, &loop, [&](int, int, const QString &why) {
        problem = why;
        loop.quit();
    });
    QTimer::singleShot(170000, &loop, &QEventLoop::quit);
    CHECK(annotator.runOnFrames({0, 1}, &error));
    loop.exec();
    CHECK(problem.isEmpty() && store.allPredictions(0).size() >= 3 && !store.allPredictions(1).isEmpty());
    for (const Prediction &one : store.allPredictions(0))
        CHECK(iou(one.box, balls[0]) < 0.5 && one.modelClassName == "ball");
}

int main(int argc, char **argv)
{
    OnnxSession::forbidTelemetry();
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName("PicAnnotateTests");
    QCoreApplication::setApplicationName("finders");
    QSettings().clear();
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const QStringList wanted = app.arguments().mid(1);
    const auto want = [&wanted](const char *name) { return wanted.isEmpty() || wanted.contains(QLatin1String(name)); };
    if (want("words")) testWordPieces();
    if (want("patch")) testPatch();
    if (want("same")) testSameResults();
    if (want("assign")) testAssign();
    if (want("linking")) testLinking();
    if (want("sam2")) testSam2();
    if (want("dfine")) testDfine();
    if (want("rfdetr")) testReadyRfDetr();
    if (want("runs")) testRuns();
    if (want("tracks")) testAutoTracks();
    if (want("text")) testFindByText();
    if (want("outline")) testMaskOutline();
    if (want("follow")) testSamVideo();
    if (want("followrun")) testFollowRun();
    if (want("live")) testLiveTrack();
    if (want("parts")) testPartwise();
    if (want("alike")) testAlike();
    if (want("sam3")) testSam3();
    if (wanted.value(0) == QLatin1String("follow-folder")) followFolder(wanted.value(1), wanted.value(2));
    if (wanted.value(0) == QLatin1String("follow-long")) followLong(wanted.mid(1));
    if (wanted.value(0) == QLatin1String("live-real")) liveReal(wanted.mid(1));
    if (wanted.contains("flirtracks")) testFlirTracks();
    // On a graphics card only when asked for: an old driver may freeze the screen.
    for (const ExecutionProvider provider : {ExecutionProvider::WebGpu, ExecutionProvider::Cuda}) {
        const QString card = QLatin1Char('-') + executionProviderToString(provider);
        if (wanted.contains("sam2" + card)) testSam2(provider);
        if (wanted.contains("dfine" + card)) testDfine(provider);
        if (wanted.contains("rfdetr" + card)) testReadyRfDetr(provider);
        if (wanted.contains("text" + card)) testFindByText(provider);
        if (wanted.contains("follow" + card)) testSamVideo(provider);
        if (wanted.contains("sam3" + card)) testSam3(provider);
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
