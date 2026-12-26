// What agents may never do: lose the user's work, or reach what lies outside the folders that
// they may use.
#include "ui/screenwindow.h"
#define private public
#include "mcp/mcptools.h"
#undef private

// Calls tools as an agent does.
struct AgentCalls
{
    AgentCalls(PicAnnotate &w, const QStringList &folders) : host(&w, false)
    {
        McpAccess::setAllowedFolders(folders);
        host.server()->handle({{"jsonrpc", "2.0"}, {"id", 0}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}, {"clientInfo", QJsonObject{{"name", "robot"}}}}}},
                              nullptr, [](const McpServer::Reply &) {});
    }
    ~AgentCalls() { McpAccess::setAllowedFolders({}); }

    // The answer; `refused` and `said` are about the last one.
    QJsonObject operator()(const QString &tool, const QJsonObject &args)
    {
        QJsonObject out;
        bool answered = false;
        host.server()->handle({{"jsonrpc", "2.0"}, {"id", ++id}, {"method", "tools/call"}, {"params", QJsonObject{{"name", tool}, {"arguments", args}}}},
                              nullptr, [&](const McpServer::Reply &reply) { out = reply.message["result"].toObject(); answered = true; });
        CHECK(QTest::qWaitFor([&answered] { return answered; }, 60000));
        refused = out["isError"].toBool();
        said = QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact));
        return out["structuredContent"].toObject();
    }

    McpHost host;
    bool refused = false;
    QString said;

private:
    int id = 0;
};

static void testAgentKeepsWork(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- agents: what the user does meanwhile is not lost\n");
    const QString here = tmp + "/agent_a", there = tmp + "/agent_b";
    makeFolder(here, 3);
    makeFolder(there, 4);
    CHECK(openFolder(w, here));
    const int car = newClasses(w, {"car"});
    AgentCalls call(w, {tmp});

    // New images are made while the user goes on labelling: they are not opened over that.
    const auto make = [&](const QString &folder, bool discard) {
        return call("create_dataset", {{"sources", QJsonArray{there}}, {"output_folder", folder}, {"take", "all"}, {"discard_unsaved", discard}, {"wait_seconds", 0}});
    };
    const auto finished = [&](const QJsonObject &job) { return call("job_status", {{"job_id", job["job_id"]}, {"wait_seconds", 30}}); };
    QJsonObject job = make(tmp + "/agent_made", false);
    CHECK(!call.refused && job["state"] == "running");
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(10, 10, 50, 40), car));
    QJsonObject r = finished(job);
    CHECK(r["state"] == "done" && r["images_written"].toInt() == 4 && r["not_opened"].toString().contains("agent_made") && w.project.frameCount() == 3 && shapesOn(w, 0) == 1 && w.hasUnsavedChanges());
    // The agent may lose what was there when it began, not what came after it.
    job = make(tmp + "/agent_made2", true);
    CHECK(!call.refused);
    w.annotations->addShape(1, AnnoShape::makeRect(QRectF(20, 10, 50, 40), car));
    r = finished(job);
    CHECK(r["state"] == "done" && r.contains("not_opened") && w.project.frameCount() == 3 && shapesOn(w, 1) == 1);
    r = finished(make(tmp + "/agent_made3", true));
    CHECK(r["state"] == "done" && !r.contains("not_opened") && w.project.frameCount() == 4 && shapesOn(w, 0) == 0);

    // An answer that is ticked on a labelling screen, without Next, is unsaved work.
    Screen screen;
    screen.id = "light";
    screen.name = "Light";
    ScreenPart image, choice;
    image.kind = ScreenPart::Kind::Image;
    image.cells = QRect(0, 0, 8, 12);
    choice.kind = ScreenPart::Kind::Choice;
    choice.name = "light";
    choice.title = "Which light?";
    choice.cells = QRect(8, 0, 4, 3);
    choice.options = QStringList{"day", "night"};
    screen.parts = {image, choice};
    CHECK(openFolder(w, here));
    w.project.screens().setScreen(screen);
    w.openScreen(screen, false);
    QApplication::processEvents();
    CHECK(w.screenWindow && !w.hasUnsavedChanges());
    QTest::keyClick(w.screenWindow, Qt::Key_2);
    call("open_source", {{"path", there}});
    CHECK(call.refused && call.said.contains("unsaved") && w.project.frameCount() == 3 && w.screenWindow && std::as_const(w.project).screens().answers.value("light").size() == 1);
    call("open_source", {{"path", there}, {"discard_unsaved", true}});
    CHECK(!call.refused && w.project.frameCount() == 4 && std::as_const(w.project).screens().answers.isEmpty());
    QApplication::processEvents();
}

