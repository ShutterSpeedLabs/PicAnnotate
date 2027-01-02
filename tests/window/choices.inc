// A dataset that leaves something to choose before it is read: nuImages with its cameras and
// classes, in the window that opens with it and for agents.
#include "io/formatregistry.h"

static void testChoices(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- choices of a dataset\n");
    // Three images of two cameras, written by the app itself.
    makeFolder(tmp + "/drive", 3);
    Project p;
    QString error;
    CHECK(p.openFolder(tmp + "/drive", &error));
    const int car = p.labelSchema().addClass("vehicle.car", Qt::red), animal = p.labelSchema().addClass("animal", Qt::blue), road = p.labelSchema().addClass("flat.driveable_surface", Qt::green);
    for (int i = 0; i < 3; ++i) {
        FrameAnnotations f;
        f.setImageSize(p.frameSize(i));
        f.addShape(AnnoShape::makePolygon({{0, 40}, {60, 40}, {60, 47}, {0, 47}}, road));
        f.addShape(AnnoShape::makePolygon({{5, 5}, {25, 5}, {28, 20}, {5, 20}}, car));
        if (i == 0)
            f.addShape(AnnoShape::makeRect(QRectF(30, 5, 12, 12), animal));
        f.setFields({{"camera", i == 2 ? "back" : "front"}});
        p.setAnnotations(i, f);
    }
    ExportOptions o;
    o.outputDir = tmp + "/nuimages";
    o.task = DatasetTask::Segmentation;
    CHECK(FormatRegistry::formatById("nuimages")->exportDataset(p, o).ok);

    {
        DatasetSummaryDialog dialog(DatasetDetector::detect(o.outputDir), 0, "Open", &w);
        CHECK(dialog.readFirst());
        dialog.show();
        QTest::qWait(30);
        auto *classes = dialog.m_offers->findChild<QComboBox *>("classes");
        auto *back = dialog.m_offers->findChild<QCheckBox *>("cameras/CAM_BACK");
        auto *front = dialog.m_offers->findChild<QCheckBox *>("cameras/CAM_FRONT");
        CHECK(classes && back && front && back->isChecked() && dialog.m_offers->isVisible() && dialog.m_readAgain->isHidden());
        CHECK(dialog.m_images->text() == "3" && dialog.m_classes->text().contains("vehicle.car 3") && dialog.m_classes->text().contains("animal 1"));
        // Nothing is read before it is asked for.
        back->setChecked(false);
        CHECK(!dialog.m_readAgain->isHidden() && dialog.m_images->text() == "3");
        back->setChecked(true);
        CHECK(dialog.m_readAgain->isHidden());
        back->setChecked(false);
        dialog.m_readAgain->click();
        QTest::qWait(30);
        back = dialog.m_offers->findChild<QCheckBox *>("cameras/CAM_BACK");
        CHECK(back && !back->isChecked() && dialog.m_images->text() == "2" && dialog.m_readAgain->isHidden() && dialog.m_openButton->isEnabled());
        keepShot(dialog, "choices.png");
        // Nothing left: says so, and can be put right.
        dialog.m_offers->findChild<QCheckBox *>("cameras/CAM_FRONT")->setChecked(false);
        dialog.m_readAgain->click();
        QTest::qWait(30);
        front = dialog.m_offers->findChild<QCheckBox *>("cameras/CAM_FRONT");
        CHECK(front && !dialog.m_openButton->isEnabled());
        front->setChecked(true);
        CHECK(dialog.m_openButton->isEnabled());
        // What is chosen last counts for Open, also without Read Again.
        classes = dialog.m_offers->findChild<QComboBox *>("classes");
        classes->setCurrentIndex(1);
        emit classes->activated(1);
        dialog.accept();
        CHECK(dialog.result() == QDialog::Accepted && dialog.dataset().schema.classes().size() == 1 && dialog.dataset().schema.classes().first().name == "car" && dialog.dataset().imageFileNames.size() == 2);
    }

    // For agents.
    McpAccess::setAllowedFolders({tmp}); McpHost host(&w, false); int id = 0;
    const auto call = [&](const QString &tool, const QJsonObject &args) { QJsonObject out; bool answered = false; host.server()->handle({{"jsonrpc", "2.0"}, {"id", ++id}, {"method", "tools/call"}, {"params", QJsonObject{{"name", tool}, {"arguments", args}}}}, nullptr, [&](const McpServer::Reply &rep) { out = rep.message["result"].toObject(); answered = true; }); for (int i = 0; i < 700 && !answered; ++i) QTest::qWait(20); CHECK(answered); const QJsonObject inside = out["structuredContent"].toObject(); return inside.isEmpty() ? out : inside; };
    host.server()->handle({{"jsonrpc", "2.0"}, {"id", 0}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}, {"clientInfo", QJsonObject{{"name", "robot"}}}}}}, nullptr, [](const McpServer::Reply &) {});
    QJsonObject r = call("inspect_folder", {{"path", o.outputDir}});
    const QJsonArray offered = r["datasets"][0]["choices"].toArray();
    CHECK(r["datasets"][0]["format"] == "nuimages" && offered.size() == 3 && offered[0]["id"] == "classes" && offered[0]["default"] == "all" && offered[1]["default"].toArray().size() == 6);
    r = call("open_source", {{"path", o.outputDir}, {"choices", QJsonObject{{"classes", "official"}, {"cameras", QJsonArray{"CAM_BACK"}}}}, {"discard_unsaved", true}, {"wait_seconds", 20}});
    CHECK(w.project.frameCount() == 1 && w.project.labelSchema().classes().size() == 1);
    r = call("open_source", {{"path", o.outputDir}, {"choices", QJsonObject{{"cameras", "CAM_TOP"}}}, {"discard_unsaved", true}, {"wait_seconds", 20}});
    CHECK(w.project.frameCount() == 1);      // refused, and what is open stays
}
