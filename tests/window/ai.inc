// Drafts, the Clips panel, training and the comparison in the real window.
#include "ai/draftwriter.h"
#include "ai/modelmanager.h"
#include "ai/predictionstore.h"
#include <QProgressBar>
#include <QProgressDialog>
#include <QRadioButton>
#include <QTcpServer>
#include <QTcpSocket>

// A server that answers every question about an image in the same way.
static QTcpServer *oneAnswerServer(QObject *parent)
{
    auto *server = new QTcpServer(parent);
    server->listen(QHostAddress::LocalHost);
    QObject::connect(server, &QTcpServer::newConnection, server, [server] {
        while (QTcpSocket *socket = server->nextPendingConnection()) {
            auto got = std::make_shared<QByteArray>();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, got] {
                *got += socket->readAll();
                const qsizetype head = got->indexOf("\r\n\r\n");
                const QByteArray lower = got->left(std::max<qsizetype>(0, head)).toLower();
                const qsizetype at = lower.indexOf("content-length:");
                if (head < 0 || (at >= 0 && got->size() < head + 4 + lower.mid(at + 15).split('\r').first().trimmed().toInt()))
                    return;
                QByteArray body = R"({"data": [{"id": "seer:4b"}, {"id": "other"}]})";
                if (got->startsWith("POST")) {
                    const QString said = R"({"caption": "A grey field", "questions": [{"question": "Is it grey?", "reply": "Yes, all of it."}]})";
                    body = QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"message", QJsonObject{{"content", said}}}, {"finish_reason", "stop"}}}}}).toJson();
                }
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        }
    });
    return server;
}

static QPushButton *button(QWidget *in, const QString &text)
{
    for (QPushButton *b : in->findChildren<QPushButton *>()) {
        if (b->text() == text)
            return b;
    }
    std::printf("   no button '%s'\n", qPrintable(text));
    return nullptr;
}

static void press(QWidget *in, const QString &text)
{
    QPushButton *b = button(in, text);
    CHECK(b && b->isEnabled());
    if (b)
        b->click();
}

