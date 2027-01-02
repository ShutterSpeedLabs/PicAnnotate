// Datasets in the real window: Open Folder, the summary, whole-image classes, exports, agents.
#include "ui/datasetsummarydialog.h"
#include "ui/importdatasetdialog.h"
#include "ui/imageclasspanel.h"
#include "io/classificationformat.h"
#include "ui/layoutsdialog.h"
#include "io/datasetlayout.h"
#include <QCheckBox>
#include <QFormLayout>

static void coco2(const QString &dir, const QStringList &names, const QString &cls = "car")
{ QJsonArray im, an; int id = 1; for (const QString &n : names) { im << QJsonObject{{"id", id}, {"file_name", n}, {"width", 320}, {"height", 240}}; an << QJsonObject{{"id", id}, {"image_id", id}, {"category_id", 1}, {"bbox", QJsonArray{50, 60, 120, 80}}}; ++id; }
  QDir().mkpath(dir); QFile f(dir + "/coco.json"); if (f.open(QIODevice::WriteOnly)) f.write(QJsonDocument(QJsonObject{{"images", im}, {"annotations", an}, {"categories", QJsonArray{QJsonObject{{"id", 1}, {"name", cls}}, QJsonObject{{"id", 2}, {"name", "never used"}}}}}).toJson()); }
static void pic(const QString &p, const QColor &c = QColor(90, 120, 150)) { QDir().mkpath(QFileInfo(p).path()); QImage i(320, 240, QImage::Format_RGB32); for (int y = 0; y < 240; ++y) for (int x = 0; x < 320; ++x) i.setPixel(x, y, qRgb((c.red() + x / 2) % 256, (c.green() + y / 2) % 256, (c.blue() + (x + y) / 4) % 256)); i.save(p); }

