// Model tests: every bundled model, loaded from inside the executable (:/models)
// through the app's own classes, run on FLIR ADAS v2 colour images and scored
// against the dataset's ground truth.
#include "testpaths.h"
#include "ai/bundledmodels.h"
#include "ai/clipclassifier.h"
#include "ai/cudasetup.h"
#include "ai/gputrials.h"
#include "ai/graphicscards.h"
#include "ai/modelmanager.h"
#include "ai/modelregistry.h"
#include "ai/onnxsession.h"
#include "ai/paligemmamaskencoder.h"
#include "ai/samsegmenter.h"
#include "ai/yolodetector.h"
#include "trackers/objecttracker.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QResource>
#include <QSettings>
#include <QTimer>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/video/tracking.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static int g_checks = 0, g_failures = 0;
#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                \
        }                                                                              \
    } while (0)

static const QString kFlir = TestPaths::flir();

// Builds that are given to everyone leave out models whose licences do not allow it, and
// so may the computer that tests them. Everything else must be there.
static bool leftOut(const QString &modelId)
{
    if (!ModelManager::instance().localPath(modelId).isEmpty())
        return false;
    const bool allowed = modelId.startsWith("yolo") || modelId.startsWith("paligemma")
                         || (modelId.startsWith("mobile-sam") && qEnvironmentVariableIsSet("PICANNOTATE_TEST_FEW_MODELS"));
    CHECK(allowed);
    std::printf("   %s is not here: left out\n", qPrintable(modelId));
    return true;
}

// FLIR category -> COCO class name the models use.
static const QHash<QString, QString> kToCoco = {
    {"person", "person"}, {"bike", "bicycle"}, {"car", "car"}, {"motor", "motorcycle"},
    {"bus", "bus"}, {"truck", "truck"}, {"light", "traffic light"},
    {"hydrant", "fire hydrant"}, {"dog", "dog"}, {"train", "train"}};

struct Gt { QRectF box; QString cls; int track = -1; };
struct Frame { QString path; QVector<Gt> gts; bool night = false; };

static QVector<Frame> loadFlir(const QString &split, bool keepOrder)
{
    QFile f(kFlir + "/" + split + "/coco.json");
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    QHash<int, QString> catName;
    for (const QJsonValue &c : root["categories"].toArray())
        catName.insert(c["id"].toInt(), c["name"].toString());
    QMap<int, int> indexOfImage;
    QVector<Frame> frames;
    for (const QJsonValue &v : root["images"].toArray()) {
        indexOfImage.insert(v["id"].toInt(), frames.size());
        frames.append({kFlir + "/" + split + "/" + v["file_name"].toString(), {},
                       v["extra_info"].toObject()["hours"].toString() == "night"});
    }
    for (const QJsonValue &v : root["annotations"].toArray()) {
        const QString name = catName.value(v["category_id"].toInt());
        if (!kToCoco.contains(name))
            continue;
        const QJsonArray b = v["bbox"].toArray();
        frames[indexOfImage.value(v["image_id"].toInt())].gts.append(
            {QRectF(b[0].toDouble(), b[1].toDouble(), b[2].toDouble(), b[3].toDouble()),
             kToCoco.value(name), v["track_id"].toInt(-1)});
    }
    if (!keepOrder)
        std::sort(frames.begin(), frames.end(),
                  [](const Frame &a, const Frame &b) { return a.path < b.path; });
    return frames;
}

static double iou(const QRectF &a, const QRectF &b)
{
    const QRectF i = a.intersected(b);
    if (i.isEmpty())
        return 0.0;
    const double inter = i.width() * i.height();
    return inter / (a.width() * a.height() + b.width() * b.height() - inter);
}

static QVector<Frame> pickFrames(const QVector<Frame> &all, int count)
{
    // Spread across the split, frames with at least three objects worth scoring.
    QVector<Frame> picked;
    const int step = std::max(1, int(all.size() / (count * 2)));
    for (int i = 0; i < all.size() && picked.size() < count; i += step) {
        int big = 0;
        for (const Gt &g : all[i].gts)
            big += std::min(g.box.width(), g.box.height()) >= 24 ? 1 : 0;
        if (big >= 3)
            picked.append(all[i]);
    }
    return picked;
}

// ---------------------------------------------------------------------------

static void testEmbedding()
{
    std::printf("-- models compiled into the executable\n");
    const QStringList files = QDir(BundledModels::directory()).entryList(QDir::Files);
    qint64 total = 0;
    bool allRaw = true, zeroCopy = true;
    for (const QString &name : files) {
        const QString path = BundledModels::directory() + "/" + name;
        const QResource r(path);
        total += r.size();
        allRaw = allRaw && r.compressionAlgorithm() == QResource::NoCompression;
        const QByteArray bytes = BundledModels::bytes(path);
        zeroCopy = zeroCopy && bytes.constData() == reinterpret_cast<const char *>(r.data())
                   && bytes.size() == r.size();
    }
    std::printf("   %d files, %.1f MB: %s\n", int(files.size()), total / 1e6,
                qPrintable(files.join(", ")));
    CHECK(files.size() >= (qEnvironmentVariableIsSet("PICANNOTATE_TEST_FEW_MODELS") ? 9 : 11));   // more with YOLO and PaliGemma's masks
    CHECK(allRaw);
    CHECK(zeroCopy);

    // The catalogue resolves each bundled model to its built-in copy.
    ModelManager &manager = ModelManager::instance();
    int resolved = 0, there = 0;
    for (const QString &id : {"yolov8n", "yolov8s", "yolov8m", "yolo11n", "yolov8n-seg",
                              "yolov8s-seg", "yolo11n-seg", "mobile-sam-encoder",
                              "mobile-sam-decoder", "clip-vit-b32-image-int8",
                              "clip-vit-b32-text-int8", "paligemma-mask-encoder",
                              "ppocrv5-text-finder", "ppocrv5-text-reader-devanagari"}) {
        if (leftOut(id))
            continue;
        ++there;
        const QString path = manager.localPath(id);
        if (BundledModels::isEmbedded(path) && manager.isAvailable(id))
            ++resolved;
        else
            std::printf("   %s resolves to '%s'\n", qPrintable(id), qPrintable(path));
    }
    CHECK(resolved == there && there >= 4);
}

