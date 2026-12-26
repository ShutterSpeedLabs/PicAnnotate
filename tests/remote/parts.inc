// What the other computer has and lacks, and installing it: what is said about it, the way
// to the internet through this computer, the order of things, and the window.

static QJsonObject partsAnswer(const char *system, bool online, double cardGb, const QJsonObject &parts)
{
    return {{"system", system}, {"online", online}, {"card_gb", cardGb}, {"disk_free_gb", 200.0}, {"memory_gb", 64.0}, {"parts", parts}};
}

static QJsonObject freshUbuntu(bool online)
{
    return partsAnswer("linux", online, 31.8,
                       {{"driver", QJsonObject{{"state", "there"}, {"version", 610.17}, {"least", 580}, {"way", "ubuntu"}}},
                        {"cuda", QJsonObject{{"state", "missing"}, {"bytes", 2.0e9}}},
                        {"detectors", QJsonObject{{"state", "missing"}, {"bytes", 8e9}, {"python", false}}},
                        {"language", QJsonObject{{"state", "there"}, {"version", "2.9.1"}, {"card", "cuda"}, {"bytes", 8e9}, {"python", true}}},
                        {"ollama", QJsonObject{{"state", "missing"}, {"way", "terminal"}, {"bytes", 1.8e9}}},
                        {"model", QJsonObject{{"state", "waits"}, {"name", "qwen3.8:27b"}, {"bytes", 17.7e9}, {"models", QJsonArray()}}}});
}

static const RemoteParts::Part &partIn(const QVector<RemoteParts::Part> &parts, const char *id)
{
    static const RemoteParts::Part none;
    for (const RemoteParts::Part &one : parts) {
        if (one.id == QLatin1String(id))
            return one;
    }
    return none;
}