static void testDatasetsWindow(PicAnnotate &w, const QString &tmp)
{
    const QString d = tmp + "/ds"; const Project &p = w.project;
    std::printf("-- datasets: Open Folder\n");
    for (const char *s : {"scenes_train", "scenes_val"}) { QStringList n; for (int i = 0; i < 4; ++i) { n << QString("data/%1_%2.jpg").arg(s).arg(i); pic(d + "/flir/" + s + "/" + n.last()); pic(d + "/flir/" + s + QString("/raw/%1_%2.png").arg(s).arg(i), Qt::darkGray); } coco2(d + "/flir/" + s, n); }
    // What the dialog shows, then accept it.
    QString seenTitle, seenImages, seenLabels, seenClasses, seenNotes; bool sawDialog = false;
    const auto answer = [&](bool accept, const QString &shot = QString()) { sawDialog = false; auto *t = new QTimer(&w); QObject::connect(t, &QTimer::timeout, &w, [&, t, accept, shot] { auto *dlg = qobject_cast<DatasetSummaryDialog *>(QApplication::activeModalWidget()); if (!dlg) return; t->stop(); t->deleteLater(); sawDialog = true; seenTitle = dlg->m_sourceCombo->currentText(); seenImages = dlg->m_images->text(); seenLabels = dlg->m_labels->text(); seenClasses = dlg->m_classes->text(); seenNotes = dlg->m_notes->toPlainText(); if (!shot.isEmpty()) grab(dlg, shot); accept ? dlg->accept() : dlg->reject(); }); t->start(30); };
    w.annotations->undoStack()->setClean(); w.unsavedOutsideUndo = false; const int before = p.frameCount();
    answer(false); w.openFolderPath(d + "/flir"); CHECK(sawDialog && p.frameCount() == before);   // Cancel leaves everything as it was
    answer(true, "dataset_summary.png"); w.openFolderPath(d + "/flir"); CHECK(sawDialog); CHECK(seenTitle.contains("COCO") && seenTitle.contains("scenes")); CHECK(seenImages == "8 (4 training, 4 validation)"); CHECK(seenLabels == "8 boxes"); CHECK(seenClasses.startsWith("2, of which 1 in use: car 8")); CHECK(seenNotes.contains("only read"));
    CHECK(p.frameCount() == 8 && p.labelSchema().classes().size() == 2 && p.datasetSplit().count(DatasetPart::Val) == 4 && !w.hasUnsavedChanges()); CHECK(w.statusBar()->currentMessage().contains("8 images")); CHECK(p.annotationsAt(0).boxesComplete()); w.onFrameRequested(1); CHECK(p.resolvedShapes(1).size() == 1);
    answer(true); w.openFolderPath(d + "/flir/scenes_val/data"); CHECK(sawDialog && seenNotes.contains("beside the folder") && p.frameCount() == 4 && p.totalShapeCount() == 4 && p.datasetSplit().isEmpty());
    makeFolder(d + "/plain", 3); answer(true); w.openFolderPath(d + "/plain"); QTest::qWait(80); CHECK(!sawDialog && p.frameCount() == 3); for (QTimer *t : w.findChildren<QTimer *>(QString(), Qt::FindDirectChildrenOnly)) if (t->interval() == 30) { t->stop(); t->deleteLater(); }
    { bool warned = false; QDir().mkpath(d + "/empty"); whenAsked([&](QMessageBox *b) { { warned = b->text().contains("no images"); b->accept(); } }); w.openFolderPath(d + "/empty"); CHECK(warned && p.frameCount() == 3); }
    // Another version of the pictures, chosen in the dialog.
    { const auto found = DatasetDetector::detect(d + "/flir"); DatasetSummaryDialog dlg(found, 0, "Open", &w); CHECK(dlg.readFirst()); CHECK(dlg.m_versionCombo->count() == 2 && dlg.m_versionCombo->currentText() == "data"); dlg.choose(0, dlg.m_versionCombo->itemData(1).toString()); CHECK(dlg.m_versionCombo->currentText() == "raw" && dlg.dataset().imageFileNames.first().endsWith(".png")); dlg.choose(1, QString()); CHECK(dlg.source().formatId == "images" && dlg.m_labels->text() == "None" && dlg.m_openButton->isEnabled()); }

    std::printf("-- datasets: the folder that would not open\n"); const QString flir = TestPaths::flir("images_thermal_val");
    if (QFileInfo::exists(flir)) { answer(true, "flir_summary.png"); w.openFolderPath(flir); CHECK(sawDialog && seenImages == QLocale().toString(1144) && seenLabels.startsWith(QLocale().toString(16696)) && p.frameCount() == 1144 && p.totalShapeCount() == 16696 && p.labelSchema().classes().size() == 80); w.onFrameRequested(5); QApplication::processEvents(); grab(&w, "flir_window.png"); }
    std::printf("-- datasets: Import with the type found out\n");
    { ImportDatasetDialog dlg(&w); CHECK(dlg.m_formatCombo->currentText() == "Detect automatically" && !dlg.selectedFormat() && dlg.m_formatCombo->findText("Images only") < 0); CHECK(dlg.m_formatCombo->count() == 28); dlg.m_formatCombo->setCurrentIndex(1); CHECK(dlg.selectedFormat()->id() == "coco"); }
    CHECK(openFolder(w, d + "/flir/scenes_val/data")); CHECK(p.totalShapeCount() == 0); ImportOptions o; o.path = d + "/flir/scenes_val/coco.json"; answer(true); whenAsked([](QMessageBox *b) { b->accept(); }); w.importDetected(o); CHECK(sawDialog && p.totalShapeCount() == 4 && p.frameCount() == 4); w.annotations->undoStack()->undo(); CHECK(p.totalShapeCount() == 0);

    std::printf("-- whole-image classes: panel, keys, filter, undo\n");
    CHECK(openFolder(w, d + "/plain")); w.onFrameRequested(0); ImageClassPanel *panel = w.imageClassPanel; QUndoStack *undo = w.annotations->undoStack(); const auto settle = [] { for (int i = 0; i < 4; ++i) QApplication::processEvents(); };
    w.project.setImageClasses(ImageClassSet()); w.refreshImageClassPanel(); for (const char *n : {"night", "rain", "snow"}) { panel->m_name->setText(n); panel->m_add->click(); } CHECK(p.imageClasses().schema.classes().size() == 3 && panel->m_list->count() == 3 && undo->count() >= 3);
    panel->m_list->item(0)->setCheckState(Qt::Checked); settle(); CHECK(p.annotationsAt(0).imageClasses().size() == 1 && p.annotationsAt(0).status() == ReviewStatus::InProgress); w.findChild<QAction *>("actionImage_Class_2")->trigger(); settle(); CHECK(p.annotationsAt(0).imageClasses().size() == 2 && panel->m_list->item(1)->checkState() == Qt::Checked); CHECK(w.findChild<QAction *>("actionImage_Class_2")->shortcut() == QKeySequence("Alt+2"));
    undo->undo(); settle(); CHECK(p.annotationsAt(0).imageClasses().size() == 1 && panel->m_list->item(1)->checkState() == Qt::Unchecked); undo->redo(); settle(); w.imageClassDock->raise(); settle(); grab(panel, "image_classes.png");
    panel->m_onlyOne->setChecked(true); settle(); CHECK(p.imageClasses().onlyOne && p.annotationsAt(0).imageClasses().size() == 1); undo->undo(); settle(); CHECK(!p.imageClasses().onlyOne && p.annotationsAt(0).imageClasses().size() == 2 && !panel->m_onlyOne->isChecked()); undo->redo(); settle(); w.findChild<QAction *>("actionImage_Class_3")->trigger(); settle(); CHECK(p.annotationsAt(0).imageClasses() == QVector<int>{p.imageClasses().schema.classes()[2].id});
    auto *filter = w.framePanel->m_classFilter; CHECK(filter->findText("Image: snow") > 0); filter->setCurrentIndex(filter->findText("Image: snow")); settle(); CHECK(w.framePanel->m_proxy->rowCount() == 1); filter->setCurrentIndex(0); settle(); const auto *model = w.framePanel->m_model; CHECK(model->data(model->index(0), FrameListModel::ImageClassesRole).toString() == "snow" && model->data(model->index(0), Qt::ToolTipRole).toString().contains("snow"));
    whenAsked([](QMessageBox *b) { b->button(QMessageBox::Yes)->click(); }); panel->m_list->setCurrentRow(2); panel->m_remove->click(); settle(); CHECK(p.imageClasses().schema.classes().size() == 2 && p.annotationsAt(0).imageClasses().isEmpty()); undo->undo(); settle(); CHECK(p.imageClasses().schema.classes().size() == 3 && p.annotationsAt(0).imageClasses().size() == 1);
    // A layout saved before this panel existed.
    { const QByteArray name = [] { QByteArray b; for (QChar c : QString("dockImageClasses")) { b.append(char(0)); b.append(c.toLatin1()); } return b; }(); CHECK(w.saveState().contains(name)); PicAnnotate old; old.show(); old.imageClassDock->setObjectName("fromAnotherTime"); QSettings s; s.beginGroup("MainWindow"); s.setValue("geometry", old.saveGeometry()); s.setValue("state", old.saveState()); s.endGroup(); PicAnnotate fresh; fresh.show(); fresh.restoreLayout(); settle(); CHECK(!fresh.imageClassDock->isFloating() && fresh.tabifiedDockWidgets(fresh.textDock).contains(fresh.imageClassDock)); s.beginGroup("MainWindow"); s.remove(""); }

    std::printf("-- datasets: export window and classification\n");
    { ExportDatasetDialog dlg(false, &w); dlg.setProject(p); const auto pick = [&](const char *id) { dlg.m_formatCombo->setCurrentIndex(dlg.m_formatCombo->findData(id)); return dlg.m_formatCombo->currentData() == id; }; CHECK(pick("classification") && dlg.m_taskCombo->isHidden() && dlg.m_emptyFramesCombo->isHidden() && dlg.options().task == DatasetTask::Classification); CHECK(pick("masks") && dlg.m_taskCombo->isHidden() && !dlg.m_emptyFramesCombo->isHidden() && dlg.options().task == DatasetTask::Segmentation); CHECK(pick("labelme") && dlg.m_taskCombo->isHidden()); CHECK(pick("coco") && !dlg.m_taskCombo->isHidden()); CHECK(pick("voc")); CHECK(dlg.m_formatCombo->findData("bdd100k") >= 0 && dlg.m_formatCombo->findData("images") < 0); }
    for (const char *s : {"train", "val"}) for (const char *c : {"cat", "dog"}) for (int i = 0; i < 2; ++i) pic(d + QString("/pets/%1/%2/%3.jpg").arg(s, c).arg(i)); answer(true, "classification_summary.png"); w.openFolderPath(d + "/pets"); settle(); CHECK(sawDialog && seenTitle.startsWith("Classification") && seenLabels == "8 images with a class" && seenClasses.contains("2 for whole images")); CHECK(p.frameCount() == 8 && p.labelSchema().classes().isEmpty() && p.imageClasses().onlyOne); CHECK(panel->isVisible()); grab(&w, "classification_window.png");

    std::printf("-- datasets: agent tools\n");
    McpAccess::setAllowedFolders({tmp}); McpHost host(&w, false); int id = 0;
    const auto call = [&](const QString &tool, const QJsonObject &args) { QJsonObject out; bool answered = false; host.server()->handle({{"jsonrpc", "2.0"}, {"id", ++id}, {"method", "tools/call"}, {"params", QJsonObject{{"name", tool}, {"arguments", args}}}}, nullptr, [&](const McpServer::Reply &rep) { out = rep.message["result"].toObject(); answered = true; }); for (int i = 0; i < 700 && !answered; ++i) QTest::qWait(20); CHECK(answered); return out; };
    host.server()->handle({{"jsonrpc", "2.0"}, {"id", 0}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}, {"clientInfo", QJsonObject{{"name", "robot"}}}}}}, nullptr, [](const McpServer::Reply &) {});
    const auto data = [](const QJsonObject &r) { return r["structuredContent"].toObject(); }; const auto refused = [](const QJsonObject &r) { return r["isError"].toBool(); };
    QJsonObject r = data(call("inspect_folder", {{"path", d + "/flir"}})); CHECK(r["images"] == 16 && r["datasets"][0]["format"] == "coco" && r["datasets"].toArray().size() == 2); CHECK(refused(call("inspect_folder", {{"path", "C:/Windows"}})));
    r = data(call("open_source", {{"path", d + "/flir"}, {"discard_unsaved", true}, {"wait_seconds", 20}})); const QString all = QString::fromUtf8(QJsonDocument(r).toJson()); CHECK(p.frameCount() == 8 && p.totalShapeCount() == 8 && all.contains("\"image_versions\"") && all.contains("\"validation\": 4")); if (p.frameCount() != 8) std::printf("%s\n", qPrintable(all.left(900)));
    r = data(call("open_source", {{"path", d + "/flir"}, {"image_version", "raw"}, {"discard_unsaved", true}, {"wait_seconds", 20}})); CHECK(p.framePath(0).endsWith(".png")); r = data(call("open_source", {{"path", d + "/plain"}, {"discard_unsaved", true}})); CHECK(p.frameCount() == 3 && r["frames"] == 3); CHECK(refused(call("open_source", {{"path", d + "/flir"}, {"dataset", 9}, {"discard_unsaved", true}})));
    r = data(call("set_image_classes", {{"frames", QJsonArray{1, 2}}, {"classes", QJsonArray{"cat"}}})); CHECK(r["frames_changed"] == 2 && p.annotationsAt(1).imageClasses().size() == 1); CHECK(data(call("get_annotations", {{"frames", QJsonArray{1}}}))["frames"][0]["image_classes"][0] == "cat"); call("edit_image_classes", {{"only_one", true}}); CHECK(refused(call("set_image_classes", {{"classes", QJsonArray{"a", "b"}}})));
    r = data(call("edit_image_classes", {{"only_one", false}, {"add", QJsonArray{"day"}}, {"rename", "cat"}, {"to", "tiger"}})); CHECK(r["one_image_class_only"] == false && QString::fromUtf8(QJsonDocument(r).toJson()).contains("tiger")); CHECK(refused(call("edit_image_classes", {{"remove", "nobody"}}))); r = data(call("set_image_classes", {{"frames", QJsonArray{3}}, {"classes", QJsonArray{"tiger", "day"}}})); CHECK(p.annotationsAt(2).imageClasses().size() == 2);
    r = data(call("export_dataset", {{"format", "classification"}, {"output_folder", d + "/cls"}, {"wait_seconds", 20}})); CHECK(QFileInfo::exists(d + "/cls/labels.csv")); r = data(call("import_dataset", {{"path", d + "/flir/scenes_val"}, {"discard_unsaved", true}})); CHECK(p.frameCount() == 4 && p.totalShapeCount() == 4); if (p.totalShapeCount() != 4) std::printf("%s\n", qPrintable(QString::fromUtf8(QJsonDocument(r).toJson()).left(600)));
}