// Pictures for computers without the FLIR photos: bright shapes on a dark ground, each
// with its box. Good enough to compare two ways of running a model.
static QVector<QPair<cv::Mat, QVector<QRectF>>> drawn(int count)
{
    QVector<QPair<cv::Mat, QVector<QRectF>>> pictures;
    for (int i = 0; i < count; ++i) {
        cv::Mat image(600, 800, CV_8UC3, cv::Scalar(40 + 10 * i, 60, 50));
        const cv::Rect r(80 + 20 * i, 100, 180, 140);
        cv::rectangle(image, r, cv::Scalar(200, 220, 240), cv::FILLED);
        const cv::Point c(560 - 15 * i, 380);
        cv::ellipse(image, c, cv::Size(110, 80), 0, 0, 360, cv::Scalar(60, 90, 230), cv::FILLED);
        pictures.append({image, {QRectF(r.x, r.y, r.width, r.height), QRectF(c.x - 110, c.y - 80, 220, 160)}});
    }
    return pictures;
}

// The same network must find the same objects wherever it runs.
static void testYoloSame(const QVector<Frame> &frames, ExecutionProvider provider)
{
    std::printf("-- YOLO through ONNX Runtime (%s) against OpenCV\n",
                qPrintable(executionProviderDisplayName(provider)));
    ModelManager &manager = ModelManager::instance();
    for (const QString &id : {"yolov8n", "yolo11n", "yolov8s-seg"}) {
        if (leftOut(id))
            continue;
        const ModelSpec *spec = manager.registry().model(id);
        YoloDetector plain, other;
        plain.setProvider(ExecutionProvider::Cpu, true);
        other.setProvider(provider);
        QString error;
        const bool loaded = spec && plain.load(*spec, manager.localPath(id), {}, &error)
                            && other.load(*spec, manager.localPath(id), {}, &error);
        CHECK(loaded);
        if (!loaded) {
            std::printf("   %s: %s\n", qPrintable(id), qPrintable(error));
            continue;
        }
        CHECK(other.activeProvider() == provider);
        CHECK(other.note().isEmpty());
        if (!other.note().isEmpty())
            std::printf("   %s: %s\n", qPrintable(id), qPrintable(other.note()));
        int objects = 0, same = 0;
        qint64 plainMs = 0, otherMs = 0;
        // On drawn pictures there is nothing it knows, so everything it suspects counts.
        QVector<cv::Mat> images;
        for (int f = 0; f < frames.size() && f < 8; ++f)
            images << cv::imread(frames[f].path.toStdString());
        YoloDetector::Options options;
        if (images.isEmpty()) {
            options.confidenceThreshold = 0.004f;
            for (const auto &picture : drawn(6))
                images << picture.first;
        }
        for (const cv::Mat &image : std::as_const(images)) {
            QElapsedTimer t;
            t.start();
            const QVector<Detection> a = plain.detect(image, options, &error);
            plainMs += t.restart();
            const QVector<Detection> b = other.detect(image, options, &error);
            otherMs += t.elapsed();
            objects += a.size();
            for (const Detection &one : a) {
                for (const Detection &two : b) {
                    if (two.className == one.className && std::abs(two.score - one.score) < 0.03
                        && iou(two.box, one.box) > 0.9 && two.hasPolygon() == one.hasPolygon()) {
                        ++same;
                        break;
                    }
                }
            }
        }
        std::printf("   %-12s %d of %d objects the same; %lld ms with OpenCV, %lld ms with ONNX Runtime\n",
                    qPrintable(id), same, objects, plainMs, otherMs);
        CHECK(objects > 0 && same >= objects * 97 / 100);
    }
}

static void testYolo(const QVector<Frame> &frames)
{
    std::printf("-- YOLO on %d FLIR colour frames (recall/precision at IoU 0.5, same class)\n",
                int(frames.size()));
    if (frames.isEmpty())
        return;
    ModelManager &manager = ModelManager::instance();
    QMap<QString, double> recallOf;
    for (const QString &id : {"yolov8n", "yolov8s", "yolov8m", "yolo11n", "yolov8n-seg",
                              "yolov8s-seg", "yolo11n-seg"}) {
        if (leftOut(id))
            continue;
        const ModelSpec *spec = manager.registry().model(id);
        YoloDetector detector;
        QString error;
        QElapsedTimer loadTimer;
        loadTimer.start();
        const bool loaded = spec && detector.load(*spec, manager.localPath(id), {}, &error);
        const qint64 loadMs = loadTimer.elapsed();
        CHECK(loaded);
        if (!loaded) {
            std::printf("   %s: %s\n", qPrintable(id), qPrintable(error));
            continue;
        }
        int gtCount = 0, matched = 0, dets = 0, truePos = 0, withMask = 0;
        qint64 ms = 0;
        for (const Frame &frame : frames) {
            const cv::Mat image = cv::imread(frame.path.toStdString());
            QElapsedTimer t;
            t.start();
            const QVector<Detection> found = detector.detect(image, YoloDetector::Options{}, &error);
            ms += t.elapsed();
            QVector<bool> used(found.size(), false);
            for (const Gt &g : frame.gts) {
                if (std::min(g.box.width(), g.box.height()) < 24)
                    continue;
                ++gtCount;
                int best = -1;
                double bestIou = 0.5;
                for (int i = 0; i < found.size(); ++i) {
                    if (!used[i] && found[i].className == g.cls && iou(found[i].box, g.box) >= bestIou) {
                        bestIou = iou(found[i].box, g.box);
                        best = i;
                    }
                }
                if (best >= 0) {
                    used[best] = true;
                    ++matched;
                }
            }
            for (int i = 0; i < found.size(); ++i) {
                withMask += found[i].hasPolygon() ? 1 : 0;
                if (std::min(found[i].box.width(), found[i].box.height()) < 24)
                    continue;
                bool known = false;
                for (const QString &c : kToCoco)
                    known = known || c == found[i].className;
                if (!known)
                    continue;
                ++dets;
                truePos += used[i] ? 1 : 0;
            }
        }
        const double recall = gtCount ? double(matched) / gtCount : 0.0;
        const double precision = dets ? double(truePos) / dets : 0.0;
        recallOf.insert(id, recall);
        std::printf("   %-12s recall %.2f  precision %.2f  %4lld ms/frame  load %4lld ms%s\n",
                    qPrintable(id), recall, precision, ms / std::max(1, int(frames.size())),
                    loadMs, detector.producesMasks()
                        ? qPrintable(QStringLiteral("  (%1 masks)").arg(withMask)) : "");
        CHECK(recall > 0.3 && precision > 0.5);
        CHECK(detector.producesMasks() == id.endsWith("-seg"));
        if (detector.producesMasks())
            CHECK(withMask > 0);
    }
    CHECK(recallOf.value("yolov8m") >= recallOf.value("yolov8n"));
}

