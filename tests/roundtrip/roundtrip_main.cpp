// Runtime checks against the real MinGW OpenCV: video seeking (B17), tracker
// re-find (B19) and the COCO round trip (B16).
#include "testpaths.h"
#include "core/annoshape.h"
#include "core/fileio.h"
#include "core/project.h"
#include "core/videoframesource.h"
#include "core/videotimes.h"
#include "io/cocoformat.h"
#include "io/datasetformat.h"
#include "trackers/objecttracker.h"

#include <QCoreApplication>
#include <QPolygonF>
#include <cstring>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QThread>

#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>
#include <opencv2/videoio/registry.hpp>

#include <algorithm>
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

// ---- B17: video frame N is the same picture however it is reached ----------

// A codec with frames that depend on others, as real videos have.
#ifdef Q_OS_MACOS
constexpr int kWriter = cv::CAP_AVFOUNDATION;
static const int kCodec = cv::VideoWriter::fourcc('a', 'v', 'c', '1');
#else
constexpr int kWriter = cv::CAP_FFMPEG;
static const int kCodec = cv::VideoWriter::fourcc('m', 'p', '4', 'v');
#endif

static constexpr int kBits = 10;
static constexpr int kBarWidth = 64;

static cv::Mat codedFrame(int index, cv::Size size)
{
    cv::Mat frame(size, CV_8UC3, cv::Scalar(0, 0, 0));
    for (int b = 0; b < kBits; ++b) {
        if (index & (1 << b))
            frame(cv::Rect(b * kBarWidth, 0, kBarWidth, size.height / 2)).setTo(cv::Scalar(255, 255, 255));
    }
    // Motion in the lower half so inter frames carry real content.
    cv::circle(frame, cv::Point((index * 7) % size.width, size.height * 3 / 4), 30,
               cv::Scalar(0, 180, 255), -1);
    return frame;
}

static int decodeFrame(const QImage &image)
{
    if (image.isNull())
        return -1;
    int value = 0;
    for (int b = 0; b < kBits; ++b) {
        const QColor c = image.pixelColor(b * kBarWidth + kBarWidth / 2, image.height() / 4);
        if (qGray(c.rgb()) > 128)
            value |= 1 << b;
    }
    return value;
}

static void testVideoSeek(const QString &root)
{
    std::printf("-- video seeking with the real FFmpeg plugin (B17)\n");
    std::printf("   videoio backends:");
    for (const cv::VideoCaptureAPIs api : cv::videoio_registry::getStreamBackends())
        std::printf(" %s", cv::videoio_registry::getBackendName(api).c_str());
    std::printf("\n");

    QDir().mkpath(root);
    const QString path = root + "/coded.mp4";
    const cv::Size size(640, 360);
    const int frames = 300;
    {
        cv::VideoWriter writer(FileIO::narrowPath(path), kWriter, kCodec, 25.0, size);
        CHECK(writer.isOpened());
        if (!writer.isOpened())
            return;
        for (int i = 0; i < frames; ++i)
            writer.write(codedFrame(i, size));
    }

    VideoFrameSource source;
    QString error;
    CHECK(source.openVideo(path, &error));
    if (!error.isEmpty())
        std::printf("   open error: %s\n", qPrintable(error));
    std::printf("   frameCount %d, fps %.2f\n", source.frameCount(), source.frameRate());
    CHECK(source.frameCount() == frames);

    // Sequential.
    int sequentialWrong = 0;
    for (int i = 0; i < source.frameCount(); ++i)
        sequentialWrong += decodeFrame(source.frameAt(i)) == i ? 0 : 1;
    std::printf("   sequential: %d wrong of %d\n", sequentialWrong, source.frameCount());
    CHECK(sequentialWrong == 0);

    // Random jumps, forwards and back, as soon as the index has got there...
    std::mt19937 rng(7);
    std::uniform_int_distribution<int> pick(0, frames - 1);
    int randomWrong = 0;
    QElapsedTimer timer;
    timer.start();
    for (int k = 0; k < 60; ++k) {
        const int i = pick(rng);
        while (!source.isReady(i))
            QThread::msleep(5);
        const int got = decodeFrame(source.frameAt(i));
        if (got != i) {
            ++randomWrong;
            std::printf("   jump to %d gave %d\n", i, got);
        }
    }
    std::printf("   60 random jumps: %d wrong, %lld ms\n", randomWrong, timer.elapsed());
    CHECK(randomWrong == 0);

    // ... and after it.
    for (int wait = 0; wait < 100 && !source.isIndexed(); ++wait)
        QThread::msleep(100);
    std::printf("   indexed: %s\n", source.isIndexed() ? "yes" : "no");
    CHECK(source.isIndexed());
    int indexedWrong = 0;
    for (int k = 0; k < 60; ++k) {
        const int i = pick(rng);
        indexedWrong += decodeFrame(source.frameAt(i)) == i ? 0 : 1;
    }
    std::printf("   60 random jumps after indexing: %d wrong\n", indexedWrong);
    CHECK(indexedWrong == 0);

    // Edges.
    CHECK(decodeFrame(source.frameAt(frames - 1)) == frames - 1);
    CHECK(decodeFrame(source.frameAt(0)) == 0);
    CHECK(source.frameAt(frames).isNull());
}

