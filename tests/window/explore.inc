// The explorer: searching, the grid, bulk changes, map, statistics, both quality checks.
#define private public
#include "ai/vlmcheck.h"
#include "ui/charts.h"
#include "ui/explorerwindow.h"
#include "ui/findingsview.h"
#include "ui/gallery.h"
#include "ui/scattermap.h"
#include "ui/serverchooser.h"
#include "ui/vlmcheckpage.h"
#undef private
#include "core/datasetchange.h"
#include "io/qualityreport.h"
#include "ui/thumbnails.h"

#include <QToolButton>

#include <random>

// Images that differ, unlike those of makeFolder().
static void busyFolder(const QString &dir, int count)
{
    QDir().mkpath(dir);
    for (int i = 0; i < count; ++i) {
        std::mt19937 random(unsigned(i) * 997u + 3u);
        QImage image(480, 360, QImage::Format_RGB32);
        image.fill(i % 2 ? QColor(20, 30, 60) : QColor(150, 180, 90));
        QPainter p(&image);
        for (int k = 0; k < 30; ++k)
            p.fillRect(QRect(int(random() % 440), int(random() % 320), 12 + int(random() % 50), 12 + int(random() % 50)), QColor::fromRgb(random() | 0xff000000u));
        p.end();
        CHECK(image.save(QStringLiteral("%1/b%2.png").arg(dir).arg(i, 2, 10, QChar('0'))));
    }
}

// Models that answer by what they are asked; `asked` counts by model.
static QTcpServer *judgingServer(QObject *parent, QMap<QString, int> *asked)
{
    auto *server = new QTcpServer(parent);
    server->listen(QHostAddress::LocalHost);
    QObject::connect(server, &QTcpServer::newConnection, server, [server, asked] {
        while (QTcpSocket *socket = server->nextPendingConnection()) {
            auto got = std::make_shared<QByteArray>();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, got, asked] {
                *got += socket->readAll();
                const qsizetype head = got->indexOf("\r\n\r\n");
                const QByteArray lower = got->left(std::max<qsizetype>(0, head)).toLower();
                const qsizetype at = lower.indexOf("content-length:");
                if (head < 0 || (at >= 0 && got->size() < head + 4 + lower.mid(at + 15).split('\r').first().trimmed().toInt()))
                    return;
                QByteArray body = R"({"data": [{"id": "small:4b"}, {"id": "strong:30b"}]})";
                if (got->startsWith("POST")) {
                    const QJsonObject request = QJsonDocument::fromJson(got->mid(head + 4)).object();
                    const QString model = request["model"].toString();
                    ++(*asked)[model];
                    const QJsonArray content = request["messages"].toArray().last()["content"].toArray();
                    const QString prompt = content.last()["text"].toString();
                    const bool strong = model.startsWith("strong");
                    QString said;
                    if (prompt.contains("Its label says: truck"))        // both object
                        said = R"({"class": "wrong", "seen": "a car", "box": "fits", "why": "four seats and no bed"})";
                    else if (prompt.contains("Its label says: person"))  // only the small one is not sure
                        said = strong ? R"({"class": "right", "seen": "person", "box": "fits", "why": "a person"})"
                                      : R"({"class": "unsure", "seen": "other", "box": "unsure", "why": "very dark"})";
                    else if (prompt.contains("Its label says: car"))     // the class is right and the box is not
                        said = R"({"class": "right", "seen": "car", "box": "too_large", "why": "much road around it"})";
                    else if (prompt.contains("should all be labelled"))
                        said = R"({"complete": "wrong", "missing": "cars, zebra", "why": "one at the left edge"})";
                    else if (prompt.contains("fit for training"))
                        said = R"(Here it is: {"usable": "right", "why": ""})";
                    else if (prompt.contains("description of this image"))
                        said = R"({"true": "wrong", "why": "there is no dog"})";
                    else if (prompt.contains("Is it night?"))
                        said = R"({"answer": "yes", "why": "dark sky"})";
                    else
                        said = "I cannot say.";
                    body = QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"message", QJsonObject{{"content", said}}}, {"finish_reason", "stop"}}}}}).toJson();
                }
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        }
    });
    return server;
}

static void answerText(const QString &text)
{
    QTimer::singleShot(100, qApp, [text] {
        auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
        CHECK(dialog);
        if (dialog) {
            dialog->setTextValue(text);
            dialog->accept();
        }
    });
}

