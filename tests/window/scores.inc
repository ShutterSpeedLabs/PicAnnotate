// Scores of models, two sets of labels, look-alikes, and training a detector.
#define private public
#include "ui/classifydialog.h"
#include "ui/detectortrainwindow.h"
#include "ui/lookalikesdialog.h"
#include "ui/mistakesdialog.h"
#include "ui/scorespage.h"
#undef private
#include "ai/autoannotator.h"
#include "ai/scorerun.h"

static DetectionScores::Found seenAt(int frame, int label, const QRectF &box, double score)
{
    DetectionScores::Found one;
    one.frame = frame;
    one.labelId = label;
    one.box = box;
    one.score = score;
    return one;
}

static void testScoresPage(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- scores in the window\n");
    busyFolder(tmp + "/scored", 12);
    CHECK(openFolder(w, tmp + "/scored"));
    w.project.setLabelSchema(LabelSchema());
    const int car = w.project.labelSchema().addClass("car", Qt::red);
    const int truck = w.project.labelSchema().addClass("truck", Qt::green);
    w.annotations->notifyLabelSchemaChanged();
    const QRectF place(40, 50, 120, 90), other(250, 200, 100, 60);
    for (int f = 0; f < 8; ++f) {
        w.annotations->addShape(f, AnnoShape::makeRect(place, car));
        if (f < 4)
            w.annotations->addShape(f, AnnoShape::makeRect(other, truck));
    }
    w.annotations->clearHistory();
    action(w, "actionScores")->trigger();
    ExplorerWindow *e = w.explorer;
    CHECK(e && e->m_pages->currentWidget() == e->m_scores);
    ScoresPage *page = e->m_scores;
    CHECK(page->m_note->text().contains("New Run") && !page->result() && !page->m_unsure->isEnabled());

    // One that is nearly always right, and one that takes trucks for cars and doubles things.
    ModelRun good, poor;
    good.name = "good model";
    poor.name = "poor model";
    for (int f = 0; f < 12; ++f) {
        good.frames << f;
        poor.frames << f;
        good.found << seenAt(f, car, place, f < 8 ? 0.9 : 0.5);
        if (f < 4)
            good.found << seenAt(f, truck, other, 0.8);
        poor.found << seenAt(f, car, place.translated(2, 0), 0.7) << seenAt(f, car, place.translated(-3, 1), 0.65);
        if (f < 4)
            poor.found << seenAt(f, car, other, 0.72);
    }
    page->add(poor);
    CHECK(page->result() && page->result()->images == 8 && page->result()->count(DetectionScores::Mistake::Kind::OtherClass) == 4);
    page->add(good);
    CHECK(page->result() && page->result()->ap > 0.999 && page->result()->mistakes.isEmpty() && page->m_table->rowCount() == 2);
    CHECK(page->m_runs->count() == 2 && page->m_summary->text().contains("100.0"));
    page->m_runs->setCurrentIndex(page->m_runs->findText("poor", Qt::MatchContains));
    page->m_others->setCurrentIndex(page->m_others->findText("good", Qt::MatchContains));
    page->compute();
    CHECK(page->m_other && page->m_table->columnCount() == 12 && page->m_against->isVisibleTo(page) && page->m_curve->curves().size() == 2);
    CHECK(page->m_table->item(0, 0)->text() == "car" && page->m_against->chart().bars[2].count == 8);
    QTest::qWait(100);
    keepShot(*e, "explorer_scores.png");
    // Numbers lead to their images.
    emit page->m_pairs->cellClicked(1, 0);          // trucks found as cars
    CHECK(e->foundFrames() == QList<int>({0, 1, 2, 3}) && e->m_pages->currentIndex() == ExplorerWindow::Images && e->m_count->text().contains("truck"));
    e->showPage(ExplorerWindow::Scores);
    emit page->m_mistakes->barClicked(page->m_mistakes->chart(), 3);
    CHECK(e->foundFrames().size() == 8);
    // Only the images of a search.
    e->setSearch("truck");
    e->showPage(ExplorerWindow::Scores);
    page->m_searched->setChecked(true);
    CHECK(page->result() && page->result()->images == 4);
    page->m_searched->setChecked(false);
    // A label changes: the scores are worked out anew when somebody looks.
    w.annotations->clearFrame(7);
    e->refreshPage();
    CHECK(page->result() && page->result()->images == 7);
    w.annotations->undoStack()->undo();
    // The images without labels that it is least sure of.
    page->m_runs->setCurrentIndex(page->m_runs->findText("good", Qt::MatchContains));
    page->compute();
    page->m_unsure->click();
    CHECK(e->foundFrames().size() == 4 && e->foundFrames().first() >= 8 && e->m_images->gallery()->items().first().note.contains("car 0.50"));

    // The predictions that wait, and a real look with the built-in detector.
    Prediction waiting;
    waiting.box = place;
    waiting.points = {place.topLeft(), place.bottomRight()};
    waiting.score = 0.9f;
    waiting.modelClassName = "car";
    w.predictionStore->setFramePredictions(0, {waiting});
    e->showPage(ExplorerWindow::Scores);
    page->add(ModelRuns::fromPredictions(w.project, w.predictionStore->everything(), "waiting"));
    CHECK(page->result() && page->result()->images == 1 && page->result()->of(car)->right == 1);
    w.predictionStore->clearAll();
    const int before = page->m_runs->count();
    whenAsked([](QMessageBox *box) {
        for (QAbstractButton *button : box->buttons()) {
            if (button->text().contains("Labelled"))
                button->click();
        }
    });
    page->newRun(ModelTask::Detection);
    CHECK(QTest::qWaitFor([&] { return !w.scoreRun->isRunning() && page->m_runs->count() == before + 1; }, 90000));
    CHECK(page->result() && page->result()->images == 8 && w.predictionStore->isEmpty());
    std::printf("     the built-in detector on noise: %d found\n", page->result() ? page->result()->found : -1);
    while (page->m_runs->count() > 0)
        page->m_remove->click();
    CHECK(!page->result() && page->m_note->text().contains("New Run"));
}

