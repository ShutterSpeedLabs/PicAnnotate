// The history of an image, versions of the project, merging, and the agent's side of them.
#include "core/edithistory.h"
#include "io/datasetmerge.h"
#include "io/projectversions.h"
#define private public
#include "ui/historydialog.h"
#include "ui/mergedialog.h"
#include "ui/versionsdialog.h"
#undef private

static void testHistoryAndVersions(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- the history of an image, and versions\n");
    const QString folder = tmp + "/versions", file = tmp + "/versions.json";
    busyFolder(folder, 5);
    CHECK(openFolder(w, folder));
    w.project.setLabelSchema(LabelSchema());
    const int car = w.project.labelSchema().addClass("car", Qt::red), bus = w.project.labelSchema().addClass("bus", Qt::blue);
    w.annotations->notifyLabelSchemaChanged();
    w.currentProjectPath.clear();
    w.editHistory->openProject(QString());
    CHECK(w.editHistory->of(0).isEmpty());
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(40, 50, 120, 90), car));
    AnnoShape changed = std::as_const(w.project).annotationsAt(0).shapes()[0];
    changed.setLabelId(bus);
    w.annotations->editShape(0, 0, changed, "Change class");
    w.annotations->undoStack()->undo();
    w.annotations->undoStack()->redo();
    QVector<EditHistory::Entry> entries = w.editHistory->of(0);
    CHECK(entries.size() == 4 && entries[3].before.isEmpty() && entries[3].after.shapes().size() == 1 && entries[1].what.startsWith("Undo") && entries[0].after.shapes()[0].labelId() == bus);
    CHECK(EditHistory::difference(entries[0].before, entries[0].after).summary() == "1 changed" && w.editHistory->of(1).isEmpty());
    // A step over the whole project counts for the images that it changed, and for no other.
    const ProjectAnnotationState before = w.project.annotationState();
    FrameAnnotations tagged; tagged.setTags({"odd"});
    w.project.setAnnotations(2, tagged);
    w.annotations->recordProjectStateChange(before, w.project.annotationState(), "Add a tag");
    CHECK(w.editHistory->of(2).size() == 1 && w.editHistory->of(2)[0].what == "Add a tag" && w.editHistory->of(0).size() == 4 && w.editHistory->of(3).isEmpty());

    CHECK(w.saveProjectTo(file) && w.editHistory->newChanges() == 0 && QFile::exists(EditHistory::fileFor(file)));
    CHECK(w.editHistory->of(0).size() == 4);
    w.annotations->deleteShape(0, 0);
    CHECK(w.editHistory->of(0).size() == 5 && w.editHistory->newChanges() == 1);
    CHECK(w.saveProjectTo(file));
    CHECK(w.openProjectFile(file) && w.editHistory->of(0).size() == 5 && w.editHistory->newChanges() == 0);   // still there after opening anew
    CHECK(w.editHistory->of(0)[0].before.shapes().size() == 1 && w.editHistory->of(0)[0].after.isEmpty());

    w.onFrameRequested(0);
    w.showImageHistory();
    HistoryDialog *dialog = w.historyDialog;
    CHECK(dialog && dialog->m_list->count() >= 5 && !dialog->m_picture->pixmap().isNull());
    dialog->m_list->setCurrentRow(1);
    QApplication::processEvents();
    keepShot(*dialog, "history.png");
    dialog->m_restore->click();
    CHECK(std::as_const(w.project).annotationsAt(0).shapes().size() == 1 && std::as_const(w.project).annotationsAt(0).shapes()[0].labelId() == bus);
    w.annotations->undoStack()->undo();
    CHECK(std::as_const(w.project).annotationsAt(0).isEmpty());
    w.annotations->undoStack()->redo();
    dialog->close();
    CHECK(!w.restoreFrame(0, std::as_const(w.project).annotationsAt(0)));      // nothing to do

    // Versions.
    QString error;
    CHECK(w.saveProjectTo(file) && w.saveVersion("first", "before the change", &error) && ProjectVersions::list(file).size() == 1);
    const ProjectVersion first = ProjectVersions::list(file)[0];
    CHECK(first.name == "first" && first.note == "before the change" && first.images == 5 && first.labelled == 1 && first.objects == 1);
    w.annotations->addShape(1, AnnoShape::makeRect(QRectF(10, 10, 60, 60), car));
    w.annotations->clearFrame(0);
    { QImage other(480, 360, QImage::Format_RGB32); other.fill(Qt::red); CHECK(other.save(folder + "/b03.png")); }
    const ProjectVersions::Changes changes = ProjectVersions::compareImages(w.project, file, first.id);
    CHECK(changes.changed == QStringList{"b03.png"} && changes.gone.isEmpty() && changes.isNew == 0);
    w.openVersions();
    CHECK(w.versionsDialog && w.versionsDialog->m_table->rowCount() == 1 && w.versionsDialog->current().id == first.id);
    keepShot(*w.versionsDialog, "versions.png");
    w.versionsDialog->close();
    CHECK(w.goBackToVersion(first.id, &error));
    CHECK(std::as_const(w.project).annotationsAt(0).shapes().size() == 1 && std::as_const(w.project).annotationsAt(1).isEmpty() && std::as_const(w.project).annotationsAt(2).tags() == QStringList{"odd"});
    w.annotations->undoStack()->undo();
    CHECK(std::as_const(w.project).annotationsAt(0).isEmpty() && std::as_const(w.project).annotationsAt(1).shapes().size() == 1);
    CHECK(!w.goBackToVersion("../../x", &error) && !error.isEmpty() && !ProjectVersions::remove(file, "../versions"));
    CHECK(ProjectVersions::remove(file, first.id) && ProjectVersions::list(file).isEmpty());

    // That an image is left out is in its history as well, or bringing back an earlier state would undo it unseen.
    DatasetChange out;
    out.kind = DatasetChange::Kind::LeaveOut;
    out.text = "blurred";
    out.frames = {4};
    const auto known = w.editHistory->of(4).size();
    CHECK(out.apply(&w.project, w.annotations) == 1 && w.editHistory->of(4).size() == known + 1);
    CHECK(w.editHistory->of(4).value(0).after.leftOutWhy() == "blurred" && !w.editHistory->of(4).value(0).before.isLeftOut());
    w.annotations->undoStack()->undo();
    CHECK(!std::as_const(w.project).annotationsAt(4).isLeftOut());
}