// A video whose frames do not come at even distances, and that says it has more than it has.
#include "unevenvideo.h"

static void testUnevenVideo(const QString &root)
{
#ifdef Q_OS_MACOS
    Q_UNUSED(root)
#else
    std::printf("-- a video with uneven times and a wrong number of frames\n");
    QDir().mkpath(root);
    const QString path = root + "/uneven.mp4";
    CHECK(UnevenVideo::write(path));
    using UnevenVideo::numberOn;

    // Most videos are even and say so in their table of times: no jump has to wait there.
    CHECK(!VideoTimes::evenFrames(path));
    const QString evenPath = root + "/even.mp4";
    CHECK(UnevenVideo::write(evenPath, true));
    const std::optional<VideoTimes::Even> even = VideoTimes::evenFrames(evenPath);
    CHECK(even && even->frames == UnevenVideo::kFrames && std::fabs(even->frameMs - 40.0) < 1e-6);
    {
        QString problem;
        VideoFrameSource at;
        CHECK(at.openVideo(evenPath, &problem) && at.isReady(250) && numberOn(at.frameAt(250)) == 250 && numberOn(at.frameAt(100)) == 100 && numberOn(at.frameAt(299)) == 299);
        while (!at.isIndexed())
            QThread::msleep(5);
        CHECK(numberOn(at.frameAt(180)) == 180 && numberOn(at.frameAt(181)) == 181);
    }
    // No video, and one that is cut off.
    CHECK(!VideoTimes::evenFrames(root + "/none.mp4"));
    {
        QFile whole(evenPath), part(root + "/part.mp4");
        CHECK(whole.open(QIODevice::ReadOnly) && part.open(QIODevice::WriteOnly) && part.write(whole.read(whole.size() - 700)) > 0);
        part.close();
        CHECK(!VideoTimes::evenFrames(root + "/part.mp4"));
    }

    // A jump right after opening gives nothing or the right picture, never another one.
    QString error;
    VideoFrameSource source;
    CHECK(source.openVideo(path, &error));
    CHECK(numberOn(source.frameAt(0)) == 0);
    const int early = numberOn(source.frameAt(250));
    CHECK(early == -1 || early == 250);
    std::printf("   says %d frames, a jump at once gave %d\n", source.frameCount(), early);
    CHECK(source.frameCount() == UnevenVideo::kFrames + UnevenVideo::kTooMany);
    for (int wait = 0; wait < 200 && !source.isIndexed(); ++wait)
        QThread::msleep(50);
    CHECK(source.isIndexed());
    int wrong = 0;
    for (int i : {250, 150, 199, 200, 201, 202, 299, 40, 101, 299, 5})
        wrong += numberOn(source.frameAt(i)) == i ? 0 : 1;
    CHECK(wrong == 0);
    // After one that is not there the first is still the first, and the next the next.
    CHECK(source.frameAt(UnevenVideo::kFrames + 2).isNull());
    CHECK(numberOn(source.frameAt(0)) == 0 && numberOn(source.frameAt(1)) == 1);
    CHECK(source.takeExactCount() && source.frameCount() == UnevenVideo::kFrames && source.statedFrameCount() == UnevenVideo::kFrames + UnevenVideo::kTooMany);

    // The project waits for the right picture, and opening it again finds the same video.
    Project p;
    CHECK(p.openVideo(path, &error));
    CHECK(numberOn(p.frameAt(250)) == 250);
    CHECK(p.goToFrame(UnevenVideo::kFrames + 1));
    for (int wait = 0; wait < 200 && !p.takeExactFrameCount(); ++wait)
        QThread::msleep(50);
    CHECK(p.frameCount() == UnevenVideo::kFrames && p.currentIndex() == UnevenVideo::kFrames - 1);
    p.annotationsAt(250).addShape(AnnoShape::makeRect(QRectF(1, 1, 20, 20), 0));
    CHECK(p.save(root + "/uneven.json", &error));
    Project q;
    const ProjectLoadResult read = q.loadProject(root + "/uneven.json");
    CHECK(read.ok && read.warnings.isEmpty() && q.annotationsAt(250).shapes().size() == 1);
#endif
}