static void testOtherLabels(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- another person's labels\n");
    const QString folder = tmp + "/ours";
    busyFolder(folder, 4);
    CHECK(openFolder(w, folder));
    w.project.setLabelSchema(LabelSchema());
    const int car = w.project.labelSchema().addClass("car", Qt::red);
    w.annotations->notifyLabelSchemaChanged();
    const QRectF place(40, 50, 120, 90), other(250, 200, 100, 60);
    // Theirs first: saved as a project, then changed into mine.
    const int bus = w.project.labelSchema().addClass("bus", Qt::blue);
    w.annotations->addShape(0, AnnoShape::makeRect(place, bus));
    w.annotations->addShape(1, AnnoShape::makeRect(place, car));
    w.annotations->addShape(1, AnnoShape::makeEllipse(other, car, 20));
    w.annotations->addShape(2, AnnoShape::makeRect(place.translated(25, 0), car));
    w.annotations->addShape(3, AnnoShape::makeRect(place, car));
    QString error;
    CHECK(w.project.save(tmp + "/theirs.pproj", &error));
    for (int f = 0; f < 4; ++f)
        w.annotations->clearFrame(f);
    w.annotations->addShape(0, AnnoShape::makeRect(place, car));
    w.annotations->addShape(1, AnnoShape::makeRect(place, car));
    w.annotations->addShape(2, AnnoShape::makeRect(place, car));
    w.annotations->addShape(3, AnnoShape::makeRect(place, car));
    w.annotations->addShape(3, AnnoShape::makeRect(other, car));
    w.annotations->clearHistory();

    LabelComparison::Result result;
    CHECK(w.compareLabelsWith(tmp + "/theirs.pproj", &result, &error) && result.images == 4 && result.differences.size() == 4);
    w.showDifferences(result, "theirs.pproj");
    MistakesDialog *dialog = w.mistakesDialog;
    CHECK(dialog && dialog->comparesLabels() && dialog->m_list->count() == 4 && !dialog->m_how->isVisible() && dialog->m_takeAll->isVisible());
    CHECK(dialog->m_intro->text().contains("kappa") && dialog->windowTitle().contains("theirs"));
    keepShot(*dialog, "compare_labels.png");
    const auto choose = [dialog](LabelMistake::Kind kind) {
        for (int i = 0; i < dialog->m_list->count(); ++i) {
            if (dialog->m_mistakes.at(dialog->m_list->item(i)->data(Qt::UserRole).toInt()).kind == kind)
                dialog->m_list->setCurrentRow(i);
        }
        return dialog->current() && dialog->current()->kind == kind;
    };
    const auto shapes = [&w](int f) { return std::as_const(w.project).annotationsAt(f).shapes(); };
    CHECK(choose(LabelMistake::Kind::OtherClass) && w.project.currentIndex() == 0);
    dialog->m_take->click();
    CHECK(shapes(0)[0].labelId() == bus && dialog->count() == 3);
    CHECK(choose(LabelMistake::Kind::Loose) && w.suggestionFrame == 2);
    dialog->m_right->click();                           // mine is right
    CHECK(shapes(2)[0].rect() == place && dialog->count() == 2 && w.rightLabels.isEmpty());
    dialog->m_takeAll->click();                         // the ellipse comes, my last box goes
    CHECK(shapes(1).size() == 2 && shapes(1)[1].type() == ShapeType::Ellipse && shapes(1)[1].rotation() == 20 && shapes(3).size() == 1 && dialog->count() == 0);
    w.annotations->undoStack()->undo();
    CHECK(shapes(1).size() == 1 && shapes(3).size() == 2);
    dialog->close();
    CHECK(!w.compareLabelsWith(tmp + "/nothing.pproj", &result, &error) && !error.isEmpty());
}