static void testPartWords()
{
    Part part("what is there, in words");
    using Way = RemoteParts::Part::Way;
    // The files that are fetched, and the model that fits.
    const QJsonObject programs = HelperParts::programs();
    for (const char *system : {"windows", "linux", "mac"}) {
        const QJsonObject python = programs["python"][QLatin1String(system)].toObject();
        CHECK(python["url"].toString().startsWith("https://github.com/") && python["sha256"].toString().size() == 64 && python["bytes"].toInteger() > 20000000);
        CHECK(RemoteWeb::isKnown(QUrl(python["url"].toString()).host()));
    }
    CHECK(programs["ollama"]["windows"]["sha256"].toString().size() == 64 && programs["ollama"]["mac"]["sha256"].toString().size() == 64 && !programs["ollama"].toObject().contains("linux"));
    CHECK(HelperParts::modelFor(31.8)["name"].toString() == "qwen3.8:27b" && HelperParts::modelFor(24)["name"].toString() == "qwen3.8:27b" && HelperParts::modelFor(16)["name"].toString() == "qwen3.5:9b"
          && HelperParts::modelFor(8)["name"].toString() == "qwen3.5:4b" && HelperParts::modelFor(0)["name"].toString() == "qwen3.5:2b");
    CHECK(HelperParts::memoryGb() > 1.0 && HelperParts::memoryGb() < 5000.0);

    // A fresh Ubuntu with a good card.
    QVector<RemoteParts::Part> parts = RemoteParts::from(freshUbuntu(true));
    CHECK(parts.size() == 6 && partIn(parts, "driver").there && partIn(parts, "driver").state.contains("610.17") && partIn(parts, "driver").way == Way::Not);
    CHECK(partIn(parts, "cuda").way == Way::Here && partIn(parts, "cuda").advised && partIn(parts, "detectors").way == Way::Here && !partIn(parts, "detectors").advised);
    CHECK(partIn(parts, "detectors").about.contains("no Python") && partIn(parts, "language").there && partIn(parts, "language").state.contains("graphics card"));
    CHECK(partIn(parts, "ollama").way == Way::Terminal && partIn(parts, "model").way == Way::Here && partIn(parts, "model").name.contains("qwen3.8:27b") && !partIn(parts, "model").advised);
    CHECK(RemoteParts::open(parts) == QStringList({"cuda", "detectors", "ollama", "model"}));
    // The same without internet: Ollama's model cannot come through here.
    parts = RemoteParts::from(freshUbuntu(false));
    CHECK(partIn(parts, "cuda").way == Way::Here && partIn(parts, "model").way == Way::Not && partIn(parts, "model").about.contains("no internet"));
    // An old driver: CUDA waits for it. A Windows computer is told where to get one.
    QJsonObject old = freshUbuntu(true), inside = old["parts"].toObject();
    inside["driver"] = QJsonObject{{"state", "old"}, {"version", 535.12}, {"least", 580}, {"way", "ubuntu"}};
    inside["cuda"] = QJsonObject{{"state", "waits"}, {"bytes", 2.0e9}};
    inside["language"] = QJsonObject{{"state", "slow"}, {"version", "2.9.1"}, {"card", ""}, {"bytes", 8e9}, {"python", true}};
    old["parts"] = inside;
    parts = RemoteParts::from(old);
    CHECK(partIn(parts, "driver").way == Way::Terminal && partIn(parts, "driver").state.contains("535.12") && partIn(parts, "driver").about.contains("restart") && partIn(parts, "cuda").way == Way::Not);
    CHECK(partIn(parts, "language").again && partIn(parts, "language").way == Way::Here && RemoteParts::open(parts).contains("language-again"));
    inside["driver"] = QJsonObject{{"state", "missing"}, {"version", 0.0}, {"least", 580}, {"way", "page"}};
    old["parts"] = inside;
    CHECK(partIn(RemoteParts::from(old), "driver").way == Way::Page && partIn(RemoteParts::from(old), "driver").about.contains("nvidia.com"));
    // A Mac has neither driver nor CUDA.
    parts = RemoteParts::from(partsAnswer("mac", true, 21, {{"detectors", QJsonObject{{"state", "missing"}, {"bytes", 2e9}, {"python", true}}}, {"ollama", QJsonObject{{"state", "stopped"}, {"way", "here"}, {"bytes", 2.4e8}}},
                                                             {"model", QJsonObject{{"state", "there"}, {"models", QJsonArray{"a:1", "b:1", "c:1", "d:1"}}}}}));
    CHECK(parts.size() == 3 && partIn(parts, "ollama").way == Way::Here && partIn(parts, "ollama").bytes == 0 && partIn(parts, "model").there && partIn(parts, "model").state.endsWith("..."));

    // The terminal: no quote may be in it that three systems would read differently.
    const QString all = RemoteParts::command({"ollama", "model", "driver"}, "qwen3.8:27b", 0);
    CHECK(all.startsWith("sh -c '") && all.endsWith("'") && all.count('\'') == 2 && !all.contains('"') && all.contains("https://ollama.com/install.sh") && all.contains("ollama pull qwen3.8:27b")
          && all.indexOf("ubuntu-drivers install") > all.indexOf("ollama pull")
          && all.indexOf("ollama list") > all.indexOf("install.sh") && all.indexOf("ollama list") < all.indexOf("ollama pull"));
    const QString through = RemoteParts::command({"ollama", "model"}, "qwen3.8:27b", 40123);
    CHECK(through.contains("HTTPS_PROXY=http://127.0.0.1:40123;") && !through.contains("ollama pull") && RemoteParts::command({}, "x", 0).isEmpty());
    // The other computer says the name; here it stands in a file that this computer runs.
    CHECK(HelperParts::isModelName("qwen3.8:27b") && HelperParts::isModelName("library/llava-1.6:7b-Q4"));
    for (const char *bad : {"", "x & calc", "x\"&calc", "x;y", "$(id)", "`id`", "x|y", "%PATH%", "x\n", "x\ny", "../x", "-x", "x'", "X Y"}) {
        CHECK(!HelperParts::isModelName(bad));
        CHECK(!RemoteParts::command({"ollama", "model"}, bad, 0).contains("ollama pull"));
    }
    RemoteComputer computer = RemoteComputers::byId("computer-1");
    computer.host = "ws";
    computer.user = "anna";
    const QString typed = RemoteComputers::byHand(computer, false, all);
    CHECK(typed.startsWith("ssh -t ") && typed.contains("anna@ws ") && typed.contains("ollama pull"));
#ifndef Q_OS_WIN
    // As a shell here takes it apart: one word for the shell there, which finds the same again.
    QProcess shell;
    shell.start("sh", {"-c", "for w in \"$@\"; do :; done; printf '%s' \"$w\"", "x"});
    shell.waitForFinished(5000);
    shell.start("sh", {"-c", "set -- " + typed.mid(typed.indexOf("anna@ws ") + 8) + "; printf '%s' \"$1\""});
    CHECK(shell.waitForFinished(5000) && QString::fromUtf8(shell.readAllStandardOutput()) == all);
#endif

    // It opens by itself only for what is new.
    parts = RemoteParts::from(freshUbuntu(true));
    CHECK(RemoteParts::isNews("computer-9", parts));
    RemoteParts::setShown("computer-9", parts);
    CHECK(!RemoteParts::isNews("computer-9", parts) && RemoteParts::isNews("computer-9", RemoteParts::from(old)) && RemoteParts::isNews("computer-8", parts));
}