static void testDraftsWindow(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- drafts: window, panel, keys\n");
    makeFolder(tmp + "/drafts", 4);
    CHECK(openFolder(w, tmp + "/drafts"));
    QTcpServer *server = oneAnswerServer(&w);
    action(w, "actionWrite_Drafts")->trigger();
    DraftsDialog *d = w.draftsDialog;
    CHECK(d && d->isVisible());
    d->m_chooser->m_url->setText(QStringLiteral("http://127.0.0.1:%1/v1").arg(server->serverPort()));
    d->m_chooser->askForModels();
    CHECK(QTest::qWaitFor([d] { return d->m_chooser->m_model->count() == 2; }, 5000));
    d->m_chooser->m_model->setCurrentText("seer:4b");
    d->m_captions->setChecked(true);
    d->m_questions->setChecked(true);
    d->m_phrases->setChecked(false);
    d->m_words->setChecked(false);
    d->m_english->setChecked(true);
    d->m_hindi->setChecked(false);
    CHECK(d->m_start->isEnabled());
    d->m_english->setChecked(false);
    CHECK(!d->m_start->isEnabled() && d->m_state->text().contains("language"));
    d->m_english->setChecked(true);
    d->m_allImages->setChecked(true);
    grab(d, "drafts.png");
    press(d, "Write Drafts");
    CHECK(QTest::qWaitFor([&w] { return !w.draftWriter->isRunning(); }, 15000));
    CHECK(w.draftWriter->summary().texts == 8 && d->m_state->text().contains("8 text"));
    CHECK(QTest::qWaitFor([&w] { return w.imagesWithDrafts == 4; }, 5000));
    CHECK(w.textPanel->m_drafts->isVisibleTo(w.textPanel) && w.textPanel->m_draftsText->text().contains("2 draft"));
    grab(&w, "drafts_done.png");
    // Accept, go on, correct, discard, take back.
    const int first = w.project.currentIndex();
    action(w, "actionAccept_Drafts")->trigger();
    CHECK(QTest::qWaitFor([&w] { return w.imagesWithDrafts == 3; }, 5000));
    CHECK(DraftWriter::draftsOn(w.project, first) == 0);
    action(w, "actionNext_Draft")->trigger();
    CHECK(w.project.currentIndex() != first && DraftWriter::draftsOn(w.project, w.project.currentIndex()) == 2);
    press(w.textPanel, "Discard");
    CHECK(QTest::qWaitFor([&w] { return w.imagesWithDrafts == 2; }, 5000));
    w.annotations->undoStack()->undo();
    CHECK(QTest::qWaitFor([&w] { return w.imagesWithDrafts == 3; }, 5000));
    CHECK(action(w, "actionNext_Draft")->shortcut() == QKeySequence(Qt::Key_N));
    // Shapes around text never get another class by themselves.
    const bool hadText = std::as_const(w.project).labelSchema().findClassByName("text") != nullptr;
    CHECK(!hadText && d->m_wordClass->currentText() == "text (new)" && !d->m_wordShapes->isEnabled());
    // The choice is kept by name, for another project gives the same number to another class.
    if (d->m_wordClass->count() > 1) {
        d->m_wordClass->setCurrentIndex(1);
        const QString chosen = d->m_wordClass->currentText();
        d->refresh();
        CHECK(d->m_wordClass->currentText() == chosen);
        d->m_wordClass->setItemText(1, "of another project");
        d->refresh();
        CHECK(d->m_wordClass->currentText() == "text (new)");
    }
    ModelManager &models = ModelManager::instance();
    if (QFile::exists(TestPaths::project("bundled-models/ppocrv5-text-finder.onnx"))) {
        models.setUserPath("ppocrv5-text-finder", TestPaths::project("bundled-models/ppocrv5-text-finder.onnx"));
        models.setUserPath("ppocrv5-text-reader-devanagari", TestPaths::project("bundled-models/ppocrv5-text-reader-devanagari.onnx"));
        d->m_captions->setChecked(false);
        d->m_questions->setChecked(false);
        d->m_words->setChecked(true);
        d->m_wordShapes->setChecked(true);
        d->m_thisImage->setChecked(true);
        press(d, "Write Drafts");
        CHECK(QTest::qWaitFor([&w] { return !w.draftWriter->isRunning(); }, 60000) && w.draftWriter->summary().error.isEmpty());
        const LabelClass *made = std::as_const(w.project).labelSchema().findClassByName("text");
        CHECK(made && d->m_wordClass->currentData().toInt() == made->id && d->m_wordClass->findData(-2) < 0 && w.hasUnsavedChanges());
        d->m_words->setChecked(false);
        d->m_captions->setChecked(true);
        d->m_questions->setChecked(true);
        d->m_allImages->setChecked(true);
    }
    // The same again finds nothing to do; opening another folder ends a run.
    press(d, "Write Drafts");
    CHECK(QTest::qWaitFor([&w] { return !w.draftWriter->isRunning(); }, 15000) && w.draftWriter->summary().texts == 0);
    d->m_onlyMissing->setChecked(false);
    press(d, "Write Drafts");
    CHECK(w.draftWriter->isRunning());
    w.annotations->undoStack()->setClean();
    w.unsavedOutsideUndo = false;
    makeFolder(tmp + "/other", 2);
    CHECK(openFolder(w, tmp + "/other"));
    CHECK(!w.draftWriter->isRunning());
    QTest::qWait(300);
    CHECK(w.project.annotationsAt(0).texts().isEmpty() && w.project.annotationsAt(1).texts().isEmpty());
    d->close();
}