// A folder that leaves open what only the user knows, and how it is remembered.
static void testLayoutsWindow(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- datasets: configurations\n"); const Project &p = w.project; const QString d = tmp + "/layouts"; QString e;
    const QString keep = DatasetLayouts::folder(); CHECK(keep.contains("PicAnnotateTest")); if (!keep.contains("PicAnnotateTest")) return; for (const DatasetLayout &one : DatasetLayouts::all()) CHECK(DatasetLayouts::remove(one.name, &e));
    const auto city = [&](const QString &name, const QStringList &days) { for (const QString &day : days) for (int i = 0; i < 6; ++i) { const QString n = QString("/%1/%2_done/").arg(name, day), f = QString("frameIndex_%1_%2").arg(i * 10).arg(day);
        pic(d + n + "annotations/" + f + ".jpg", i % 2 ? QColor(40, 60, 30) : QColor(90, 40, 60)); pic(d + n + "16BitFrames/" + f + ".png", Qt::black); QFile t(d + n + "annotations/" + f + ".txt"); if (t.open(QIODevice::WriteOnly) && i % 3) t.write("0 0.5 0.5 0.2 0.4\n1 0.25 0.5 0.1 0.3\n"); } };
    city("Berlin", {"2019-11-16_23.08.04", "2019-11-17_00.59.17"}); const auto settle = [](int ms = 60) { QTest::qWait(ms); };
    w.annotations->undoStack()->setClean(); w.unsavedOutsideUndo = false;
    const auto open = [&](const QString &folder, const std::function<void(DatasetSummaryDialog *)> &look) { bool saw = false; auto *t = new QTimer(&w); QObject::connect(t, &QTimer::timeout, &w, [&, t] { auto *dlg = qobject_cast<DatasetSummaryDialog *>(QApplication::activeModalWidget()); if (!dlg || saw) return; saw = true; t->stop(); t->deleteLater(); look(dlg); }); t->start(30); w.openFolderPath(folder); return saw; };

    CHECK(open(d + "/Berlin", [&](DatasetSummaryDialog *dlg) {
        CHECK(!dlg->m_table->isHidden() && dlg->m_table->rowCount() == 2 && dlg->m_classes->isHidden()); CHECK(dlg->m_layoutCombo->currentText().contains("new") && !dlg->m_remember->isHidden() && dlg->m_remember->isChecked() && dlg->m_name->text() == "Berlin");
        CHECK(dlg->m_versionCombo->currentText() == "The ones beside the labels" && dlg->m_versionCombo->count() == 2); CHECK(dlg->m_form->isRowVisible(dlg->m_emptyCombo) && dlg->m_emptyCombo->currentIndex() == 0 && dlg->m_notes->toPlainText().contains("4 images have a label file"));
        for (int i = 0; i < 60 && dlg->m_examples.size() < 2; ++i) settle(50); settle(100); CHECK(dlg->m_examples.size() == 2 && !dlg->m_table->item(0, 3)->data(Qt::DecorationRole).value<QPixmap>().isNull());
        // By hand, and in words.
        dlg->m_table->item(0, 1)->setText("  pedestrian "); CHECK(dlg->m_table->item(0, 1)->text() == "pedestrian");
        dlg->m_words->setText("1 is cyclist, empty files mean nobody is there, every folder is a recording"); CHECK(dlg->m_take->isDefault()); QTest::keyClick(dlg->m_words, Qt::Key_Return); settle();
        CHECK(dlg->isVisible() && dlg->m_table->item(1, 1)->text() == "cyclist" && dlg->m_emptyCombo->currentIndex() == 1); CHECK(dlg->m_said->text().startsWith("Understood:") && !dlg->m_said->isHidden()); CHECK(dlg->layoutNow().series.kind == SeriesRule::Kind::Folder && dlg->layoutNow().series.above == 1);
        grab(dlg, "dataset_layout.png");
        dlg->m_words->setText("9 is a tree"); dlg->m_take->click(); CHECK(dlg->m_said->text().contains("Not in this dataset")); dlg->m_words->setText("hello there"); dlg->m_take->click(); CHECK(dlg->m_said->text().contains("Nothing of this"));
        // Other images: the names stay.
        dlg->m_versionCombo->setCurrentIndex(1); emit dlg->m_versionCombo->activated(1); settle(); CHECK(dlg->m_dataset.version == "16BitFrames" && dlg->m_table->item(1, 1)->text() == "cyclist" && dlg->m_emptyCombo->currentIndex() == 1); dlg->m_versionCombo->setCurrentIndex(0); emit dlg->m_versionCombo->activated(0); settle();
        dlg->m_name->setText("Night drives"); dlg->accept(); }));
    CHECK(p.frameCount() == 12 && p.framePath(0).endsWith(".jpg") && p.labelSchema().findClassByName("pedestrian") && p.labelSchema().findClassByName("cyclist") && p.labelSchema().classes().size() == 2); { int n = 0; for (int i = 0; i < 12; ++i) n += p.annotationsAt(i).boxesComplete(); CHECK(n == 12); } CHECK(p.seriesRule().above == 1 && !w.hasUnsavedChanges());
    CHECK(DatasetLayouts::all().size() == 1 && DatasetLayouts::all().value(0).name == "Night drives" && DatasetLayouts::all().value(0).version == ".");

    // The next city: known, and nothing to remember.
    city("Paris", {"2024-05-01_10.00.00"}); CHECK(open(d + "/Paris", [&](DatasetSummaryDialog *dlg) { CHECK(dlg->m_layoutCombo->currentText() == "Night drives" && dlg->m_table->item(0, 1)->text() == "pedestrian" && dlg->m_emptyCombo->currentIndex() == 1 && dlg->m_remember->isHidden());
        // Something is changed: it asks whether the configuration is to have it too.
        dlg->m_table->item(1, 1)->setText("rider"); CHECK(!dlg->m_remember->isHidden() && !dlg->m_remember->isChecked() && dlg->m_name->text() == "Night drives"); settle(80); grab(dlg, "dataset_layout_known.png"); dlg->accept(); }));
    CHECK(p.frameCount() == 6 && p.labelSchema().findClassByName("rider") && DatasetLayouts::all().value(0).classNames.value("class_1") == "cyclist");
    // Without it after all.
    CHECK(open(d + "/Paris", [&](DatasetSummaryDialog *dlg) { dlg->m_layoutCombo->setCurrentIndex(0); emit dlg->m_layoutCombo->activated(0); settle(); CHECK(dlg->m_table->item(0, 1)->text().isEmpty() && !dlg->m_remember->isHidden()); dlg->m_remember->setChecked(false); dlg->accept(); }));
    CHECK(p.labelSchema().findClassByName("class_0") && !p.annotationsAt(0).boxesComplete() && DatasetLayouts::all().size() == 1);
    // A name that is taken is asked about; no name is refused.
    CHECK(open(d + "/Paris", [&](DatasetSummaryDialog *dlg) { dlg->useSaved(-1); dlg->m_remember->setChecked(true); dlg->m_name->setText("night DRIVES"); bool asked = false; whenAsked([&](QMessageBox *b) { asked = true; b->button(QMessageBox::No)->click(); }); dlg->accept(); CHECK(asked && dlg->isVisible());
        dlg->m_name->clear(); asked = false; whenAsked([&](QMessageBox *b) { asked = true; b->accept(); }); dlg->accept(); CHECK(asked && dlg->isVisible()); dlg->reject(); }));
    // A list of classes under another name than usual is read by itself.
    { QFile f(d + "/Paris/what_is_what.txt"); if (f.open(QIODevice::WriteOnly)) f.write("0 = walker\n1 = biker\n"); } CHECK(open(d + "/Paris", [&](DatasetSummaryDialog *dlg) { dlg->useSaved(-1); for (int i = 0; i < 40 && dlg->m_table->item(1, 1)->text().isEmpty(); ++i) settle(50); CHECK(dlg->m_table->item(0, 1)->text() == "walker" && dlg->m_table->item(1, 1)->text() == "biker" && dlg->m_said->text().contains("what_is_what.txt")); dlg->reject(); }));

    // The list of them.
    { LayoutsDialog dlg(&w); dlg.show(); CHECK(dlg.m_list->count() == 1 && dlg.m_about->text().contains("0 = pedestrian") && dlg.m_about->text().contains("beside the labels") && dlg.m_about->text().contains("nothing is on the image")); grab(&dlg, "dataset_configurations.png");
      DatasetLayout one = DatasetLayouts::all().value(0); const QString file = d + "/sent.dataset.json"; CHECK(DatasetLayouts::writeFile(one, file, &e)); dlg.takeFile(file); CHECK(dlg.m_list->count() == 1); one.emptyIsNothing = false; CHECK(DatasetLayouts::writeFile(one, file, &e)); dlg.takeFile(file); CHECK(dlg.m_list->count() == 2 && dlg.current() == "Night drives 2");
      bool warned = false; whenAsked([&](QMessageBox *b) { warned = b->text().contains("no dataset configuration"); b->accept(); }); { QFile f(d + "/other.json"); if (f.open(QIODevice::WriteOnly)) f.write("{}"); } dlg.takeFile(d + "/other.json"); CHECK(warned && dlg.m_list->count() == 2);
      for (int left = 1; left >= 0; --left) { whenAsked([](QMessageBox *b) { b->button(QMessageBox::Yes)->click(); }); dlg.m_remove->click(); CHECK(dlg.m_list->count() == left); } CHECK(!dlg.m_rename->isEnabled() && DatasetLayouts::all().isEmpty()); }
    CHECK(w.findChild<QAction *>("actionDataset_Configurations"));

    // The same for agents.
    McpAccess::setAllowedFolders({tmp}); McpHost host(&w, false); int id = 0;
    const auto call = [&](const QString &tool, const QJsonObject &args) { QJsonObject out; bool answered = false; host.server()->handle({{"jsonrpc", "2.0"}, {"id", ++id}, {"method", "tools/call"}, {"params", QJsonObject{{"name", tool}, {"arguments", args}}}}, nullptr, [&](const McpServer::Reply &rep) { out = rep.message["result"].toObject(); answered = true; }); for (int i = 0; i < 700 && !answered; ++i) QTest::qWait(20); CHECK(answered); return out; };
    host.server()->handle({{"jsonrpc", "2.0"}, {"id", 0}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}, {"clientInfo", QJsonObject{{"name", "robot"}}}}}}, nullptr, [](const McpServer::Reply &) {});
    const auto data = [](const QJsonObject &r) { return r["structuredContent"].toObject(); };
    QJsonObject r = data(call("open_source", {{"path", d + "/Berlin"}, {"discard_unsaved", true}, {"wait_seconds", 20}, {"class_names", QJsonObject{{"0", "person"}}}}))["dataset"].toObject(); CHECK(r["classes_without_a_name"].toArray() == QJsonArray{"class_1"} && r["empty_label_files"] == 4 && r["empty_label_files_mean"] == "not_labelled_yet" && r["image_version"] == ".");
    r = data(call("open_source", {{"path", d + "/Berlin"}, {"discard_unsaved", true}, {"wait_seconds", 20}, {"class_names", QJsonObject{{"0", "person"}, {"1", "rider"}}}, {"empty_label_files", "nothing_there"}, {"recordings", QJsonObject{{"by", "folder"}, {"above", 1}}}, {"remember_as", "By an agent"}}))["dataset"].toObject(); CHECK(r["configuration"] == "By an agent" && p.annotationsAt(0).boxesComplete() && p.seriesRule().above == 1);
    r = data(call("open_source", {{"path", d + "/Paris"}, {"discard_unsaved", true}, {"wait_seconds", 20}}))["dataset"].toObject(); CHECK(r["configuration"] == "By an agent" && p.labelSchema().findClassByName("rider")); CHECK(call("open_source", {{"path", d + "/Paris"}, {"configuration", "gone"}, {"discard_unsaved", true}, {"wait_seconds", 20}})["isError"].toBool());
    CHECK(data(call("dataset_configurations", {}))["configurations"].toArray().size() == 1); CHECK(data(call("dataset_configurations", {{"action", "delete"}, {"name", "By an agent"}}))["configurations"].toArray().isEmpty());
    w.annotations->undoStack()->setClean(); w.unsavedOutsideUndo = false;
}