// A program there gets to the internet through here. The "internet" is a server of this test.
static void testWeb()
{
    Part part("the internet through this computer");
    CHECK(RemoteWeb::isKnown("pypi.org") && RemoteWeb::isKnown("files.pythonhosted.org") && RemoteWeb::isKnown("download.pytorch.org") && RemoteWeb::isKnown("release-assets.githubusercontent.com") && RemoteWeb::isKnown("ollama.com"));
    CHECK(!RemoteWeb::isKnown("notpypi.org") && !RemoteWeb::isKnown("pypi.org.example.com") && !RemoteWeb::isKnown("192.168.1.1") && !RemoteWeb::isKnown("localhost") && !RemoteWeb::isKnown(""));
    QTcpServer internet;
    CHECK(internet.listen(QHostAddress::LocalHost));
    QByteArray large(30 << 20, Qt::Uninitialized);
    QRandomGenerator(5).fillRange(reinterpret_cast<quint32 *>(large.data()), large.size() / 4);
    QByteArray asked;
    QObject::connect(&internet, &QTcpServer::newConnection, &internet, [&] {
        QTcpSocket *socket = internet.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
            asked += socket->readAll();
            if (!asked.endsWith("please\n"))
                return;
            socket->write(large);
            socket->disconnectFromHost();
        });
    });
    RemoteWeb::s_instead = [&internet](const QString &) { return std::pair<QString, quint16>("127.0.0.1", internet.serverPort()); };
    CHECK(waitFor([] { theLink()->connectNow(); return theLink()->state() == RemoteLink::State::Ready; }, 30000));
    int port = 0;
    theLink()->ask({{"op", "parts.web"}}, {}, qApp, [&port](const RemoteAnswer &answer) { port = answer.data["port"].toInt(); });
    CHECK(waitFor([&port] { return port > 0; }, 10000));
    const auto through = [&](const QByteArray &line, const QByteArray &then, int ms) {
        QTcpSocket socket;
        QByteArray got;
        QObject::connect(&socket, &QTcpSocket::readyRead, &socket, [&] { got += socket.readAll(); });
        socket.connectToHost(QHostAddress::LocalHost, quint16(port));
        CHECK(waitFor([&] { return socket.state() == QAbstractSocket::ConnectedState; }, 5000));
        socket.write(line + "\r\nHost: x\r\n\r\n" + then);
        CHECK(waitFor([&] { return socket.state() == QAbstractSocket::UnconnectedState; }, ms));
        return got + socket.readAll();
    };
    // Not allowed as long as nothing is being installed.
    CHECK(through("CONNECT pypi.org:443 HTTP/1.1", "please\n", 10000).startsWith("HTTP/1.1 502") && asked.isEmpty());
    RemoteWeb::allow(theLink(), true);
    const qint64 before = RemoteWeb::s_sent;
    const QByteArray got = through("CONNECT pypi.org:443 HTTP/1.1", "please\n", 60000);
    const QByteArray yes = "HTTP/1.1 200 Connection established\r\n\r\n";
    CHECK(got.startsWith(yes) && got.mid(yes.size()) == large && asked == "please\n" && RemoteWeb::s_sent - before == large.size());
    // Nowhere else, and nothing that is not encrypted.
    asked.clear();
    CHECK(through("CONNECT example.com:443 HTTP/1.1", "please\n", 10000).startsWith("HTTP/1.1 502") && through("CONNECT pypi.org:80 HTTP/1.1", "please\n", 10000).startsWith("HTTP/1.1 502"));
    CHECK(through("GET http://pypi.org/ HTTP/1.1", "", 10000).startsWith("HTTP/1.1 405") && asked.isEmpty());
    // One that nobody reads does not fill the memory.
    {
        const qint64 start = RemoteWeb::s_sent;
        QTcpSocket lazy;
        lazy.setReadBufferSize(1000);
        lazy.connectToHost(QHostAddress::LocalHost, quint16(port));
        CHECK(waitFor([&] { return lazy.state() == QAbstractSocket::ConnectedState; }, 5000));
        lazy.write("CONNECT pypi.org:443 HTTP/1.1\r\n\r\nplease\n");
        QTest::qWait(1500);
        CHECK(RemoteWeb::s_sent - start > 0 && RemoteWeb::s_sent - start < (16 << 20));
        lazy.abort();
    }

    // The line breaks: the port stays, who asks there waits, and this side leads on when it is back.
    RemoteWeb::allow(theLink(), false);
    CHECK(!RemoteWeb::isAllowed(theLink()));
    RemoteWeb::s_lookMs = 100;
    RemoteWeb::allow(theLink(), true);
    CHECK(RemoteWeb::isAllowed(theLink()));
    theLink()->disconnectNow();
    QByteArray later;
    // Not once for all: one that asked before the other side saw the end is cut off with it.
    for (int i = 0; i < 5 && !later.startsWith(yes); ++i) {
        asked.clear();
        later = through("CONNECT pypi.org:443 HTTP/1.1", "please\n", 60000);
    }
    CHECK(later.startsWith(yes) && later.mid(yes.size()) == large);
    // Another window does not take the way of this one, and only says how it is.
    RemoteAnswer state;
    bool told = false;
    theLink()->ask({{"op", "parts.state"}}, {}, qApp, [&](const RemoteAnswer &answer) { state = answer; told = true; });
    CHECK(waitFor([&] { return told; }, 10000) && state.data["led"].toBool() && !state.data["mine"].toBool() && !state.data["running"].toBool() && !state.data["through"].toBool());
    RemoteWeb::allow(theLink(), false);

    // For an installation it is allowed whatever happens to the window, and until it is over.
    RemoteWeb::whileInstalling(theLink());
    RemoteComputer computer = RemoteComputers::byId("computer-1");
    { PartsDialog window(computer, freshUbuntu(false)); }
    CHECK(RemoteWeb::isAllowed(theLink()));
    const int usual = std::exchange(RemoteWeb::s_beginsMs, 200);
    CHECK(waitFor([] { return !RemoteWeb::isAllowed(theLink()); }, 10000));
    RemoteWeb::s_beginsMs = usual;
    // The window is opened again while one goes on that has lost its way.
    QJsonObject running = freshUbuntu(false);
    running["running"] = running["through"] = running["led"] = true;
    { PartsDialog window(computer, running); }
    CHECK(!RemoteWeb::isAllowed(theLink()));
    running["led"] = false;
    { PartsDialog window(computer, running); }
    CHECK(RemoteWeb::isAllowed(theLink()));
    RemoteWeb::whileInstalling(theLink(), false);
    CHECK(!RemoteWeb::isAllowed(theLink()));
    RemoteWeb::s_lookMs = 5000;
    RemoteWeb::s_instead = nullptr;
}