static void testAlikeWindow(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- more like these, in the window\n");
    const QString folder = tmp + "/alike";
    QDir().mkpath(folder);
    for (int i = 0; i < 3; ++i) {
        QImage image(800, 600, QImage::Format_RGB32);
        image.fill(QColor(190, 175, 150));
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(200, 30, 40));
        for (const QPoint &at : {QPoint(150 + 30 * i, 150), QPoint(520, 300 - 20 * i)})
            p.drawEllipse(at, 70, 70);
        p.setBrush(QColor(50, 150, 60));
        p.drawRect(260, 380, 150, 130);
        p.end();
        CHECK(image.save(QStringLiteral("%1/a%2.png").arg(folder).arg(i)));
    }
    CHECK(openFolder(w, folder));
    w.project.setLabelSchema(LabelSchema());
    const int ball = w.project.labelSchema().addClass("ball", Qt::red);
    w.annotations->notifyLabelSchemaChanged();
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(80, 80, 140, 140), ball));
    w.ui->graphicsView->selectShapes({0});
    action(w, "actionFind_Alike")->trigger();
    LookAlikesDialog *dialog = w.alikeDialog;
    CHECK(dialog && dialog->examples().size() == 1 && dialog->examples()[0].className == "ball" && dialog->m_find->isEnabled());
    keepShot(*dialog, "look_alikes.png");
    w.ui->graphicsView->selectShapes({});
    dialog->m_addUnlike->click();
    CHECK(dialog->m_note->text().contains("Select"));
    if (!ModelManager::instance().isUsable(ModelManager::instance().selectedModelId(ModelTask::ExampleDetection))) {
        std::printf("   left out: OWLv2 is not here\n");
        return;
    }
    const ModelTask task = w.autoAnnotator->task();
    dialog->m_where->setCurrentIndex(dialog->m_where->findData(LookAlikesDialog::AllImages));
    dialog->m_find->click();
    CHECK(w.alikeRunning && !dialog->m_find->isEnabled());
    CHECK(QTest::qWaitFor([&w] { return !w.alikeRunning; }, 170000));
    int found = 0;
    for (int f = 0; f < 3; ++f)
        found += w.predictionStore->visibleCount(f);
    std::printf("     %d found: %s\n", found, qPrintable(dialog->m_note->text().left(120)));
    CHECK(found >= 5 && w.autoAnnotator->task() == task && w.autoAnnotator->detectorOptions().examples.isEmpty());
    keepShot(w, "look_alikes_found.png");
    CHECK(w.predictionController->acceptFrame(1) >= 2 && std::as_const(w.project).annotationsAt(1).shapes()[0].labelId() == ball);
    w.predictionStore->clearAll();
}