static void testSam(const QVector<Frame> &frames, ExecutionProvider provider)
{
    if (leftOut("mobile-sam-encoder") || leftOut("mobile-sam-decoder"))
        return;
    std::printf("-- MobileSAM, box prompts from ground truth (%s)\n",
                qPrintable(executionProviderDisplayName(provider)));
    SamSegmenter sam;
    SamSegmenter::Config config;
    config.encoderId = "mobile-sam-encoder";
    config.encoderPath = ModelManager::instance().localPath("mobile-sam-encoder");
    config.decoderId = "mobile-sam-decoder";
    config.decoderPath = ModelManager::instance().localPath("mobile-sam-decoder");
    config.provider = provider;
    QString error;
    const bool loaded = sam.load(config, &error);
    CHECK(loaded);
    if (!loaded) {
        std::printf("   %s\n", qPrintable(error));
        return;
    }
    std::printf("   running on: %s\n", qPrintable(executionProviderDisplayName(sam.activeProvider())));
    CHECK(sam.activeProvider() == provider);
    QVector<double> ious;
    qint64 encodeMs = 0, decodeMs = 0;
    int images = 0;
    if (frames.isEmpty()) {
        for (const auto &[image, boxes] : drawn(4)) {
            QElapsedTimer t;
            t.start();
            CHECK(sam.setImage(image, &error));
            encodeMs += t.restart();
            for (const QRectF &box : boxes) {
                SamSegmenter::Prompt prompt;
                prompt.box = box.adjusted(-6, -6, 6, 6);
                const auto result = sam.segment(prompt, 1.5, &error);
                CHECK(result && result->isValid() && iou(result->box, box) > 0.85);
            }
        }
        std::printf("   drawn shapes; encode %lld ms/image\n", encodeMs / 4);
        return;
    }
    for (const Frame &frame : frames) {
        if (images == 6)
            break;
        const cv::Mat image = cv::imread(frame.path.toStdString());
        QElapsedTimer t;
        t.start();
        if (!sam.setImage(image, &error)) {
            std::printf("   %s\n", qPrintable(error));
            CHECK(false);
            return;
        }
        encodeMs += t.elapsed();
        ++images;
        for (const Gt &g : frame.gts) {
            if ((g.cls != "person" && g.cls != "car") || std::min(g.box.width(), g.box.height()) < 40)
                continue;
            SamSegmenter::Prompt prompt;
            prompt.box = g.box;
            t.restart();
            const auto result = sam.segment(prompt, 1.5, &error);
            decodeMs += t.elapsed();
            ious.append(result && result->isValid() ? iou(result->box, g.box) : 0.0);
        }
    }
    std::sort(ious.begin(), ious.end());
    const double median = ious.isEmpty() ? 0.0 : ious[ious.size() / 2];
    std::printf("   after the first runs: %s\n",
                qPrintable(executionProviderDisplayName(sam.activeProvider())));
    std::printf("   %d masks; mask-box IoU with ground truth: median %.2f, worst %.2f; "
                "encode %lld ms/image, decode %lld ms/mask\n",
                int(ious.size()), median, ious.isEmpty() ? 0.0 : ious.first(),
                encodeMs / std::max(1, images), decodeMs / std::max(1, int(ious.size())));
    CHECK(ious.size() >= 10 && median > 0.75);
}

// What CLIP gets to see of a large region: all of it, not a pixel here and there.
static void testClipSees()
{
    std::printf("-- a large image as CLIP sees it\n");
    cv::Mat lines(2240, 2240, CV_8UC3, cv::Scalar(0, 0, 0));
    for (int x = 0; x < lines.cols; x += 10)
        lines(cv::Rect(x, 0, 1, lines.rows)).setTo(cv::Scalar(255, 255, 255));   // a tenth of it is white
    const cv::Mat seen = ClipClassifier::fitted(lines);
    CHECK(seen.size() == cv::Size(224, 224) && std::fabs(cv::mean(seen)[0] - 25.5) < 3.0);
    // Up to twice the size it is the training's own way, unchanged.
    cv::Mat small(300, 448, CV_8UC3), plain;
    cv::randu(small, 0, 255);
    cv::resize(small, plain, cv::Size(224, 224), 0, 0, cv::INTER_CUBIC);
    CHECK(cv::norm(ClipClassifier::fitted(small), plain, cv::NORM_INF) == 0.0);
}