// ---- B19: tracker follows, survives a short occlusion, re-finds ------------

static double iou(const QRect &a, const QRect &b)
{
    const QRect inter = a.intersected(b);
    if (inter.isEmpty())
        return 0.0;
    const double i = double(inter.width()) * inter.height();
    return i / (double(a.width()) * a.height() + double(b.width()) * b.height() - i);
}

static void testTracker()
{
    std::printf("-- NanoTrack on a synthetic sequence (B19)\n");
    const QString models = TestPaths::project(QStringLiteral("models/"));
    ObjectTracker tracker;
    QString error;
    const bool ready = tracker.ensureInitialized(models + "nanotrack_backbone_sim.onnx",
                                                 models + "nanotrack_head_sim.onnx", &error);
    CHECK(ready);
    if (!ready) {
        std::printf("   %s\n", qPrintable(error));
        return;
    }

    const cv::Size size(480, 360);
    cv::Mat background(size, CV_8UC3);
    cv::RNG noise(3);
    noise.fill(background, cv::RNG::UNIFORM, 60, 120);
    cv::GaussianBlur(background, background, cv::Size(7, 7), 0);

    cv::Mat target(60, 60, CV_8UC3);
    for (int y = 0; y < 60; ++y)
        for (int x = 0; x < 60; ++x)
            target.at<cv::Vec3b>(y, x) = ((x / 15 + y / 15) % 2) ? cv::Vec3b(20, 40, 230)
                                                                   : cv::Vec3b(240, 220, 30);

    const auto truth = [](int f) { return QRect(60 + 4 * f, 150 + (f % 10), 60, 60); };
    const auto frameAt = [&](int f, bool visible) {
        cv::Mat frame = background.clone();
        if (visible) {
            const QRect r = truth(f);
            target.copyTo(frame(cv::Rect(r.x(), r.y(), r.width(), r.height())));
        }
        return frame;
    };

    CHECK(tracker.start(frameAt(0, true), truth(0), &error));

    int followed = 0;
    for (int f = 1; f < 25; ++f) {
        const auto r = tracker.update(frameAt(f, true));
        if (r && iou(r->box, truth(f)) > 0.5)
            ++followed;
    }
    std::printf("   visible frames 1-24: followed on %d of 24\n", followed);
    CHECK(followed >= 22);

    int lostWhileHidden = 0;
    for (int f = 25; f < 30; ++f) {
        const auto r = tracker.update(frameAt(f, false));
        if (!r)
            ++lostWhileHidden;
        else
            std::printf("   hidden frame %d: box (%d,%d %dx%d) score %.2f%s\n", f, r->box.x(),
                        r->box.y(), r->box.width(), r->box.height(), r->score,
                        r->reacquired ? " re-found" : "");
    }
    std::printf("   hidden frames 25-29: reported lost on %d of 5\n", lostWhileHidden);
    CHECK(lostWhileHidden == 5);

    int refound = -1;
    int followedAfter = 0;
    for (int f = 30; f < 45; ++f) {
        const auto r = tracker.update(frameAt(f, true));
        const bool on = r && iou(r->box, truth(f)) > 0.5;
        if (on && refound < 0)
            refound = f;
        if (on)
            ++followedAfter;
    }
    std::printf("   after reappearing at 30: first on target at %d, on target %d of 15\n",
                refound, followedAfter);
    CHECK(refound >= 30 && refound <= 32);
    CHECK(followedAfter >= 12);
}