static void testDetectorWindow(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- the window for training a detector\n");
    QSettings().remove("training");
    const QString folder = tmp + "/totrain";
    QDir().mkpath(folder);
    for (int i = 0; i < 40; ++i) {
        QImage image(96, 72, QImage::Format_RGB32);
        image.fill(QColor(60 + i, 70, 80));
        QPainter p(&image);
        p.fillRect(10 + i, 12, 34, 34, i % 2 ? QColor(230, 30, 30) : QColor(30, 60, 230));
        p.end();
        CHECK(image.save(QStringLiteral("%1/t%2.png").arg(folder).arg(i, 2, 10, QLatin1Char('0'))));
    }
    CHECK(openFolder(w, folder));
    w.project.setLabelSchema(LabelSchema());
    const int thing = w.project.labelSchema().addClass("thing", Qt::red);
    ImageClassSet classes;
    const int red = classes.schema.addClass("red", Qt::red), blue = classes.schema.addClass("blue", Qt::blue);
    classes.onlyOne = true;
    w.project.setImageClasses(classes);
    w.annotations->notifyLabelSchemaChanged();
    for (int i = 0; i < 30; ++i) {
        FrameAnnotations a;
        a.addShape(AnnoShape::makeRect(QRectF(10 + i, 12, 34, 34), thing));
        a.setImageClasses({i % 2 ? red : blue});
        w.annotations->setFrameAnnotations(i, a, "label");
    }
    w.annotations->clearHistory();
    action(w, "actionTrain_Detector")->trigger();
    DetectorTrainWindow *window = w.detectorTrainWindow;
    CHECK(window && window->task() == DetectorDataset::Task::Classes && window->m_supply->text().contains("30"));
    window->m_task->setCurrentIndex(window->m_task->findData(int(DetectorDataset::Task::Outlines)));
    CHECK(window->m_supply->text().contains("Nothing") && !window->m_start->isEnabled());
    window->m_task->setCurrentIndex(window->m_task->findData(int(DetectorDataset::Task::Boxes)));
    CHECK(window->m_supply->text().contains("30") && window->m_model->count() == 4 && !window->m_modelNote->text().isEmpty());
    CHECK(QDir(window->folder()) != QDir(folder));
    QTest::qWait(100);
    keepShot(*window, "train_detector.png");

    const QString python = qEnvironmentVariable("PICANNOTATE_DETECTOR_PYTHON", qEnvironmentVariable("PYTHON"));
    window->m_python->setText(python);
    window->m_task->setCurrentIndex(window->m_task->findData(int(DetectorDataset::Task::Classes)));
    window->examinePython();
    if (python.isEmpty() || !QTest::qWaitFor([window] { return window->m_pythonGood || !window->m_pythonState->text().contains("..."); }, 90000) || !window->m_pythonGood) {
        std::printf("   training left out: %s\n", qPrintable(window->m_pythonState->text().left(100)));
        return;
    }
    // One without ONNX would fail when all is learnt; without RF-DETR it still does for classes.
    {
        const QJsonObject whole = window->m_found;
        window->m_found["missing"] = QJsonArray{"rfdetr", "pytorch_lightning"};
        window->judgePython();
        CHECK(window->m_pythonGood);
        window->m_task->setCurrentIndex(window->m_task->findData(int(DetectorDataset::Task::Boxes)));
        CHECK(!window->m_pythonGood && !window->m_start->isEnabled() && window->m_pythonState->text().contains("rfdetr"));
        window->m_task->setCurrentIndex(window->m_task->findData(int(DetectorDataset::Task::Classes)));
        window->m_found["missing"] = QJsonArray{"onnx"};
        window->judgePython();
        CHECK(!window->m_pythonGood && window->m_pythonState->text().contains("onnx"));
        window->m_found = whole;
        window->judgePython();
    }
    window->m_folder->setText(tmp + "/trained here");
    window->m_quick->setChecked(true);
    window->m_quickSteps->setValue(16);
    window->m_batch->setValue(8);
    window->m_size->setValue(64);
    window->m_model->setCurrentIndex(window->m_model->findData("nano"));
    qputenv("PICANNOTATE_TEST_NO_WEIGHTS", "1");           // nothing is downloaded
    CHECK(window->m_start->isEnabled());
    window->m_start->click();
    CHECK(QTest::qWaitFor([window] { return window->run().state() == TrainRun::State::Training; }, 90000));
    CHECK(window->m_stop->isEnabled() && !window->m_start->isEnabled() && !w.project.datasetSplit().isEmpty());
    CHECK(QTest::qWaitFor([window] { return !window->run().isActive(); }, 170000));
    if (window->run().state() != TrainRun::State::Done)
        std::printf("     %s\n", qPrintable(window->run().error()));
    CHECK(window->run().state() == TrainRun::State::Done && window->m_rounds->rowCount() == 1 && w.project.notes().rounds.size() == 1);
    CHECK(window->m_use->isEnabled() && !window->m_score->isEnabled() && window->m_begin->count() == 2 && window->m_curve->curves().size() == 1);
    keepShot(*window, "train_detector_done.png");
    window->m_use->click();
    const QString id = ModelManager::instance().selectedModelId(ModelTask::Classification);
    CHECK(id.startsWith("own-") && w.project.notes().rounds.first().modelId == id && window->m_score->isEnabled());
    // Another window finds the round again.
    window->close();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    action(w, "actionTrain_Detector")->trigger();
    window = w.detectorTrainWindow;
    CHECK(window->task() == DetectorDataset::Task::Classes && QDir(window->folder()) == QDir(tmp + "/trained here") && window->run().state() == TrainRun::State::Done);
    CHECK(w.project.notes().rounds.size() == 1);

    // What it says about the ten images without a class.
    window->m_score->click();
    ClassifyDialog *dialog = w.classifyDialog;
    CHECK(dialog);
    dialog->m_run->click();
    CHECK(QTest::qWaitFor([&w, dialog] { return !w.imageClassRun->isRunning() && dialog->m_table->rowCount() > 0; }, 60000));
    CHECK(dialog->m_note->text().contains("10"));
    dialog->m_sure->setValue(0.05);
    CHECK(dialog->chosen().size() == 10);
    keepShot(*dialog, "classify.png");
    emit dialog->m_table->cellDoubleClicked(0, 0);
    CHECK(w.explorer && w.explorer->m_these);
    dialog->m_take->click();
    CHECK(!std::as_const(w.project).annotationsAt(35).imageClasses().isEmpty());
    w.annotations->undoStack()->undo();
    CHECK(std::as_const(w.project).annotationsAt(35).imageClasses().isEmpty());
    QString error;
    CHECK(ModelManager::instance().registry().removeUserModel(id, &error));
    QSettings().remove("training");
}

