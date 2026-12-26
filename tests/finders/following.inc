// Following with a SAM that remembers, and SAM 3: whichever of the models is here.
#include "ai/followrun.h"
#include "ai/imageblob.h"
#include "ai/maskoutline.h"
#include "io/maskpaint.h"
#include "ai/sam3detector.h"
#include "ai/samvideo.h"

#include <QPolygonF>

// A red ball that crosses the picture, goes behind a wall and comes out again, and a green
// one that goes the other way.
struct Moving
{
    static constexpr int kFrames = 12;
    static QPointF red(int f) { return QPointF(90 + f * 26, 230 + int(20 * std::sin(f / 2.0))); }
    static QPointF green(int f) { return QPointF(520 - f * 18, 140); }
    static bool hidden(int f) { return f == 6 || f == 7; }

    static cv::Mat frame(int f)
    {
        cv::Mat coarse(24, 32, CV_8UC3), image;
        cv::RNG random(5);
        random.fill(coarse, cv::RNG::UNIFORM, 60, 140);
        cv::resize(coarse, image, cv::Size(640, 480), 0, 0, cv::INTER_CUBIC);
        const cv::Point at(int(red(f).x()), int(red(f).y()));
        cv::ellipse(image, at, {56, 34}, f * 6, 0, 360, cv::Scalar(40, 40, 210), cv::FILLED, cv::LINE_AA);
        cv::circle(image, at + cv::Point(20, -6), 9, cv::Scalar(230, 230, 230), cv::FILLED, cv::LINE_AA);
        cv::circle(image, {int(green(f).x()), int(green(f).y())}, 40, cv::Scalar(60, 190, 70), cv::FILLED, cv::LINE_AA);
        if (hidden(f))
            cv::rectangle(image, cv::Rect(at.x - 90, 120, 180, 240), cv::Scalar(90, 90, 90), cv::FILLED);
        return image;
    }
    static QRectF redBox(int f)
    {
        const double angle = f * 6 * M_PI / 180, a = 56, b = 34;
        const double w = std::hypot(a * std::cos(angle), b * std::sin(angle)), h = std::hypot(a * std::sin(angle), b * std::cos(angle));
        return QRectF(red(f).x() - w, red(f).y() - h, 2 * w, 2 * h);
    }
    static QRectF greenBox(int f) { return QRectF(green(f).x() - 40, green(f).y() - 40, 80, 80); }
};

static QStringList videoModelsHere()
{
    QStringList here;
    for (const char *id : {"edgetam-video", "sam2.1-tiny-video", "sam3-video"}) {
        if (ModelManager::instance().isUsable(id))
            here << id;
    }
    if (here.isEmpty())
        std::printf("   left out: no model for following is here\n");
    return here;
}

static void testMaskOutline()
{
    std::printf("-- from a network's mask to an outline\n");
    // A grid of 100 x 100 over an image of 800 x 400: cells of 8 x 4 pixels.
    cv::Mat grid(100, 100, CV_32F, cv::Scalar(-4.0f));
    CHECK(!MaskOutline::of(grid, QSize(800, 400)));
    grid(cv::Rect(20, 30, 40, 20)).setTo(4.0f);
    grid(cv::Rect(80, 80, 1, 1)).setTo(4.0f);   // a speck that is not part of it
    const auto found = MaskOutline::of(grid, QSize(800, 400));
    CHECK(found && iou(found->box, QRectF(160, 120, 320, 80)) > 0.95 && found->outline.size() <= 12);
    // Up to the edge of the image, and not over it.
    grid.setTo(-4.0f);
    grid(cv::Rect(0, 0, 10, 100)).setTo(4.0f);
    const auto edge = MaskOutline::of(grid, QSize(800, 400));
    CHECK(edge && edge->box.left() == 0 && edge->box.top() == 0 && edge->box.bottom() == 400 && std::fabs(edge->box.right() - 80) < 5);

    // The outline of a mask that is as large as the image goes round its pixels, the last ones too.
    cv::Mat mask(80, 100, CV_8U, cv::Scalar(0));
    mask(cv::Rect(50, 30, 20, 20)).setTo(255);
    mask(cv::Rect(56, 36, 5, 5)).setTo(0);      // a hole is filled
    mask(cv::Rect(5, 5, 3, 3)).setTo(255);      // a speck is no object
    QVector<QPointF> outline = ImageBlob::largestContourPolygon(mask);
    CHECK(outline.size() == 4 && QPolygonF(outline).boundingRect() == QRectF(50, 30, 20, 20) && ImageBlob::maskBounds(mask).right() == 70);
    mask.setTo(0);
    mask(cv::Rect(90, 70, 10, 10)).setTo(255);
    CHECK(QPolygonF(ImageBlob::largestContourPolygon(mask)).boundingRect() == QRectF(90, 70, 10, 10));
    mask.setTo(0);
    int pixels = 0;
    for (int y = 0; y < mask.rows; ++y) {
        for (int x = 0; x < mask.cols; ++x) {
            const bool on = std::hypot(x + 0.5 - 40.2, y + 0.5 - 39.7) <= 10.0;
            mask.at<uchar>(y, x) = on ? 255 : 0;
            pixels += on ? 1 : 0;
        }
    }
    outline = ImageBlob::largestContourPolygon(mask);
    CHECK(outline.size() >= 6 && outline.size() <= 16 && std::fabs(MaskPaint::areaOf({outline}) / pixels - 1.0) < 0.06);
}