static QJsonObject installThere(const QJsonObject &wish, int ms)
{
    QJsonObject last;
    bool begun = false, over = false;
    QString error;
    QJsonObject request = wish;
    request.insert("op", "parts.install");
    theLink()->ask(request, {}, qApp, [&](const RemoteAnswer &answer) { begun = true; error = answer.error; });
    CHECK(waitFor([&] { return begun; }, 20000));
    if (!error.isEmpty())
        return {{"error", error}};
    QString said;
    CHECK(waitFor([&] {
        static bool asking = false;
        if (!asking && !over) {
            asking = true;
            theLink()->ask({{"op", "parts.state"}}, {}, qApp, [&](const RemoteAnswer &answer) {
                asking = false;
                if (!answer.ok || over)
                    return;
                last = answer.data;
                over = !last["running"].toBool();
                if (const QString now = last["text"].toString().section(':', 0, 0).left(100); !now.isEmpty() && now != said && !qEnvironmentVariableIsEmpty("GITHUB_ACTIONS")) {
                    said = now;
                    std::printf("     %s\n", qPrintable(now));
                }
            });
        }
        return over;
    }, ms));
    return last["results"].toObject();
}

static void testParts(const QString &root)
{
    Part part("what the other computer has and lacks");
    CHECK(waitFor([] { theLink()->connectNow(); return theLink()->state() == RemoteLink::State::Ready; }, 30000));
    // What there is here in truth.
    RemoteAnswer found;
    bool here = false;
    theLink()->ask({{"op", "parts.look"}}, {}, qApp, [&](const RemoteAnswer &answer) { found = answer; here = true; }, 90000);
    CHECK(waitFor([&] { return here; }, 95000) && found.ok);
    std::printf("     %s\n", QJsonDocument(found.data).toJson(QJsonDocument::Compact).left(1500).constData());
    const QVector<RemoteParts::Part> parts = RemoteParts::from(found.data);
    CHECK(!partIn(parts, "detectors").id.isEmpty() && !partIn(parts, "language").id.isEmpty() && !partIn(parts, "ollama").id.isEmpty() && !partIn(parts, "model").id.isEmpty() && found.data["disk_free_gb"].toDouble() > 0);
    CHECK(partIn(parts, "driver").id.isEmpty() == partIn(parts, "cuda").id.isEmpty());

    // One after the other, without a download. The environment is made in truth, but empty.
    const QJsonObject done = installThere({{"what", QJsonArray{"model", "ollama", "language", "cuda"}}, {"model", "qwen3.5:2b"}, {"dry", true}}, 180000);
    for (const char *id : {"cuda", "language", "ollama", "model"}) {
        CHECK(done[QLatin1String(id)]["ok"].toBool());
        if (!done[QLatin1String(id)]["ok"].toBool())
            std::printf("     %s: %s\n", id, qPrintable(done[QLatin1String(id)]["error"].toString().right(300)));
    }
    if (!g_home.isEmpty())
        CHECK(QFile::exists(g_home + "/user/training-env/made-by-helper.txt"));
    CHECK(installThere({{"what", QJsonArray{"rm -rf"}}}, 1000)["error"].toString().contains("nothing to install"));
    CHECK(installThere({{"what", QJsonArray{"model"}}, {"model", "x; y"}}, 1000)["error"].toString().contains("nothing to install"));
    Q_UNUSED(root);
}