// Label files of an unknown kind: the window that shows what they are taken for, the format that
// is remembered, and opening at once.
static void testCustomWindow(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- datasets: a format of its own\n"); const Project &p = w.project; const QString d = tmp + "/own"; QString e;
    if (!DatasetLayouts::folder().contains("PicAnnotateTest")) return; for (const DatasetLayout &one : DatasetLayouts::all()) CHECK(DatasetLayouts::remove(one.name, &e));
    const auto make = [&](const QString &name, const QString &second) { QJsonArray a; for (int i = 0; i < 9; ++i) { const QString f = QString("n%1.jpg").arg(i); QImage im(320, 240, QImage::Format_RGB32); im.fill(QColor(60, 70 + i * 5, 90)); { QPainter q(&im); q.fillRect(40 + i * 12, 60, 50, 70, QColor(200, 150, 60)); q.fillRect(200, 30 + i * 10, 70, 40, QColor(90, 190, 120)); } QDir().mkpath(d + "/" + name); im.save(d + "/" + name + "/" + f);
        a << QJsonObject{{"foto", f}, {"dinge", QJsonArray{QJsonObject{{"klasse", "Kiste"}, {"rahmen", QJsonArray{40 + i * 12, 60, 90 + i * 12, 130}}, {"id", i * 2}}, QJsonObject{{"klasse", second}, {"rahmen", QJsonArray{200, 30 + i * 10, 270, 70 + i * 10}}, {"id", i * 2 + 1}}}}}; }
        QFile f(d + "/" + name + "/labels.json"); if (f.open(QIODevice::WriteOnly)) f.write(QJsonDocument(a).toJson()); };
    make("erste", "Palette"); w.annotations->undoStack()->setClean(); w.unsavedOutsideUndo = false;
    int windows = 0, formats = 0;
    const auto open = [&](const QString &folder, const std::function<void(CustomFormatDialog *)> &first, const std::function<void(DatasetSummaryDialog *)> &then) { windows = formats = 0; QTimer t; QObject::connect(&t, &QTimer::timeout, &w, [&] { QWidget *now = QApplication::activeModalWidget(); if (auto *c = qobject_cast<CustomFormatDialog *>(now); c && !formats) { ++formats; first(c); } else if (auto *s = qobject_cast<DatasetSummaryDialog *>(now); s && !windows) { ++windows; then(s); } }); t.start(30); w.openFolderPath(folder); };

    open(d + "/erste", [&](CustomFormatDialog *c) {
        CHECK(c->m_ok->isEnabled() && c->m_fields->rowCount() == 4 && c->m_shown.size() == 9 && c->m_shown[0].objects.size() == 2 && c->m_format.boxForm == CustomFormat::BoxForm::Corners); CHECK(c->m_fit->text().contains("All 18 objects")); QTest::qWait(150); grab(c, "custom_format.png");
        // A wrong meaning shows at once, and is put right.
        c->m_form->setCurrentIndex(1); emit c->m_form->activated(1); CHECK(c->m_fit->text().contains("% of 18 objects")); grab(c, "custom_format_wrong.png"); c->m_form->setCurrentIndex(0); emit c->m_form->activated(0);
        int row = -1; for (int i = 0; i < 4; ++i) if (c->m_fields->item(i, 0)->text().endsWith("rahmen")) row = i; CHECK(row >= 0); auto *means = qobject_cast<QComboBox *>(c->m_fields->cellWidget(row, 2)); means->setCurrentIndex(0); emit means->activated(0); CHECK(!c->m_ok->isEnabled() && c->m_fit->text().contains("No field says")); means->setCurrentIndex(means->findData(int(CustomFormat::Meaning::Box))); emit means->activated(means->currentIndex()); CHECK(c->m_ok->isEnabled() && c->m_shown[0].objects.size() == 2);
        c->m_next->click(); CHECK(c->m_at == 1 && c->m_name->text().contains("n1.jpg")); c->m_again->click(); CHECK(c->m_ok->isEnabled()); c->accept(); },
        [&](DatasetSummaryDialog *s) { CHECK(s->m_labels->text().contains("18 boxes") && s->m_format->text() == "Fields..." && !s->m_remember->isHidden() && s->m_remember->isChecked() && s->m_beside->isChecked() && !s->m_beside->isHidden() && !s->m_atOnce->isChecked()); s->m_name->setText("Warehouse"); s->m_atOnce->setChecked(true); QTest::qWait(60); grab(s, "custom_remember.png"); s->accept(); });
    CHECK(formats == 1 && windows == 1 && p.frameCount() == 9 && p.totalShapeCount() == 18 && p.labelSchema().findClassByName("Palette") && p.annotationsAt(0).boxesComplete());
    CHECK(DatasetLayouts::all().size() == 1 && DatasetLayouts::all().value(0).custom && DatasetLayouts::all().value(0).atOnce); CHECK(QFileInfo::exists(d + "/erste.dataset.json") && QDir(d + "/erste").entryList({"*.dataset.json"}).isEmpty());
    // The same format once more: without a word.
    make("zweite", "Palette"); open(d + "/zweite", [](CustomFormatDialog *c) { c->reject(); }, [](DatasetSummaryDialog *s) { s->reject(); }); CHECK(formats == 0 && windows == 0 && p.frameCount() == 9 && p.sourceDirectory().endsWith("zweite"));
    // A class that is new: the window comes, with everything filled in.
    make("dritte", "Fass"); open(d + "/dritte", [](CustomFormatDialog *c) { c->reject(); }, [&](DatasetSummaryDialog *s) { CHECK(s->m_layoutCombo->currentText() == "Warehouse" && s->m_labels->text().contains("18 boxes")); s->accept(); }); CHECK(formats == 0 && windows == 1 && p.labelSchema().findClassByName("Fass"));
    // Broken files are listed.
    // On another computer the file beside the folder says it; the window comes once.
    CHECK(DatasetLayouts::remove("Warehouse", &e)); open(d + "/erste", [](CustomFormatDialog *c) { c->reject(); }, [&](DatasetSummaryDialog *s) { CHECK(s->m_layoutCombo->currentText() == "Warehouse" && !s->m_remember->isHidden() && s->m_remember->isChecked()); s->accept(); }); CHECK(formats == 0 && windows == 1 && p.sourceDirectory().endsWith("erste") && DatasetLayouts::all().size() == 1);
    // A known type can be read by hand as well.
    open(d + "/erste", {}, [&](DatasetSummaryDialog *s) { QTimer::singleShot(100, s, [] { if (auto *c = qobject_cast<CustomFormatDialog *>(QApplication::activeModalWidget())) c->accept(); }); s->m_format->click(); CHECK(s->isVisible() && s->m_labels->text().contains("18 boxes")); s->reject(); });
    { LayoutsDialog l(&w); l.show(); CHECK(l.m_about->text().contains("Fields:") && l.m_about->text().contains("rahmen = box")); l.m_atOnce->click(); CHECK(DatasetLayouts::all().value(0).atOnce != false || !l.m_atOnce->isChecked()); }
    for (const DatasetLayout &one : DatasetLayouts::all()) CHECK(DatasetLayouts::remove(one.name, &e));
    w.annotations->undoStack()->setClean(); w.unsavedOutsideUndo = false;
}