static void testExplorer(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- the explorer: search, grid, bulk changes, statistics\n");
    const QString folder = tmp + "/explored";
    busyFolder(folder, 14);
    CHECK(openFolder(w, folder));
    w.project.setLabelSchema(LabelSchema());
    w.project.setImageClasses({});
    LabelSchema &schema = w.project.labelSchema();
    const int car = schema.addClass("car", Qt::red);
    const int truck = schema.addClass("truck", Qt::green);
    w.annotations->notifyLabelSchemaChanged();
    for (int i = 0; i < 10; ++i) {
        w.annotations->addShape(i, AnnoShape::makeRect(QRectF(20 + 10 * i, 30, 60 + i, 40), car));
        if (i < 3)
            w.annotations->addShape(i, AnnoShape::makeRect(QRectF(200, 100, 9, 9), truck));
    }
    w.annotations->clearHistory();

    CHECK(w.menuDataset && w.menuDataset->actions().size() >= 6);
    action(w, "actionExplore")->trigger();
    CHECK(w.explorer);
    ExplorerWindow *e = w.explorer;
    CHECK(QTest::qWaitForWindowExposed(e));
    CHECK(e->m_images->gallery()->items().size() == 14 && e->m_count->text().contains("14"));
    // Pictures come by themselves.
    CHECK(QTest::qWaitFor([e] { return !e->m_thumbnails->get(0, QSize(e->m_images->gridSize().width() - 12, 150)).isNull(); }, 10000));
    keepShot(*e, "explorer_images.png");

    e->setSearch("truck");
    CHECK(e->foundFrames() == QList<int>({0, 1, 2}) && e->m_clear->isVisible());
    e->setSearch("trukc");
    CHECK(e->m_count->text().contains("no class") && e->foundFrames().size() == 3);
    e->setSearch("car not truck");
    CHECK(e->foundFrames().size() == 7);

    // Tag, find again by the tag, take it back.
    e->m_images->selectAll();
    CHECK(e->m_tag->isEnabled() && e->m_chosen->text().contains("7"));
    answerText("only cars");
    e->m_tag->click();
    CHECK(std::as_const(w.project).annotationsAt(5).tags() == QStringList{"only cars"} && std::as_const(w.project).annotationsAt(0).tags().isEmpty());
    CHECK(w.annotations->undoStack()->count() == 1 && w.knownTags() == QStringList{"only cars"});
    e->setSearch("tag = \"only cars\"");
    CHECK(e->foundFrames().size() == 7);
    w.annotations->undoStack()->undo();
    CHECK(std::as_const(w.project).annotationsAt(5).tags().isEmpty());

    // Left out: said in the list, skipped by exports, taken back in.
    e->setSearch("name = b03");
    CHECK(e->foundFrames() == QList<int>{3});
    e->m_images->selectAll();
    e->m_leaveOut->click();
    CHECK(std::as_const(w.project).annotationsAt(3).isLeftOut() && e->m_takeBack->isVisible() && !e->m_leaveOut->isEnabled());
    CHECK(w.framePanel->model()->index(3).data(FrameListModel::LeftOutRole).toBool()
          && w.framePanel->model()->index(3).data(Qt::ToolTipRole).toString().contains("Left out"));
    w.onFrameRequested(3);
    CHECK(action(w, "actionLeave_Out")->isChecked());
    action(w, "actionLeave_Out")->trigger();
    CHECK(!std::as_const(w.project).annotationsAt(3).isLeftOut() && !action(w, "actionLeave_Out")->isChecked());

    // Objects: the small ones, and their class for all at once.
    e->setSearch("width < 20");
    e->showPage(ExplorerWindow::Objects);
    CHECK(e->m_objects->gallery()->items().size() == 3 && e->m_count->text().contains("3"));
    QTest::qWait(200);
    keepShot(*e, "explorer_objects.png");
    e->m_objects->selectAll();
    CHECK(e->m_class->text().contains("Change"));
    DatasetChange change;
    change.kind = DatasetChange::Kind::SetClass;
    change.label = car;
    e->changeChosen(change);
    CHECK(std::as_const(w.project).annotationsAt(1).shapes().at(1).labelId() == car && std::as_const(w.project).annotationsAt(0).shapes().size() == 2);
    w.annotations->undoStack()->undo();
    CHECK(std::as_const(w.project).annotationsAt(1).shapes().at(1).labelId() == truck);
    // A click goes to the image and selects the object.
    emit e->m_objects->opened(e->m_objects->gallery()->items().at(2));
    CHECK(w.project.currentIndex() == 2 && w.ui->graphicsView->selectedShapeIndices() == QVector<int>{1});

    // A search is kept with the project.
    e->setSearch("car >= 1");
    answerText("Cars");
    e->m_saved->menu()->actions().first()->trigger();
    CHECK(w.project.notes().searches.size() == 1 && w.project.notes().searches.first().second == "car >= 1" && w.hasUnsavedChanges());
    e->setSearch("");
    for (QAction *one : e->m_saved->menu()->actions()) {
        if (one->text() == "Cars")
            one->trigger();
    }
    CHECK(e->m_search->text() == "car >= 1" && e->foundFrames().size() == 10);

    // Parts belong to no image and are not on the undo stack.
    e->showPage(ExplorerWindow::Images);
    e->m_images->selectAll();
    e->m_part->menu()->actions().at(1)->trigger();
    CHECK(w.project.datasetSplit().count(DatasetPart::Val) == 10);

    // Statistics of everything; a click on a bar shows its images.
    e->setSearch("");
    e->showPage(ExplorerWindow::Statistics);
    CHECK(e->m_statistics.finished && e->m_statistics.objects == 13 && e->m_bars.size() >= 5 && e->m_heatOf->count() == 3);
    QTest::qWait(50);
    keepShot(*e, "explorer_statistics.png");
    auto *classes = e->findChild<BarChart *>("chart_class_objects");
    CHECK(classes && classes->chart().bars.size() == 2);
    emit classes->barClicked(classes->chart(), 1);
    CHECK(e->foundFrames() == QList<int>({0, 1, 2}) && e->m_pages->currentIndex() == ExplorerWindow::Images && e->m_count->text().contains("truck"));
    e->m_clear->click();
    CHECK(e->foundFrames().size() == 14);
    // A label changes while the numbers are in sight: they are called old, and nothing is
    // counted in the middle of the work. Asked for, or opened again, they are right.
    e->showPage(ExplorerWindow::Statistics);
    auto *again = e->findChild<QPushButton *>("explorerCountAgain");
    CHECK(again && !again->isVisible());
    w.annotations->addShape(5, AnnoShape::makeRect(QRectF(200, 200, 30, 30), car));
    CHECK(QTest::qWaitFor([e] { return !e->m_later->isActive(); }, 5000));
    QApplication::processEvents();
    CHECK(again && again->isVisible() && e->m_statistics.objects == 13);
    if (again)
        again->click();
    CHECK(again && !again->isVisible() && e->m_statistics.objects == 14);
    w.annotations->undoStack()->undo();
    e->showPage(ExplorerWindow::Images);
    CHECK(again && !again->isVisible());
    e->showPage(ExplorerWindow::Statistics);
    CHECK(again && !again->isVisible() && e->m_statistics.objects == 13);

    // An ellipse is drawn as one on the pictures, not as two dots.
    e->setSearch("name = b11");
    e->showPage(ExplorerWindow::Images);
    CHECK(e->foundFrames() == QList<int>{11});
    CHECK(QTest::qWaitFor([e] { return !e->m_thumbnails->get(11, QSize(e->m_images->gridSize().width() - 12, 150)).isNull(); }, 10000));
    const auto pictures = [e] { return e->m_images->viewport()->grab().toImage(); };
    const QImage plain = pictures();
    w.annotations->addShape(11, AnnoShape::makeEllipse(QRectF(60, 50, 340, 250), truck));
    QApplication::processEvents();
    const QImage drawn = pictures();
    int line = 0;
    for (int y = 0; y < std::min(plain.height(), drawn.height()); ++y) {
        for (int x = 0; x < std::min(plain.width(), drawn.width()); ++x)
            line += plain.pixel(x, y) != drawn.pixel(x, y) ? 1 : 0;
    }
    std::printf("   the ellipse changes %d pixels\n", line);
    CHECK(line > 120);
    w.annotations->undoStack()->undo();
    e->setSearch("");

    // Tags and fields in the panel.
    w.onFrameRequested(4);
    auto *tags = w.imageClassPanel->findChild<QLineEdit *>("imageTags");
    tags->setText("night, Trip 2,");
    tags->setModified(true);
    emit tags->editingFinished();
    CHECK(std::as_const(w.project).annotationsAt(4).tags() == QStringList({"night", "Trip 2"}));
    ImageClassSet fields;
    ClassField wet{"wet", ClassField::Kind::YesNo, {}, false, {}};
    ClassField depth{"depth", ClassField::Kind::Number, {}, false, "wet = yes"};
    fields.fields = {wet, depth};
    w.onImageClassesEdited(fields, -1, "fields");
    auto *panel = w.imageClassPanel->findChild<FieldsPanel *>();
    CHECK(panel && panel->findChild<QComboBox *>("field_wet") && !panel->findChild<QLineEdit *>("field_depth")->isVisibleTo(panel));
    emit panel->valueChanged("wet", true);
    CHECK(std::as_const(w.project).annotationsAt(4).fields().value("wet").toBool() && panel->findChild<QLineEdit *>("field_depth")->isVisibleTo(panel));
    CHECK(w.saveProjectTo(tmp + "/explored.json") && w.openProjectFile(tmp + "/explored.json"));
    CHECK(!w.explorer || !w.explorer->isVisible());
    CHECK(std::as_const(w.project).annotationsAt(4).tags().size() == 2 && std::as_const(w.project).imageClasses().fields == fields.fields);
}