static void testTrackerRotating()
{
    std::printf("-- NanoTrack on a slowly turning target (appearance check must not drop it)\n");
    const QString models = TestPaths::project(QStringLiteral("models/"));
    ObjectTracker tracker;
    QString error;
    if (!tracker.ensureInitialized(models + "nanotrack_backbone_sim.onnx",
                                   models + "nanotrack_head_sim.onnx", &error))
        return;

    const cv::Size size(480, 360);
    cv::Mat background(size, CV_8UC3);
    cv::RNG noise(5);
    noise.fill(background, cv::RNG::UNIFORM, 60, 120);
    cv::GaussianBlur(background, background, cv::Size(7, 7), 0);

    // A patterned disc that turns 1.5 degrees a frame (90 over the run), grows
    // 50% and brightens, while moving.
    cv::Mat pattern(120, 120, CV_8UC3, cv::Scalar(30, 30, 30));
    cv::rectangle(pattern, cv::Rect(10, 40, 100, 40), cv::Scalar(20, 40, 230), -1);
    cv::circle(pattern, cv::Point(85, 25), 14, cv::Scalar(240, 220, 30), -1);
    cv::circle(pattern, cv::Point(30, 95), 10, cv::Scalar(30, 230, 60), -1);

    const int frames = 60;
    const auto sideAt = [](int f) { return 60 + f / 2; };
    const auto truth = [&](int f) { return QRect(80 + 3 * f, 120, sideAt(f), sideAt(f)); };
    const auto frameAt = [&](int f) {
        cv::Mat frame = background.clone();
        const cv::Mat turn = cv::getRotationMatrix2D(cv::Point2f(60, 60), 1.5 * f, 1.0);
        cv::Mat rotated;
        cv::warpAffine(pattern, rotated, turn, pattern.size(), cv::INTER_LINEAR,
                       cv::BORDER_CONSTANT, cv::Scalar(30, 30, 30));
        cv::Mat scaled;
        cv::resize(rotated, scaled, cv::Size(sideAt(f), sideAt(f)), 0, 0, cv::INTER_AREA);
        scaled.convertTo(scaled, -1, 1.0 + f / 150.0, 0);
        const QRect r = truth(f);
        scaled.copyTo(frame(cv::Rect(r.x(), r.y(), r.width(), r.height())));
        return frame;
    };

    CHECK(tracker.start(frameAt(0), truth(0), &error));
    int on = 0;
    int lost = 0;
    for (int f = 1; f < frames; ++f) {
        const auto r = tracker.update(frameAt(f));
        if (!r)
            ++lost;
        else if (iou(r->box, truth(f)) > 0.5)
            ++on;
    }
    std::printf("   on target %d of %d, reported lost %d\n", on, frames - 1, lost);
    CHECK(lost == 0);
    CHECK(on >= frames - 4);
}

// ---- B16: COCO export and import round trip, RLE import --------------------

static QString findFile(const QString &dir, const QString &pattern)
{
    QDirIterator it(dir, {pattern}, QDir::Files, QDirIterator::Subdirectories);
    return it.hasNext() ? it.next() : QString();
}