static void testSam3Reading()
{
    std::printf("-- what SAM 3's answers mean\n");
    Tensor logits = Tensor::fromFloats({1, 3}, {3.0f, -3.0f, 2.0f}), presence = Tensor::fromFloats({1, 1}, {8.0f});
    const Tensor boxes = Tensor::fromFloats({1, 3, 4}, {0.1f, 0.2f, 0.5f, 0.6f, 0, 0, 1, 1, 0.6f, 0.6f, 1.2f, 0.9f});
    std::vector<float> values(3 * 50 * 50, -5.0f);
    for (int y = 10; y < 30; ++y)
        for (int x = 5; x < 25; ++x)
            values[size_t(y * 50 + x)] = 5.0f;
    const Tensor masks = Tensor::fromFloats({1, 3, 50, 50}, values);
    QVector<Detection> found = Sam3Detector::read(logits, boxes, presence, masks, QSize(200, 100), 0.5f, 0.002);
    CHECK(found.size() == 2 && found[0].score > found[1].score && iou(found[0].box, QRectF(20, 20, 80, 40)) > 0.99);
    CHECK(found[0].hasPolygon() && iou(QPolygonF(found[0].polygon).boundingRect(), QRectF(20, 20, 80, 40)) > 0.9);
    CHECK(!found[1].hasPolygon() && found[1].box.right() <= 200.001);   // an empty mask, and a box over the edge
    // Nothing of the kind is there, whatever the candidates say.
    presence.f32 = {-6.0f};
    CHECK(Sam3Detector::read(logits, boxes, presence, masks, QSize(200, 100), 0.05f, 0.002).isEmpty());
}