static void testAgentScores(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- agent tools for scores and comparing\n");
    busyFolder(tmp + "/agentscored", 4);
    CHECK(openFolder(w, tmp + "/agentscored"));
    w.project.setLabelSchema(LabelSchema());
    const int car = w.project.labelSchema().addClass("car", Qt::red);
    w.annotations->notifyLabelSchemaChanged();
    for (int f = 0; f < 3; ++f)
        w.annotations->addShape(f, AnnoShape::makeRect(QRectF(40, 50, 120, 90), car));
    QString error;
    CHECK(w.project.save(tmp + "/agentscored.pproj", &error));
    w.annotations->clearFrame(1);
    w.annotations->addShape(1, AnnoShape::makeRect(QRectF(300, 200, 90, 90), car));
    QFile results(tmp + "/results.json");
    CHECK(results.open(QIODevice::WriteOnly));
    results.write(R"([{"image_id": 1, "category_id": 1, "bbox": [40, 50, 120, 90], "score": 0.9}, {"image_id": 4, "category_id": 1, "bbox": [40, 50, 120, 90], "score": 0.5}])");
    results.close();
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
    host.server()->handle({{"jsonrpc", "2.0"}, {"id", 0}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}, {"clientInfo", QJsonObject{{"name", "t"}, {"version", "1"}}}, {"capabilities", QJsonObject()}}}},
                          nullptr, [](const McpServer::Reply &) {});
    const auto refused = [](const QJsonObject &r) { return r["isError"].toBool(); };
    const auto content = [](const QJsonObject &r) { return r["structuredContent"].toObject(); };
    CHECK(refused(call("score_model", {{"file", "C:/elsewhere/results.json"}})) && refused(call("score_model", {{"run", "nothing"}})) && refused(call("least_sure_images", {})));
    QJsonObject r = call("score_model", {{"file", tmp + "/results.json"}});
    CHECK(!refused(r) && content(r)["scores"].toObject()["images"].toInt() == 1 && content(r)["scores"].toObject()["ap"].toDouble() == 1.0);
    const QString run = content(r)["run"].toString();
    CHECK(content(call("list_model_runs", {}))["runs"].toArray().size() == 1);
    r = call("least_sure_images", {{"run", run}});
    CHECK(content(r)["images"].toArray().size() == 1 && content(r)["images"].toArray()[0].toObject()["frame"].toInt() == 4);
    r = call("compare_labels", {{"path", tmp + "/agentscored.pproj"}});
    CHECK(content(r)["images_in_both"].toInt() == 3 && content(r)["differences"].toArray().size() == 2 && !content(r).contains("taken_over"));
    r = call("compare_labels", {{"path", tmp + "/agentscored.pproj"}, {"take", QJsonArray{"missing", "nothing_there"}}});
    CHECK(content(r)["taken_over"].toInt() == 2 && std::as_const(w.project).annotationsAt(1).shapes().size() == 1
          && std::as_const(w.project).annotationsAt(1).shapes()[0].rect().x() == 40);
    CHECK(refused(call("find_alike", {{"ids", QJsonArray{"nothing"}}})));
    ModelRuns::remove(w.project, run);
}
