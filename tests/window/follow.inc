// Following with SAM from the window, and what an agent does with following, wrong labels,
// similar images and outlines.
#define private public
#include "ui/followdialog.h"
#undef private
#include "ai/followrun.h"
#include "ai/livetrack.h"

static void testFollowWindow(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- following from the window\n");
    rollingBall(tmp + "/roll", 7);
    CHECK(openFolder(w, tmp + "/roll"));
    w.project.setLabelSchema(LabelSchema());
    const int ball = w.project.labelSchema().addClass("ball", Qt::red);
    const int flat = w.project.labelSchema().addClass("flat", Qt::blue, RectShapeFlag, QString());
    w.annotations->notifyLabelSchemaChanged();
    w.annotations->clearHistory();
    const auto ballBox = [](int f) { return QRectF(110 + 14 * f, 250, 180, 180); };
    w.annotations->addShape(2, AnnoShape::makeRect(ballBox(2), ball));
    w.annotations->addShape(2, AnnoShape::makeRect(QRectF(20, 20, 60, 60), flat));
    w.annotations->addShape(2, AnnoShape::makeKeypoint(QPointF(5, 5), ball));
    w.onFrameRequested(2);

    // The question: where to, and what it becomes.
    {
        FollowDialog dialog(w.project, {0}, &w);
        CHECK(dialog.m_forward->isChecked() && dialog.m_to->minimum() == 4 && dialog.m_to->maximum() == 7 && dialog.m_to->value() == 7);
        CHECK(dialog.settings().from == 2 && dialog.settings().to == 6 && dialog.settings().shapes.size() == 1);
        dialog.m_backward->setChecked(true);
        CHECK(dialog.m_to->minimum() == 1 && dialog.m_to->maximum() == 2 && dialog.settings().to == 0);
        CHECK(dialog.m_outlines->isEnabled());
        FollowDialog boxesOnly(w.project, {0, 1, 2}, &w);
        CHECK(boxesOnly.m_shapes.size() == 2 && !boxesOnly.m_outlines->isEnabled() && !boxesOnly.settings().outlines);   // one may not be an outline
    }
    // Nothing chosen.
    w.ui->graphicsView->selectShapes({2});
    whenAsked([](QMessageBox *box) { CHECK(box->text().contains("Select a box")); box->accept(); });
    action(w, "actionFollow_Shapes")->trigger();

    const ModelManager &manager = ModelManager::instance();
    if (!manager.isUsable("edgetam-video")) {
        std::printf("   left out: EdgeTAM is not here\n");
        return;
    }
    ModelManager::instance().use("edgetam-video");
    w.ui->graphicsView->selectShapes({0});
    QTimer::singleShot(200, &w, [&w] {
        auto *dialog = qobject_cast<FollowDialog *>(QApplication::activeModalWidget());
        CHECK(dialog && dialog->m_start->isEnabled() && dialog->m_model->currentData() == "edgetam-video");
        if (dialog) {
            keepShot(*dialog, "follow.png");
            dialog->m_outlines->setChecked(true);
            dialog->accept();
        }
    });
    action(w, "actionFollow_Shapes")->trigger();
    CHECK(w.followRun->isRunning() && w.runInProgress && w.runProgress);
    CHECK(QTest::qWaitFor([&w] { return !w.followRun->isRunning(); }, 120000));
    QApplication::processEvents();
    CHECK(!w.runInProgress && !w.runProgress && w.project.currentIndex() == 2);
    const TrackTimeline &tracks = std::as_const(w.project).tracks();
    CHECK(tracks.trackCount() == 1);
    if (tracks.trackCount() == 1) {
        const AnnoTrack &track = tracks.tracks().first();
        CHECK(track.type() == ShapeType::Polygon && track.firstFrame() == 2 && track.lastFrame() == 6 && track.keyframeCount() == 5);
        for (int f = 2; f < 7; ++f) {
            const QRectF both = track.shapeAt(f)->boundingRect() & ballBox(f), all = track.shapeAt(f)->boundingRect() | ballBox(f);
            CHECK(both.width() * both.height() > 0.85 * all.width() * all.height());
        }
    }
    CHECK(w.annotations->undoStack()->undoText().contains("Follow"));
    w.annotations->undoStack()->undo();
    CHECK(tracks.isEmpty() && std::as_const(w.project).annotationsAt(2).shapes().size() == 3);
}

