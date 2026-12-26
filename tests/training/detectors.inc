// Training a detector: what is written for it, what its models say, and a real small
// training of a model for classes of images.
#include "ai/autoannotator.h"
#include "ai/clipcontroller.h"
#include "ai/detector.h"
#include "ai/imageclassifier.h"
#include "ai/imageindex.h"
#include "ai/modelmanager.h"
#include "ai/predictioncontroller.h"
#include "ai/predictionstore.h"
#include "ai/rfdetrdetector.h"
#include "ai/samcontroller.h"
#include "ai/yolodetector.h"
#include "io/detectordataset.h"
#include "io/imageobjects.h"
#include "../turnedphoto.h"

#include <QStandardPaths>

#include <opencv2/imgproc.hpp>

static QJsonObject jsonOf(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

static void testDetectorDataset(const QString &root)
{
    std::printf("-- the dataset for a detector\n");
    using namespace DetectorDataset;
    CHECK(mirrored({"nose", "left eye", "right eye", "left_ear", "right_ear"}) == QList<int>({1, 2, 3, 4}));
    CHECK(mirrored({"R wrist", "L wrist", "leftover"}) == QList<int>({1, 0}) && mirrored({"a", "b"}).isEmpty());

    Project p;
    QString error;
    int car, person;
    street(&p, root + "/det images", 20, &car, &person);
    const QByteArray before = [&] { QFile f(p.framePath(0)); f.open(QIODevice::ReadOnly); return f.readAll(); }();
    KeypointTemplate skeleton = KeypointTemplate::fromNames("body", "body", {"left hand", "right hand", "head"}, {{0, 2}, {1, 2}});
    p.labelSchema().addKeypointTemplate(skeleton);
    p.labelSchema().setClassKeypointTemplate(person, "body");
    const int unused = p.labelSchema().addClass("never used", Qt::gray);
    Q_UNUSED(unused);
    const auto edit = [&p](int frame, const std::function<void(FrameAnnotations &)> &change) {
        FrameAnnotations all = std::as_const(p).annotationsAt(frame);
        change(all);
        p.setAnnotations(frame, all);
    };
    for (int f = 0; f < 20; ++f) {
        FrameAnnotations a;
        a.addShape(box(100 + f, 100, 200, 100, car));
        if (f % 2)
            a.addShape(AnnoShape::makeSkeleton({{500, 300}, {540, 240}, {520, 200}}, person, {2, 1, 0}));
        p.setAnnotations(f, a);
    }
    edit(3, [](FrameAnnotations &a) { a.setLeftOut(true, "blurred"); });
    p.setAnnotations(4, FrameAnnotations());                                    // nobody looked at it
    { FrameAnnotations a; a.markDone(true, false); p.setAnnotations(5, a); }     // nothing there, says somebody

    Options options;
    options.name = "my model";
    options.val = 0.2;
    Result r = write(p, root + "/det boxes", options);
    CHECK(r.ok && r.classes == QStringList({"car", "person"}) && r.images[0] + r.images[1] == 18 && r.images[1] >= 2 && !r.split.isEmpty());
    if (!r.ok)
        std::printf("     %s\n", qPrintable(r.error));
    const QJsonObject task = jsonOf(root + "/det boxes/task.json");
    CHECK(task["task"].toString() == "boxes" && task["name"].toString() == "my model" && task["images"].toObject()["train"].toInt() == r.images[0] && task["classes"].toArray().size() == 2);
    const QJsonObject coco = jsonOf(root + "/det boxes/train/_annotations.coco.json");
    CHECK(coco["images"].toArray().size() == r.images[0] && coco["categories"].toArray()[0].toObject()["id"].toInt(-1) == 0 && coco["categories"].toArray()[1].toObject()["name"].toString() == "person");
    CHECK(coco["annotations"].toArray()[0].toObject()["bbox"].toArray()[2].toDouble() == 200 && coco["annotations"].toArray()[0].toObject()["iscrowd"].toInt(-1) == 0);
    for (const QJsonValue &image : coco["images"].toArray())
        CHECK(QFile::exists(root + "/det boxes/train/" + image["file_name"].toString()));
    CHECK(QFile::exists(root + "/det boxes/train_detector.py") && QFile::exists(root + "/det boxes/valid/_annotations.coco.json") && !QFile::exists(root + "/det boxes/test"));
    // Once more: what was there before goes, and nothing doubles. In a strange folder it does nothing.
    CHECK(write(p, root + "/det boxes", options).ok && QDir(root + "/det boxes/train").entryList({"*.jpg", "*.png"}).size() == r.images[0]);
    QDir().mkpath(root + "/strange/train");
    CHECK(!write(p, root + "/strange", options).ok && QDir(root + "/strange/train").exists());

    // A photo that asks to be turned is written upright, also where the others are linked.
    {
        const QString photos = root + "/det photos";
        QDir().mkpath(photos);
        for (int i = 0; i < 4; ++i)
            CHECK(writeTurnedPhoto(photos + QString("/p%1.jpg").arg(i)));
        Project phone;
        CHECK(phone.openFolder(photos, &error));
        const int one = phone.labelSchema().addClass("car", Qt::red);
        for (int f = 0; f < phone.frameCount(); ++f) {
            FrameAnnotations a;
            a.addShape(box(5, 5, 20, 30, one));
            phone.setAnnotations(f, a);
        }
        Options linked = options;
        linked.link = true;
        CHECK(write(phone, root + "/det upright", linked).ok);
        int upright = 0;
        for (const char *part : {"train", "valid", "test"}) {
            for (const QFileInfo &file : QDir(root + "/det upright/" + part).entryInfoList({"*.jpg"}, QDir::Files))
                upright += isUprightPhoto(file.absoluteFilePath()) ? 1 : 0;
        }
        CHECK(upright == 4 && !isUprightPhoto(photos + "/p0.jpg"));
    }

    // A dataset that was opened to add to it: its images are those of the project, and stay.
    {
        Project again;
        CHECK(again.openFolder(root + "/det boxes/train", &error));
        const int one = again.labelSchema().addClass("car", Qt::red);
        const QStringList names = QDir(root + "/det boxes/train").entryList(QDir::Files);
        for (int f = 0; f < again.frameCount(); ++f) {
            FrameAnnotations a;
            a.addShape(box(100, 100, 200, 100, one));
            again.setAnnotations(f, a);
        }
        for (const bool link : {false, true}) {
            Options same = options;
            same.link = link;
            const Result refused = write(again, root + "/det boxes", same);
            CHECK(!refused.ok && !refused.error.isEmpty() && QDir(root + "/det boxes/train").entryList(QDir::Files) == names);
        }
    }

    // Turned boxes as outlines with four corners.
    edit(0, [&](FrameAnnotations &a) {
        AnnoShape turned = box(300, 300, 100, 40, car);
        turned.setRotation(30);
        a.addShape(turned);
    });
    options.task = Task::Turned;
    r = write(p, root + "/det turned", options);
    CHECK(r.ok && r.classes == QStringList{"car"});
    bool found = false;
    for (const char *part : {"train", "valid"}) {
        for (const QJsonValue &one : jsonOf(root + "/det turned/" + part + "/_annotations.coco.json")["annotations"].toArray()) {
            CHECK(one["segmentation"].toArray()[0].toArray().size() == 8);
            found = found || std::fabs(one["area"].toDouble() - 4000) < 2;
        }
    }
    CHECK(found);

    // Outlines: an image with a box only would teach that nothing is there.
    CHECK(supplyFor(p, Task::Outlines).images == 0);
    for (int f = 6; f < 16; ++f) {
        FrameAnnotations a;
        AnnoShape left = AnnoShape::makePolygon({{100, 100}, {150, 100}, {150, 200}, {100, 200}}, car), right = AnnoShape::makePolygon({{200, 100}, {250, 100}, {250, 200}}, car);
        left.setAttribute(ShapeAttribute::kObjectGroup, "g");
        right.setAttribute(ShapeAttribute::kObjectGroup, "g");
        a.addShape(left);
        a.addShape(right);
        a.addShape(AnnoShape::makeEllipse(QRectF(400, 300, 80, 60), car));
        p.setAnnotations(f, a);
    }
    options.task = Task::Outlines;
    r = write(p, root + "/det outlines", options);
    CHECK(r.ok && r.objects == 20 && r.images[0] + r.images[1] == 11 && !r.notes.isEmpty());   // ten and the empty one
    const QJsonObject outlines = jsonOf(root + "/det outlines/train/_annotations.coco.json");
    int doubles = 0;
    for (const QJsonValue &one : outlines["annotations"].toArray())
        doubles += one["segmentation"].toArray().size() == 2 && std::fabs(one["area"].toDouble() - 7500) < 1 ? 1 : 0;
    CHECK(doubles == outlines["annotations"].toArray().size() / 2);

    for (int f = 0; f < 20; f += 2)
        edit(f, [&](FrameAnnotations &a) { a.addShape(AnnoShape::makeSkeleton({{500, 300}, {540, 300}, {520, 200}}, person, {2, 1, 0})); });
    options.task = Task::Keypoints;
    r = write(p, root + "/det points", options);
    const QJsonObject points = jsonOf(root + "/det points/train/_annotations.coco.json");
    CHECK(r.ok && r.classes == QStringList{"person"} && points["categories"].toArray()[0].toObject()["keypoints"].toArray().size() == 3);
    CHECK(points["categories"].toArray()[0].toObject()["skeleton"].toArray()[0].toArray()[1].toInt() == 3);        // counted from 1
    const QJsonArray one = points["annotations"].toArray()[0].toObject()["keypoints"].toArray();
    CHECK(one.size() == 9 && one[2].toInt() == 2 && one[5].toInt() == 1 && one[6].toDouble() == 0 && points["annotations"].toArray()[0].toObject()["num_keypoints"].toInt() == 2);
    const QJsonObject learnt = jsonOf(root + "/det points/task.json");
    CHECK(learnt["flip_pairs"].toArray() == QJsonArray({0, 1}) && learnt["keypoints"].toArray()[0].toObject()["edges"].toArray()[0].toArray() == QJsonArray({0, 2}));

    // Somebody with a box alone, and somebody of whom no point is marked: such an image would
    // teach that nobody is there.
    const int usable = r.images[0] + r.images[1] + r.images[2], supplied = supplyFor(p, Task::Keypoints).images;
    edit(1, [&](FrameAnnotations &a) { a.addShape(box(20, 20, 60, 120, person)); });
    edit(2, [&](FrameAnnotations &a) { a.addShape(AnnoShape::makeSkeleton({{0, 0}, {0, 0}, {0, 0}}, person, {0, 0, 0})); });
    r = write(p, root + "/det points less", options);
    CHECK(r.ok && r.images[0] + r.images[1] + r.images[2] == usable - 2 && r.notes.filter("no points").size() == 1);
    CHECK(supplyFor(p, Task::Keypoints).images == supplied - 2);

    // The box that a dataset gave somebody is learnt, not only what the marked points span.
    for (int f = 0; f < 20; ++f) {
        FrameAnnotations a;
        AnnoShape known = AnnoShape::makeSkeleton({{500, 300}, {540, 300}, {520, 200}}, person, {2, 2, 2});
        SkeletonBox::keep(&known, QRectF(450, 150, 160, 250), std::as_const(p).frameSize(f));
        a.addShape(known);
        p.setAnnotations(f, a);
    }
    r = write(p, root + "/det points with boxes", options);
    const QJsonArray whole = jsonOf(root + "/det points with boxes/train/_annotations.coco.json")["annotations"].toArray()[0].toObject()["bbox"].toArray();
    CHECK(r.ok && std::fabs(whole[0].toDouble() - 450) < 1 && std::fabs(whole[2].toDouble() - 160) < 1 && std::fabs(whole[3].toDouble() - 250) < 1);

    QFile again(p.framePath(0));
    CHECK(again.open(QIODevice::ReadOnly) && again.readAll() == before);   // the user's image is as it was
}

static void testTrainedModels(const QString &root)
{
    std::printf("-- what trained models say\n");
    const QString data = TestPaths::project("tests/data/detectors/");
    DetectorOptions options;
    options.confidenceThreshold = 0.3f;
    QString error;
    const cv::Mat image(720, 960, CV_8UC3, cv::Scalar(90, 90, 90));
    const auto load = [&](const char *file, const QString &family, const QStringList &names, const std::function<void(ModelSpec &)> &change = {}) {
        ModelSpec spec;
        spec.id = file;
        spec.displayName = file;
        spec.family = family;
        spec.task = ModelTask::Detection;
        if (change)
            change(spec);
        auto detector = Detector::forModel(spec);
        error.clear();
        const bool ok = detector->load(spec, data + file + ".onnx", names, &error);
        if (!ok)
            std::printf("     %s: %s\n", file, qPrintable(error));
        CHECK(ok);
        return detector;
    };
    // Outlines. The second query sees the same thing once more; "nothing" is no class.
    auto detector = load("rfdetr_outlines", "rfdetr", {"car", "bus"});
    QVector<Detection> found = detector->detect(image, options, &error);
    CHECK(found.size() == 2 && found[0].className == "car" && std::fabs(found[0].score - 0.9f) < 0.01f && found[0].polygon.size() >= 4 && !found[0].isTurned());
    CHECK(found[1].className == "bus" && std::fabs(found[1].box.x() - 48) < 1 && std::fabs(found[1].box.width() - 192) < 1);
    // The ready models have the classes at COCO's own numbers, with gaps between.
    {
        Tensor boxes, logits;
        boxes.shape = {1, 1, 4};
        boxes.f32 = {0.5f, 0.5f, 0.2f, 0.2f};
        logits.shape = {1, 1, 91};
        logits.f32.assign(91, -9.0f);
        logits.f32[13] = 2.0f;        // "stop sign": 13 there, the 12th here
        logits.f32[12] = 5.0f;        // no class at all
        RfDetrDetector::Layout layout;
        for (int i = 0; i < 80; ++i)
            layout.classNames << QString::number(i);
        layout.places = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 14};
        const QVector<Detection> one = RfDetrDetector::decode(boxes, logits, nullptr, nullptr, cv::Size(100, 100), layout, options);
        CHECK(one.size() == 1 && one[0].classIndex == 11 && std::fabs(one[0].score - 0.88f) < 0.01f);
    }
    // The same as turned boxes: 400 x 200 by 30 degrees about the middle.
    detector = load("rfdetr_outlines", "rfdetr", {"car", "bus"}, [](ModelSpec &spec) { spec.turnedBoxes = true; });
    found = detector->detect(image, options, &error);
    CHECK(found.size() == 2 && found[0].isTurned() && !found[0].hasPolygon());
    double wide = found[0].turned.width(), high = found[0].turned.height(), angle = found[0].rotation;
    if (wide < high) {
        std::swap(wide, high);
        angle += 90;
    }
    angle = std::remainder(angle, 180.0);
    std::printf("     turned: %.0f x %.0f by %.1f degrees\n", wide, high, angle);
    CHECK(std::fabs(wide - 400) < 25 && std::fabs(high - 200) < 25 && std::fabs(angle - 30) < 3);
    CHECK(QLineF(found[0].turned.center(), QPointF(480, 360)).length() < 8);

    // Keypoints, and on to a label: the class gets the points it did not have.
    detector = load("rfdetr_keypoints", "rfdetr", {"person", "sign"}, [](ModelSpec &spec) { spec.pointsOfClass = {3, 2}; });
    found = detector->detect(image, options, &error);
    CHECK(found.size() == 2 && found[0].className == "person" && found[0].keypoints.size() == 3 && found[1].className == "sign" && found[1].keypoints.size() == 2);
    CHECK(std::fabs(found[0].keypoints[0].x() - 0.4 * 960) < 0.1 && std::fabs(found[0].keypoints[2].y() - 0.6 * 720) < 0.1 && found[0].keypointScores[2] < 0.1f);
    CHECK(std::fabs(found[1].keypoints[1].x() - 0.2 * 960) < 0.1);

    // YOLO's: read from what the file says about itself.
    detector = load("yolo_pose", QString(), {});
    found = detector->detect(image, options, &error);
    CHECK(found.size() == 1 && found[0].className == "person" && found[0].keypoints.size() == 2);
    // 960 x 720 fits into 64 x 64 at a fifteenth, 8 pixels from the top.
    CHECK(std::fabs(found[0].keypoints[0].x() - 450) < 1 && std::fabs(found[0].keypoints[0].y() - (25 - 8) * 15) < 1);
    detector = load("yolo_obb", QString(), {});
    found = detector->detect(image, options, &error);
    CHECK(found.size() == 2 && found[0].className == "ship" && found[0].isTurned() && std::fabs(found[0].rotation - 30) < 0.1);
    CHECK(std::fabs(found[0].turned.width() - 450) < 1 && std::fabs(found[0].turned.height() - 150) < 1);

    // Files that were added without saying what they are: known by what they give.
    CHECK(Detector::familyOf(data + "detr.onnx") == "detr" && Detector::familyOf(data + "rfdetr_outlines.onnx") == "rfdetr");
    CHECK(Detector::familyOf(data + "yolo_pose.onnx").isEmpty() && Detector::familyOf(data + "nothing.onnx").isEmpty());
    {
        DetectionWorker worker;
        ModelSpec spec;
        spec.id = spec.displayName = "added";
        spec.task = ModelTask::Detection;
        bool ready = false;
        QObject::connect(&worker, &DetectionWorker::configured, &worker, [&](bool ok, const QString &why) { ready = ok; error = why; });
        QObject::connect(&worker, &DetectionWorker::detected, &worker, [&](quint64, int, const QVector<Detection> &all, const QString &why) { found = all; error = why; });
        const int cpu = int(ExecutionProvider::Cpu);
        worker.configure(spec, data + "detr.onnx", {}, cpu, {});
        CHECK(ready && error.isEmpty());
        worker.detect(1, 0, image, options);
        CHECK(found.size() == 1 && found[0].classIndex == 2 && !found[0].className.isEmpty() && std::fabs(found[0].box.x() - 384) < 1 && std::fabs(found[0].box.height() - 288) < 1);
        // What nobody can read is refused, instead of being taken for YOLO.
        worker.configure(spec, data + "unknown.onnx", {}, cpu, {});
        CHECK(!ready && error.contains("300"));
        YoloDetector yolo;
        CHECK(!yolo.load(spec, data + "detr.onnx", {}, &error) && error.contains("pred_boxes") && !yolo.load(spec, data + "rfdetr_keypoints.onnx", {}, &error));
        worker.configure(spec, data + "yolo_pose.onnx", {}, cpu, {});
        CHECK(ready && error.isEmpty());
    }

    // Into the program, from the folder of a training.
    QDir().mkpath(root + "/round");
    CHECK(QFile::copy(data + "rfdetr_keypoints.onnx", root + "/round/model.onnx"));
    QFile about(root + "/round/model.json");
    CHECK(about.open(QIODevice::WriteOnly));
    about.write(R"({"family": "rfdetr", "task": "keypoints", "name": "Hände & Köpfe", "base": "preview", "classes": ["person", "sign"], "width": 64, "height": 64,
        "keypoints": [{"class": "person", "points": ["left", "right", "head"], "edges": [[0, 2]]}, {"class": "sign", "points": ["a", "b"], "edges": []}],
        "scores": {"ap": 0.61, "split": "validation"}, "trained": "2026-12-24T10:00:00", "license": "Apache-2.0"})");
    about.close();
    ModelManager &manager = ModelManager::instance();
    const QString id = manager.addTrained(about.fileName(), QString(), &error);
    CHECK(!id.isEmpty() && manager.isUsable(id) && manager.selectedModelId(ModelTask::Detection) == id && manager.registry().isUserModel(id));
    manager.registry().reload();                                        // as after a restart
    const ModelSpec *kept = manager.registry().model(id);
    CHECK(kept && kept->pointsOfClass == QVector<int>({3, 2}) && kept->description.contains("61") && manager.registry().classNamesFor(*kept) == QStringList({"person", "sign"}));
    CHECK(manager.registry().labelSet(kept->labelSetId)->skeletons.value("person").pointNames.value(2) == "head");
    CHECK(manager.addTrained(root + "/nothing/model.json", QString(), &error).isEmpty() && !error.isEmpty());

    // Predictions of every kind survive the project file and become labels.
    Prediction skeleton;
    skeleton.type = ShapeType::Skeleton;
    skeleton.points = {{10, 10}, {20, 10}, {15, 30}};
    skeleton.visibility = {2, 1, 0};
    skeleton.box = QRectF(5, 5, 20, 30);
    skeleton.modelClassName = "person";
    skeleton.modelId = id;
    skeleton.score = 0.9f;
    Prediction turned;
    turned.points = {{100, 100}, {200, 140}};
    turned.rotation = 25;
    turned.box = QRectF(90, 80, 120, 80);
    turned.modelClassName = "ship";
    turned.score = 0.8f;
    CHECK(Prediction::fromJson(skeleton.toJson()).visibility == skeleton.visibility && Prediction::fromJson(skeleton.toJson()).isSkeleton());
    CHECK(Prediction::fromJson(turned.toJson()).rotation == 25 && Prediction::fromJson(turned.toJson()).turnedCorners().size() == 4);
    Project p;
    int car, person;
    street(&p, root + "/accept", 2, &car, &person);
    p.setAnnotations(0, FrameAnnotations());
    AnnotationController annotations(&p);
    PredictionStore store;
    PredictionController controller(&p, &annotations, &store);
    store.setFramePredictions(0, {skeleton, turned});
    CHECK(controller.acceptFrame(0) == 2);
    const QVector<AnnoShape> shapes = std::as_const(p).annotationsAt(0).shapes();
    CHECK(shapes.size() == 2 && shapes[0].type() == ShapeType::Skeleton && shapes[0].visibilityFlags() == QVector<int>({2, 1, 0}));
    CHECK(p.labelSchema().templateForClass(shapes[0].labelId()).pointNames == QStringList({"left", "right", "head"}));
    CHECK(shapes[1].rotation() == 25 && shapes[1].rect() == QRectF(100, 100, 100, 40));
    CHECK(controller.whyLeft().isEmpty());

    // Key points that the user made stay as they are, and so does the prediction.
    LabelSchema &schema = p.labelSchema();
    const KeypointTemplate own = KeypointTemplate::fromNames("mine", "mine", {"nose", "tail"});
    schema.addKeypointTemplate(own);
    schema.setClassKeypointTemplate(shapes[0].labelId(), own.id);
    store.setFramePredictions(1, {skeleton, turned});
    p.setAnnotations(1, FrameAnnotations());
    CHECK(controller.acceptFrame(1) == 1 && store.visibleCount(1) == 1);
    CHECK(schema.templateForClass(shapes[0].labelId()).pointNames == own.pointNames && std::as_const(p).annotationsAt(1).shapes().size() == 1);
    CHECK(controller.whyLeft().contains("person") && !controller.acceptOne(1, store.allPredictions(1).first().id) && !controller.whyLeft().isEmpty());
    // The usual 17 points are the user's as well, once something is labelled with them.
    schema.setClassKeypointTemplate(shapes[0].labelId(), QString());
    CHECK(controller.acceptFrame(1) == 0 && schema.templateForClass(shapes[0].labelId()).pointCount() == 17);
    store.clearAll();
    CHECK(manager.registry().removeUserModel(id, &error));

    // Classes of images: red, green or blue. OpenCV has blue first.
    ImageClassifier classifier;
    ModelSpec spec;
    spec.displayName = "colours";
    spec.family = "classes";
    CHECK(classifier.load(spec, data + "classes.onnx", {"red", "green", "blue"}, &error));
    const QVector<float> shares = classifier.classify(cv::Mat(40, 60, CV_8UC3, cv::Scalar(20, 30, 220)), &error);
    CHECK(shares.size() == 3 && shares[0] > 0.9f);
    CHECK(!classifier.load(spec, data + "classes.onnx", {"one", "two"}, &error) && error.contains("3"));
    CHECK(!classifier.load(spec, data + "rfdetr_outlines.onnx", {}, &error) && !error.isEmpty());
    // Before a training the models leave the card; what was never loaded is no problem either.
    {
        ImageClassWorker worker;
        QVector<float> answer;
        QObject::connect(&worker, &ImageClassWorker::classified, &worker, [&](quint64, int, const QVector<float> &all, const QString &why) { answer = all; error = why; });
        worker.configure(spec, data + "classes.onnx", {"red", "green", "blue"}, int(ExecutionProvider::Cpu));
        worker.classify(1, 0, cv::Mat(40, 60, CV_8UC3, cv::Scalar(20, 30, 220)));
        CHECK(answer.size() == 3 && error.isEmpty());
        worker.release();
        worker.classify(2, 0, cv::Mat(40, 60, CV_8UC3, cv::Scalar(20, 30, 220)));
        CHECK(answer.isEmpty() && !error.isEmpty());
        SamController sam(&p);
        ClipController clip(&p, &annotations);
        SimilarImages similar(&p);
        ImageClassRun classes(&p);
        sam.release();
        clip.release();
        similar.release();
        classes.release();
        CHECK(!sam.isActive() && !sam.isBusy() && !clip.isBusy() && !similar.isRunning() && !classes.isRunning());
    }
    const QVector<float> softened = ImageClassifier::asShares({2.0f, 1.0f, -3.0f}, true), several = ImageClassifier::asShares({2.0f, -2.0f}, false);
    CHECK(std::fabs(softened[0] - 0.727f) < 0.01f && std::fabs(several[0] - 0.881f) < 0.01f && std::fabs(several[1] - 0.119f) < 0.01f);
}