static void testClip(const QVector<Frame> &frames, ExecutionProvider provider)
{
    std::printf("-- CLIP ViT-B/32 int8, classifying ground-truth crops (%s)\n",
                qPrintable(executionProviderDisplayName(provider)));
    ClipClassifier clip;
    ClipClassifier::Config config;
    config.imagePath = ModelManager::instance().localPath("clip-vit-b32-image-int8");
    config.textPath = ModelManager::instance().localPath("clip-vit-b32-text-int8");
    config.provider = provider;
    config.tokenizerDirectories = {BundledModels::directory()};
    QString error;
    const bool loaded = clip.load(config, &error);
    CHECK(loaded);
    if (!loaded) {
        std::printf("   %s\n", qPrintable(error));
        return;
    }
    std::printf("   running on: %s\n", qPrintable(executionProviderDisplayName(clip.activeProvider())));
    CHECK(clip.activeProvider() == ExecutionProvider::Cpu);   // int8 stays off graphics cards
    if (frames.isEmpty())
        return;
    QVector<ClipClassifier::Candidate> candidates;
    const QStringList names = {"person", "bicycle", "car", "motorcycle", "bus", "truck",
                               "traffic light", "fire hydrant"};
    for (int i = 0; i < names.size(); ++i)
        candidates.append({i, names[i]});
    CHECK(clip.setCandidates(candidates, &error));
    int total = 0, correct = 0;
    QMap<QString, QPair<int, int>> perClass;
    QMap<QString, int> confusions;
    QMap<QString, QPair<int, int>> buckets;
    QMap<QString, QPair<int, int>> variantScore;
    qint64 ms = 0;
    for (const Frame &frame : frames) {
        const cv::Mat image = cv::imread(frame.path.toStdString());
        for (const Gt &g : frame.gts) {
            if (!names.contains(g.cls) || std::min(g.box.width(), g.box.height()) < 40)
                continue;
            QElapsedTimer t;
            t.start();
            const QVector<ClipClassifier::Score> scores = clip.classifyRegion(image, g.box, &error);
            ms += t.elapsed();
            const bool right = !scores.isEmpty() && scores.first().className == g.cls;
            {
                // The same object prepared three other ways, through classifyCrop().
                const cv::Rect r = cv::Rect(int(g.box.x()), int(g.box.y()), int(g.box.width()),
                                            int(g.box.height())) & cv::Rect(0, 0, image.cols, image.rows);
                const cv::Mat tight = image(r).clone();
                const int side = std::max(tight.cols, tight.rows);
                cv::Mat padded(side, side, tight.type(), cv::Scalar(104, 117, 123));   // CLIP mean, BGR
                tight.copyTo(padded(cv::Rect((side - tight.cols) / 2, (side - tight.rows) / 2,
                                             tight.cols, tight.rows)));
                const int shortSide = std::min(tight.cols, tight.rows);
                const cv::Mat centre = tight(cv::Rect((tight.cols - shortSide) / 2,
                                                      (tight.rows - shortSide) / 2, shortSide, shortSide));
                const QList<QPair<QString, cv::Mat>> variants = {
                    {"tight, stretched", tight}, {"tight, padded square", padded},
                    {"centre crop", centre}};
                for (const auto &variant : variants) {
                    const auto vs = clip.classifyCrop(variant.second, &error);
                    variantScore[variant.first].first += !vs.isEmpty() && vs.first().className == g.cls;
                    variantScore[variant.first].second += 1;
                }
                variantScore["app: square + 15% context"].first += right;
                variantScore["app: square + 15% context"].second += 1;
            }
            if (!right && !scores.isEmpty())
                confusions[g.cls + " -> " + scores.first().className]++;
            ++total;
            correct += right ? 1 : 0;
            const double side = std::min(g.box.width(), g.box.height());
            const QString bucket = QStringLiteral("%1, %2 px").arg(frame.night ? "night" : "day",
                side < 80 ? "40-80" : side < 160 ? "80-160" : "160+");
            buckets[bucket].first += right ? 1 : 0;
            buckets[bucket].second += 1;
            perClass[g.cls].first += right ? 1 : 0;
            perClass[g.cls].second += 1;
        }
        if (total >= 400)
            break;
    }
    QStringList breakdown;
    for (auto it = perClass.cbegin(); it != perClass.cend(); ++it)
        breakdown << QStringLiteral("%1 %2/%3").arg(it.key()).arg(it->first).arg(it->second);
    std::printf("   top-1 accuracy %.2f over %d crops (%s); %lld ms/crop\n",
                total ? double(correct) / total : 0.0, total, qPrintable(breakdown.join(", ")),
                ms / std::max(1, total));
    QStringList mixups;
    for (auto it = confusions.cbegin(); it != confusions.cend(); ++it)
        mixups << QStringLiteral("%1 x%2").arg(it.key()).arg(it.value());
    std::printf("   mistakes: %s\n", qPrintable(mixups.join(", ")));
    for (auto it = variantScore.cbegin(); it != variantScore.cend(); ++it)
        std::printf("   region as %-28s %.2f\n", qPrintable(it.key()),
                    double(it->first) / std::max(1, it->second));
    for (auto it = buckets.cbegin(); it != buckets.cend(); ++it)
        std::printf("   %-18s %3d/%3d = %.2f\n", qPrintable(it.key()), it->first, it->second,
                    double(it->first) / it->second);
    // Measured on these FLIR crops (day and night dashcam objects): about 0.54
    // for int8 ViT-B/32. This is a regression floor, not a target.
    CHECK(total >= 50 && double(correct) / total > 0.45);
}

// Follows one object through a clip with the app's tracker and returns the
// mean IoU with its ground-truth boxes (0 for frames where it was lost).
static double trackClip(ObjectTracker &tracker, const QVector<Frame> &clip, int track, int start,
                        int length, double *templateContrast)
{
    QRectF first;
    for (const Gt &g : clip[start].gts)
        if (g.track == track) first = g.box;
    const cv::Mat firstFrame = cv::imread(clip[start].path.toStdString());
    const QRect r = first.toRect() & QRect(0, 0, firstFrame.cols, firstFrame.rows);
    cv::Scalar mean, sd;
    cv::meanStdDev(firstFrame(cv::Rect(r.x(), r.y(), r.width(), r.height())), mean, sd);
    *templateContrast = std::max({sd[0], sd[1], sd[2]});
    QString error;
    if (!tracker.start(firstFrame, r, &error))
        return 0.0;
    QVector<double> ious;
    for (int i = start + 1; i < std::min(int(clip.size()), start + 1 + length); ++i) {
        QRectF truth;
        for (const Gt &g : clip[i].gts)
            if (g.track == track) truth = g.box;
        const auto result = tracker.update(cv::imread(clip[i].path.toStdString()));
        if (truth.isNull())
            break;   // the object left the annotations: stop scoring
        ious.append(result ? iou(QRectF(result->box), truth) : 0.0);
    }
    double total = 0;
    for (double v : ious) total += v;
    return ious.isEmpty() ? 0.0 : total / ious.size();
}