static void testSamVideo(ExecutionProvider provider = ExecutionProvider::Cpu)
{
    std::printf("-- following with a memory (%s)\n", qPrintable(executionProviderDisplayName(provider)));
    // Where the processor plays the graphics card a frame takes a minute: a few of them and
    // one model say whether it calculates rightly.
    const bool few = qEnvironmentVariableIsSet("PICANNOTATE_TEST_FEW_FRAMES");
    for (const QString &id : videoModelsHere().mid(0, few ? 1 : -1)) {
        // To behind the wall and out again is enough for the slower ones.
        const int frames = few ? 3 : id.startsWith("edgetam") ? Moving::kFrames : 9;
        SamVideo sam;
        SamVideo::Config config{id, ModelManager::instance().localPath(id), provider};
        QString error;
        CHECK(sam.load(config, &error));
        if (!sam.isReady()) {
            std::printf("   %s: %s\n", qPrintable(id), qPrintable(error));
            continue;
        }
        SamVideo::Outcome one;
        CHECK(!sam.follow(0, &one, &error) && !sam.add(QRectF(0, 0, 9, 9), {}, &one, &error));   // no frame yet
        sam.begin(Moving::kFrames);
        QElapsedTimer time;
        time.start();
        double worst = 1.0, worstGreen = 1.0;
        for (int f = 0; f < frames; ++f) {
            CHECK(sam.look(Moving::frame(f), &error));
            SamVideo::Outcome red, green;
            if (f == 0) {
                CHECK(sam.add(Moving::redBox(0).adjusted(-2, -2, 2, 2), {}, &red, &error));
                // This one by an outline that a person drew.
                QVector<QPointF> drawn;
                for (int i = 0; i < 24; ++i)
                    drawn.append(Moving::green(0) + QPointF(40 * std::cos(i * M_PI / 12), 40 * std::sin(i * M_PI / 12)));
                CHECK(sam.add(Moving::greenBox(0), drawn, &green, &error) && sam.objects() == 2);
            } else {
                CHECK(sam.follow(0, &red, &error) && sam.follow(1, &green, &error));
            }
            std::printf("   %2d  red %s %5.1f %5.1f %5.1f %5.1f (%.2f), %d points   green %s (%.2f)\n", f, red.visible ? "seen  " : "hidden", red.box.left(),
                        red.box.top(), red.box.right(), red.box.bottom(), red.visible ? iou(red.box, Moving::redBox(f)) : 0.0, int(red.outline.size()),
                        green.visible ? "seen  " : "hidden", green.visible ? iou(green.box, Moving::greenBox(f)) : 0.0);
            CHECK(red.visible == !Moving::hidden(f));
            if (red.visible) {
                worst = std::min(worst, iou(red.box, Moving::redBox(f)));
                CHECK(red.outline.size() >= 8 && red.outline.size() < 60 && QPolygonF(red.outline).containsPoint(Moving::red(f), Qt::OddEvenFill));
            }
            // The wall comes near the green one, which stays what it is.
            if (green.visible)
                worstGreen = std::min(worstGreen, iou(green.box, Moving::greenBox(f)));
            CHECK(green.visible || Moving::hidden(f));
        }
        std::printf("   %s on %s: %.0f ms a frame for two; boxes at least %.2f and %.2f right\n", qPrintable(id),
                    qPrintable(executionProviderDisplayName(sam.activeProvider())), double(time.elapsed()) / frames, worst, worstGreen);
        CHECK(sam.activeProvider() == provider && worst > 0.7 && worstGreen > 0.6);
        if (provider != ExecutionProvider::Cpu && sam.activeProvider() == provider) {
            // Loaded again it is known to be right on this card, and not compared once more.
            SamVideo again;
            CHECK(again.load(config, &error));
            again.begin(2);
            const int known = int(QSettings().allKeys().filter("ai/gpu/right/").size());
            time.restart();
            CHECK(again.look(Moving::frame(0), &error) && again.activeProvider() == provider);
            std::printf("   known to be right: %d networks; the first frame then takes %lld ms\n", known, (long long)time.elapsed());
            CHECK(known >= 4);
        }
        // A new video: what was followed is forgotten.
        sam.begin(3);
        CHECK(sam.objects() == 0 && !sam.follow(0, &one, &error));
    }
}