static void testPartsWindow()
{
    Part part("the window with the list");
    RemoteComputer computer = RemoteComputers::byId("computer-1");
    computer.name = "Workstation";
    QStringList commands;
    PartsDialog::s_terminal = [&commands](const RemoteComputer &, const QString &command, QString *) { commands << command; return true; };
    PartsDialog dialog(computer, freshUbuntu(true));
    dialog.show();
    auto *list = dialog.findChild<QTreeWidget *>("partsList");
    auto *button = dialog.findChild<QPushButton *>("partsInstall");
    CHECK(list->topLevelItemCount() == 6 && dialog.ticked() == QStringList{"cuda"} && button->isEnabled() && dialog.findChild<QLabel *>("partsSum")->text().contains("2.0 GB"));
    CHECK(!(list->topLevelItem(0)->flags() & Qt::ItemIsUserCheckable));      // the driver is there
    if (const QString shots = TestPaths::shots(); !shots.isEmpty()) {
        QTest::qWait(200);
        dialog.grab().save(shots + "/parts.png");
    }
    // Ollama and its model go into one terminal; the rest is nothing here.
    list->topLevelItem(1)->setCheckState(0, Qt::Unchecked);
    CHECK(!button->isEnabled());
    list->topLevelItem(4)->setCheckState(0, Qt::Checked);
    list->topLevelItem(5)->setCheckState(0, Qt::Checked);
    CHECK(dialog.ticked() == QStringList({"ollama", "model"}) && button->isEnabled());
    button->click();
    CHECK(commands.size() == 1 && commands.first().contains("install.sh") && commands.first().contains("ollama pull qwen3.8:27b") && dialog.findChild<QLabel *>("partsState")->text().contains("terminal"));
    // Everything ticked is more than the disk holds: it says so.
    PartsDialog small(computer, [] { QJsonObject answer = freshUbuntu(true); answer["disk_free_gb"] = 10.0; return answer; }());
    small.show();
    auto *other = small.findChild<QTreeWidget *>("partsList");
    for (int i = 0; i < other->topLevelItemCount(); ++i) {
        if (other->topLevelItem(i)->flags() & Qt::ItemIsUserCheckable)
            other->topLevelItem(i)->setCheckState(0, Qt::Checked);
    }
    CHECK(small.findChild<QLabel *>("partsSum")->text().contains("too much"));
    PartsDialog::s_terminal = nullptr;
}