// A folder with nothing but videos, and one with nothing but texts.
static void testOtherMedia(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- folders of videos and of texts\n"); const QString d = tmp + "/films"; QDir().mkpath(d + "/more"); const Project &p = w.project;
    for (const char *name : {"/a1.avi", "/a2.avi", "/more/b.avi"}) { cv::VideoWriter out(FileIO::narrowPath(d + name), cv::VideoWriter::fourcc('M', 'J', 'P', 'G'), 10.0, cv::Size(160, 120)); for (int i = 0; i < 30; ++i) out.write(cv::Mat(120, 160, CV_8UC3, cv::Scalar(i * 8, 90, 200 - i * 5))); }
    w.annotations->undoStack()->setClean(); w.unsavedOutsideUndo = false;
    CHECK(VideosDialog::advice(3, 0).keep && VideosDialog::advice(20, 300).keep && !VideosDialog::advice(20, 4000).keep && !VideosDialog::advice(20, 0).keep);
    int asked = 0; { QTimer t; QObject::connect(&t, &QTimer::timeout, &w, [&] { if (auto *v = qobject_cast<VideosDialog *>(QApplication::activeModalWidget()); v && !asked) { ++asked; CHECK(v->keepsVideos()); grab(v, "videos_dialog.png"); v->accept(); } }); t.start(30); w.openFolderPath(d); }
    CHECK(asked == 1 && p.isVideoSource() && p.sourcePath().endsWith("a1.avi") && !w.videosDock->isHidden()); auto *list = w.videoList->findChild<QListWidget *>("videoList"); CHECK(list->count() == 3 && list->currentRow() == 0 && !list->item(0)->text().startsWith(QChar(0x2713)));
    // Labelled and saved beside it: it has a tick, and the next one comes.
    w.annotations->addShape(2, AnnoShape::makeRect(QRectF(10, 10, 40, 30), w.project.labelSchema().ensureClass("ball"))); CHECK(VideoList::projectNameFor(p.sourcePath()) == QFileInfo(d).absoluteFilePath() + "/a1.json" && w.saveProjectTo(VideoList::projectNameFor(p.sourcePath()))); CHECK(list->item(0)->text().startsWith(QChar(0x2713)) && VideoList::projectOf(d + "/a1.avi").endsWith("a1.json"));
    w.videoList->findChild<QPushButton *>("videoNext")->click(); CHECK(p.sourcePath().endsWith("a2.avi") && p.totalShapeCount() == 0);
    // Back to the first: with its labels.
    emit list->itemActivated(list->item(0)); CHECK(p.sourcePath().endsWith("a1.avi") && p.totalShapeCount() == 1 && w.currentProjectPath.endsWith("a1.json"));
    // Images instead: the wizard has the videos in it.
    asked = 0; int wizard = 0; { QTimer t; QObject::connect(&t, &QTimer::timeout, &w, [&] { QWidget *now = QApplication::activeModalWidget(); if (auto *v = qobject_cast<VideosDialog *>(now); v && !asked) { ++asked; v->m_images->setChecked(true); v->accept(); } else if (auto *z = qobject_cast<DatasetWizard *>(now); z && !wizard) { ++wizard; CHECK(z->m_sources.size() == 3); z->reject(); } }); t.start(30); w.openFolderPath(d); } CHECK(asked == 1 && wizard == 1 && p.sourcePath().endsWith("a1.avi"));
    w.videosDock->hide();

    QDir().mkpath(tmp + "/words"); for (int i = 0; i < 3; ++i) { QFile f(tmp + QString("/words/t%1.txt").arg(i)); if (f.open(QIODevice::WriteOnly)) f.write("A page about ships and harbours.\n"); }
    w.openFolderPath(tmp + "/words"); CHECK(w.textWindow && w.textWindow->isVisible() && w.textWindow->project().count() == 3 && p.sourcePath().endsWith("a1.avi")); if (w.textWindow) CHECK(w.textWindow->close());
    QDir().mkpath(tmp + "/nothing"); bool said = false; whenAsked([&](QMessageBox *b) { said = b->text().contains("no images, videos or texts"); b->accept(); }); w.openFolderPath(tmp + "/nothing"); CHECK(said);
    CHECK(w.findChild<QAction *>("actionTexts"));
    // The same for agents.
    { McpAccess::setAllowedFolders({tmp}); McpHost host(&w, false); int id = 0;
      const auto call = [&](const QJsonObject &args) { QJsonObject out; bool answered = false; host.server()->handle({{"jsonrpc", "2.0"}, {"id", ++id}, {"method", "tools/call"}, {"params", QJsonObject{{"name", "texts"}, {"arguments", args}}}}, nullptr, [&](const McpServer::Reply &rep) { out = rep.message["result"].toObject(); answered = true; }); for (int i = 0; i < 300 && !answered; ++i) QTest::qWait(20); CHECK(answered); return out; };
      host.server()->handle({{"jsonrpc", "2.0"}, {"id", 0}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}, {"clientInfo", QJsonObject{{"name", "robot"}}}}}}, nullptr, [](const McpServer::Reply &) {});
      const auto data = [](const QJsonObject &r) { return r["structuredContent"].toObject(); };
      CHECK(data(call({{"action", "open"}, {"path", tmp + "/words"}, {"discard_changes", true}}))["texts"] == 3); CHECK(call({{"action", "open"}, {"path", QDir::rootPath()}})["isError"].toBool());
      QJsonObject r = data(call({{"action", "get"}, {"text", "t1.txt"}})); CHECK(r["content"].toString().contains("harbours") && r["pairs"].toArray().isEmpty());
      r = data(call({{"action", "add"}, {"text", "t1.txt"}, {"pairs", QJsonArray{QJsonObject{{"question", "What is it about?"}, {"answer", "Ships and harbours."}}, QJsonObject{{"question", "Who wrote it?"}, {"answer", "Nobody knows."}, {"written_by", "person"}}}}})); CHECK(r["pairs"].toArray().size() == 2 && !r["pairs"][0]["accepted"].toBool() && r["pairs"][1]["accepted"].toBool());
      CHECK(call({{"action", "add"}, {"text", "t1.txt"}, {"pairs", QJsonArray{QJsonObject{{"question", "Alone?"}, {"answer", " "}}}}})["isError"].toBool()); r = data(call({{"action", "delete"}, {"text", "t1.txt"}, {"ids", QJsonArray{r["pairs"][1]["id"].toString()}}})); CHECK(r["pairs"].toArray().size() == 1);
      CHECK(call({{"action", "export"}, {"output_folder", tmp + "/words_out"}})["isError"].toBool()); r = data(call({{"action", "export"}, {"output_folder", tmp + "/words_out"}, {"drafts", true}})); CHECK(r["files"].toArray().contains("train.jsonl")); CHECK(data(call({{"action", "save"}}))["file"].toString().endsWith("words questions.json") && !w.textWindow->hasUnsaved()); CHECK(w.textWindow->close()); McpAccess::setAllowedFolders({}); }
    w.annotations->undoStack()->setClean(); w.unsavedOutsideUndo = false;
}