static void testFollowRun()
{
    std::printf("-- from shapes to tracks by following\n");
    const QStringList models = videoModelsHere();
    if (models.isEmpty())
        return;
    ModelManager::instance().use(models.first());
    QTemporaryDir folder;
    for (int f = 0; f < Moving::kFrames; ++f)
        cv::imwrite(folder.filePath(QString("f%1.png").arg(f, 2, 10, QChar('0'))).toStdString(), Moving::frame(f));
    Project project;
    QString error;
    CHECK(project.openFolder(folder.path(), &error));
    AnnotationController annotations(&project);
    const int ball = project.labelSchema().addClass("ball", Qt::red);
    AnnoShape red = AnnoShape::makeRect(Moving::redBox(0), ball);
    red.setAttribute("colour", "red");
    annotations.addShape(0, red);
    annotations.addShape(0, AnnoShape::makeKeypoint({5, 5}, ball));
    FollowRun run(&project, &annotations);
    int objects = -1, frames = -1;
    QString problem;
    QObject::connect(&run, &FollowRun::finished, [&](int o, int f, const QString &why) { objects = o; frames = f; problem = why; });
    FollowRun::Settings settings;
    settings.to = 0;
    settings.shapes = QStringList{red.id()};
    CHECK(!run.start(settings, &error));   // nowhere to go
    settings.to = Moving::kFrames - 1;
    settings.shapes = QStringList{std::as_const(project).annotationsAt(0).shapes().at(1).id()};
    CHECK(!run.start(settings, &error) && !run.isRunning());   // a point
    settings.shapes = QStringList{red.id()};
    CHECK(run.start(settings, &error));
    CHECK(waitFor(&run, &FollowRun::finished));
    if (!problem.isEmpty())
        std::printf("   %s\n", qPrintable(problem));
    CHECK(objects == 1 && frames == Moving::kFrames && project.tracks().trackCount() == 1);
    CHECK(std::as_const(project).annotationsAt(0).shapes().size() == 1);   // the point; the box is a track now
    if (project.tracks().trackCount() == 1) {
        const AnnoTrack &track = project.tracks().tracks().first();
        CHECK(track.type() == ShapeType::Polygon && track.labelId() == ball);
        CHECK(!track.isLiveAt(6) && !track.isLiveAt(7) && track.isLiveAt(5) && track.isLiveAt(8) && track.isLiveAt(11));
        CHECK(track.shapeAt(10)->attributes().value("colour") == "red" && track.shapeAt(10)->source() == ShapeSource::Tracked);
        CHECK(iou(track.shapeAt(10)->boundingRect(), Moving::redBox(10)) > 0.7 && iou(track.shapeAt(0)->boundingRect(), Moving::redBox(0)) > 0.85);
        // From the middle on again: only what comes after it changes.
        const QVector<QPointF> early = track.shapeAt(3)->points();
        settings.from = 8;
        settings.shapes = QStringList{QString("track:%1").arg(track.id())};
        CHECK(run.start(settings, &error));
        CHECK(waitFor(&run, &FollowRun::finished));
        CHECK(objects == 1 && project.tracks().trackCount() == 1 && project.tracks().tracks().first().shapeAt(3)->points() == early
              && project.tracks().tracks().first().isLiveAt(11) && !project.tracks().tracks().first().isLiveAt(6));
        annotations.undoStack()->undo();
    }
    annotations.undoStack()->undo();
    CHECK(project.tracks().isEmpty() && std::as_const(project).annotationsAt(0).shapes().size() == 2);

    // Back in time, as boxes.
    AnnoShape late = AnnoShape::makeRect(Moving::redBox(5), ball);
    annotations.addShape(5, late);
    settings.from = 5;
    settings.to = 0;
    settings.outlines = false;
    settings.shapes = QStringList{late.id()};
    CHECK(run.start(settings, &error));
    CHECK(waitFor(&run, &FollowRun::finished));
    CHECK(objects == 1 && frames == 6 && project.tracks().trackCount() == 1);
    if (project.tracks().trackCount() == 1) {
        const AnnoTrack &track = project.tracks().tracks().first();
        std::printf("   back over 5 frames with %d keyframes\n", track.keyframeCount());
        CHECK(track.type() == ShapeType::Rect && track.firstFrame() == 0 && track.lastFrame() == 5 && track.keyframeCount() <= 5);
        CHECK(iou(track.shapeAt(5)->rect(), Moving::redBox(5)) > 0.9 && iou(track.shapeAt(1)->rect(), Moving::redBox(1)) > 0.75);
    }
    annotations.undoStack()->undo();
    // Stopped: what there is by then is kept.
    settings.from = 0;
    settings.to = Moving::kFrames - 1;
    settings.outlines = true;
    settings.shapes = QStringList{red.id()};
    const auto stopper = QObject::connect(&run, &FollowRun::progress, [&run](int done, int, int) { if (done == 3) run.cancel(); });
    CHECK(run.start(settings, &error));
    CHECK(waitFor(&run, &FollowRun::finished));
    QObject::disconnect(stopper);
    CHECK(problem.isEmpty() && objects == 1 && frames >= 3 && frames < Moving::kFrames && project.tracks().trackCount() == 1);
    CHECK(FollowRun::usualMs(models.first()) > 1.0);
    run.release();
}

