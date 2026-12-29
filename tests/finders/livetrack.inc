// Tracking while one watches: pause, correct, draw what is new, go on.
#include "ai/gputrials.h"
#include "ai/livetrack.h"

#include "remote/remotecomputer.h"
#include "remote/remotelink.h"
#include "remote/workplace.h"

#include <QPainter>
#include <QTest>

static QStringList liveModelsHere()
{
    QStringList here{LiveTrackRun::kSimple};
    if (ModelManager::instance().isUsable("edgetam-video"))
        here << "edgetam-video";
    return here;
}

static void testLiveTrack()
{
    std::printf("-- tracking while one watches\n");
    // Something tiny of which the model is never sure does not stop everything again and again;
    // one that it was sure of does, once.
    {
        double tiny = 0.6;
        int stops = 0;
        bool guess = false;
        for (double sure : {0.55, 0.48, 0.42, 0.52, 0.44, 0.40, 0.51, 0.38, 0.45, 0.41, 0.36, 0.47}) {
            const bool now = LiveTrackRun::isGuess(sure, guess, &tiny);
            stops += now && !guess;
            guess = now;
        }
        CHECK(stops == 0 && tiny > 0.4 && tiny < 0.6);
        double person = 0.9;
        guess = false;
        for (double sure : {0.92, 0.88, 0.44, 0.47, 0.40, 0.52, 0.9, 0.91}) {
            const bool now = LiveTrackRun::isGuess(sure, guess, &person);
            stops += now && !guess;
            guess = now;
        }
        CHECK(stops == 1 && !guess && person > 0.85);
        CHECK(LiveTrackRun::isGuess(0.1, false, &tiny));
    }
    QTemporaryDir folder;
    for (int f = 0; f < Moving::kFrames; ++f)
        cv::imwrite(folder.filePath(QString("f%1.png").arg(f, 2, 10, QChar('0'))).toStdString(), Moving::frame(f));
    const int last = Moving::kFrames - 1;
    for (const QString &model : liveModelsHere()) {
        const bool simple = model == LiveTrackRun::kSimple;
        std::printf("   %s\n", qPrintable(model));
        Project project;
        QString error;
        CHECK(project.openFolder(folder.path(), &error));
        AnnotationController annotations(&project);
        PredictionStore suggestions;
        const int ball = project.labelSchema().addClass("ball", Qt::red), other = project.labelSchema().addClass("other", Qt::green);
        LiveTrackRun run(&project, &annotations, &suggestions);
        run.setSimpleModel(TestPaths::project("bundled-models/nanotrack_backbone_sim.onnx"), TestPaths::project("bundled-models/nanotrack_head_sim.onnx"));
        LiveTrackRun::Settings settings;
        settings.model = model;
        settings.pauseWhenLost = settings.pauseWhenNew = false;
        run.setSettings(settings);
        CHECK(LiveTrackRun::Settings::load().model == model && !LiveTrackRun::Settings::load().pauseWhenLost);
        LiveTrackRun::Why why = LiveTrackRun::Why::User;
        QString said, problem;
        QList<int> frames;
        int pauseAt = -1;
        QObject::connect(&run, &LiveTrackRun::paused, [&](LiveTrackRun::Why w, const QString &text) { why = w; said = text; });
        QObject::connect(&run, &LiveTrackRun::finished, [&](int, int, const QString &text) { problem = text; });
        QObject::connect(&run, &LiveTrackRun::frameAdvanced, [&](int frame) { frames << frame; if (frame == pauseAt) run.pause(); });
        const auto go = [&](const QStringList &only = {}) {
            frames.clear();
            error.clear();
            problem.clear();
            if (!run.start(only, &error))
                return false;
            const bool over = QTest::qWaitFor([&run] { return !run.isRunning(); }, 120000);
            if (!problem.isEmpty())
                std::printf("     %s\n", qPrintable(problem));
            return over && problem.isEmpty();
        };
        const auto tracks = [&]() -> const TrackTimeline & { return std::as_const(project).tracks(); };
        const auto indexOf = [&](int track) {
            const QVector<AnnoShape> shapes = std::as_const(project).resolvedShapes(project.currentIndex());
            return int(std::find_if(shapes.cbegin(), shapes.cend(), [&](const AnnoShape &s) { return s.trackId() == track; }) - shapes.cbegin());
        };

        CHECK(!go() && !error.isEmpty() && annotations.undoStack()->count() == 0);      // nothing there
        AnnoShape green = AnnoShape::makeRect(Moving::greenBox(0), other);
        green.setAttribute("colour", "green");
        annotations.addShape(0, green);
        pauseAt = 3;
        CHECK(go() && run.state() == LiveTrackRun::State::Paused && why == LiveTrackRun::Why::User && project.currentIndex() == 3 && frames == QList<int>({1, 2, 3}));
        CHECK(tracks().trackCount() == 1 && annotations.undoStack()->count() == 2 && std::as_const(project).annotationsAt(0).shapes().isEmpty());
        if (tracks().trackCount() != 1)
            return;
        const int first = tracks().trackIds().first();
        const auto at = [&](int track, int frame) { const AnnoTrack *t = tracks().track(track); const auto s = t ? t->shapeAt(frame) : std::nullopt; return s ? s->boundingRect() : QRectF(); };
        CHECK(iou(at(first, 3), Moving::greenBox(3)) > 0.7 && tracks().track(first)->labelId() == other && tracks().track(first)->shapeAt(3)->attributes().value("colour") == "green");

        // Corrected, and a new one drawn: both are followed from here, each with its class.
        const QRectF mine = Moving::greenBox(3).adjusted(3, 3, -3, -3);
        AnnoShape corrected = std::as_const(project).resolvedShapes(3).value(indexOf(first));
        corrected.setRect(mine);
        annotations.editShape(3, indexOf(first), corrected, "corrected");
        annotations.addShape(3, AnnoShape::makeRect(Moving::redBox(3), ball));
        pauseAt = 5;
        CHECK(go() && project.currentIndex() == 5 && frames == QList<int>({4, 5}) && tracks().trackCount() == 2);
        const int second = tracks().trackIds().last();
        CHECK(at(first, 3) == mine && tracks().track(first)->keyframe(3).shape.source() == ShapeSource::Manual);
        CHECK(iou(at(second, 5), Moving::redBox(5)) > 0.6 && tracks().track(second)->labelId() == ball && tracks().track(second)->firstFrame() == 3);
        CHECK(at(first, 5).width() < 90 && iou(at(first, 5), Moving::greenBox(5)) > 0.6);

        // A box that was drawn with a margin keeps it, on every side as much.
        if (!simple) {
            Project loose;
            CHECK(loose.openFolder(folder.path(), &error));
            AnnotationController there(&loose);
            there.addShape(0, AnnoShape::makeRect(Moving::greenBox(0).adjusted(-20, -10, 6, 14), loose.labelSchema().addClass("x", Qt::blue)));
            LiveTrackRun wide(&loose, &there, &suggestions);
            wide.setSettings(settings);
            QObject::connect(&wide, &LiveTrackRun::frameAdvanced, [&wide](int frame) { if (frame == 4) wide.pause(); });
            CHECK(wide.start({}, &error) && QTest::qWaitFor([&wide] { return !wide.isRunning(); }, 60000));
            const QVector<AnnoShape> now = std::as_const(loose).resolvedShapes(4);
            CHECK(now.size() == 1 && iou(now.value(0).boundingRect(), Moving::greenBox(4).adjusted(-20, -10, 6, 14)) > 0.85);
            wide.stop();
        }

        // To the end. The red one is behind the wall on two frames.
        pauseAt = -1;
        CHECK(go() && why == LiveTrackRun::Why::End && project.currentIndex() == last && run.state() == LiveTrackRun::State::Paused);
        CHECK(iou(at(first, last), Moving::greenBox(last)) > 0.6);
        if (!simple)
            CHECK(at(second, 6).isNull() && at(second, 7).isNull() && iou(at(second, last), Moving::redBox(last)) > 0.6);
        else
            std::printf("     behind the wall: %s, at the end %.2f\n", at(second, 6).isNull() ? "gone" : "seen", iou(at(second, last), Moving::redBox(last)));
        CHECK(!run.start({}, &error) && run.state() == LiveTrackRun::State::Paused);     // nowhere to go
        run.stop();
        CHECK(run.state() == LiveTrackRun::State::Idle && problem.isEmpty());

        // Again from an earlier frame: a correction of the user further on stays, and counts.
        CHECK(project.goToFrame(8));
        const QRectF later = Moving::greenBox(8).translated(6, 4);
        corrected.setRect(later);
        annotations.editShape(8, indexOf(first), corrected, "corrected");
        const QRectF early = at(first, 2);
        CHECK(project.goToFrame(5));
        annotations.deleteShape(5, indexOf(second));
        settings.step = 2;
        run.setSettings(settings);
        const int steps = annotations.undoStack()->count();
        CHECK(go({QString("track:%1").arg(first)}));
        CHECK(frames == QList<int>({7, 8, 10, 11}) && at(first, 8) == later && tracks().track(first)->keyframe(8).shape.source() == ShapeSource::Manual);
        CHECK(at(first, 2) == early && !tracks().track(first)->hasKeyframeAt(6) && !at(first, 6).isNull() && annotations.undoStack()->count() == steps + 1);
        CHECK(iou(at(first, 9), Moving::greenBox(9)) > 0.5);     // filled in
        annotations.undoStack()->undo();
        CHECK(tracks().track(first)->hasKeyframeAt(6) && at(first, 8) == later);
        run.stop();

        // Every so many frames.
        settings.step = 1;
        settings.pauseEvery = 2;
        run.setSettings(settings);
        CHECK(project.goToFrame(0) && go() && why == LiveTrackRun::Why::Every && project.currentIndex() == 2 && go() && project.currentIndex() == 4);
        // Elsewhere in between: it begins there.
        CHECK(project.goToFrame(1) && go() && frames == QList<int>({2, 3}));
        run.stop();
        settings.pauseEvery = 0;

        // It waits after each frame, and a pause ends the waiting.
        settings.waitMs = 400;
        run.setSettings(settings);
        QElapsedTimer clock;
        clock.start();
        pauseAt = 3;
        CHECK(project.goToFrame(0) && go() && clock.elapsed() >= 800);
        pauseAt = -1;
        run.stop();
        settings.waitMs = 0;

        if (simple) {
            // No outlines, and it says so.
            Project outlined;
            CHECK(outlined.openFolder(folder.path(), &error));
            AnnotationController there(&outlined);
            there.addShape(0, AnnoShape::makePolygon({{10, 10}, {90, 10}, {50, 90}}, outlined.labelSchema().addClass("x", Qt::blue)));
            LiveTrackRun boxes(&outlined, &there, &suggestions);
            boxes.setSettings(settings);
            CHECK(!boxes.start({}, &error) && error.contains("boxes only") && there.undoStack()->count() == 1 && !boxes.isActive());
            continue;
        }
        // One that is lost: it pauses. Told that it has left, it is not looked for any more.
        settings.pauseWhenLost = true;
        run.setSettings(settings);
        for (int id : tracks().trackIds())
            annotations.deleteTrack(id);
        CHECK(project.goToFrame(3));
        annotations.addShape(3, AnnoShape::makePolygon({{Moving::redBox(3).topLeft()}, {Moving::redBox(3).topRight()}, {Moving::redBox(3).bottomRight()}, {Moving::redBox(3).bottomLeft()}}, ball));
        annotations.addShape(3, AnnoShape::makeRect(Moving::greenBox(3), other));
        bool reached = false;
        for (int i = 0; i < 4 && !reached; ++i)
            reached = go() && why == LiveTrackRun::Why::Lost;      // it may be unsure before that
        CHECK(reached && project.currentIndex() == 6 && run.lostTracks().size() == 1 && said.contains("ball"));
        const int lost = run.lostTracks().value(0);
        CHECK(at(lost, 6).isNull() && !at(lost, 5).isNull() && tracks().track(lost) && tracks().track(lost)->type() == ShapeType::Polygon);
        run.placeHere(lost);
        CHECK(!at(lost, 6).isNull());
        annotations.undoStack()->undo();
        run.hasLeft(lost);
        CHECK(run.lostTracks().isEmpty());
        for (int i = 0; i < 4 && why != LiveTrackRun::Why::End; ++i)
            CHECK(go());
        CHECK(at(lost, last).isNull() && !at(first, last).isNull() == false);
        run.stop();
        run.release();
    }
}