static void tryFolder(PicAnnotate &w, const QString &folder)
{
    QElapsedTimer clock;
    clock.start();
    const auto open = [&](const std::function<void(DatasetSummaryDialog *)> &look) {
        bool saw = false;
        QTimer watch;
        QObject::connect(&watch, &QTimer::timeout, &w, [&] {
            auto *dlg = qobject_cast<DatasetSummaryDialog *>(QApplication::activeModalWidget());
            if (!dlg || saw)
                return;
            saw = true;
            std::printf("     the summary is there after %.1f s\n", clock.elapsed() / 1000.0);
            for (int i = 0; i < 400 && dlg->m_examples.size() < dlg->m_table->rowCount(); ++i)
                QTest::qWait(50);
            QTest::qWait(1500);
            std::printf("     %s; %s images, %s; versions %s, used \"%s\"; %d empty label files\n", qPrintable(dlg->m_sourceCombo->currentText()), qPrintable(dlg->m_images->text()),
                        qPrintable(dlg->m_labels->text()), qPrintable(dlg->m_dataset.versions.join(" | ")), qPrintable(dlg->m_dataset.version), int(dlg->m_dataset.emptyLabels.size()));
            for (int row = 0; row < dlg->m_table->rowCount(); ++row)
                std::printf("     class %s \"%s\": %s\n", qPrintable(dlg->m_table->item(row, 0)->text()), qPrintable(dlg->m_table->item(row, 1)->text()), qPrintable(dlg->m_table->item(row, 2)->text()));
            for (int i = 0; i < dlg->m_seriesCombo->count(); ++i)
                std::printf("     %s %s\n", i == dlg->m_seriesCombo->currentIndex() ? "->" : "  ", qPrintable(dlg->m_seriesCombo->itemText(i)));
            std::printf("     configuration: %s\n", qPrintable(dlg->m_layoutCombo->currentText()));
            look(dlg);
        });
        watch.start(50);
        clock.restart();
        w.openFolderPath(folder);
        CHECK(saw);
        std::printf("     opened after %.1f s: %d images, %d shapes, %d classes\n", clock.elapsed() / 1000.0, w.project.frameCount(), w.project.totalShapeCount(), int(w.project.labelSchema().classes().size()));
    };
    const QString words = qEnvironmentVariable("PICANNOTATE_WORDS");
    open([&](DatasetSummaryDialog *dlg) {
        if (!words.isEmpty()) {
            dlg->m_words->setText(words);
            dlg->m_take->click();
            std::printf("     %s\n", qPrintable(dlg->m_said->text()));
        }
        grab(dlg, "tried_folder.png");
        dlg->accept();
    });
    int complete = 0;
    for (int i = 0; i < w.project.frameCount(); ++i)
        complete += std::as_const(w.project).annotationsAt(i).boxesComplete();
    std::printf("     %d images are known to be complete\n", complete);
    QTest::qWait(1500);
    grab(&w, "tried_window.png");
    w.annotations->undoStack()->setClean();
    w.unsavedOutsideUndo = false;
    if (!DatasetLayouts::all().isEmpty()) {
        open([&](DatasetSummaryDialog *dlg) {
            grab(dlg, "tried_again.png");
            dlg->accept();
        });
    }
}