// The user's way through a video: mark the first frame, watch, pause, correct, draw what is new, go on.
static void testLiveWindow(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- tracking from the window while one watches\n");
    using State = LiveTrackRun::State;
    rollingBall(tmp + "/live", 9);
    CHECK(openFolder(w, tmp + "/live"));
    w.project.setLabelSchema(LabelSchema());
    const int ball = w.project.labelSchema().addClass("ball", Qt::red), sports = w.project.labelSchema().addClass("sports ball", Qt::blue);
    w.annotations->notifyLabelSchemaChanged();
    w.annotations->clearHistory();
    const auto ballBox = [](int f) { return QRectF(110 + 14 * f, 250, 180, 180); };
    AnnotationGraphicsView *view = w.ui->graphicsView;
    TrackPanel *panel = w.trackPanel;
    const auto child = [panel](const char *name) { return panel->findChild<QWidget *>(name); };
    auto *go = panel->findChild<QPushButton *>("liveTrack"), *stop = panel->findChild<QPushButton *>("liveStop");
    auto *model = panel->findChild<QComboBox *>("liveModel");
    CHECK(go && stop && model && go->text() == "Track From Here" && !stop->isEnabled() && child("liveLost") && !child("liveLost")->isVisibleTo(panel));
    CHECK(model->findData("simple") > 0 && model->itemData(0).toString().isEmpty() && model->itemText(0).startsWith("Automatic"));
    model->setCurrentIndex(model->findData("simple"));
    emit model->activated(model->currentIndex());
    panel->findChild<QCheckBox *>("livePauseNew")->setChecked(false);
    panel->findChild<QCheckBox *>("livePauseLost")->setChecked(true);
    auto *often = panel->findChild<QCheckBox *>("livePauseOften");
    often->setChecked(true);
    panel->findChild<QSpinBox *>("liveOften")->setValue(3);
    CHECK(w.liveTrack->settings().model == "simple" && w.liveTrack->settings().pauseEvery == 3 && !w.liveTrack->settings().pauseWhenNew);

    // The app has the simple tracker's files built in; this program looks for them beside itself.
    QDir().mkpath(ModelManager::programDirectory());
    for (const char *name : {"nanotrack_backbone_sim.onnx", "nanotrack_head_sim.onnx"})
        QFile::copy(TestPaths::project(QStringLiteral("bundled-models/") + name), ModelManager::programDirectory() + '/' + name);
    if (!QFileInfo::exists(ModelManager::programDirectory() + "/nanotrack_head_sim.onnx")) {
        std::printf("   left out: the simple tracker is not here\n");
        return;
    }

    // Nothing is marked: it says so.
    whenAsked([](QMessageBox *box) { CHECK(box->text().contains("Draw one first")); box->accept(); });
    go->click();
    CHECK(w.liveTrack->state() == State::Idle && !w.runInProgress);

    w.annotations->addShape(0, AnnoShape::makeRect(ballBox(0), ball));
    w.onFrameRequested(0);
    go->click();
    CHECK(w.liveTrack->isRunning() && w.runInProgress && go->text() == "Pause" && stop->isEnabled() && !w.framePanel->isEnabled());
    const auto held = [&w] { return QTest::qWaitFor([&w] { return !w.liveTrack->isRunning(); }, 60000); };
    CHECK(held() && w.liveTrack->state() == State::Paused && w.project.currentIndex() == 3 && w.shownFrame == 3 && go->text() == "Go On" && !w.runInProgress && w.framePanel->isEnabled());
    CHECK(std::as_const(w.project).resolvedShapes(3).size() == 1 && panel->findChild<QLabel *>("trackStatus")->text().contains("3 frame"));
    // Nothing is cut off at the width that the dock has at first.
    QWidget *content = panel->findChild<QScrollArea *>()->widget();
    CHECK(content->minimumSizeHint().width() <= 300 && content->width() >= content->minimumSizeHint().width());
    std::printf("   the panel: %d of %d pixels, needs %d\n", content->width(), panel->width(), content->minimumSizeHint().width());
    if (!TestPaths::shots().isEmpty()) {
        const QSize before = content->size();
        content->resize(250, content->sizeHint().height());
        content->grab().save(TestPaths::shots() + "/live_panel.png");
        content->resize(before);
    }
    if (std::as_const(w.project).resolvedShapes(3).isEmpty())
        return;

    // Corrected by hand, a second one drawn, and on with Space.
    AnnoShape shape = std::as_const(w.project).resolvedShapes(3).first();
    shape.setRect(ballBox(3));
    w.annotations->editShape(3, 0, shape, "corrected");
    w.annotations->addShape(3, AnnoShape::makeRect(ballBox(3).adjusted(40, 40, -40, -40), sports));
    view->setFocus();
    QTest::keyClick(view, Qt::Key_Space);
    CHECK(w.liveTrack->isRunning());
    // A click on the image pauses, and changes nothing.
    const int shapes = int(std::as_const(w.project).resolvedShapes(w.project.currentIndex()).size());
    QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->viewport()->rect().center());
    CHECK(held() && w.liveTrack->state() == State::Paused && w.project.currentIndex() >= 3 && w.project.currentIndex() < 6);
    CHECK(int(std::as_const(w.project).resolvedShapes(w.project.currentIndex()).size()) == shapes && std::as_const(w.project).tracks().trackCount() == 2);

    // Space held to pan is no tap.
    QTest::keyPress(view, Qt::Key_Space);
    QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->viewport()->rect().center());
    QTest::keyRelease(view, Qt::Key_Space);
    CHECK(w.liveTrack->state() == State::Paused);

    // One that is lost: what the panel offers.
    often->setChecked(false);
    while (w.liveTrack->state() == State::Paused && w.project.currentIndex() < 8) {
        go->click();
        CHECK(held());
    }
    CHECK(w.project.currentIndex() == 8);
    for (int id : std::as_const(w.project).tracks().trackIds())
        CHECK(std::as_const(w.project).tracks().track(id)->lastFrame() == 8);
    stop->click();
    CHECK(w.liveTrack->state() == State::Idle && go->text() == "Track From Here" && !stop->isEnabled());

    // Something new: drawn dashed, taken with Enter, a click or refused with Delete.
    Prediction seen;
    seen.id = "live-8-0";
    seen.box = QRectF(20, 20, 80, 60);
    seen.points = {seen.box.topLeft(), seen.box.bottomRight()};
    seen.score = 0.9f;
    seen.modelClassName = "sports ball";
    const int before = int(std::as_const(w.project).annotationsAt(8).shapes().size());
    for (const char *how : {"enter", "click", "delete"}) {
        w.predictionStore->setFramePredictions(8, {seen});
        view->selectShapes({});
        view->setClickTakesPredictions(true);
        view->setFocus();
        if (*how == 'e')
            QTest::keyClick(view, Qt::Key_Return);
        else if (*how == 'c')
            QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->mapFromScene(seen.box.center()));
        else
            QTest::keyClick(view, Qt::Key_Delete);
        CHECK(w.predictionStore->allPredictions(8).isEmpty());
        CHECK(int(std::as_const(w.project).annotationsAt(8).shapes().size()) == before + (*how == 'd' ? 0 : 1));
        if (*how != 'd')
            w.annotations->undoStack()->undo();
    }
    view->setClickTakesPredictions(false);

    // Another source ends it.
    w.onFrameRequested(0);
    go->click();
    CHECK(w.liveTrack->isRunning() && openFolder(w, tmp + "/frames") && w.liveTrack->state() == State::Idle);
    w.liveTrack->stop();
    CHECK(!w.runInProgress);
    w.annotations->undoStack()->setClean();
}