static void testQualityWindow(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- the quality check in the window\n");
    {
        // The end of a run can wait in the queue while its bar is moved. It must not come in
        // between: it deletes the window that is being worked on.
        w.showRunProgress("A run", "1 of 10", 10, [] {});
        CHECK(QTest::qWaitFor([&w] { return w.runProgress && w.runProgress->isVisible(); }, 3000));
        bool over = false;
        QMetaObject::invokeMethod(&w, [&] { over = true; w.closeRunProgress(); }, Qt::QueuedConnection);
        w.moveRunProgress(3, "3 of 10");
        CHECK(!over && w.runProgress && w.runBar && w.runBar->value() == 3);
        CHECK(QTest::qWaitFor([&] { return over; }, 3000) && !w.runProgress);
    }
    const QString folder = tmp + "/checked";
    busyFolder(folder, 16);
    QImage dark(480, 360, QImage::Format_RGB32);
    dark.fill(QColor(4, 4, 4));
    { QPainter p(&dark); p.fillRect(100, 100, 40, 40, QColor(30, 30, 30)); }
    CHECK(dark.save(folder + "/c_dark.png"));
    CHECK(QFile::copy(folder + "/b03.png", folder + "/d_copy.png"));
    CHECK(openFolder(w, folder));
    w.project.setLabelSchema(LabelSchema());
    w.project.setImageClasses({});
    const int car = w.project.labelSchema().addClass("car", Qt::red);
    w.annotations->notifyLabelSchemaChanged();
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(450, 30, 60, 40), car));   // over the edge
    w.annotations->addShape(1, AnnoShape::makeRect(QRectF(50, 30, 60, 40), car));
    w.annotations->addShape(1, AnnoShape::makeRect(QRectF(50, 30, 60, 40), car));    // twice
    w.annotations->clearHistory();
    action(w, "actionCheck_Quality")->trigger();
    ExplorerWindow *e = w.explorer;
    CHECK(e && e->isVisible() && e->quality() && e->m_pages->currentIndex() == ExplorerWindow::Quality);
    const auto framesOf = [e](const char *id) {
        const QualityCheck::Finding *finding = e->quality()->find(QLatin1String(id));
        return finding ? finding->frames() : QList<int>();
    };
    CHECK(framesOf("dark_images") == QList<int>{16} && framesOf("copies") == QList<int>{17});
    CHECK(framesOf("outside_image") == QList<int>{0} && framesOf("doubled_labels") == QList<int>{1});
    QTest::qWait(200);
    keepShot(*e, "explorer_quality.png");

    // The search knows the findings.
    e->setSearch("finding = dark_images");
    CHECK(e->foundFrames() == QList<int>{16});

    FindingsView *view = e->m_findings;
    view->select("outside_image");
    CHECK(view->currentId() == "outside_image" && view->m_correct->isVisible() && view->m_correct->text().startsWith("Cut"));
    view->m_correct->click();
    CHECK(std::as_const(w.project).annotationsAt(0).shapes().first().rect() == QRectF(450, 30, 30, 40));
    view->select("doubled_labels");
    view->m_correct->click();
    CHECK(std::as_const(w.project).annotationsAt(1).shapes().size() == 1);
    view->select("dark_images");
    view->m_leaveOut->click();
    CHECK(std::as_const(w.project).annotationsAt(16).isLeftOut() && std::as_const(w.project).annotationsAt(16).leftOutWhy() == "dark images");
    view->select("copies");
    CHECK(view->chosen().size() == 1);
    view->m_right->click();
    CHECK(w.project.notes().settled.size() == 1 && w.hasUnsavedChanges());
    e->checkQuality();
    CHECK(framesOf("dark_images").isEmpty() && framesOf("copies").isEmpty() && framesOf("outside_image").isEmpty() && framesOf("doubled_labels").isEmpty());

    // The report holds the pictures.
    w.annotations->undoStack()->undo();
    const QVector<QualityCheck::Finding> findings = QualityCheck::run(w.project, {}).findings;
    const QByteArray html = QualityReport::toHtml(w.project, findings);
    CHECK(html.contains("data:image/jpeg;base64,") && html.contains("c_dark.png"));
    CHECK(QualityReport::toCsv(w.project, findings).contains("dark_images,advice,c_dark.png,"));
    CHECK(QualityReport::toHtml(w.project, findings, [](int, int) { return false; }).isEmpty());

    // The map: similar images lie together. It needs CLIP.
    const ModelManager &manager = ModelManager::instance();
    if (!manager.isUsable(manager.selectedModelId(ModelTask::ClipImage))) {
        std::printf("   left out: the map (no CLIP here)\n");
        return;
    }
    e->setSearch("");
    e->showPage(ExplorerWindow::Map);
    e->m_draw->click();
    CHECK(QTest::qWaitFor([e] { return e->m_map->count() > 0; }, 120000));
    CHECK(e->m_map->count() == 18 && e->m_mapItems.size() == 18 && e->m_legend->text().contains("car"));
    e->m_map->setChosen({1, 2});
    CHECK(e->m_chosen->text().contains("2") && e->m_tag->isEnabled());
    keepShot(*e, "explorer_map.png");
    e->m_mapOf->setCurrentIndex(1);
    e->m_draw->click();
    CHECK(QTest::qWaitFor([e] { return e->m_map->count() == 2; }, 60000));
    CHECK(!e->m_mapItems.first().shape.isEmpty() && e->m_class->text().contains("Change"));
    e->showPage(ExplorerWindow::Images);
    e->setSearch("like = \"a dark night\"");
    CHECK(QTest::qWaitFor([e] { return e->m_count->text().contains("image"); }, 60000));
    CHECK(e->foundFrames().size() == 18);   // the hundred best of eighteen
}