#include "core/datasetchange.h"
#include "unevenvideo.h"

static void testJumpInVideo(PicAnnotate &w, const QString &tmp)
{
#ifdef Q_OS_MACOS
    Q_UNUSED(w)
    Q_UNUSED(tmp)
#else
    std::printf("-- a jump in a video that was just opened\n");
    const QString path = tmp + "/uneven.mp4";
    CHECK(UnevenVideo::write(path));
    QString error;
    CHECK(w.project.openVideo(path, &error));
    w.onSourceOpened();
    // It may have to wait, and then shows the image that was asked for.
    w.onFrameRequested(250);
    CHECK(w.project.currentIndex() == 250 && w.shownFrame == 250 && UnevenVideo::numberOn(w.project.currentFrame()) == 250);
    // The file says it has more images than there are; the window finds out and leaves the empty one.
    w.onFrameRequested(std::min(UnevenVideo::kFrames + 2, w.project.frameCount() - 1));
    CHECK(QTest::qWaitFor([&w] { return w.project.frameCount() == UnevenVideo::kFrames && !w.exactFramesTimer->isActive(); }, 20000));
    CHECK(w.project.currentIndex() == UnevenVideo::kFrames - 1 && w.shownFrame == UnevenVideo::kFrames - 1);
    CHECK(w.frameNavigator->findChild<QSpinBox *>()->maximum() == UnevenVideo::kFrames);
#endif
}

static void testAgentVersions(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- agent tools for versions, history and merging\n");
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
    const QString file = w.currentProjectPath;
    CHECK(!file.isEmpty() && w.saveProjectTo(file));
    QJsonObject r = call("versions", {{"action", "save"}, {"name", "agent's"}});
    const QString version = content(r)["versions"].toArray()[0].toObject()["version"].toString();
    CHECK(!refused(r) && !version.isEmpty());
    r = call("add_shapes", {{"frame", 4}, {"shapes", QJsonArray{QJsonObject{{"class", "car"}, {"box", QJsonArray{20, 20, 50, 40}}}}}});
    if (refused(r)) std::printf("   %s\n", QJsonDocument(r).toJson().constData());
    r = call("image_history", {{"frame", 4}});
    CHECK(content(r)["changes"].toArray().size() == 1 && content(r)["changes"].toArray()[0].toObject()["who"].toString() == "agent");
    r = call("versions", {{"action", "compare"}, {"version", version}});
    CHECK(content(r)["differences_found"].toInt() == 1 && content(r)["differences"].toArray()[0].toObject()["kind"].toString() == "only_now");
    r = call("image_history", {{"frame", 4}, {"restore", 0}});
    CHECK(content(r)["changed"].toBool() && std::as_const(w.project).annotationsAt(3).isEmpty());
    CHECK(refused(call("image_history", {{"frame", 5}, {"restore", 3}})) && refused(call("versions", {{"action", "compare"}, {"version", "nothing"}})));
    r = call("versions", {{"action", "go_back"}, {"version", version}});
    CHECK(content(r)["versions"].toArray().size() == 2);
    CHECK(w.saveProjectTo(file));

    CHECK(refused(call("merge_datasets", {{"sources", QJsonArray{file, "C:/elsewhere"}}})));
    busyFolder(tmp + "/other", 3);
    { Project other; QString e; CHECK(other.openFolder(tmp + "/other", &e)); const int cars = other.labelSchema().addClass("Cars", Qt::green); FrameAnnotations a; a.addShape(AnnoShape::makeRect(QRectF(200, 200, 50, 50), cars)); other.setAnnotations(1, a); CHECK(other.save(tmp + "/other.json", &e)); }
    const QJsonArray sources{file, tmp + "/other.json"};
    r = call("merge_datasets", {{"sources", sources}});
    CHECK(content(r)["sources"].toArray()[1].toObject()["classes"].toObject()["Cars"].toString() == "car");
    r = call("merge_datasets", {{"sources", sources}, {"output_folder", tmp + "/merged"}});
    if (refused(r)) std::printf("   %s\n", QJsonDocument(r).toJson().constData());
    CHECK(content(r)["images"].toInt() == 5 && content(r)["doubled_images"].toInt() == 3 && w.currentProjectPath == tmp + "/merged/project.json" && w.project.frameCount() == 5);
    CHECK(refused(call("merge_datasets", {{"sources", sources}, {"output_folder", tmp + "/merged"}})));       // not empty

    MergeDialog dialog(&w);
    CHECK(dialog.addSource(file) && dialog.addSource(tmp + "/other.json") && !dialog.addSource(file) && !dialog.addSource(tmp + "/nowhere"));
    CHECK(dialog.m_classes->rowCount() == 3 && !dialog.m_merge->isEnabled());
    dialog.setFolder(tmp + "/merged2");
    CHECK(dialog.m_merge->isEnabled());
    dialog.show();
    QApplication::processEvents();
    keepShot(dialog, "merge.png");
}