static void testNanoTrack()
{
    std::printf("-- NanoTrack (unpacked from the executable): longest car track in each FLIR video\n");
    QString error;
    const QString backbone = BundledModels::onDisk(":/models/nanotrack_backbone_sim.onnx", &error);
    const QString neckhead = BundledModels::onDisk(":/models/nanotrack_head_sim.onnx", &error);
    CHECK(!backbone.isEmpty() && !neckhead.isEmpty() && !BundledModels::isEmbedded(backbone));
    ObjectTracker tracker;
    CHECK(tracker.ensureInitialized(backbone, neckhead, &error));

    const QVector<Frame> frames = loadFlir("video_rgb_test", true);
    if (frames.isEmpty())
        return;
    QMap<QString, QVector<Frame>> videos;
    for (const Frame &f : frames)
        videos[f.path.section("-frame-", 0, 0)].append(f);
    QVector<double> means;
    for (auto it = videos.begin(); it != videos.end(); ++it) {
        QVector<Frame> &clip = it.value();
        std::sort(clip.begin(), clip.end(), [](const Frame &a, const Frame &b) { return a.path < b.path; });
        QHash<int, int> lengths;
        for (const Frame &f : clip)
            for (const Gt &g : f.gts)
                if (g.cls == "car" && std::min(g.box.width(), g.box.height()) >= 30)
                    lengths[g.track]++;
        int track = -1, longest = 0;
        for (auto l = lengths.cbegin(); l != lengths.cend(); ++l)
            if (l.value() > longest) { longest = l.value(); track = l.key(); }
        if (longest < 30)
            continue;
        int start = -1;
        for (int i = 0; i < clip.size() && start < 0; ++i)
            for (const Gt &g : clip[i].gts)
                if (g.track == track && std::min(g.box.width(), g.box.height()) >= 30) { start = i; break; }
        double contrast = 0;
        const double mean = trackClip(tracker, clip, track, start, 120, &contrast);
        // FLIR labels its colour video partly from the paired thermal camera,
        // so some objects are invisible in the colour frames (a car in pitch
        // darkness, contrast about 5): nothing can track those from colour.
        const bool visible = contrast >= 10.0;
        if (visible)
            means.append(mean);
        std::printf("   %-28s car %5d: template contrast %5.1f, mean IoU %.2f%s\n",
                    qPrintable(it.key().section('/', -1)), track, contrast, mean,
                    visible ? "" : "  (not visible in colour; not scored)");
    }
    std::sort(means.begin(), means.end());
    const double median = means.isEmpty() ? 0.0 : means[means.size() / 2];
    std::printf("   median over %d visible objects: %.2f\n", int(means.size()), median);
    CHECK(means.size() >= 4 && median > 0.5);
}

static void testPaliGemma()
{
    std::printf("-- PaliGemma mask encoder from the executable\n");
    if (leftOut("paligemma-mask-encoder"))
        return;
    PaliGemmaMaskEncoder encoder;
    QString error;
    CHECK(encoder.load(":/models/paligemma-mask-encoder.pgvq", &error));
    const QString base = TestPaths::data("mask_encoder_real");
    QFile maskFile(base + "/masks.f32"), codeFile(base + "/codes.json");
    if (!maskFile.open(QIODevice::ReadOnly) || !codeFile.open(QIODevice::ReadOnly))
        return;
    const QByteArray raw = maskFile.readAll();
    const QJsonArray expected = QJsonDocument::fromJson(codeFile.readAll()).array();
    int wrong = 0;
    for (int m = 0; m < expected.size(); ++m) {
        cv::Mat mask(64, 64, CV_32F);
        std::memcpy(mask.data, raw.constData() + m * 64 * 64 * 4, 64 * 64 * 4);
        const auto codes = encoder.encode(mask);
        for (int i = 0; i < 16; ++i)
            wrong += codes && codes->at(i) == expected[m].toArray()[i].toInt() ? 0 : 1;
    }
    std::printf("   %d of %d codes differ from the reference\n", wrong, int(expected.size()) * 16);
    CHECK(wrong == 0);
}