// Tracking as a person does it, on a real video whose tracks are known: the first frame is marked,
// and at every pause what is lost or wrong is put right by them, what has left is let go, and what
// is new is drawn. How much is right, and how often did it need help?
//     live-real MODEL VIDEO-OR-FLIR-NAME [PROJECT.json] [FRAMES] [STEP]
// PICANNOTATE_TEST_COMPUTER, "host|user|key file|program|system", has the models run there.
static void liveReal(const QStringList &given)
{
    if (const QStringList c = qEnvironmentVariable("PICANNOTATE_TEST_COMPUTER").split('|'); c.size() == 5) {
        RemoteComputer there;
        there.name = "there";
        there.host = c[0];
        there.user = c[1];
        there.keyFile = c[2];
        there.program = c[3];
        there.system = c[4];
        there.shell = c[4] == "windows" ? "cmd" : "sh";
        there.version = APP_VERSION;
        WorkPlace::instance().setComputer(RemoteComputers::add(there).id);
        const bool ready = QTest::qWaitFor([] { return WorkPlace::link() && WorkPlace::link()->state() == RemoteLink::State::Ready && !WorkPlace::modelsThere().isEmpty(); }, 60000);
        std::printf("   the models run there: %d, %s\n", ready, qPrintable(executionProviderDisplayName(WorkPlace::provider())));
        if (!ready)
            return;
    }
    // A card of this computer that is known to work: it is not tried first.
    if (const ExecutionProvider card = executionProviderFromString(qEnvironmentVariable("PICANNOTATE_TEST_PROVIDER")); card != ExecutionProvider::Cpu) {
        GpuTrial works;
        works.state = GpuTrial::State::Works;
        GpuTrials::record(card, works);
    }
    const int most = given.value(3, "60").toInt();
    Project project, known;
    QString error;
    QMap<int, QMap<int, QRectF>> truth;      // frame -> track -> box
    if (given.value(1).contains('/')) {
        CHECK(project.openVideo(given.value(1), &error) && known.loadProject(given.value(2), given.value(1)).ok);
        for (const AnnoTrack &track : std::as_const(known).tracks().tracks()) {
            for (int f = 0; f < most; ++f) {
                if (const auto shape = track.shapeAt(f))
                    truth[f].insert(track.id(), shape->boundingRect());
            }
        }
        QTest::qWaitFor([&project, most] { return project.isFrameReady(std::min(most, project.frameCount()) - 1); }, 60000);
    } else {
        const QString root = TestPaths::flir() + "/video_rgb_test";
        QFile file(root + "/coco.json");
        CHECK(file.open(QIODevice::ReadOnly));
        const QJsonObject coco = QJsonDocument::fromJson(file.readAll()).object();
        QMap<int, QString> names;
        for (const QJsonValue &c : coco["categories"].toArray())
            names.insert(c["id"].toInt(), c["name"].toString());
        QMap<QString, int> images;
        for (const QJsonValue &i : coco["images"].toArray()) {
            if (i["file_name"].toString().contains(given.value(1)))
                images.insert(QFileInfo(i["file_name"].toString()).fileName(), i["id"].toInt());
        }
        const QStringList files = images.keys().mid(0, most);
        QHash<int, int> frames;
        for (int f = 0; f < files.size(); ++f)
            frames.insert(images.value(files.at(f)), f);
        for (const QJsonValue &a : coco["annotations"].toArray()) {
            const QJsonArray b = a["bbox"].toArray();
            if (const auto f = frames.constFind(a["image_id"].toInt(-1)); f != frames.cend() && std::min(b[2].toDouble(), b[3].toDouble()) >= 16
                                                                         && QStringList({"person", "car", "truck", "bus", "bike", "motor"}).contains(names.value(a["category_id"].toInt())))
                truth[*f].insert(a["track_id"].toInt(), QRectF(b[0].toDouble(), b[1].toDouble(), b[2].toDouble(), b[3].toDouble()));
        }
        CHECK(project.openImageList(root + "/data", files, &error));
    }
    AnnotationController annotations(&project);
    PredictionStore suggestions;
    const int label = project.labelSchema().addClass("object", Qt::red);
    LiveTrackRun run(&project, &annotations, &suggestions);
    run.setSimpleModel(TestPaths::project("bundled-models/nanotrack_backbone_sim.onnx"), TestPaths::project("bundled-models/nanotrack_head_sim.onnx"));
    LiveTrackRun::Settings settings;
    settings.model = given.value(0);
    settings.step = std::max(1, given.value(4, "1").toInt());
    settings.pauseWhenNew = false;
    settings.pauseEvery = 0;
    run.setSettings(settings);
    QMap<int, int> trackOf;                  // the known one -> ours
    int drawn = 0, corrected = 0, let = 0, pauses = 0;
    LiveTrackRun::Why why = LiveTrackRun::Why::User;
    QObject::connect(&run, &LiveTrackRun::paused, [&](LiveTrackRun::Why w, const QString &) { why = w; ++pauses; });
    QString problem;
    QObject::connect(&run, &LiveTrackRun::finished, [&](int, int, const QString &text) { problem = text; });
    const auto tracks = [&]() -> const TrackTimeline & { return std::as_const(project).tracks(); };
    const auto help = [&] {
        const int frame = project.currentIndex();
        for (auto it = truth[frame].cbegin(); it != truth[frame].cend(); ++it) {
            const AnnoTrack *track = tracks().track(trackOf.value(it.key(), -1));
            if (!track) {
                trackOf.insert(it.key(), annotations.startTrack(frame, AnnoShape::makeRect(it.value(), label), ShapeType::Rect));
                ++drawn;
                continue;
            }
            const auto shape = track->shapeAt(frame);
            if (shape && iou(shape->boundingRect(), it.value()) >= 0.5)
                continue;
            AnnoShape mine = AnnoShape::makeRect(it.value(), label);
            mine.setSource(ShapeSource::Manual);
            annotations.changeKeyframes({{track->id(), {{frame, TrackKeyframe{mine, false, false}}}}}, "corrected");
            ++corrected;
        }
        for (int lost : run.lostTracks()) {
            const int known = trackOf.key(lost, -1);
            if (!truth[frame].contains(known) && !truth.value(frame + 5).contains(known)) {
                run.hasLeft(lost);
                ++let;
            }
        }
    };
    project.goToFrame(0);
    help();
    const int last = std::min(most, project.frameCount()) - 1;
    QObject::connect(&run, &LiveTrackRun::frameAdvanced, [&](int frame) { if (frame >= last) run.pause(); });
    QElapsedTimer clock;
    clock.start();
    qint64 ms = 0;
    while (project.currentIndex() < last) {
        clock.restart();
        if (!run.start({}, &error) || !QTest::qWaitFor([&run] { return !run.isRunning(); }, 1500000) || !problem.isEmpty()) {
            std::printf("   at frame %d: %s %s\n", project.currentIndex(), qPrintable(error), qPrintable(problem));
            break;
        }
        ms += clock.elapsed();
        help();
    }
    run.stop();
    // To see for oneself: green is what was known, red what tracking says.
    if (!TestPaths::shots().isEmpty()) {
        QImage sheet(3 * 640, 2 * 512, QImage::Format_RGB32);
        sheet.fill(Qt::black);
        QPainter painter(&sheet);
        for (int i = 0; i < 6; ++i) {
            const int f = i * last / 5;
            QImage picture = project.frameAt(f).convertToFormat(QImage::Format_RGB32);
            {
                QPainter on(&picture);
                const double wide = std::max(1.0, picture.width() / 640.0);
                for (const QRectF &box : std::as_const(truth[f])) {
                    on.setPen(QPen(QColor(60, 220, 90), wide));
                    on.drawRect(box);
                }
                for (int id : std::as_const(trackOf)) {
                    if (const auto shape = tracks().track(id) ? tracks().track(id)->shapeAt(f) : std::nullopt) {
                        on.setPen(QPen(QColor(255, 60, 60), wide));
                        on.drawRect(shape->boundingRect());
                    }
                }
            }
            picture = picture.scaled(640, 512, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            painter.drawImage((i % 3) * 640, (i / 3) * 512, picture);
        }
        painter.end();
        sheet.save(TestPaths::shots() + QString("/real_%1_%2.png").arg(QFileInfo(given.value(1)).completeBaseName(), given.value(0)));
    }
    int all = 0, hits = 0, close = 0, extra = 0;
    for (int f = 0; f <= last; ++f) {
        for (auto it = truth[f].cbegin(); it != truth[f].cend(); ++it) {
            if (!trackOf.contains(it.key()) || tracks().track(trackOf.value(it.key()))->firstFrame() > f)
                continue;           // not marked yet: a person had not paused there
            ++all;
            const auto shape = tracks().track(trackOf.value(it.key()))->shapeAt(f);
            const double fits = shape ? iou(shape->boundingRect(), it.value()) : 0.0;
            hits += fits >= 0.5 ? 1 : 0;
            close += fits >= 0.75 ? 1 : 0;
        }
        for (auto it = trackOf.cbegin(); it != trackOf.cend(); ++it)
            extra += !truth[f].contains(it.key()) && tracks().track(it.value()) && tracks().track(it.value())->isLiveAt(f) ? 1 : 0;
    }
    std::printf("   %s, %s, every %d: %d frames, %.0f ms each; %d objects drawn, %d corrected, %d let go, %d pauses\n      %.1f%% of %d boxes right (overlap 0.5), %.1f%% close (0.75); %d boxes where nothing is known\n",
                qPrintable(given.value(0)), qPrintable(QFileInfo(given.value(1)).fileName()), settings.step, last + 1, double(ms) / std::max(1, last / settings.step), drawn, corrected, let, pauses,
                100.0 * hits / std::max(1, all), all, 100.0 * close / std::max(1, all), extra);
}

// follow-long PROVIDER [FRAMES] [OBJECTS]: how long each frame takes on a card once the memory of the
// objects has grown to its full size. The card's own memory is read beside it, with nvidia-smi.
static void followLong(const QStringList &given)
{
    const ExecutionProvider provider = executionProviderFromString(given.value(0));
    const int frames = given.value(1, "24").toInt(), objects = given.value(2, "3").toInt();
    for (const QString &id : videoModelsHere()) {
        SamVideo sam;
        QString error;
        if (!sam.load({id, ModelManager::instance().localPath(id), provider}, &error)) {
            std::printf("   %s: %s\n", qPrintable(id), qPrintable(error));
            continue;
        }
        sam.begin(frames);
        QElapsedTimer clock;
        for (int f = 0; f < frames; ++f) {
            clock.restart();
            bool ok = sam.look(Moving::frame(f % 6), &error);
            for (int i = 0; i < objects && ok; ++i) {
                SamVideo::Outcome one;
                ok = f == 0 ? sam.add(i % 2 ? Moving::greenBox(0) : Moving::redBox(0), {}, &one, &error) : sam.follow(i, &one, &error);
            }
            std::printf("%s%lld", f == 0 ? qPrintable(QString("   %1 on %2: ms ").arg(id, executionProviderDisplayName(sam.activeProvider()))) : " ", (long long)clock.elapsed());
            if (!ok) {
                std::printf("   %s", qPrintable(error));
                break;
            }
        }
        std::printf("\n");
    }
}
