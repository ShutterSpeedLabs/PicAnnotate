// What agents may never do: lose the user's work, or reach what lies outside the folders that
// they may use.
#include "ui/screenwindow.h"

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

static void testAgents(PicAnnotate &w, const QString &tmp)
{
    testAgentShares(tmp);
    testAgentKeepsWork(w, tmp);
}