// Everything about graphics cards that needs none.
static void testGpuRules()
{
    std::printf("-- graphics cards: what is tried, kept and chosen (touches no card)\n");
    using State = GpuTrial::State;
    for (const GraphicsCard &card : GraphicsCards::list())
        std::printf("   this computer has %s\n", qPrintable(card.describe()));
    const QDate today(2026, 12, 23);
    const GraphicsCard old{"Old", GraphicsCard::Maker::Intel, "30.0", QDate(2022, 5, 18)};
    const GraphicsCard recent{"New", GraphicsCard::Maker::Nvidia, "610.1", QDate(2026, 11, 2)};
    const GraphicsCard undated{"Linux", GraphicsCard::Maker::Amd, "Linux 6.14", QDate()};
    CHECK(GraphicsCards::risk({old, recent}, today).contains("May 2022"));
    CHECK(GraphicsCards::risk({recent, undated}, today).isEmpty() && GraphicsCards::risk({}, today).isEmpty());
    GraphicsCard updated = old;
    updated.driver = "32.0";
    CHECK(GraphicsCards::fingerprint({old, recent}) == GraphicsCards::fingerprint({recent, old}));
    CHECK(GraphicsCards::fingerprint({old}) != GraphicsCards::fingerprint({updated}));
    CHECK(executionProviderFromString("directml") == ExecutionProvider::WebGpu);   // settings of earlier versions

    // Nothing about its use leaves the computer: the switch is on once a model was loaded.
    qunsetenv("ORT_DISABLE_TELEMETRY");
    OnnxSession::forbidTelemetry();
    CHECK(qgetenv("ORT_DISABLE_TELEMETRY") == "1");

    // What the other process says.
    const auto read = [](const char *text, bool crashed = false) { return GpuTrials::fromOutput(text, crashed); };
    CHECK(read("Dawn says hello\n{\"works\":true,\"processor_ms\":900,\"card_ms\":100}\n").state == State::Works);
    CHECK(read("{\"works\":true,\"processor_ms\":100,\"card_ms\":95}").state == State::Slower);
    CHECK(read("{\"works\":true,\"processor_ms\":120,\"card_ms\":100}").state == State::Slower);   // by chance, perhaps
    CHECK(read("{\"works\":true,\"processor_ms\":130,\"card_ms\":100}").state == State::Works);
    CHECK(read("{\"works\":false,\"reason\":\"no card\"}").reason == "no card");
    CHECK(read("", true).state == State::Failed && read("", true).reason.contains("driver"));
    CHECK(read("half a line {", false).state == State::Failed);

    // A folder with a library that is none: there is a part, but it cannot be used.
    QTemporaryDir folder;
    const auto place = [&folder](const QString &name) {
#if defined(Q_OS_WIN)
        const QString file = "onnxruntime_providers_" + name + ".dll";
#elif defined(Q_OS_MACOS)
        const QString file = "libonnxruntime_providers_" + name + ".dylib";
#else
        const QString file = "libonnxruntime_providers_" + name + ".so";
#endif
        QDir(folder.path()).mkpath(name);
        QFile out(folder.filePath(name + "/" + file));
        CHECK(out.open(QIODevice::WriteOnly) && out.write("nothing") > 0);
    };
    qputenv("PICANNOTATE_GPU_DIR", QFile::encodeName(folder.path()));
    CHECK(OnnxSession::availableProviders() == QList<ExecutionProvider>{ExecutionProvider::Cpu});
    place("webgpu");
    CHECK(OnnxSession::availableProviders() == QList<ExecutionProvider>({ExecutionProvider::Cpu, ExecutionProvider::WebGpu}));
    ModelManager &manager = ModelManager::instance();
    OnnxSession session;
    QString error;
    CHECK(session.load(manager.localPath("ppocrv5-text-finder"), ExecutionProvider::WebGpu, &error));
    CHECK(session.activeProvider() == ExecutionProvider::Cpu && !session.fallbackReason().isEmpty());
    std::printf("   a broken part: %s\n", qPrintable(session.fallbackReason()));
    place("cuda");

    // Which one is used, by what is known about each.
    const auto know = [](ExecutionProvider provider, State state) {
        GpuTrial trial;
        trial.state = state;
        trial.processorMs = 100;
        trial.cardMs = state == State::Works ? 20 : 120;
        GpuTrials::record(provider, trial);
    };
    const auto Cpu = ExecutionProvider::Cpu, WebGpu = ExecutionProvider::WebGpu, Cuda = ExecutionProvider::Cuda;
    manager.setProviderChoice("auto");
    GpuTrials::forget(WebGpu);
    GpuTrials::forget(Cuda);
    CHECK(manager.preferredProvider() == Cpu);            // not tried: not touched
    know(WebGpu, State::Works);
    CHECK(manager.preferredProvider() == WebGpu);
    know(Cuda, State::Works);
    CHECK(manager.preferredProvider() == Cuda);           // the faster one
    know(Cuda, State::Failed);
    CHECK(manager.preferredProvider() == WebGpu);
    know(WebGpu, State::Slower);
    CHECK(manager.preferredProvider() == Cpu);
    manager.setProviderChoice("webgpu");
    CHECK(manager.preferredProvider() == WebGpu);         // asked for, though slower
    know(WebGpu, State::Interrupted);
    CHECK(manager.preferredProvider() == Cpu);            // it took the computer down
    know(WebGpu, State::Works);
    manager.setProviderChoice("cpu");
    CHECK(manager.preferredProvider() == Cpu && manager.providerChoice() == "cpu");
    QSettings().setValue("ai/executionProvider", "nonsense");
    CHECK(manager.providerChoice() == "auto");
    QSettings().setValue("ai/gpu/webgpu/cards", "another card");
    CHECK(GpuTrials::result(WebGpu).state == State::NotTried);   // a new driver: tried again

    // The trial beside the program: one that works, one that crashes, one that hangs.
    GpuTrials &trials = GpuTrials::instance();
    int changes = 0;
    QObject::connect(&manager, &ModelManager::preferredProviderChanged, &manager, [&changes] { ++changes; });
    const auto tryWith = [&trials](const char *behaviour, int limit) {
        trials.setCommand(QCoreApplication::applicationFilePath(), {"--stand-in", behaviour}, limit);
        QEventLoop loop;
        QObject::connect(&trials, &GpuTrials::finished, &loop, &QEventLoop::quit);
        trials.start(ExecutionProvider::WebGpu);
        CHECK(trials.isRunning() && GpuTrials::result(ExecutionProvider::WebGpu).state == GpuTrial::State::Interrupted);
        loop.exec();
        const GpuTrial trial = GpuTrials::result(ExecutionProvider::WebGpu);
        std::printf("   %s: %s\n", behaviour, qPrintable(GpuTrials::describe(ExecutionProvider::WebGpu, trial)));
        return trial;
    };
    manager.setProviderChoice("auto");
    CHECK(tryWith("works", 20000).state == State::Works && manager.preferredProvider() == WebGpu && changes == 1);
    CHECK(tryWith("crashes", 20000).state == State::Failed && manager.preferredProvider() == Cpu && changes == 2);
    const GpuTrial hung = tryWith("hangs", 1500);
    CHECK(hung.state == State::Failed && hung.reason.contains("answer") && !trials.isRunning());
    // Whoever is told opens a large dataset at once, for longer than a trial may take. The limit
    // of the trial that is over must not count any more: the program crashed.
    {
        trials.setCommand(QCoreApplication::applicationFilePath(), {"--stand-in", "works"}, 2500);
        int ends = 0;
        QEventLoop loop;
        const auto told = QObject::connect(&trials, &GpuTrials::finished, &loop, [&] {
            if (++ends > 1)
                return;
            QEventLoop opening;
            QTimer::singleShot(4000, &opening, &QEventLoop::quit);
            opening.exec();
            loop.quit();
        });
        trials.start(ExecutionProvider::WebGpu);
        loop.exec();
        QObject::disconnect(told);
        CHECK(ends == 1 && GpuTrials::result(ExecutionProvider::WebGpu).state == State::Works);
    }
    // The program is closed during a trial: that says nothing about the card.
    const auto closeWith = [&trials](const GpuTrial &before) {
        if (before.state == State::NotTried)
            GpuTrials::forget(ExecutionProvider::WebGpu);
        else
            GpuTrials::record(ExecutionProvider::WebGpu, before);
        trials.setCommand(QCoreApplication::applicationFilePath(), {"--stand-in", "hangs"}, 20000);
        trials.start(ExecutionProvider::WebGpu);
        CHECK(trials.isRunning() && GpuTrials::result(ExecutionProvider::WebGpu).state == State::Interrupted);
        trials.giveUp();
        CHECK(!trials.isRunning());
        return GpuTrials::result(ExecutionProvider::WebGpu);
    };
    CHECK(closeWith(GpuTrial()).state == State::NotTried);
    GpuTrial good;
    good.state = State::Works;
    good.processorMs = 100;
    good.cardMs = 20;
    CHECK(closeWith(good).state == State::Works && GpuTrials::result(WebGpu).cardMs == 20);
    trials.setCommand(folder.filePath("missing"), {}, 1000);
    trials.start(WebGpu);
    // Some systems say at once that there is no such program, others a moment later.
    QElapsedTimer waited;
    waited.start();
    while (trials.isRunning() && waited.elapsed() < 10000)
        QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 100);
    CHECK(!trials.isRunning() && GpuTrials::result(WebGpu).state == State::Failed);
    trials.setCommand(QString(), {}, 1000);
    trials.start(WebGpu);
    CHECK(!trials.isRunning());   // nothing to start it with

    GpuTrials::forget(WebGpu);
    GpuTrials::forget(Cuda);
    qunsetenv("PICANNOTATE_GPU_DIR");
}