static void testClipsPanel(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- clips panel: chats, events, undo, export\n");
    makeFolder(tmp + "/clips", 12);
    CHECK(openFolder(w, tmp + "/clips"));
    MediaPanel *m = w.mediaPanel;
    w.mediaDock->raise();
    CHECK(!m->m_addClip->isEnabled() && m->m_addImages->isEnabled() && m->m_hint->isVisibleTo(m));
    m->m_rate->setValue(2.0);
    emit m->m_rate->editingFinished();
    CHECK(m->m_addClip->isEnabled() && w.project.clipRate() == 2.0);
    w.onFrameRequested(2);
    // On a laptop's low screen, what was added is in sight to be filled in.
    const QSize large = w.size();
    w.resize(1280, 800);
    w.resizeDocks({w.labelDock, w.mediaDock, w.ui->dockFiles}, {160, 100, 300}, Qt::Vertical);
    QTest::qWait(50);
    const int low = w.mediaDock->height();
    press(m, "Clip Chat");
    const auto inSight = [&w](const QWidget *field) {
        const auto *area = qobject_cast<QScrollArea *>(w.mediaDock->widget());
        const QRect place(field->mapTo(area->viewport(), QPoint(0, 0)), field->size());
        return area->viewport()->rect().intersected(place).height();
    };
    const auto *view = qobject_cast<QScrollArea *>(w.mediaDock->widget());
    // A busy computer takes a moment to lay it out.
    (void)QTest::qWaitFor([&] { return w.mediaDock->height() > low && inSight(m->m_turns) >= std::min(m->m_turns->height(), view->viewport()->height()) - 2; }, 5000);
    std::printf("   the panel was %d high and is %d; %d of the questions' %d are in sight, in %d\n", low, w.mediaDock->height(),
                inSight(m->m_turns), m->m_turns->height(), view->viewport()->height());
    // All of it, or as much as the panel holds.
    CHECK(w.mediaDock->height() > low && inSight(m->m_turns) >= std::min(m->m_turns->height(), view->viewport()->height()) - 2);
    CHECK(w.ui->dockFiles->height() >= 170);   // its filter stays whole
    w.resize(large);
    CHECK(w.project.mediaTexts().conversations.size() == 1 && w.project.mediaTexts().conversations[0].from == 2);
    // The answer is open to be written, and what is half written is not lost.
    auto *cell = m->m_turns->viewport()->findChild<QLineEdit *>();
    CHECK(cell && m->m_turns->currentColumn() == 1);
    if (cell)
        QTest::keyClicks(cell, "No field");   // N alone is a shortcut
    w.textPanel->commitPending();
    CHECK(w.project.mediaTexts().conversations[0].turns[0].answer == "No field");
    m->m_turns->item(0, 1)->setText("A field turns grey.");
    CHECK(w.project.mediaTexts().conversations[0].turns[0].answer == "A field turns grey.");
    w.onFrameRequested(6);
    m->m_toHere->click();
    CHECK(w.project.mediaTexts().conversations[0].to == 6);
    w.onFrameRequested(9);
    m->m_fromHere->click();   // past the end: the end goes along
    CHECK(w.project.mediaTexts().conversations[0].from == 9 && w.project.mediaTexts().conversations[0].to == 9);
    w.annotations->undoStack()->undo();
    CHECK(w.project.mediaTexts().conversations[0].from == 2 && m->m_from->value() == 3 && m->m_to->value() == 7);
    press(m, "Image Chat");
    w.onFrameRequested(1);
    m->m_addThis->click();
    CHECK(w.project.mediaTexts().conversations[1].frames == QList<int>({9, 1}));
    m->m_turns->item(0, 0)->setText("What is on both?");
    m->m_turns->item(0, 1)->setText("A field.");
    w.onFrameRequested(4);
    press(m, "Event");
    m->m_text->setText("a bird lands");
    m->commitPending();
    emit m->m_text->editingFinished();
    CHECK(w.project.mediaTexts().events.size() == 1 && w.project.mediaTexts().events[0].text == "a bird lands" && m->m_eventsComplete->isVisibleTo(m));
    m->m_eventsComplete->setChecked(true);
    CHECK(w.project.mediaTexts().eventsComplete && m->m_list->count() == 3);
    grab(&w, "clips.png");
    m->m_list->setCurrentRow(0);
    emit m->m_list->itemClicked(m->m_list->item(0));
    CHECK(w.project.currentIndex() == 2);

    // Chats and events without a single shape can be exported.
    CHECK(w.project.totalShapeCount() == 0 && w.project.hasLabels());
    bool opened = false;
    QTimer::singleShot(400, &w, [&opened] {
        opened = qobject_cast<ExportDatasetDialog *>(QApplication::activeModalWidget()) != nullptr;
        if (QWidget *modal = QApplication::activeModalWidget())
            modal->close();
    });
    w.on_actionExport_Dataset_triggered();
    CHECK(opened);
    ExportOptions talksOnly;
    talksOnly.outputDir = tmp + "/only_talks";
    const IoReport written = VlmFormat(VlmFormat::Model::Qwen).exportDataset(w.project, talksOnly);
    std::printf("   chats and events only: %s\n", qPrintable(written.ok ? written.summary : written.error));
    CHECK(written.ok && QFileInfo(talksOnly.outputDir + "/train.jsonl").size() > 0);

    ExportDatasetDialog dialog(false, &w);
    dialog.setProject(w.project);
    dialog.m_formatCombo->setCurrentIndex(dialog.m_formatCombo->findData("qwen"));
    dialog.show();
    CHECK(dialog.m_vlmChats->isVisible() && dialog.m_vlmChats->isEnabled() && dialog.m_clipRow->isVisible() && dialog.m_seesRow->isVisible());
    dialog.m_parts->setCurrentIndex(dialog.m_parts->findData(3));
    dialog.m_clipFrames->setValue(8);
    dialog.m_everyNth->setValue(2);
    const ExportOptions o = dialog.options();
    CHECK(o.vlm.parts == 3 && o.vlm.talks.mostFrames == 8 && o.everyNth == 2 && o.vlm.imageSize == 1024 && o.vlm.talks.chats);
    grab(&dialog, "export_clips.png");
    dialog.m_formatCombo->setCurrentIndex(dialog.m_formatCombo->findData("paligemma"));
    CHECK(!dialog.m_vlmChats->isEnabled() && !dialog.m_clipRow->isVisible() && dialog.options().vlm.imageSize == 448);
    dialog.m_formatCombo->setCurrentIndex(dialog.m_formatCombo->findData("coco"));
    CHECK(!dialog.m_seesRow->isVisible() && dialog.options().vlm.parts == 0);
    const QRect screen = dialog.screen()->availableGeometry();
    dialog.m_formatCombo->setCurrentIndex(dialog.m_formatCombo->findData("qwen"));
    QTest::qWait(20);
    std::printf("   the export window is %d x %d\n", dialog.width(), dialog.height());
    CHECK(dialog.height() <= std::max(screen.height(), 760));
    dialog.close();
    press(m, "Remove");
    CHECK(w.project.mediaTexts().conversations.size() == 1);
}