// Only the names are looked at: nothing here may reach into a network.
static void testAgentShares(const QString &tmp)
{
    std::printf("-- agents: servers in the network that nobody allowed\n");
    McpAccess::setAllowedFolders({tmp, "\\\\Office-PC\\Pictures\\cars"});
#ifdef Q_OS_WIN
    for (const char *path : {"//some.server.invalid/x", "\\\\some.server.invalid\\x\\a.jpg", "//some.server.invalid", "//office-pc/other/cars", "//office-pc/pictures2/cars", "//office-pc/pictures/../other/a.jpg"}) {
        QString error;
        CHECK(McpAccess::isStrangeShare(path) && McpAccess::resolved(path).isEmpty() && !McpAccess::isAllowed(path, &error) && error.contains("outside the folders"));
    }
    CHECK(!McpAccess::isStrangeShare("//office-pc/PICTURES/cars/a.jpg") && !McpAccess::isStrangeShare("\\\\Office-PC\\Pictures"));
#endif
    CHECK(!McpAccess::isStrangeShare(tmp + "/a.jpg") && !McpAccess::isStrangeShare("a.jpg") && !McpAccess::isStrangeShare("") && McpAccess::isAllowed(tmp + "/not there yet.jpg"));
    McpAccess::setAllowedFolders({});
}

