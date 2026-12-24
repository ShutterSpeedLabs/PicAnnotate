// Stage 1 in the real window: marks, drafts, filters, the export dialog and the agent tools.
#include "mcp/mcphost.h"
#include "mcp/mcpserver.h"
#include "mcp/mcpaccess.h"
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QMessageBox>
#include <QSortFilterProxyModel>

static void grab(QWidget *w, const QString &name)
{ const QString dir = qEnvironmentVariable("PICANNOTATE_TEST_SHOTS"); if (!dir.isEmpty()) w->grab().save(dir + "/" + name); }

static void testStage1Window(PicAnnotate &w, const QString &dir)
{
    std::printf("-- stage 1: marks and menu\n");
    makeFolder(dir + "/stage1", 5); CHECK(openFolder(w, dir + "/stage1")); w.onFrameRequested(0);
    const Project &p = w.project; const int car = w.project.labelSchema().addClass("s1car", Qt::red);
    QAction *done = w.ui->actionMark_Frame_Done, *complete = w.ui->actionBoxes_Complete; QUndoStack *undo = w.annotations->undoStack();
    CHECK(complete->isEnabled() && !complete->isChecked()); w.annotations->addShape(0, AnnoShape::makeRect(QRectF(5, 5, 60, 40), car));
    done->trigger(); CHECK(done->isChecked() && complete->isChecked() && p.annotationsAt(0).boxesComplete()); complete->trigger(); CHECK(!complete->isChecked() && done->isChecked());
    undo->undo(); CHECK(complete->isChecked()); done->trigger(); CHECK(!done->isChecked() && !complete->isChecked()); undo->undo();
    // Only a caption: done, but not complete; the status bar says why. Typing is committed first.
    w.onFrameRequested(1); w.textPanel->m_addCaption->click(); w.textPanel->m_text->setPlainText("A red car."); done->trigger();
    CHECK(p.annotationsAt(1).texts().size() == 1 && p.annotationsAt(1).status() == ReviewStatus::Completed && !p.annotationsAt(1).boxesComplete()); CHECK(w.statusBar()->currentMessage().contains("Boxes Complete"));
    complete->trigger(); CHECK(p.annotationsAt(1).boxesComplete()); undo->undo(); CHECK(!complete->isChecked());
    // Every annotated frame at once, after a question.
    w.annotations->addShape(2, AnnoShape::makeRect(QRectF(5, 5, 60, 40), car)); w.annotations->addShape(3, AnnoShape::makeRect(QRectF(5, 5, 60, 40), car));
    const auto answer = [](QMessageBox::StandardButton b) { QTimer::singleShot(0, [b] { if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) box->button(b)->click(); }); };
    answer(QMessageBox::Cancel); w.ui->actionAll_Boxes_Complete->trigger(); CHECK(!p.annotationsAt(2).boxesComplete());
    answer(QMessageBox::Yes); w.ui->actionAll_Boxes_Complete->trigger(); CHECK(p.annotationsAt(2).boxesComplete() && p.annotationsAt(3).boxesComplete() && !p.annotationsAt(1).boxesComplete());
    undo->undo(); CHECK(!p.annotationsAt(2).boxesComplete() && p.annotationsAt(0).boxesComplete());

    std::printf("-- stage 1: drafts\n");
    const TextOrigin draft = TextOrigin::fromModel("test-model"); FrameAnnotations a = p.annotationsAt(2); ImageText t; t.text = "A street with one car."; t.origin = draft; ImageText t2 = t; t2.text = "Second draft."; a.setTexts({t, t2}); w.annotations->setFrameAnnotations(2, a, "x");
    { AnnoShape s = p.annotationsAt(3).shapes().first(); ShapeText st; st.text = "the only car"; st.origin = draft; s.setText(st); w.annotations->editShape(3, 0, s, "x"); }
    w.onFrameRequested(2); TextPanel *panel = w.textPanel; CHECK(!panel->m_accept->isHidden() && panel->m_origin->text().contains("test-model") && panel->m_origin->text().contains("Not reviewed")); grab(panel, "textpanel_draft.png");
    int before = undo->index(); panel->m_accept->click(); CHECK(p.annotationsAt(2).texts().at(0).origin.reviewed && !p.annotationsAt(2).texts().at(1).origin.reviewed && undo->index() == before + 1); CHECK(panel->m_accept->isHidden()); CHECK(panel->m_origin->text().contains("Reviewed"));
    panel->m_list->setCurrentRow(1); CHECK(!panel->m_accept->isHidden()); panel->m_text->setPlainText("Second, corrected."); panel->commitEditor(); CHECK(p.annotationsAt(2).texts().at(1).origin.reviewed && p.annotationsAt(2).texts().at(1).origin.model == "test-model" && p.annotationsAt(2).texts().at(1).text == "Second, corrected.");
    undo->undo(); QApplication::processEvents(); CHECK(!p.annotationsAt(2).texts().at(1).origin.reviewed); CHECK(panel->m_list->currentRow() == 1 && !panel->m_accept->isHidden());
    w.onFrameRequested(3); w.ui->graphicsView->selectShapes({0}); CHECK(!panel->m_shapeAccept->isHidden() && panel->m_shapeOrigin->text().contains("test-model")); 
    // The filter lists what is left to review and to complete.
    auto *filter = w.framePanel->m_statusFilter; const auto rows = [&](const char *name) { filter->setCurrentIndex(filter->findText(name)); QApplication::processEvents(); return w.framePanel->m_proxy->rowCount(); };
    CHECK(rows("Text to review") == 2); CHECK(rows("Boxes not complete") == 2); CHECK(rows("All frames") == 5);
    panel->m_shapeAccept->click(); CHECK(p.annotationsAt(3).shapes().first().text().origin.reviewed && panel->m_shapeAccept->isHidden()); CHECK(rows("Text to review") == 1); rows("All frames");
    const FrameListModel *model = w.framePanel->m_model; CHECK(model->data(model->index(0), Qt::ToolTipRole).toString().contains("boxes complete")); CHECK(model->data(model->index(3), Qt::ToolTipRole).toString().contains("not marked complete")); CHECK(model->data(model->index(2), Qt::ToolTipRole).toString().contains("waiting for review"));

    std::printf("-- stage 1: export dialog\n");
    {
        ExportDatasetDialog d(false, &w); d.setMaskEncoderAvailable(true); d.setProject(p); d.m_formatCombo->setCurrentIndex(d.m_formatCombo->findData("yolo")); CHECK(d.m_valSplitSpin->value() == 0.0); d.m_formatCombo->setCurrentIndex(d.m_formatCombo->findData("paligemma")); CHECK(d.m_valSplitSpin->value() == 0.1);
        CHECK(d.m_vlmNote->text().contains("on 1 of the 3 images") && !d.m_vlmNote->isHidden()); CHECK(d.m_vlmUnreviewed->text().contains("Include 1 text") && !d.m_vlmUnreviewed->isHidden() && !d.options().vlm.records.unreviewedText); CHECK(d.m_newSplitCheck->isHidden() && !d.options().newSplit);
        d.show(); QApplication::processEvents(); grab(&d, "export_dialog.png");
        d.m_valSplitSpin->setValue(0.3); d.m_formatCombo->setCurrentIndex(d.m_formatCombo->findData("yolo")); CHECK(d.m_valSplitSpin->value() == 0.3);
        for (const auto &e : d.sampleChecks()) e.first->setChecked(e.first == d.m_vlmCaptions); d.m_formatCombo->setCurrentIndex(d.m_formatCombo->findData("gemma4")); CHECK(d.m_vlmNote->isHidden());
    }
    undo->setClean(); w.unsavedOutsideUndo = false; VlmFormat pali(VlmFormat::Model::PaliGemma); ExportOptions o; o.outputDir = dir + "/s1out"; o.valSplit = 0.34; const IoReport r = pali.exportDataset(w.project, o); CHECK(r.ok); w.keepDatasetSplit(r); CHECK(w.hasUnsavedChanges() && !p.datasetSplit().isEmpty());
    { ExportDatasetDialog d(false, &w); d.setProject(p); CHECK(!d.m_newSplitCheck->isHidden() && d.m_valSplitSpin->value() == 0.34 && d.m_newSplitCheck->text().contains("train")); d.m_newSplitCheck->setChecked(true); CHECK(d.options().newSplit && d.options().splitSeed == p.datasetSplit().seed + 1); }
    w.unsavedOutsideUndo = false; w.keepDatasetSplit(r); CHECK(!w.hasUnsavedChanges());   // the same split again changes nothing

    std::printf("-- stage 1: agent tools\n");
    McpAccess::setAllowedFolders({dir}); McpHost host(&w, false); int id = 0;
    const auto call = [&](const QString &tool, const QJsonObject &args) { QJsonObject out; bool answered = false; QJsonObject msg{{"jsonrpc", "2.0"}, {"id", ++id}, {"method", "tools/call"}, {"params", QJsonObject{{"name", tool}, {"arguments", args}}}};
        host.server()->handle(msg, nullptr, [&](const McpServer::Reply &rep) { out = rep.message["result"].toObject(); answered = true; }); for (int i = 0; i < 500 && !answered; ++i) QTest::qWait(20); CHECK(answered); return out; };
    host.server()->handle({{"jsonrpc", "2.0"}, {"id", 0}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}, {"clientInfo", QJsonObject{{"name", "robot"}}}}}}, nullptr, [](const McpServer::Reply &) {});
    const auto data = [](const QJsonObject &r) { return r["structuredContent"].toObject(); }; const auto refused = [](const QJsonObject &r) { return r["isError"].toBool(); };
    QJsonObject f = data(call("set_image_texts", {{"frame", 5}, {"texts", QJsonArray{QJsonObject{{"kind", "caption"}, {"text", "From an agent."}}, QJsonObject{{"kind", "caption"}, {"text", "Dictated."}, {"written_by", "person"}}, QJsonObject{{"kind", "caption"}, {"text", "Checked."}, {"model", "gemma-x"}, {"reviewed", true}}}}}));
    QVector<ImageText> ts = p.annotationsAt(4).texts(); CHECK(ts.size() == 3); CHECK(ts.value(0).origin.model == "robot" && ts.value(0).origin.isDraft()); CHECK(ts.value(1).origin == TextOrigin()); CHECK(ts.value(2).origin.model == "gemma-x" && ts.value(2).origin.reviewed);
    CHECK(f["texts"][0]["written_by"] == "model" && f["texts"][0]["reviewed"] == false && !f["texts"][1].toObject().contains("written_by") && f["boxes_complete"] == false);
    // Writing the same words back does not make them the agent's.
    call("set_image_texts", {{"frame", 5}, {"texts", QJsonArray{QJsonObject{{"kind", "caption"}, {"text", "Dictated."}, {"language", "hi"}}, QJsonObject{{"kind", "caption"}, {"text", "New."}}}}}); ts = p.annotationsAt(4).texts(); CHECK(ts.size() == 2 && ts.value(0).origin == TextOrigin() && ts.value(1).origin.isDraft());
    call("add_shapes", {{"frame", 5}, {"shapes", QJsonArray{QJsonObject{{"class", "s1car"}, {"box", QJsonArray{5, 5, 30, 30}}, {"text", "the car"}}}}}); CHECK(p.annotationsAt(4).shapes().size() == 1 && p.annotationsAt(4).shapes().first().text().origin.model == "robot");
    const QJsonObject shape = data(call("get_annotations", {{"frames", QJsonArray{5}}}))["frames"][0]["shapes"][0].toObject(); CHECK(shape["text_written_by"] == "model" && shape["text_reviewed"] == false);
    call("edit_shapes", {{"frame", 5}, {"shapes", QJsonArray{QJsonObject{{"id", shape["id"]}, {"box", QJsonArray{6, 6, 30, 30}}}}}}); CHECK(p.annotationsAt(4).shapes().first().text().origin.isDraft()); call("edit_shapes", {{"frame", 5}, {"shapes", QJsonArray{QJsonObject{{"id", shape["id"]}, {"text_reviewed", true}}}}}); CHECK(p.annotationsAt(4).shapes().first().text().origin.reviewed && p.annotationsAt(4).shapes().first().text().text == "the car");
    CHECK(data(call("list_frames", {{"boxes_complete", true}}))["matches"] == 1); CHECK(data(call("set_boxes_complete", {{"frames", QJsonArray{5}}}))["frames_marked"] == 1 && p.annotationsAt(4).boxesComplete()); CHECK(data(call("set_boxes_complete", {{"frames", QJsonArray{5}}, {"complete", false}}))["frames_marked"] == 1 && !p.annotationsAt(4).boxesComplete());
    CHECK(refused(call("set_boxes_complete", {{"all_with_shapes", true}, {"complete", false}}))); CHECK(refused(call("set_boxes_complete", {{"frames", QJsonArray{99}}}))); CHECK(data(call("set_boxes_complete", {{"all_with_shapes", true}}))["frames_marked"] == 3);
    call("set_frame_status", {{"frames", QJsonArray{5}}, {"status", "in_progress"}}); CHECK(!p.annotationsAt(4).boxesComplete()); call("set_frame_status", {{"frames", QJsonArray{5}}, {"status", "done"}}); CHECK(p.annotationsAt(4).boxesComplete());
    QJsonObject state = data(call("get_state", {})); CHECK(state["frames_with_boxes_complete"] == 4 && state["dataset_split"].toObject().contains("validation"));
    const QJsonObject ex = data(call("export_dataset", {{"format", "gemma4"}, {"output_folder", dir + "/s1agent"}, {"wait_seconds", 20}})); const QString all = QString::fromUtf8(QJsonDocument(ex).toJson()); CHECK(all.contains("nobody has accepted")); CHECK(QFileInfo::exists(dir + "/s1agent/train.jsonl") && QFileInfo::exists(dir + "/s1agent/val.jsonl"));
    CHECK(p.datasetSplit().val == 0.34);   // the project's own fraction, not the default
    const DatasetSplit old = p.datasetSplit(); call("export_dataset", {{"format", "gemma4"}, {"output_folder", dir + "/s1agent"}, {"replace_previous", true}, {"new_split", true}, {"include_unreviewed_text", true}, {"wait_seconds", 20}}); CHECK(p.datasetSplit().seed != old.seed && p.datasetSplit().frames != old.frames);
    { QFile j(dir + "/s1agent/train.jsonl"), v(dir + "/s1agent/val.jsonl"); CHECK(j.open(QIODevice::ReadOnly) && v.open(QIODevice::ReadOnly)); CHECK((j.readAll() + v.readAll()).contains("New.")); }
    w.framePanel->allFramesChanged(); w.onFrameRequested(2); QApplication::processEvents(); grab(&w, "window.png");
}