static void testCoco(const QString &root)
{
    std::printf("-- COCO round trip and RLE import (B16)\n");
    const QString src = root + "/src";
    QDir().mkpath(src);
    for (const QString &name : {QStringLiteral("a.png"), QStringLiteral("b.png")}) {
        QImage img(100, 80, QImage::Format_RGB32);
        img.fill(Qt::gray);
        img.save(src + "/" + name);
    }

    Project project;
    QString error;
    CHECK(project.openFolder(src, &error));
    const int cat = project.labelSchema().addClass("cat", Qt::red);
    const int dog = project.labelSchema().addClass("dog", Qt::blue);
    const QVector<QPointF> poly{{10, 10}, {60, 12}, {55, 50}, {12, 45}};
    {
        FrameAnnotations fa;
        fa.addShape(AnnoShape::makePolygon(poly, cat));
        fa.addShape(AnnoShape::makePolygon({{70, 10}, {90, 10}, {90, 30}, {70, 30}}, dog));
        project.setAnnotations(0, fa);
        FrameAnnotations fb;
        fb.addShape(AnnoShape::makePolygon({{5, 5}, {30, 5}, {30, 30}}, dog));
        project.setAnnotations(1, fb);
    }

    CocoFormat coco;
    ExportOptions options;
    options.outputDir = root + "/out";
    options.task = DatasetTask::Segmentation;
    const IoReport exported = coco.exportDataset(project, options);
    CHECK(exported.ok);
    for (const QString &w : exported.warnings)
        std::printf("   export warning: %s\n", qPrintable(w));
    const QString json = findFile(options.outputDir, "*.json");
    CHECK(!json.isEmpty());

    ImportOptions importOptions;
    importOptions.path = json;
    ImportedDataset imported;
    const IoReport back = coco.importDataset(importOptions, &imported);
    CHECK(back.ok);
    for (const QString &w : back.warnings)
        std::printf("   import warning: %s\n", qPrintable(w));
    CHECK(imported.schema.classes().size() == 2);
    const QVector<AnnoShape> a = imported.byFileName.value("a.png").shapes();
    const QVector<AnnoShape> b = imported.byFileName.value("b.png").shapes();
    CHECK(a.size() == 2 && b.size() == 1);
    bool polygonSame = false;
    for (const AnnoShape &s : a) {
        if (s.type() == ShapeType::Polygon && s.points() == poly)
            polygonSame = true;
    }
    CHECK(polygonSame);
    // Shape ids survive the trip, so a re-import updates rather than duplicates.
    const QVector<AnnoShape> original = project.annotationsAt(0).shapes();
    bool idsSame = !a.isEmpty();
    for (const AnnoShape &s : a) {
        idsSame = idsSame && std::any_of(original.begin(), original.end(),
                                         [&](const AnnoShape &o) { return o.id() == s.id(); });
    }
    CHECK(idsSame);

    // A crowd region as compressed RLE: a 20x10 block at (30,20) on a 100x80 image.
    cv::Mat mask(80, 100, CV_8U, cv::Scalar(0));
    mask(cv::Rect(30, 20, 20, 10)).setTo(1);
    QVector<quint32> counts;
    {
        // Column-major runs, starting with zeros.
        quint8 current = 0;
        quint32 run = 0;
        for (int x = 0; x < mask.cols; ++x) {
            for (int y = 0; y < mask.rows; ++y) {
                const quint8 v = mask.at<quint8>(y, x);
                if (v != current) {
                    counts.append(run);
                    run = 0;
                    current = v;
                }
                ++run;
            }
        }
        counts.append(run);
    }
    QJsonArray countsJson;
    for (quint32 c : counts)
        countsJson.append(int(c));
    const QJsonObject doc{
        {"images", QJsonArray{QJsonObject{{"id", 1}, {"file_name", "a.png"}, {"width", 100}, {"height", 80}}}},
        {"categories", QJsonArray{QJsonObject{{"id", 1}, {"name", "crowd"}}}},
        {"annotations",
         QJsonArray{QJsonObject{{"id", 1}, {"image_id", 1}, {"category_id", 1}, {"iscrowd", 1},
                                {"bbox", QJsonArray{30, 20, 20, 10}},
                                {"area", 200},
                                {"segmentation", QJsonObject{{"size", QJsonArray{80, 100}},
                                                             {"counts", countsJson}}}}}}};
    const QString rlePath = src + "/rle.json";
    {
        QFile f(rlePath);
        f.open(QIODevice::WriteOnly);
        f.write(QJsonDocument(doc).toJson());
    }
    importOptions.path = rlePath;
    ImportedDataset rle;
    const IoReport rleReport = coco.importDataset(importOptions, &rle);
    CHECK(rleReport.ok);
    for (const QString &w : rleReport.warnings)
        std::printf("   rle warning: %s\n", qPrintable(w));
    const QVector<AnnoShape> crowd = rle.byFileName.value("a.png").shapes();
    CHECK(crowd.size() == 1);
    if (crowd.size() == 1) {
        const QRectF box = crowd.first().boundingRect();
        std::printf("   RLE polygon bounds (%.1f,%.1f %.1fx%.1f), iscrowd=%s\n", box.x(), box.y(),
                    box.width(), box.height(),
                    qPrintable(crowd.first().attributes().value("iscrowd").toString()));
        // Along pixel edges: exactly the 20x10 block.
        CHECK(box == QRectF(30, 20, 20, 10));
        CHECK(crowd.first().attributes().value("iscrowd").toInt() == 1);
    }

    // Two blocks with a one-pixel gap between them: x 10..19 and 21..29.
    {
        cv::Mat two(80, 100, CV_8U, cv::Scalar(0));
        two(cv::Rect(10, 10, 10, 10)).setTo(1);
        two(cv::Rect(21, 10, 9, 10)).setTo(1);
        QVector<quint32> runs;
        quint8 current = 0;
        quint32 run = 0;
        for (int x = 0; x < two.cols; ++x)
            for (int y = 0; y < two.rows; ++y) {
                const quint8 v = two.at<quint8>(y, x);
                if (v != current) {
                    runs.append(run);
                    run = 0;
                    current = v;
                }
                ++run;
            }
        runs.append(run);
        QJsonArray runsJson;
        for (quint32 c : runs)
            runsJson.append(int(c));
        QJsonObject twoDoc = doc;
        QJsonArray anns;
        QJsonObject ann = doc["annotations"].toArray().first().toObject();
        ann["segmentation"] = QJsonObject{{"size", QJsonArray{80, 100}}, {"counts", runsJson}};
        anns.append(ann);
        twoDoc["annotations"] = anns;
        const QString twoPath = src + "/two.json";
        QFile f(twoPath);
        f.open(QIODevice::WriteOnly);
        f.write(QJsonDocument(twoDoc).toJson());
        f.close();
        importOptions.path = twoPath;
        ImportedDataset twoImported;
        CHECK(coco.importDataset(importOptions, &twoImported).ok);
        const QVector<AnnoShape> parts = twoImported.byFileName.value("a.png").shapes();
        std::printf("   two blocks one pixel apart -> %d polygon(s)\n", int(parts.size()));
        CHECK(parts.size() == 2);
        bool left = false, right = false;
        for (const AnnoShape &s : parts) {
            left = left || s.boundingRect() == QRectF(10, 10, 10, 10);
            right = right || s.boundingRect() == QRectF(21, 10, 9, 10);
        }
        CHECK(left && right);
    }
}