static void testAiQuality(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- the quality check by vision-language models\n");
    QMap<QString, int> asked;
    QTcpServer *server = judgingServer(&w, &asked);
    const QString url = QStringLiteral("http://127.0.0.1:%1/v1").arg(server->serverPort());
    const QString folder = tmp + "/judged";
    busyFolder(folder, 3);
    CHECK(openFolder(w, folder));
    w.project.setLabelSchema(LabelSchema());
    LabelSchema &schema = w.project.labelSchema();
    const int car = schema.addClass("car", Qt::red);
    const int truck = schema.addClass("truck", Qt::green);
    const int person = schema.addClass("person", Qt::blue);
    w.annotations->notifyLabelSchemaChanged();
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(20, 30, 60, 40), truck));
    w.annotations->addShape(1, AnnoShape::makeRect(QRectF(20, 30, 20, 40), person));
    w.annotations->addShape(2, AnnoShape::makeRect(QRectF(20, 30, 60, 40), car));
    FrameAnnotations texts = std::as_const(w.project).annotationsAt(0);
    ImageText caption;
    caption.text = "A dog beside a truck";
    texts.setTexts({caption});
    texts.markDone(true, false);
    w.annotations->setFrameAnnotations(0, texts, "text");
    w.annotations->clearHistory();

    // What is asked: the object cut out and enlarged, with the names of all classes.
    VlmCheck::Options options;
    options.missing = options.images = options.texts = true;
    options.about = "toy cars";
    options.own = {{"Is it night?", true, false, -1}, {"Is it a real one?", false, true, car}};
    const QVector<VlmCheck::Target> targets = VlmCheck::targetsOn(w.project, 0, options);
    CHECK(targets.size() == 5);   // image, label, missing (it is done), text, own
    CHECK(VlmCheck::targetsOn(w.project, 1, options).size() == 3 && VlmCheck::targetsOn(w.project, 2, options).size() == 4);
    const QImage image = w.project.frameAt(0);
    const ChatServer::Request label = VlmCheck::request(w.project, image, targets.at(1), options);
    CHECK(targets.at(1).ask == VlmCheck::Ask::Label && label.images.size() == 1 && std::max(label.images[0].width(), label.images[0].height()) == 512);
    CHECK(label.prompt.contains("car, truck, person") && label.prompt.contains("toy cars") && label.schema["required"].toArray().size() == 4);
    CHECK(!VlmCheck::read(w.project, "no idea", targets.at(1), options));
    CHECK(VlmCheck::read(w.project, R"({"class": "wrong", "seen": "truck", "box": "fits", "why": ""})", targets.at(1), options)->verdict == VlmCheck::Verdict::Unsure);
    CHECK(VlmCheck::read(w.project, R"({"class": "right", "seen": "truck", "box": "beside", "why": ""})", targets.at(1), options)->loose);

    action(w, "actionCheck_Quality_AI")->trigger();
    ExplorerWindow *e = w.explorer;
    CHECK(e && e->m_ai && e->m_pages->currentWidget() == e->m_ai);
    VlmCheckPage *page = e->m_ai;
    ChatServer::Settings settings;
    settings.url = url;
    settings.model = "small:4b";
    page->m_first->setSettings(settings);
    settings.model = "strong:30b";
    page->m_second->setSettings(settings);
    page->m_useSecond->setChecked(true);
    for (QCheckBox *box : {page->m_labels, page->m_missing, page->m_images, page->m_texts})
        box->setChecked(true);
    page->m_own->setRowCount(0);
    page->addOwn({"Is it night?", true, false, -1});
    CHECK(QTest::qWaitFor([page] { return page->m_first->m_model->count() == 2 && page->m_all->isEnabled(); }, 5000));
    keepShot(*e, "explorer_ai_before.png");
    page->m_all->click();
    CHECK(w.vlmCheckRun->isRunning() && page->m_stop->isVisible());
    CHECK(QTest::qWaitFor([&w] { return !w.vlmCheckRun->isRunning(); }, 30000));
    const VlmCheckRun::Summary &summary = w.vlmCheckRun->summary();
    // 3 images, 3 labels, 1 complete image, 1 text, 3 times the own question.
    CHECK(summary.targets == 11 && summary.failed == 0 && asked["small:4b"] == 11);
    // Right were the three images only; the second is asked about the rest.
    CHECK(summary.doubted == 8 && asked["strong:30b"] == 8);
    const auto finding = [&w](const QString &id) {
        for (const QualityCheck::Finding &one : w.vlmCheckRun->findings()) {
            if (one.id.startsWith(id))
                return one;
        }
        return QualityCheck::Finding();
    };
    CHECK(finding("ai_class").items.size() == 1 && finding("ai_class").items[0].frame == 0 && finding("ai_class").items[0].label == car
          && finding("ai_class").items[0].sure == 1.0);       // the person was right after all
    CHECK(finding("ai_box").items.size() == 1 && finding("ai_box").items[0].frame == 2);
    CHECK(finding("ai_missing").items.size() == 1 && finding("ai_missing").items[0].note.startsWith("car:"));
    CHECK(finding("ai_text").items.size() == 1 && finding("ai_own").items.size() == 3 && finding("ai_image").items.isEmpty());
    QTest::qWait(150);
    keepShot(*e, "explorer_ai.png");

    // Taken over, and counted for how often the model is right.
    page->findings()->select("ai_class");
    page->findings()->m_correct->click();
    CHECK(std::as_const(w.project).annotationsAt(0).shapes().first().labelId() == car && page->m_state->text().contains("100"));
    page->findings()->select("ai_box");
    page->findings()->m_right->click();
    CHECK(page->m_state->text().contains("50"));

    // The same questions are not asked twice; the changed label is.
    asked.clear();
    page->m_all->click();
    CHECK(QTest::qWaitFor([&w] { return !w.vlmCheckRun->isRunning(); }, 30000));
    CHECK(asked["small:4b"] <= 2 && w.vlmCheckRun->summary().remembered >= 9);
    CHECK(finding("ai_box").items.size() == 1 && finding("ai_box").items[0].frame == 0);   // the other one is settled

    // Not to a server elsewhere, and not without a model.
    VlmCheckRun::Setup setup;
    setup.first.url = "https://example.com/v1";
    setup.first.model = "x";
    QString error;
    CHECK(!w.vlmCheckRun->start({0}, setup, &error) && error.contains("own"));
    setup.first.url = url;
    setup.first.model.clear();
    CHECK(!w.vlmCheckRun->start({0}, setup, &error) && !error.isEmpty());
    // A server that is gone ends the run with its reason.
    server->close();
    setup.first.model = "new";
    CHECK(w.vlmCheckRun->start({0, 1, 2}, setup, &error));
    CHECK(QTest::qWaitFor([&w] { return !w.vlmCheckRun->isRunning(); }, 30000));
    CHECK(w.vlmCheckRun->summary().failed == 3 && w.vlmCheckRun->summary().problem.contains("No AI server"));
}