// What a project file says about its images may lead anywhere.
static void testAgentSources(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- agents: projects whose images lie outside of the allowed folders\n");
    const QString in = QFileInfo(tmp).canonicalFilePath() + "/agent_in", out = QFileInfo(tmp).canonicalFilePath() + "/agent_out";
    makeFolder(in + "/one", 3);
    makeFolder(in + "/two", 4);
    makeFolder(out, 3);
    QString error;
    const auto project = [&](const QString &file, const QString &folder, const QStringList &names) {
        Project made;
        CHECK((names.isEmpty() ? made.openFolder(folder, &error) : made.openImageList(folder, names, &error)) && made.frameCount() == (names.isEmpty() ? made.frameCount() : int(names.size())));
        const int thing = made.labelSchema().addClass("thing", Qt::red);
        FrameAnnotations a;
        a.addShape(AnnoShape::makeRect(QRectF(20, 30, 100, 80), thing));
        made.setAnnotations(0, a);
        CHECK(made.save(in + '/' + file, &error));
    };
    project("fine.json", in + "/one", {});
    project("both.json", in + "/one", {"img0.png", "../two/img3.png"});
    project("outside.json", out, {});
    project("sneaky.json", in + "/one", {"img0.png", "../../agent_out/img1.png"});

    CHECK(McpAccess::mayUse(in, {"a.jpg", "b/c.jpg", "b..c.jpg"}) == false);      // nothing is allowed yet
    AgentCalls call(w, {in});
    CHECK(McpAccess::mayUse(in, {"a.jpg", "b/c.jpg", "b..c.jpg", "b/../c.jpg"}) && !McpAccess::mayUse(in, {"a.jpg", "../agent_out/a.jpg"}) && !McpAccess::mayUse(in, {"b/../../agent_out/a.jpg"})
          && !McpAccess::mayUse(in, {out + "/a.jpg"}) && !McpAccess::mayUse(out, {}));
    CHECK(McpAccess::levelsAbove(in + "/one") == 1 && McpAccess::levelsAbove(in) == 0);
    CHECK(openFolder(w, in + "/one"));
    for (const char *bad : {"outside.json", "sneaky.json"}) {
        call("open_source", {{"path", in + '/' + bad}});
        CHECK(call.refused && call.said.contains("outside the folders") && w.project.sourcePath() == in + "/one");
        call("merge_datasets", {{"sources", QJsonArray{in + "/fine.json", in + '/' + bad}}});
        CHECK(call.refused && call.said.contains(bad));
        call("merge_datasets", {{"sources", QJsonArray{in + "/fine.json", in + '/' + bad}}, {"output_folder", in + "/merged"}});
        CHECK(call.refused && !QFileInfo::exists(in + "/merged"));
    }
    // The user has it open; an agent still sees nothing of it.
    CHECK(w.project.openImageList(in + "/one", {"img0.png", "../../agent_out/img1.png"}, &error) && w.project.frameCount() == 2);
    call("get_image", {{"frame", 2}});
    CHECK(call.refused);
    call("get_image", {{"frame", 1}});
    CHECK(call.refused);
    // Names that stay in an allowed folder are welcome.
    call("open_source", {{"path", in + "/both.json"}});
    CHECK(!call.refused && w.project.frameCount() == 2);
    call("get_image", {{"frame", 2}});
    CHECK(!call.refused);
    call("compare_labels", {{"path", in + "/fine.json"}});
    CHECK(!call.said.contains("outside the folders"));
    call("merge_datasets", {{"sources", QJsonArray{in + "/fine.json", in + "/both.json"}}, {"output_folder", in + "/merged"}, {"discard_changes", true}});
    CHECK(!call.refused && QDir(in + "/merged/images").entryList(QDir::Files).size() >= 3);
    if (w.mistakesDialog)
        w.mistakesDialog->close();
    QApplication::processEvents();
    // Images that are gone are not called forbidden.
    CHECK(openFolder(w, in + "/one"));
    QFile file(in + "/gone.json");
    CHECK(file.open(QIODevice::WriteOnly) && file.write(R"({"version": 5, "source": {"type": "folder", "path": "/no such folder/x"}, "classes": []})") > 0);
    file.close();
    call("open_source", {{"path", in + "/gone.json"}});
    CHECK(call.refused && call.said.contains("source_path") && call.said.contains("no such folder"));
}