// The user's own models: a file that people may write in by hand.
static void testRegistry()
{
    std::printf("-- the list of the user's own models\n");
    QStandardPaths::setTestModeEnabled(true);
    const QString path = ModelRegistry::userCatalogPath();
    const auto clear = [&path] {
        QDir folder = QFileInfo(path).absoluteDir();
        for (const QString &name : folder.entryList({"custom-models.json*"}, QDir::Files))
            folder.remove(name);
    };
    clear();
    ModelRegistry registry;
    const ModelSpec first = registry.modelsForTask(ModelTask::Detection).value(0), second = registry.modelsForTask(ModelTask::Detection).value(1);
    CHECK(!first.id.isEmpty() && !second.id.isEmpty() && !registry.isUserModel(first.id));

    // Own ones in place of two that come with the program, and one more. Removing one brings back
    // only the one that it stood for.
    QString error;
    ModelSpec mine = first, too = second, other = first;
    mine.displayName = "my first";
    too.displayName = "my second";
    other.id = "quite-another";
    CHECK(registry.addUserModel(mine, &error) && registry.addUserModel(too, &error) && registry.addUserModel(other, &error));
    CHECK(registry.model(first.id)->displayName == "my first" && registry.removeUserModel(first.id, &error));
    CHECK(registry.model(first.id)->displayName == first.displayName && !registry.isUserModel(first.id));
    CHECK(registry.model(second.id)->displayName == "my second" && registry.isUserModel(second.id));
    CHECK(registry.removeUserModel(other.id, &error) && !registry.model(other.id));
    registry.reload();                               // as after a restart
    CHECK(registry.model(second.id)->displayName == "my second" && registry.isUserModel(second.id));
    CHECK(registry.userCatalogProblem().isEmpty());

    // A comma that is missing: it is said, and what is in the file is not lost with the next model.
    const auto put = [&path](const QByteArray &text) {
        QFile file(path);
        CHECK(file.open(QIODevice::WriteOnly) && file.write(text) == text.size());
    };
    const QByteArray broken = "{\"models\": [\n  {\"id\": \"a\"\n   \"fileName\": \"a.onnx\"}\n]}\n";
    put(broken);
    registry.reload();
    std::printf("   %s\n", qPrintable(registry.userCatalogProblem()));
    CHECK(registry.userCatalogProblem().contains("line ") && !registry.isUserModel("a") && registry.model(first.id));
    CHECK(!QFile::exists(path + ".bak") && registry.addUserModel(other, &error) && registry.userCatalogProblem().isEmpty());
    QFile kept(path + ".bak");
    CHECK(kept.open(QIODevice::ReadOnly) && kept.readAll() == broken);
    registry.reload();
    CHECK(registry.isUserModel(other.id) && registry.userCatalogProblem().isEmpty());
    // One model of two is no model: the other is there, and the file is kept once more.
    put("{\"models\": [{\"id\": \"a\", \"fileName\": \"a.onnx\"}, {\"fileName\": \"b.onnx\"}]}");
    registry.reload();
    CHECK(registry.isUserModel("a") && !registry.userCatalogProblem().isEmpty());
    CHECK(registry.removeUserModel("a", &error) && QFile::exists(path + ".bak2"));
    clear();
    QStandardPaths::setTestModeEnabled(false);
}

// The model that is chosen for a task stays that one, also when it was the one in use by itself.
static void testChoice()
{
    std::printf("-- choosing a model that is in use already\n");
    ModelManager &manager = ModelManager::instance();
    const ModelTask task = ModelTask::Detection;
    const QString before = manager.isSelectionChosen(task) ? manager.selectedModelId(task) : QString();
    manager.setSelectedModelId(task, QString());
    const QString byItself = manager.selectedModelId(task);
    CHECK(!byItself.isEmpty() && !manager.isSelectionChosen(task));
    int changes = 0;
    const auto link = QObject::connect(&manager, &ModelManager::selectionChanged, &manager, [&changes] { ++changes; });
    manager.setSelectedModelId(task, byItself);
    CHECK(manager.isSelectionChosen(task) && manager.selectedModelId(task) == byItself && changes == 0);   // nothing is loaded anew
    QObject::disconnect(link);
    manager.setSelectedModelId(task, before);
}

// The trial as the other process does it, with the processor in the card's place.
static void testTrialItself()
{
    std::printf("-- the trial of a card, on the processor: ");
    CHECK(GpuTrials::run(ExecutionProvider::Cpu) == 0);
}