// SAM 3 on a photograph of two cats with two remote controls: PICANNOTATE_CATS names the
// file (COCO, val2017, 39769). The numbers are those of tests/heavy/sam3_look.py.
static void testSam3(ExecutionProvider provider = ExecutionProvider::Cpu)
{
    std::printf("-- finding by text with SAM 3\n");
    testSam3Reading();
    const cv::Mat cats = cv::imread(qEnvironmentVariable("PICANNOTATE_CATS").toStdString());
    if (cats.empty()) {
        std::printf("   left out: PICANNOTATE_CATS names no picture\n");
        return;
    }
    for (const char *id : {"sam3-light", "sam3"}) {
        if (!isHere(id))
            continue;
        const ModelSpec *spec = ModelManager::instance().registry().model(id);
        auto detector = Detector::forModel(*spec);
        detector->setProvider(provider);
        QString error;
        CHECK(detector->load(*spec, ModelManager::instance().localPath(id), {}, &error));
        DetectorOptions options;
        CHECK(detector->detect(cats, options, &error).isEmpty() && !error.isEmpty());   // nothing asked
        options.phrases = QStringList{"cat", "remote control", "elephant"};
        options.confidenceThreshold = 0.5f;
        QElapsedTimer time;
        time.start();
        error.clear();
        const QVector<Detection> found = detector->detect(cats, options, &error);
        std::printf("   %s on %s: %lld ms %s\n", id, qPrintable(executionProviderDisplayName(detector->activeProvider())), (long long)time.elapsed(), qPrintable(error));
        for (const Detection &one : found)
            std::printf("     %-15s %.2f  %4.0f %4.0f %4.0f %4.0f  %d points\n", qPrintable(one.className), one.score, one.box.left(), one.box.top(),
                        one.box.right(), one.box.bottom(), int(one.polygon.size()));
        const auto has = [&](const char *name, const QRectF &box) {
            return std::any_of(found.cbegin(), found.cend(), [&](const Detection &d) {
                return d.className == name && iou(d.box, box) > 0.9 && d.hasPolygon() && iou(QPolygonF(d.polygon).boundingRect(), box) > 0.85;
            });
        };
        CHECK(found.size() == 4 && detector->activeProvider() == provider);
        CHECK(has("cat", QRectF(QPointF(13, 55), QPointF(315, 473))) && has("cat", QRectF(QPointF(347, 26), QPointF(639, 370))));
        CHECK(has("remote control", QRectF(QPointF(41, 74), QPointF(175, 117))) && has("remote control", QRectF(QPointF(334, 77), QPointF(370, 187))));
    }
    // The same encoder with clicks and boxes.
    if (!isHere("sam3-encoder"))
        return;
    SamSegmenter sam;
    SamSegmenter::Config config;
    const ModelManager &manager = ModelManager::instance();
    config.encoderId = "sam3-encoder";
    config.encoderPath = manager.localPath("sam3-encoder");
    config.decoderId = "sam3-decoder";
    config.decoderPath = manager.localPath("sam3-decoder");
    config.provider = provider;
    QString error;
    CHECK(sam.load(config, &error) && sam.setImage(cats, &error));
    const auto cat = sam.outlineOf(QRectF(QPointF(13, 55), QPointF(315, 473)), &error);
    CHECK(cat && iou(cat->box, QRectF(QPointF(13, 55), QPointF(315, 473))) > 0.9);
    SamSegmenter::Prompt click;
    click.positivePoints = {QPointF(500, 200)};
    const auto other = sam.segment(click, SamSegmenter::kFineTolerance, &error);
    if (other)
        std::printf("   a click on the right cat: %.0f %.0f %.0f %.0f, %.2f\n", other->box.left(), other->box.top(), other->box.right(), other->box.bottom(), other->score);
    CHECK(other && iou(other->box, QRectF(QPointF(347, 26), QPointF(639, 370))) > 0.5);
}

// Frames of a folder and a box on the first, for comparing with the Python version by hand:
// test_finders follow-folder FOLDER LEFT,TOP,RIGHT,BOTTOM
static void followFolder(const QString &path, const QString &corners)
{
    const QStringList c = corners.split(',');
    for (const QString &id : videoModelsHere()) {
        SamVideo sam;
        QString error;
        if (!sam.load({id, ModelManager::instance().localPath(id), ExecutionProvider::Cpu}, &error)) {
            std::printf("%s\n", qPrintable(error));
            continue;
        }
        const QStringList files = QDir(path).entryList({"*.png", "*.jpg"}, QDir::Files, QDir::Name);
        sam.begin(int(files.size()));
        for (int f = 0; f < files.size(); ++f) {
            SamVideo::Outcome one;
            const bool ok = sam.look(cv::imread((path + '/' + files.at(f)).toStdString()), &error)
                            && (f == 0 ? sam.add(QRectF(QPointF(c[0].toDouble(), c[1].toDouble()), QPointF(c[2].toDouble(), c[3].toDouble())), {}, &one, &error)
                                       : sam.follow(0, &one, &error));
            double area = 0;
            for (int i = 0; i < one.outline.size(); ++i) {
                const QPointF a = one.outline.at(i), b = one.outline.at((i + 1) % one.outline.size());
                area += (a.x() * b.y() - b.x() * a.y()) / 2;
            }
            std::printf("%s %d %s sure %.3f box [%.1f, %.1f, %.1f, %.1f] area %.0f, %d points %s\n", qPrintable(id), f, one.visible ? "seen" : "hidden", one.sure,
                        one.box.left(), one.box.top(), one.box.right(), one.box.bottom(), std::fabs(area), int(one.outline.size()), ok ? "" : qPrintable(error));
        }
    }
}