// ---- P1: frame cache and prefetch against the real decoder ------------------

#include "core/framecache.h"
#include "core/imagefoldersource.h"

static void testFrameCache(const QString &root)
{
    std::printf("-- P1: frame cache, eviction, prefetch, concurrent decoding\n");

    // Video: the UI thread reads frames in a jumpy order while the prefetcher
    // keeps decoding others through the same reader.
    QDir().mkpath(root);
    const QString path = root + "/coded.mp4";
    const cv::Size size(640, 360);
    {
        cv::VideoWriter writer(FileIO::narrowPath(path), kWriter, kCodec, 25.0, size);
        for (int i = 0; i < 120; ++i)
            writer.write(codedFrame(i, size));
    }
    auto video = std::make_shared<VideoFrameSource>();
    QString error;
    CHECK(video->openVideo(path, &error));
    for (int wait = 0; wait < 100 && !video->isIndexed(); ++wait)
        QThread::msleep(100);
    FrameCache cache;
    cache.setBudgetBytes(qint64(64) * 1024 * 1024);
    cache.setSource(video);

    std::mt19937 rng(11);
    std::uniform_int_distribution<int> pick(0, 119);
    int wrong = 0;
    for (int k = 0; k < 150; ++k) {
        const int index = (k % 3 == 0) ? pick(rng) : (k % 120);
        cache.prefetch({index + 1, index + 2, (index * 7) % 120});
        if (decodeFrame(cache.frame(index)) != index)
            ++wrong;
    }
    cache.waitForPrefetch();
    std::printf("   150 reads with prefetch racing: %d wrong, %d cached, %.1f MB used\n", wrong,
                cache.cachedCount(), cache.usedBytes() / 1048576.0);
    CHECK(wrong == 0);
    CHECK(cache.usedBytes() <= cache.budgetBytes());

    // A frame read twice is decoded once: the second read is the cached image.
    const QImage first = cache.frame(5);
    const QImage again = cache.frame(5);
    CHECK(first.cacheKey() == again.cacheKey());

    // Prefetch lands in the cache.
    cache.setSource(video);   // clears
    CHECK(cache.cachedCount() == 0);
    cache.prefetch({30, 31, 32});
    cache.waitForPrefetch();
    CHECK(cache.contains(30) && cache.contains(31) && cache.contains(32));
    CHECK(decodeFrame(cache.frame(31)) == 31);

    // Eviction keeps the budget: 640x360 RGB32 is ~0.9 MB a frame.
    cache.setBudgetBytes(qint64(16) * 1024 * 1024);
    for (int i = 0; i < 40; ++i)
        cache.frame(i);
    std::printf("   16 MB budget after 40 frames: %d cached (%.1f MB)\n", cache.cachedCount(),
                cache.usedBytes() / 1048576.0);
    CHECK(cache.usedBytes() <= cache.budgetBytes());
    CHECK(cache.contains(39) && !cache.contains(0));   // least recently used went first

    // Switching source while a prefetch is running is safe, and nothing from
    // the old source leaks into the new one.
    QDir().mkpath(root + "/imgs");
    for (int i = 0; i < 6; ++i) {
        QImage image(64, 48, QImage::Format_RGB32);
        image.fill(QColor(i * 40, 0, 0));
        image.save(QStringLiteral("%1/imgs/f%2.png").arg(root).arg(i));
    }
    cache.prefetch({60, 61, 62, 63, 64, 65, 66, 67});
    auto folder = std::make_shared<ImageFolderSource>();
    CHECK(folder->openFolder(root + "/imgs", &error));
    cache.setSource(folder);
    video.reset();   // the prefetcher may now hold the last reference
    cache.waitForPrefetch();
    const QImage f3 = cache.frame(3);
    CHECK(f3.size() == QSize(64, 48) && qRed(f3.pixel(0, 0)) == 120);
    CHECK(!cache.contains(60));
}