// Fetching CUDA, without the 1 GB: who is offered it, what is fetched, and unpacking.
void testCudaSetup()
{
    std::printf("CUDA setup\n");
    CHECK(qAbs(CudaSetup::nvidiaDriver("32.0.16.1017") - 610.17) < 0.001);
    CHECK(qAbs(CudaSetup::nvidiaDriver("31.0.15.7680") - 576.80) < 0.001);
    CHECK(qAbs(CudaSetup::nvidiaDriver("32.0.15.8") - 500.08) < 0.001);
    CHECK(qAbs(CudaSetup::nvidiaDriver("610.43.02") - 610.43) < 0.001);
    CHECK(CudaSetup::nvidiaDriver("") == 0.0);

    const CudaSetup::Package one{"a", "https://example.org/a", "00", 1};
    CHECK(CudaSetup::obstacle(true, "32.0.16.1017", false, {one}).isEmpty());
    CHECK(CudaSetup::obstacle(true, "610.43.02", false, {one}).isEmpty());
    CHECK(CudaSetup::obstacle(true, "", false, {one}).isEmpty());                  // unknown: the trial decides
    CHECK(CudaSetup::obstacle(true, "31.0.15.7680", false, {one}).contains("576.80"));   // too old
    CHECK(!CudaSetup::obstacle(true, "610.43.02", true, {one}).isEmpty());         // there already
    CHECK(!CudaSetup::obstacle(true, "610.43.02", false, {}).isEmpty());           // a Mac
    CHECK(!CudaSetup::obstacle(false, "", false, {one}).isEmpty());

    const QVector<CudaSetup::Package> packages = CudaSetup::packages();
#ifdef Q_OS_MACOS
    CHECK(packages.isEmpty());
#else
    CHECK(packages.size() == 5 && packages.first().name.startsWith("cuda_ep_"));
    CHECK(CudaSetup::downloadBytes() > 900000000 && CudaSetup::downloadBytes() < 1500000000);
#endif
    for (const CudaSetup::Package &package : packages) {
        CHECK(package.url.startsWith("https://") && package.url.endsWith(package.name));
        CHECK(package.sha256.size() == 64 && package.bytes > 0);
    }
    CHECK(QFileInfo(CudaSetup::folder()).fileName() == "cuda");

    QTemporaryDir folder;
    const QString wheel = folder.filePath("nvidia_cublas-13.0-py3-none-any.whl"), target = folder.filePath("cuda");
    QFile file(wheel);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(QByteArray::fromBase64(
        "UEsDBBQAAAAIAAAAIVy8mIChCQAAAAcAAAAcAAAAbnZpZGlhL3gvYmluL2N1YmxhczY0XzEzLmRsbMvJTCpKLKoEAFBLAwQUAAAA"
        "CAAAACFcvJiAoQkAAAAHAAAAHAAAAG52aWRpYS94L2xpYi9saWJjdWJsYXMuc28uMTPLyUwqSiyqBABQSwMEFAAAAAgAAAAhXJgw"
        "FXcGAAAABAAAABkAAABudmlkaWEveC9pbmNsdWRlL2N1Ymxhcy5oS85PSQUAUEsDBBQAAAAIAAAAIVxxP6KIBwAAAAUAAAAmAAAA"
        "bnZpZGlhX2N1Ymxhcy0xMy5kaXN0LWluZm8vTGljZW5zZS50eHQrSS3KLQYAUEsBAhQAFAAAAAgAAAAhXLyYgKEJAAAABwAAABwA"
        "AAAAAAAAAAAAAIABAAAAAG52aWRpYS94L2Jpbi9jdWJsYXM2NF8xMy5kbGxQSwECFAAUAAAACAAAACFcvJiAoQkAAAAHAAAAHAAA"
        "AAAAAAAAAAAAgAFDAAAAbnZpZGlhL3gvbGliL2xpYmN1Ymxhcy5zby4xM1BLAQIUABQAAAAIAAAAIVyYMBV3BgAAAAQAAAAZAAAA"
        "AAAAAAAAAACAAYYAAABudmlkaWEveC9pbmNsdWRlL2N1Ymxhcy5oUEsBAhQAFAAAAAgAAAAhXHE/oogHAAAABQAAACYAAAAAAAAA"
        "AAAAAIABwwAAAG52aWRpYV9jdWJsYXMtMTMuZGlzdC1pbmZvL0xpY2Vuc2UudHh0UEsFBgAAAAAEAAQALwEAAA4BAAAAAA=="));
    file.close();
    CHECK(QDir().mkpath(target));
    QString error;
    CHECK(CudaSetup::unpack(wheel, target, &error));
    if (!error.isEmpty())
        std::printf("   %s\n", qPrintable(error));
    const QStringList there = QDir(target).entryList(QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name);
    CHECK(there == QStringList({"cublas64_13.dll", "libcublas.so.13", "nvidia_cublas-License.txt"}));
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write("not a package") > 0);
    file.close();
    CHECK(!CudaSetup::unpack(wheel, target, &error) && !error.isEmpty());
    std::printf("   a broken package: %s\n", qPrintable(error));
}

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName("PicAnnotateTest");
    QCoreApplication::setApplicationName("mt");

    // In place of the process that tries a card; see testGpuRules().
    if (app.arguments().value(1) == "--stand-in") {
        const QString behaviour = app.arguments().value(2);
        if (behaviour == "works")
            std::printf("a library's own line\n{\"works\":true,\"processor_ms\":300,\"card_ms\":50}\n");
        else if (behaviour == "hangs")
            QThread::sleep(60);
        else
            std::_Exit(3);
        return 0;
    }

    // Tests to run: all by default, or the names given on the command line.
    QStringList wanted = app.arguments().mid(1);
    const auto want = [&wanted](const char *name) {
        // Old drivers freeze the screen: tests that use a card run only by name.
        const bool usesGpu = QLatin1String(name).endsWith(QLatin1String("-webgpu"))
                             || QLatin1String(name).endsWith(QLatin1String("-cuda"));
        return wanted.contains(QLatin1String(name)) || (wanted.isEmpty() && !usesGpu);
    };
    const QVector<Frame> frames = pickFrames(loadFlir("images_rgb_val", false), 40);
    if (want("gpu-rules")) testGpuRules();
    if (want("cuda-setup")) testCudaSetup();
    if (want("trial")) testTrialItself();
    if (want("registry")) testRegistry();
    if (want("choice")) testChoice();
    if (want("embed")) testEmbedding();
    if (want("yolo")) testYolo(frames);
    if (want("yolo-ort")) testYoloSame(frames, ExecutionProvider::Cpu);
    if (want("yolo-webgpu")) testYoloSame(frames, ExecutionProvider::WebGpu);
    if (want("yolo-cuda")) testYoloSame(frames, ExecutionProvider::Cuda);
    if (want("sam")) testSam(frames, ExecutionProvider::Cpu);
    if (want("sam-webgpu")) testSam(frames, ExecutionProvider::WebGpu);
    if (want("sam-cuda")) testSam(frames, ExecutionProvider::Cuda);
    if (want("clip-sees")) testClipSees();
    if (want("clip")) testClip(frames, ExecutionProvider::Cpu);
    if (want("clip-webgpu")) testClip(frames, ExecutionProvider::WebGpu);
    if (want("clip-cuda")) testClip(frames, ExecutionProvider::Cuda);
    if (want("track")) testNanoTrack();
    if (want("paligemma")) testPaliGemma();

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