// Recordings, and the versions beside a project file, that the user has open somewhere else.
static void testAgentOtherSources(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- agents: recordings and versions outside of the allowed folders\n");
    const QString root = QFileInfo(tmp).canonicalFilePath(), in = root + "/agent_sound", out = root + "/agent_sound_out";
    for (const QString &folder : {in, out}) {
        QDir().mkpath(folder);
        QFile file(folder + "/talk.wav");
        CHECK(file.open(QIODevice::WriteOnly) && file.write(tones(2.0).wav()) > 0);
    }
    QString error;
    const auto project = [&](const QString &file, const QString &folder) {
        SoundProject made;
        CHECK(made.openFolder(folder, &error) && made.count() == 1 && made.save(file, &error));
    };
    project(in + "/fine.json", in);
    project(in + "/outside.json", out);
    project(in + "/sneaky.json", in);
    QFile sneaky(in + "/sneaky.json");
    CHECK(sneaky.open(QIODevice::ReadOnly));
    const QByteArray text = sneaky.readAll();
    sneaky.close();
    CHECK(text.contains("\"talk.wav\"") && sneaky.open(QIODevice::WriteOnly) && sneaky.write(QByteArray(text).replace("\"talk.wav\"", "\"../agent_sound_out/talk.wav\"")) > 0);
    sneaky.close();

    AgentCalls call(w, {in});
    for (const char *bad : {"outside.json", "sneaky.json"}) {
        call("recordings", {{"action", "open"}, {"path", in + '/' + bad}, {"discard_changes", true}});
        CHECK(call.refused && call.said.contains("outside the folders"));
    }
    call("recordings", {{"action", "open"}, {"path", in + "/fine.json"}, {"discard_changes", true}});
    CHECK(!call.refused && call("recordings", {})["recordings"].toArray().size() == 1);
    // The user opens others: nothing of them is told, changed or written into an allowed folder.
    SoundProject private1;
    CHECK(private1.openFolder(out, &error) && w.soundWindow);
    w.soundWindow->take(private1, QString());
    for (const char *action : {"list", "get", "add_marks", "classes", "export", "save"}) {
        call("recordings", {{"action", action}, {"output_folder", in + "/pieces"}, {"path", in + "/taken.json"}, {"classes", QJsonArray{"secret"}},
                            {"marks", QJsonArray{QJsonObject{{"from", 0.1}, {"to", 0.5}, {"class", "x"}}}}});
        CHECK(call.refused && call.said.contains("agents may not use"));
    }
    CHECK(std::as_const(*w.soundWindow).project().file(0).marks.isEmpty() && !QFileInfo::exists(in + "/pieces") && !QFileInfo::exists(in + "/taken.json"));
    w.soundWindow->close();

    // Its images are in an allowed folder, but its file, with the versions beside it, is not.
    makeFolder(in + "/images", 2);
    CHECK(openFolder(w, in + "/images") && w.saveProjectTo(out + "/mine.json") && w.currentProjectPath == out + "/mine.json");
    CHECK(w.saveVersion("first", QString(), &error));
    const auto kept = [&] { return ProjectVersions::list(out + "/mine.json"); };
    CHECK(kept().size() == 1);
    for (const char *action : {"list", "save", "compare", "go_back", "delete"}) {
        call("versions", {{"action", action}, {"name", "by an agent"}, {"version", kept().value(0).id}});
        CHECK(call.refused && call.said.contains("outside the folders") && kept().size() == 1);
    }
    call("save_project", {{"path", in + "/mine.json"}});
    CHECK(!call.refused);
    call("versions", {{"action", "save"}, {"name", "by an agent"}});
    CHECK(!call.refused && ProjectVersions::list(in + "/mine.json").size() == 1);
}

// Files that are there are replaced only when the agent says so.
static void testAgentReplaces(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- agents: files that are there already\n");
    const QString in = QFileInfo(tmp).canonicalFilePath() + "/agent_files";
    makeFolder(in, 2);
    const auto contentOf = [](const QString &path) { QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); };
    CHECK(openFolder(w, in) && w.saveProjectTo(in + "/project.json"));
    const QByteArray labels = contentOf(in + "/project.json");
    {
        QFile file(in + "/talk.wav");
        CHECK(!labels.isEmpty() && file.open(QIODevice::WriteOnly) && file.write(tones(2.0).wav()) > 0);
    }
    AgentCalls call(w, {in});
    call("recordings", {{"action", "open"}, {"path", in}, {"discard_changes", true}});
    CHECK(!call.refused);
    call("recordings", {{"action", "save"}, {"path", in + "/project.json"}});
    CHECK(call.refused && call.said.contains("overwrite") && contentOf(in + "/project.json") == labels);
    call("recordings", {{"action", "save"}, {"path", in + "/sounds.json"}});
    CHECK(!call.refused && contentOf(in + "/sounds.json").contains("picannotate_sound"));
    call("recordings", {{"action", "save"}});                                    // its own file
    CHECK(!call.refused);
    call("recordings", {{"action", "add_marks"}, {"marks", QJsonArray{QJsonObject{{"from", 0.1}, {"to", 0.5}, {"class", "horn"}}}}});
    CHECK(!call.refused);
    const QStringList before = QDir(in).entryList(QDir::Files);
    call("recordings", {{"action", "export"}, {"output_folder", in}});
    CHECK(call.refused && call.said.contains("overwrite") && QDir(in).entryList(QDir::Files) == before);
    call("recordings", {{"action", "export"}, {"output_folder", in + "/pieces"}});
    CHECK(!call.refused && QFile::exists(in + "/pieces/sound.jsonl"));
    call("recordings", {{"action", "export"}, {"output_folder", in + "/pieces"}, {"overwrite", true}});
    CHECK(!call.refused);
    call("recordings", {{"action", "save"}});
    w.soundWindow->close();

    Screen screen;
    screen.id = "usable";
    screen.name = "Usable";
    ScreenPart choice;
    choice.kind = ScreenPart::Kind::Choice;
    choice.name = "usable";
    choice.title = "Usable?";
    choice.cells = QRect(0, 0, 4, 3);
    choice.options = QStringList{"yes", "no"};
    screen.parts = {choice};
    w.project.screens().setScreen(screen);
    call("labelling_screens", {{"action", "answer"}, {"screen", "usable"}, {"frame", 1}, {"answers", QJsonObject{{"usable", "yes"}}}});
    CHECK(!call.refused);
    call("labelling_screens", {{"action", "export"}, {"screen", "usable"}, {"file", in + "/project.json"}});
    CHECK(call.refused && call.said.contains("overwrite") && contentOf(in + "/project.json") == labels);
    call("labelling_screens", {{"action", "export"}, {"screen", "usable"}, {"file", in + "/answers.jsonl"}});
    CHECK(!call.refused && contentOf(in + "/answers.jsonl").contains("yes"));
    call("labelling_screens", {{"action", "export"}, {"screen", "usable"}, {"file", in + "/answers.jsonl"}});
    CHECK(call.refused);
    call("labelling_screens", {{"action", "export"}, {"screen", "usable"}, {"file", in + "/answers.jsonl"}, {"overwrite", true}});
    CHECK(!call.refused);
}