// ---- VLM: PaliGemma mask encoder port vs the numpy reference -----------------

#include "ai/paligemmamaskencoder.h"
#include "io/vlmrecords.h"

static void testMaskEncoder()
{
    std::printf("-- VLM: PaliGemma mask encoder (C++) matches the numpy reference\n");
    const QString dir = TestPaths::data(QStringLiteral("mask_encoder_made_up"));
    PaliGemmaMaskEncoder encoder;
    QString error;
    CHECK(encoder.load(dir + "/fake.pgvq", &error));
    if (!encoder.isLoaded()) {
        std::printf("   %s\n", qPrintable(error));
        return;
    }

    QFile maskFile(dir + "/masks.f32");
    QFile codeFile(dir + "/codes.json");
    CHECK(maskFile.open(QIODevice::ReadOnly) && codeFile.open(QIODevice::ReadOnly));
    const QByteArray raw = maskFile.readAll();
    const QJsonArray expected = QJsonDocument::fromJson(codeFile.readAll()).array();
    const int count = int(raw.size() / (64 * 64 * 4));
    CHECK(count == expected.size());

    int mismatched = 0;
    for (int m = 0; m < count; ++m) {
        cv::Mat mask(64, 64, CV_32F);
        std::memcpy(mask.data, raw.constData() + m * 64 * 64 * 4, 64 * 64 * 4);
        const std::optional<QVector<int>> codes = encoder.encode(mask);
        CHECK(codes && codes->size() == 16);
        const QJsonArray want = expected.at(m).toArray();
        for (int i = 0; codes && i < 16; ++i)
            mismatched += codes->at(i) == want.at(i).toInt() ? 0 : 1;
    }
    std::printf("   %d masks, %d of %d codes differ from the reference\n", count, mismatched, count * 16);
    CHECK(mismatched == 0);

    // A file that is not an encoder is refused with a reason.
    PaliGemmaMaskEncoder bad;
    CHECK(!bad.load(dir + "/codes.json", &error) && error.contains(QStringLiteral("pgvq")));

    // The export path: polygon -> 64x64 soft crop -> codes in range.
    const QImage crop = Vlm::maskCrop64({{{0.2, 0.2}, {0.8, 0.25}, {0.5, 0.9}}},
                                        Vlm::Box{0.2, 0.2, 0.9, 0.8}, QSize(640, 480));
    const std::optional<QVector<int>> fromCrop = encoder.encode(crop);
    CHECK(fromCrop && fromCrop->size() == 16);
    bool inRange = fromCrop.has_value();
    for (int i = 0; fromCrop && i < 16; ++i)
        inRange = inRange && fromCrop->at(i) >= 0 && fromCrop->at(i) < 128;
    CHECK(inRange);
}

static void testMaskEncoderRealWeights()
{
    std::printf("-- VLM: C++ mask encoder on Google's real vae-oid weights\n");
    const QString weights = TestPaths::project(QStringLiteral("bundled-models/paligemma-mask-encoder.pgvq"));
    if (!QFile::exists(weights)) {
        std::printf("   left out: bundled-models/ has no mask encoder\n");
        return;
    }
    PaliGemmaMaskEncoder encoder;
    QString error;
    CHECK(encoder.load(weights, &error));
    if (!encoder.isLoaded()) {
        std::printf("   %s\n", qPrintable(error));
        return;
    }
    QFile maskFile(TestPaths::data(QStringLiteral("mask_encoder_real/masks.f32")));
    QFile codeFile(TestPaths::data(QStringLiteral("mask_encoder_real/codes.json")));
    CHECK(maskFile.open(QIODevice::ReadOnly) && codeFile.open(QIODevice::ReadOnly));
    const QByteArray raw = maskFile.readAll();
    const QJsonArray expected = QJsonDocument::fromJson(codeFile.readAll()).array();
    const int count = int(raw.size() / (64 * 64 * 4));
    int mismatched = 0;
    for (int m = 0; m < count; ++m) {
        cv::Mat mask(64, 64, CV_32F);
        std::memcpy(mask.data, raw.constData() + m * 64 * 64 * 4, 64 * 64 * 4);
        const std::optional<QVector<int>> codes = encoder.encode(mask);
        const QJsonArray want = expected.at(m).toArray();
        for (int i = 0; codes && i < 16; ++i)
            mismatched += codes->at(i) == want.at(i).toInt() ? 0 : 1;
    }
    std::printf("   %d masks, %d of %d codes differ from the numpy reference\n", count, mismatched,
                count * 16);
    CHECK(count == 7 && mismatched == 0);
}