static void testTrainAndCompare(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- training and comparing\n");
    makeFolder(tmp + "/learn", 6);
    w.annotations->undoStack()->setClean();
    w.unsavedOutsideUndo = false;
    w.project.setLabelSchema(LabelSchema());
    CHECK(openFolder(w, tmp + "/learn"));
    const int car = w.project.labelSchema().ensureClass("vehicle_01");
    ClassWords words;
    words.name = "car";
    w.project.labelSchema().setClassWords(car, words);
    for (int f = 0; f < 6; ++f) {
        FrameAnnotations a;
        a.addShape(AnnoShape::makeRect(QRectF(100, 100, 120, 90), car));
        a.setImageSize(QSize(640, 480));
        a.setBoxesComplete(true);
        w.project.setAnnotations(f, a);
    }
    ExportOptions o;
    o.outputDir = tmp + "/learn_out";
    o.valSplit = 0.3;
    CHECK(VlmFormat(VlmModel::Qwen).exportDataset(w.project, o).ok);

    action(w, "actionTrain_Model")->trigger();
    TrainWindow *t = w.trainWindow;
    CHECK(t && t->isVisible());
    t->setFolder(tmp);
    CHECK(!t->m_startButton->isEnabled() && t->m_folderState->text().contains("train.jsonl"));
    t->setFolder(o.outputDir);
    CHECK(t->m_model == VlmModel::Qwen && t->m_base->currentText().startsWith("Qwen/") && t->m_imageSize->currentData().toInt() == 1024);
    CHECK(t->m_folderState->text().contains("samples to train on"));
    t->m_quick->setChecked(true);
    t->m_small->setChecked(true);
    const QStringList args = t->arguments(true, false);
    CHECK(args.contains("--steps") && args.contains("--qlora") && args.contains("--resume") && args.contains("--image-tokens"));
    CHECK(!t->arguments(false, true).contains("--steps") && t->arguments(false, true).contains("--eval-only"));
    // Every argument is one that the script knows.
    QByteArray script;
    for (const char *name : {"/train_qwen.py", "/vlm_chat_training.py", "/vlm_run.py"}) {
        QFile file(o.outputDir + name);
        CHECK(file.open(QIODevice::ReadOnly));
        script += file.readAll();
    }
    for (const QString &arg : args) {
        if (arg.startsWith("--"))
            CHECK(script.contains("\"" + arg.toUtf8() + "\""));
    }
    t->m_base->setCurrentText("Qwen/Qwen3.8-27B");
    CHECK(t->m_small->isChecked() && t->m_batch->value() == 1);
    grab(t, "train.png");
    const QString python = qEnvironmentVariable("PYTHON");
    if (!python.isEmpty()) {
        // A script that only pretends, so that the window has something to show.
        QFile pretend(o.outputDir + "/train_qwen.py");
        CHECK(pretend.open(QIODevice::WriteOnly));
        pretend.write(R"(
import json, os, sys, time
out = sys.argv[sys.argv.index("--output") + 1]
say = lambda **k: print("@@" + json.dumps(k), flush=True)
say(event="begin", model="Qwen/Qwen3-VL-4B-Instruct", training=812, held_out=90, gpu="NVIDIA GeForce RTX 5090", gpu_gb=31.8); say(event="training", step=0, steps=600)
for i in range(1, 61): time.sleep(0.02); say(event="step", step=i * 10, steps=600, loss=3.4 / (1 + i / 6) + (i % 4) * 0.06, gpu_gb=17.4, seconds=i * 4.0)
time.sleep(0.6)
say(event="answers", path=os.path.join(out, "answers_val.jsonl"))
say(event="done", scores=[{"task": "detect_all", "samples": 45, "unread": 0, "precision": 0.91, "recall": 0.87, "overlap": 0.83}, {"task": "question_count", "samples": 45, "unread": 0, "exact": 0.78}])
)");
        pretend.close();
        t->m_python->setText(python);
        t->m_pythonGood = true;
        t->updateButtons();
        w.annotations->undoStack()->setClean();
        press(t, "Start");
        CHECK(QTest::qWaitFor([t] { return t->run().state() == TrainRun::State::Training && t->run().progress().loss.size() > 20; }, 30000));
        CHECK(!t->m_startButton->isEnabled() && t->m_stopButton->isEnabled() && t->m_progress->isVisible());
        grab(t, "train_running.png");
        CHECK(QTest::qWaitFor([t] { return !t->run().isActive(); }, 30000) && t->run().state() == TrainRun::State::Done);
        CHECK(t->m_scores->rowCount() == 2 && t->m_scores->item(0, 2)->text().contains("0.87") && t->m_compareButton->isEnabled());
        grab(t, "train_done.png");
    }

    // The model missed one, found one more, and is right otherwise.
    const QString answers = o.outputDir + "/answers_val.jsonl";
    QFile file(answers);
    CHECK(file.open(QIODevice::WriteOnly));
    for (int f = 0; f < 3; ++f) {
        QJsonArray boxes;
        if (f != 1)
            boxes << QJsonObject{{"label", "car"}, {"box", QJsonArray{100 / 480.0, 100 / 640.0, 190 / 480.0, 220 / 640.0}}};
        if (f == 2)
            boxes << QJsonObject{{"label", "car"}, {"box", QJsonArray{0.6, 0.6, 0.8, 0.9}}};
        file.write(QJsonDocument(QJsonObject{{"task", "detect_all"}, {"boxes", boxes}, {"right", f == 0},
                                             {"about", QJsonObject{{"format", "qwen"}, {"frame", f + 1}, {"name", w.project.frameLabel(f)},
                                                                   {"area", QJsonArray{0, 0, 640, 480}}, {"classes", QJsonArray{"car"}}}}})
                       .toJson(QJsonDocument::Compact) + "\n");
    }
    file.close();
    w.compareModel(answers);
    CompareDialog *c = w.compareDialog;
    CHECK(c && c->isVisible() && c->m_images->count() == 2 && c->m_classes->rowCount() == 1);
    grab(c, "compare.png");
    CHECK(c->m_summary->text().contains("3 images with 3 labelled"));
    int extra = -1, missed = -1;
    for (int i = 0; i < c->m_images->count(); ++i)
        (c->m_images->item(i)->text().contains("not labelled") ? extra : missed) = i;
    CHECK(extra >= 0 && missed >= 0);
    emit c->m_images->itemClicked(c->m_images->item(std::max(0, missed)));
    CHECK(w.project.currentIndex() == 1 && w.ui->graphicsView->selectedShapeIndices() == QVector<int>{0});
    emit c->m_images->itemClicked(c->m_images->item(std::max(0, extra)));
    CHECK(w.project.currentIndex() == 2 && w.predictionStore->visibleCount(2) == 1);
    CHECK(w.ui->graphicsView->m_predictionItems.size() == 2);   // the dashed box and its name
    CHECK(w.predictionStore->visiblePredictions(2).value(0).box.toRect() == QRect(384, 288, 192, 96));
    QTest::qWait(50);
    grab(&w, "compare_image.png");
    {   // It can really be seen, and does not only exist: the inside of the box is tinted.
        AnnotationGraphicsView *view = w.ui->graphicsView;
        const QImage seen = view->viewport()->grab().toImage();
        const qreal ratio = seen.devicePixelRatio();
        const auto at = [&](double x, double y) { return seen.pixelColor((QPointF(view->mapFromScene(QPointF(x, y))) * ratio).toPoint()); };
        CHECK(at(480, 340) != at(480, 440) && at(480, 440) == at(300, 440));
    }
    w.onAcceptFramePredictionsRequested(2);   // the label was missing
    CHECK(w.project.annotationsAt(2).shapes().size() == 2);
    CHECK(w.project.annotationsAt(2).shapes().last().labelId() == car);
    c->open(answers);
    CHECK(c->m_images->count() == 1);
    c->m_filter->setCurrentIndex(c->m_filter->findData(4));
    CHECK(c->m_images->count() == 3);
    c->close();
    t->close();
}