static void testAgentImages(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- agents: which picture a number stands for, and copies of objects of several parts\n");
    const QString in = QFileInfo(tmp).canonicalFilePath() + "/agent_copies";
    makeFolder(in, 3);
    CHECK(openFolder(w, in));
    // SAM keeps the picture that it has looked at; it must not take it for another one.
    const QString first = McpTools::keyOfImage(w.project, 1);
    CHECK(first == McpTools::keyOfImage(w.project, 1) && first != McpTools::keyOfImage(w.project, 0));
    CHECK(QFile::copy(in + "/img2.png", in + "/img0a.png") && openFolder(w, in) && w.project.frameCount() == 4 && w.project.frameLabel(1) != "img1.png");
    CHECK(McpTools::keyOfImage(w.project, 1) != first);
    const QString before = McpTools::keyOfImage(w.project, 1);
    QFile file(w.project.framePath(1));
    CHECK(file.open(QIODevice::ReadWrite) && file.setFileTime(QDateTime::currentDateTime().addSecs(-1000), QFileDevice::FileModificationTime));
    file.close();
    CHECK(McpTools::keyOfImage(w.project, 1) != before);

    const int car = newClasses(w, {"car"});
    const auto twoParts = [&](int frame) {
        for (int x : {10, 200}) {
            AnnoShape part = AnnoShape::makeRect(QRectF(x, 10 + 100 * frame, 50, 40), car);
            part.setAttribute(QLatin1String(ShapeAttribute::kObjectGroup), "1");
            w.annotations->addShape(frame, part);
        }
    };
    twoParts(0);
    twoParts(1);
    AgentCalls call(w, {in});
    call("copy_shapes", {{"from_frame", 1}, {"to_frames", QJsonArray{2, 3}}});
    CHECK(!call.refused && shapesOn(w, 1) == 4 && shapesOn(w, 2) == 2);
    QHash<QString, int> objects;
    for (const AnnoShape &one : w.project.resolvedShapes(1))
        ++objects[one.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString()];
    CHECK(objects.size() == 2 && objects.value("1") == 2 && !objects.contains(QString()));      // two objects of two parts, not one of four
}

static void testAgents(PicAnnotate &w, const QString &tmp)
{
    testAgentImages(w, tmp);
    testAgentReplaces(w, tmp);
    testAgentOtherSources(w, tmp);
    testAgentShares(tmp);
    testAgentSources(w, tmp);
    testAgentKeepsWork(w, tmp);
}