static void testAgentCurate(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- agent tools for outlines, following, wrong labels and similar images\n");
    rollingBall(tmp + "/agentball", 6);
    CHECK(openFolder(w, tmp + "/agentball"));
    w.project.setLabelSchema(LabelSchema());
    const int ball = w.project.labelSchema().addClass("sports ball", Qt::red);
    w.annotations->notifyLabelSchemaChanged();
    w.annotations->clearHistory();
    McpAccess::setAllowedFolders({tmp});
    McpHost host(&w, false);
    int id = 0;
    const auto call = [&](const QString &tool, const QJsonObject &args) {
        QJsonObject out;
        bool answered = false;
        host.server()->handle({{"jsonrpc", "2.0"}, {"id", ++id}, {"method", "tools/call"}, {"params", QJsonObject{{"name", tool}, {"arguments", args}}}},
                              nullptr, [&](const McpServer::Reply &reply) { out = reply.message["result"].toObject(); answered = true; });
        CHECK(QTest::qWaitFor([&answered] { return answered; }, 60000));
        return out;
    };
    const auto finished = [&](QJsonObject reply) {
        for (int i = 0; i < 10; ++i) {
            const QJsonObject content = reply["structuredContent"].toObject();
            if (reply["isError"].toBool() || !content.contains("job_id") || content.contains("result") || (content.contains("state") && content["state"] != "running"))
                break;
            reply = call("job_status", {{"job_id", content["job_id"]}, {"wait_seconds", 20}});
        }
        return reply;
    };
    host.server()->handle({{"jsonrpc", "2.0"}, {"id", 0}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}, {"clientInfo", QJsonObject{{"name", "robot"}}}}}},
                          nullptr, [](const McpServer::Reply &) {});
    const auto refused = [](const QJsonObject &r) { return r["isError"].toBool(); };
    const auto text = [](const QJsonObject &r) { return QString::fromUtf8(QJsonDocument(r).toJson(QJsonDocument::Compact)); };
    const auto shapes = [&w] { return std::as_const(w.project).annotationsAt(0).shapes(); };
    const auto area = [&](int i) { return MaskPaint::areaOf({shapes().value(i).points()}); };

    // Outlines.
    CHECK(refused(call("edit_outlines", {{"frame", 1}, {"action", "paint"}, {"class", "sports ball"}})));   // where?
    CHECK(refused(call("edit_outlines", {{"frame", 1}, {"action", "paint"}, {"path", QJsonArray{QJsonArray{200, 340}}}})));   // what?
    QJsonObject r = call("edit_outlines", {{"frame", 1}, {"action", "paint"}, {"class", "sports ball"}, {"radius", 40}, {"path", QJsonArray{QJsonArray{200, 340}, QJsonArray{260, 340}}}});
    CHECK(!refused(r) && shapes().size() == 1 && shapes()[0].type() == ShapeType::Polygon && std::fabs(area(0) - (M_PI * 1600 + 4800)) < 150);
    const QString first = shapes().value(0).id();
    r = call("edit_outlines", {{"frame", 1}, {"action", "erase"}, {"ids", QJsonArray{first}}, {"radius", 5}, {"path", QJsonArray{QJsonArray{230, 280}, QJsonArray{230, 400}}}});
    CHECK(!refused(r) && shapes().size() == 2 && !shapes()[0].attributes().value(ShapeAttribute::kObjectGroup).toString().isEmpty());
    CHECK(!refused(call("undo", {})) && shapes().size() == 1);
    CHECK(refused(call("edit_outlines", {{"frame", 1}, {"action", "join"}, {"ids", QJsonArray{first}}})));
    call("edit_outlines", {{"frame", 1}, {"action", "paint"}, {"class", "sports ball"}, {"radius", 10}, {"path", QJsonArray{QJsonArray{200, 340}}}});
    const QString second = shapes().value(1).id();
    const double before = area(0);
    CHECK(!refused(call("edit_outlines", {{"frame", 1}, {"action", "cut_out"}, {"ids", QJsonArray{second, first}}})) && std::fabs(before - area(0) - M_PI * 100) < 25);
    CHECK(!refused(call("edit_outlines", {{"frame", 1}, {"action", "fill_holes"}, {"ids", QJsonArray{first}}})) && std::fabs(before - area(0)) < 60);
    CHECK(!refused(call("edit_outlines", {{"frame", 1}, {"action", "join"}, {"ids", QJsonArray{first, second}}})) && shapes().size() == 1);
    const int points = int(shapes()[0].points().size());
    CHECK(!refused(call("edit_outlines", {{"frame", 1}, {"action", "simplify"}, {"ids", QJsonArray{first}}, {"tolerance", 4}})) && shapes()[0].points().size() < points);
    // The smaller one covers all of the larger one's kind: nothing would be left.
    w.annotations->clearFrame(0);

    // Similar images.
    const ModelManager &manager = ModelManager::instance();
    if (manager.isUsable(manager.selectedModelId(ModelTask::ClipImage))) {
        r = finished(call("find_similar_images", {{"words", "a red ball"}, {"count", 3}, {"wait_seconds", 40}}));
        CHECK(!refused(r) && text(r).contains("likeness") && text(r).count("\"frame\"") >= 3 && !w.similarDialog);
        CHECK(!refused(finished(call("find_similar_images", {{"count", 2}, {"wait_seconds", 40}}))));
        CHECK(refused(call("find_similar_images", {{"like_frame", 99}})));
        QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/similar").removeRecursively();
    }
    // Wrong labels: on the third image there is one where nothing is.
    if (manager.isUsable("dfine-s")) {
        ModelManager::instance().use("dfine-s");
        CHECK(refused(finished(call("find_label_mistakes", {}))));   // nothing is labelled
        w.annotations->addShape(2, AnnoShape::makeRect(QRectF(600, 20, 150, 150), ball));
        r = finished(call("find_label_mistakes", {{"min_score", 0.3}, {"wait_seconds", 40}}));
        std::printf("   %s\n", qPrintable(text(r["structuredContent"].toObject()).left(420)));
        CHECK(!refused(r) && text(r).contains("nothing_there") && !w.mistakesDialog && !w.runInProgress);
        CHECK(std::as_const(w.project).annotationsAt(2).shapes().size() == 1);   // it only says so
    }
    if (manager.isUsable("edgetam-video")) {
        ModelManager::instance().use("edgetam-video");
        w.annotations->clearFrame(2);
        w.annotations->addShape(0, AnnoShape::makeRect(QRectF(110, 250, 180, 180), ball));
        const QString box = shapes()[0].id();
        CHECK(refused(call("follow_objects", {{"frame", 1}, {"ids", QJsonArray{"nobody"}}, {"to_frame", 4}})));
        r = finished(call("follow_objects", {{"frame", 1}, {"ids", QJsonArray{box}}, {"to_frame", 4}, {"result", "boxes"}, {"wait_seconds", 50}}));
        const TrackTimeline &tracks = std::as_const(w.project).tracks();
        CHECK(!refused(r) && text(r).contains("\"objects_followed\":1") && tracks.trackCount() == 1 && !w.runsForAgent && !w.runInProgress);
        CHECK(tracks.trackCount() == 1 && tracks.tracks().first().type() == ShapeType::Rect && tracks.tracks().first().lastFrame() == 3);
    }
    // A run goes on with what is left.
    if (manager.isUsable("dfine-s")) {
        w.predictionStore->clearAll();
        CHECK(!refused(finished(call("run_detection", {{"frames", QJsonArray{1, 2}}, {"wait_seconds", 40}}))));
        r = finished(call("run_detection", {{"frames", QJsonArray{1, 2, 3}}, {"only_new", true}, {"wait_seconds", 40}}));
        CHECK(text(r).contains("\"frames_processed\":1"));
        r = call("run_detection", {{"frames", QJsonArray{1, 2, 3}}, {"only_new", true}});
        CHECK(!refused(r) && text(r).contains("\"frames_processed\":0"));
        w.autoAnnotator->release();
    }
}