static void testAiTools(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- agent tools for drafts, clips and comparing\n");
    McpAccess::setAllowedFolders({tmp});
    McpHost host(&w, false);
    int id = 0;
    const auto call = [&](const QString &tool, const QJsonObject &args) {
        QJsonObject out;
        bool answered = false;
        host.server()->handle({{"jsonrpc", "2.0"}, {"id", ++id}, {"method", "tools/call"}, {"params", QJsonObject{{"name", tool}, {"arguments", args}}}},
                              nullptr, [&](const McpServer::Reply &reply) { out = reply.message["result"].toObject(); answered = true; });
        CHECK(QTest::qWaitFor([&answered] { return answered; }, 30000));
        return out;
    };
    host.server()->handle({{"jsonrpc", "2.0"}, {"id", 0}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}, {"clientInfo", QJsonObject{{"name", "robot"}}}}}},
                          nullptr, [](const McpServer::Reply &) {});
    const auto data = [](const QJsonObject &r) { return r["structuredContent"].toObject(); };
    const auto refused = [](const QJsonObject &r) { return r["isError"].toBool(); };
    const auto text = [](const QJsonObject &r) { return QString::fromUtf8(QJsonDocument(r).toJson(QJsonDocument::Compact)); };

    QTcpServer *server = oneAnswerServer(&w);
    const QString url = QStringLiteral("http://127.0.0.1:%1/v1").arg(server->serverPort());
    CHECK(data(call("list_ai_models", {{"server", url}}))["models"].toArray().size() == 2);
    CHECK(refused(call("list_ai_models", {{"server", "https://api.openai.com/v1"}})));
    QJsonObject r = call("write_drafts", {{"frames", QJsonArray{1, 2}}, {"captions", true}, {"questions", 1}, {"server", url}, {"model", "other"}});
    CHECK(data(r)["texts_written"] == 4 && DraftWriter::draftsOn(w.project, 0) == 2);
    CHECK(refused(call("write_drafts", {{"frames", QJsonArray{1}}})) && refused(call("write_drafts", {{"captions", true}, {"frames", QJsonArray{99}}})));
    CHECK(refused(call("write_drafts", {{"captions", true}, {"server", "http://example.com/v1"}, {"model", "x"}})));
    CHECK(data(call("discard_drafts", {{"all", true}}))["removed"] == 4 && DraftWriter::draftsOn(w.project, 0) == 0);

    CHECK(refused(call("set_chat", {{"from_frame", 1}, {"to_frame", 3}, {"turns", QJsonArray{QJsonObject{{"question", "q"}, {"answer", "a"}}}}})));
    r = data(call("set_events", {{"images_per_second", 5}, {"add", QJsonArray{QJsonObject{{"from_frame", 2}, {"to_frame", 4}, {"text", "a man waves"}}}}, {"all_marked", true}}));
    CHECK(r["events"] == 1 && r["events_complete"] == true && w.project.mediaTexts().events[0].origin.isDraft() && w.project.mediaTexts().events[0].origin.model == "robot");
    r = data(call("set_chat", {{"from_frame", 1}, {"to_frame", 3}, {"turns", QJsonArray{QJsonObject{{"question", "q"}, {"answer", "a"}}}}, {"reviewed_by_person", true}}));
    const QString chat = r["id"].toString();
    CHECK(!chat.isEmpty() && w.project.mediaTexts().conversations[0].origin.reviewed);
    r = data(call("set_chat", {{"id", chat}, {"frames", QJsonArray{1, 5}}, {"turns", QJsonArray{QJsonObject{{"question", "q2"}, {"answer", "a2"}}}}}));
    CHECK(w.project.mediaTexts().conversations.size() == 1 && w.project.mediaTexts().conversations[0].frames == QList<int>({0, 4}));
    CHECK(refused(call("set_chat", {{"frames", QJsonArray{77}}, {"turns", QJsonArray{QJsonObject{{"question", "q"}, {"answer", "a"}}}}})));
    r = data(call("list_chats_and_events", {}));
    CHECK(r["chats"].toArray().size() == 1 && r["events"].toArray().size() == 1 && r["frames_per_second"] == 5);
    CHECK(data(call("remove_chats_and_events", {{"ids", QJsonArray{chat}}}))["removed"] == 1 && w.project.mediaTexts().conversations.isEmpty());

    if (!qEnvironmentVariable("PYTHON").isEmpty()) {
        r = data(call("training_status", {{"folder", tmp + "/learn_out"}}));
        CHECK(r["state"] == "done" && r["steps"] == 600 && r["scores"].toArray().size() == 2 && r["runs_on"].toString().contains("5090"));
    }
    CHECK(refused(call("training_status", {{"folder", tmp + "/clips"}})) && refused(call("training_status", {{"folder", "C:/Windows"}})));
    r = data(call("compare_model_answers", {{"path", tmp + "/learn_out/answers_val.jsonl"}}));
    CHECK(r["classes"][0]["class"] == "car" && r["images"].toArray().size() >= 1 && !text(r).isEmpty());
    CHECK(refused(call("compare_model_answers", {{"path", "C:/Windows/win.ini"}})));
    r = data(call("check_dataset", {{"model", "qwen"}, {"parts", 3}, {"wait_seconds", 30}, {"include_unreviewed_text", true}}));
    CHECK(r.contains("parts_of_images") && text(r).contains("event_when"));
    r = call("export_dataset", {{"format", "qwen"}, {"output_folder", tmp + "/agent_out"}, {"parts", 2}, {"image_size", 256}, {"every_nth", 2}, {"wait_seconds", 30}});
    CHECK(!refused(r) && QFile::exists(tmp + "/agent_out/train.jsonl"));
    CHECK(refused(call("export_dataset", {{"format", "qwen"}, {"output_folder", tmp + "/agent_out2"}, {"image_size", 300}})));
}