// A real training, small enough for a processor: which images have a red square on them?
static void testClassTraining(const QString &root)
{
    std::printf("-- training a model for classes of images\n");
    const QString python = qEnvironmentVariable("PYTHON");
    bool good = false, told = false;
    if (!python.isEmpty()) {
        TrainRun::examine(python, qApp, [&](const QJsonObject &found) {
            good = !found.contains("error") && found["missing"].toArray().isEmpty();
            told = true;
        }, {"torch", "torchvision", "PIL", "onnx"});
        CHECK(QTest::qWaitFor([&] { return told; }, 90000));
    }
    if (!good) {
        std::printf("   left out: PYTHON has no torch, torchvision and onnx\n");
        return;
    }
    QDir().mkpath(root + "/shapes");
    std::mt19937 random(3);
    const auto number = [&random](int from, int to) { return std::uniform_int_distribution<int>(from, to)(random); };
    for (int i = 0; i < 60; ++i) {
        QImage image(96, 72, QImage::Format_RGB32);
        image.fill(QColor(number(40, 90), number(40, 90), number(40, 90)));
        QPainter painter(&image);
        painter.fillRect(number(5, 50), number(5, 30), 34, 34, i % 2 ? QColor(230, 30, 30) : QColor(30, 60, 230));
        painter.end();
        image.save(QStringLiteral("%1/shapes/%2.png").arg(root).arg(i, 2, 10, QLatin1Char('0')));
    }
    Project p;
    QString error;
    CHECK(p.openFolder(root + "/shapes", &error));
    ImageClassSet classes;
    const int red = classes.schema.addClass("red", Qt::red), blue = classes.schema.addClass("blue", Qt::blue);
    classes.onlyOne = true;
    p.setImageClasses(classes);
    for (int i = 0; i < 50; ++i) {
        FrameAnnotations a;
        a.setImageClasses({i % 2 ? red : blue});
        p.setAnnotations(i, a);
    }
    DetectorDataset::Options options;
    options.task = DetectorDataset::Task::Classes;
    options.name = "red or blue";
    options.val = 0.2;
    const DetectorDataset::Result written = DetectorDataset::write(p, root + "/class training", options);
    CHECK(written.ok && written.images[0] + written.images[1] == 50 && written.classes == QStringList({"red", "blue"}));
    TrainRun run;
    TrainRun::Setup setup{python, root + "/class training/train_classes.py", root + "/class training/trained",
                          {"--model", "nano", "--no-pretrained", "--steps", "24", "--batch", "10", "--resolution", "64", "--lr", "2e-3", "--device", "cpu"}};
    CHECK(run.start(setup, &error));
    CHECK(QTest::qWaitFor([&] { return !run.isActive(); }, 170000));
    const TrainRun::Progress &progress = run.progress();
    CHECK(run.state() == TrainRun::State::Done && progress.measured.size() >= 4 && progress.measure == "accuracy" && !progress.modelPath.isEmpty());
    if (run.state() != TrainRun::State::Done)
        std::printf("     %s\n", qPrintable(run.error()));
    std::printf("     accuracy %.2f after %d steps\n", progress.detectorScores["accuracy"].toDouble(), progress.step);
    CHECK(progress.detectorScores["accuracy"].toDouble() >= 0.7 && TrainRun::canContinue(run.output()));

    // The trained model at work, on images that it never saw.
    const QString id = ModelManager::instance().addTrained(progress.modelPath, QString(), &error);
    CHECK(!id.isEmpty() && ModelManager::instance().selectedModelId(ModelTask::Classification) == id);
    ImageClassRun classify(&p);
    QVector<ImageClassRun::Answer> answers;
    bool finished = false;
    QObject::connect(&classify, &ImageClassRun::finished, [&](const QVector<ImageClassRun::Answer> &all, const QString &why) {
        answers = all;
        finished = true;
        CHECK(why.isEmpty());
    });
    CHECK(classify.start({50, 51, 52, 53, 54, 55, 56, 57, 58, 59}, &error) && QTest::qWaitFor([&] { return finished; }, 30000));
    int right = 0;
    for (const ImageClassRun::Answer &answer : std::as_const(answers))
        right += answer.classes.value(0).first == (answer.frame % 2 ? "red" : "blue") ? 1 : 0;
    std::printf("     %d of %d new images right\n", right, int(answers.size()));
    CHECK(answers.size() == 10 && right >= 7);
    CHECK(ModelManager::instance().registry().removeUserModel(id, &error));
}