static void testAgentExplore(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- agent tools for searching and quality\n");
    const QString folder = tmp + "/agentexplored";
    busyFolder(folder, 14);
    CHECK(QFile::copy(folder + "/b01.png", folder + "/z.png"));
    CHECK(openFolder(w, folder));
    w.project.setLabelSchema(LabelSchema());
    const int car = w.project.labelSchema().addClass("car", Qt::red);
    ImageClassSet classes;
    classes.fields = {{"place", ClassField::Kind::Text, {}, false, {}}};
    w.project.setImageClasses(classes);
    w.annotations->notifyLabelSchemaChanged();
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(20, 30, 60, 40), car));
    w.annotations->addShape(2, AnnoShape::makeRect(QRectF(20, 30, 6, 4), car));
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
    host.server()->handle({{"jsonrpc", "2.0"}, {"id", 0}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}, {"clientInfo", QJsonObject{{"name", "t"}, {"version", "1"}}}, {"capabilities", QJsonObject()}}}},
                          nullptr, [](const McpServer::Reply &) {});
    const auto refused = [](const QJsonObject &r) { return r["isError"].toBool(); };
    const auto content = [](const QJsonObject &r) { return r["structuredContent"].toObject(); };
    CHECK(content(call("search_dataset", {{"search", "car"}}))["frames"].toArray() == QJsonArray({1, 3}));
    CHECK(content(call("search_dataset", {{"search", "width < 10"}, {"find", "objects"}}))["objects"].toArray().size() == 1);
    CHECK(refused(call("search_dataset", {{"search", "bus"}})) && refused(call("search_dataset", {{"search", "finding = any"}})));
    QJsonObject r = call("check_quality", {{"wait_seconds", 50}});
    CHECK(!refused(r));
    const QJsonObject checked = content(r).contains("result") ? content(r)["result"].toObject() : content(r);
    bool copies = false;
    for (const QJsonValue &one : checked["findings"].toArray())
        copies = copies || (one["id"].toString() == "copies" && one["items"].toArray().at(0)["frame"].toInt() == 15 && one["items"].toArray().at(0)["other_frame"].toInt() == 2);
    CHECK(copies);
    CHECK(content(call("search_dataset", {{"search", "finding = copies"}}))["frames"].toArray() == QJsonArray{15});
    CHECK(content(call("sort_images", {{"search", "finding = copies"}, {"leave_out", true}, {"why", "a copy"}, {"add_tag", "double"}}))["changed"].toInt() == 1);
    CHECK(std::as_const(w.project).annotationsAt(14).leftOutWhy() == "a copy" && std::as_const(w.project).annotationsAt(14).hasTag("double"));
    CHECK(w.annotations->undoStack()->count() == 1);
    CHECK(!refused(call("sort_images", {{"frames", QJsonArray{1}}, {"field", "place"}, {"value", "Pune"}})) && refused(call("sort_images", {{"frames", QJsonArray{1}}, {"field", "nowhere"}})));
    CHECK(refused(call("sort_images", {{"frames", QJsonArray{1}}})));
    const QJsonObject counts = content(call("dataset_statistics", {}));
    CHECK(counts["images"].toInt() == 14 && counts["left_out"].toInt() == 1 && counts["objects"].toInt() == 2);
    CHECK(content(call("get_annotations", {{"frames", QJsonArray{1}}}))["frames"].toArray()[0].toObject()["fields"].toObject()["place"].toString() == "Pune");
    CHECK(refused(call("check_quality_ai", {{"server", "https://example.com/v1"}, {"model", "x"}})));
}