// On a computer that is there for it (GitHub's): a Python and Ollama in truth, once through
// the internet of the window's computer.
static void testPartsInTruth(const QString &)
{
    Part part("installing in truth");
    if (qEnvironmentVariableIsEmpty("GITHUB_ACTIONS")) {
        std::printf("     left out: it would install Ollama on this computer\n");
        return;
    }
    RemoteWeb::allow(theLink(), true);
    const qint64 before = RemoteWeb::s_sent;
    const auto show = [](const QJsonObject &results) {
        for (auto it = results.begin(); it != results.end(); ++it) {
            CHECK(it.value().toObject()["ok"].toBool());
            if (!it.value().toObject()["ok"].toBool())
                std::printf("     %s: %s\n", qPrintable(it.key()), qPrintable(it.value().toObject()["error"].toString().right(500)));
        }
        CHECK(!results.isEmpty());
    };
    QJsonObject wish{{"what", QJsonArray{"detectors"}}, {"through", true}, {"dry", true}, {"fetch", true}};
    show(installThere(wish, 400000));
    std::printf("     %lld MB came through here\n", (RemoteWeb::s_sent - before) / 1000000);
    CHECK(RemoteWeb::s_sent - before > 20000000);
    RemoteWeb::allow(theLink(), false);

    const RemoteComputer there = RemoteComputers::byId("computer-1");
    if (there.system == "linux") {
        // What a person would do in the terminal. GitHub's computers ask for no password.
        RemoteSetup::Said said;
        away([&] { said = RemoteSetup::run(there, RemoteParts::command({"ollama", "model"}, "all-minilm:latest", 0), {}, 900000); });
        CHECK(said.ok());
        if (!said.ok())
            std::printf("     %s %s\n", said.out.right(600).constData(), said.error.right(600).constData());
    } else {
        show(installThere({{"what", QJsonArray{"ollama", "model"}}, {"model", "all-minilm:latest"}}, 1200000));
    }
    RemoteAnswer found;
    bool here = false;
    theLink()->ask({{"op", "parts.look"}}, {}, qApp, [&](const RemoteAnswer &answer) { found = answer; here = true; }, 90000);
    CHECK(waitFor([&] { return here; }, 95000));
    std::printf("     %s\n", QJsonDocument(found.data).toJson(QJsonDocument::Compact).left(1500).constData());
    const QVector<RemoteParts::Part> parts = RemoteParts::from(found.data);
    CHECK(partIn(parts, "ollama").there && partIn(parts, "model").there && partIn(parts, "model").state.contains("all-minilm") && found.data["online"].toBool());
}