static void writeBytes(const QString &path, const QByteArray &bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    f.open(QIODevice::WriteOnly | QIODevice::Truncate);
    f.write(bytes);
}

static void testCocoBoxShapedSegmentation(const QString &root)
{
    std::printf("-- COCO: a box stored as a crossed 4-point segmentation imports as a box\n");
    const QRectF want(10, 5, 50, 35);
    // COCO, the way FLIR ADAS stores boxes: bbox plus a crossed 4-point segmentation.
    const QString coco = root + "/coco";
    QDir().mkpath(coco + "/images");
    QImage(100, 50, QImage::Format_RGB32).save(coco + "/images/f1.png");
    writeBytes(coco + "/annotations.json", R"({
        "images": [{"id": 1, "file_name": "images/f1.png", "width": 100, "height": 50}],
        "categories": [{"id": 1, "name": "person"}, {"id": 2, "name": "sign"}],
        "annotations": [
          {"id": 1, "image_id": 1, "category_id": 1, "bbox": [10, 5, 50, 35], "area": 1750,
           "iscrowd": 0, "segmentation": [[10, 5, 60, 5, 10, 40, 60, 40]]},
          {"id": 2, "image_id": 1, "category_id": 2, "bbox": [70, 10, 20, 30], "area": 300,
           "iscrowd": 0, "segmentation": [[70, 10, 90, 10, 80, 40]]}
        ]})");
    ImportOptions options;
    options.path = coco + "/annotations.json";
    ImportedDataset imported;
    const IoReport report = CocoFormat().importDataset(options, &imported);
    CHECK(report.ok);
    const QVector<AnnoShape> shapes = imported.byFileName.value("f1.png").shapes();
    CHECK(shapes.size() == 2);
    int rects = 0, polygons = 0;
    for (const AnnoShape &s : shapes) {
        if (s.type() == ShapeType::Rect && s.rect() == want)
            ++rects;
        if (s.type() == ShapeType::Polygon && s.points().size() == 3)
            ++polygons;
    }
    CHECK(rects == 1 && polygons == 1);
    CHECK(report.warnings.join(" ").contains("four corners"));
    if (rects != 1 || polygons != 1 || !report.ok)
        std::printf("   coco: ok=%d error=%s shapes=%d\n", report.ok, qPrintable(report.error),
                    int(shapes.size()));

}

static void checkFlirImport()
{
    // The user's own dataset, when present: every box must arrive as a box.
    const QString path = TestPaths::flir(QStringLiteral("images_thermal_val/coco.json"));
    if (!QFile::exists(path))
        return;
    std::printf("-- FLIR ADAS v2 thermal val, imported with the fixed COCO reader\n");
    ImportOptions options;
    options.path = path;
    ImportedDataset imported;
    QElapsedTimer timer;
    timer.start();
    const IoReport report = CocoFormat().importDataset(options, &imported);
    int rects = 0, polygons = 0, other = 0;
    for (const FrameAnnotations &frame : imported.byFileName)
        for (const AnnoShape &shape : frame.shapes())
            (shape.type() == ShapeType::Rect ? rects : shape.type() == ShapeType::Polygon ? polygons : other)++;
    std::printf("   ok=%d, %d frames, %d boxes, %d polygons, %d other, %lld ms\n", report.ok,
                int(imported.byFileName.size()), rects, polygons, other, timer.elapsed());
    for (const QString &w : report.warnings)
        std::printf("   note: %s\n", qPrintable(w));
    CHECK(report.ok && polygons == 0 && rects > 0);
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp;
    if (!tmp.isValid())
        return 2;

    testVideoSeek(tmp.path() + "/video");
    testUnevenVideo(tmp.path() + "/uneven");
    testTracker();
    testTrackerRotating();
    testCoco(tmp.path() + "/coco");
    testCocoBoxShapedSegmentation(tmp.path() + "/cocobox");
    checkFlirImport();
    testFrameCache(tmp.path() + "/cache");
    testMaskEncoder();
    testMaskEncoderRealWeights();

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
