// Services on the internet: what is sent there, when, and with which key. A server on this
// computer plays the service.

struct Asked
{
    QByteArray head;
    QJsonObject body;
};

// `reply` gives the status and the body for each request.
static QTcpServer *playedService(QObject *parent, QList<Asked> *asked, const std::function<QPair<QByteArray, QByteArray>(const Asked &)> &reply)
{
    auto *server = new QTcpServer(parent);
    server->listen(QHostAddress::LocalHost);
    QObject::connect(server, &QTcpServer::newConnection, server, [server, asked, reply] {
        while (QTcpSocket *socket = server->nextPendingConnection()) {
            auto got = std::make_shared<QByteArray>();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, got, asked, reply] {
                *got += socket->readAll();
                const qsizetype end = got->indexOf("\r\n\r\n");
                const QByteArray lower = got->left(std::max<qsizetype>(0, end)).toLower();
                const qsizetype at = lower.indexOf("content-length:");
                const int length = at < 0 ? 0 : lower.mid(at + 15).split('\r').first().trimmed().toInt();
                if (end < 0 || got->size() < end + 4 + length)
                    return;
                Asked one{got->left(end), QJsonDocument::fromJson(got->mid(end + 4, length)).object()};
                got->remove(0, end + 4 + length);
                asked->append(one);
                const auto [status, body] = reply(one);
                socket->write("HTTP/1.1 " + status + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            });
        }
    });
    return server;
}

static QByteArray saying(const QString &text, double cost = -1)
{
    QJsonObject usage{{"prompt_tokens", 1100}, {"completion_tokens", 40}};
    if (cost >= 0)
        usage["cost"] = cost;
    return QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"message", QJsonObject{{"content", text}}}, {"finish_reason", "stop"}}}}, {"usage", usage}}).toJson();
}

static void testKeyStore()
{
    std::printf("-- keys in the system's password store\n");
    const QString name = "test-" + QString::number(QCoreApplication::applicationPid());
    CHECK(KeyStore::read(name).isEmpty());
    QString error;
    const KeyStore::Kept kept = KeyStore::write(name, QString::fromUtf8("sk-test-ключ-123"), &error);
    std::printf("     %s: %s%s\n", qPrintable(KeyStore::storeName()), kept == KeyStore::Kept::InStore ? "kept there" : "not there: ", qPrintable(error));
    // Windows and the Mac always have one; on Linux it needs a desktop, or CI starts one.
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    CHECK(kept == KeyStore::Kept::InStore);
#else
    CHECK(kept == KeyStore::Kept::InStore || qEnvironmentVariableIsEmpty("PICANNOTATE_TEST_KEYRING"));
#endif
    CHECK(KeyStore::read(name) == QString::fromUtf8("sk-test-ключ-123"));
    CHECK(KeyStore::write(name, "other") == kept && KeyStore::read(name) == "other");
    KeyStore::write(name, QString());
    CHECK(KeyStore::read(name).isEmpty());

    // One that is locked now may be open later, but is not asked again by each image of a run.
    int asked = 0;
    bool locked = true;
    KeyStore::s_instead = [&](const QString &) {
        ++asked;
        return locked ? QString() : QStringLiteral("sk-kept");
    };
    CHECK(KeyStore::read(name + "-locked").isEmpty() && KeyStore::read(name + "-locked").isEmpty() && asked == 1);
    locked = false;
    const int usual = std::exchange(KeyStore::s_noneMs, 0);
    CHECK(KeyStore::read(name + "-locked") == "sk-kept" && KeyStore::read(name + "-locked") == "sk-kept" && asked == 2);
    KeyStore::s_noneMs = usual;
    KeyStore::s_instead = nullptr;
}

static void testServices()
{
    std::printf("-- services on the internet\n");
    QObject parent;
    QList<Asked> asked;
    int refusals = 0, busy = 0;
    QTcpServer *server = playedService(&parent, &asked, [&](const Asked &one) -> QPair<QByteArray, QByteArray> {
        if (one.head.startsWith("GET"))
            return {"200 OK", R"({"data": [{"id": "models/seer-2", "architecture": {"input_modalities": ["text", "image"]}, "pricing": {"prompt": "0.000001", "completion": "0.000004"}},
                {"id": "blind-1", "architecture": {"input_modalities": ["text"]}}, {"id": "curious", "modalities": {"input": ["image"]}, "mayTrainOnYourPrompts": true}]})"};
        if (!one.head.contains("Bearer sk-right"))
            return {"401 Unauthorized", R"({"error": {"message": "Incorrect API key provided"}})"};
        if (one.body.contains("reasoning_effort")) {
            ++refusals;
            return {"400 Bad Request", R"({"error": {"message": "Unrecognized request argument supplied: reasoning_effort"}})"};
        }
        if (one.body["model"].toString() == "plain" && one.body.contains("response_format")) {
            ++refusals;
            return {"400 Bad Request", R"({"error": {"message": "response_format json_schema is not supported"}})"};
        }
        if (busy > 0) {
            --busy;
            return {"429 Too Many Requests", R"({"error": {"message": "slow down"}})"};
        }
        return {"200 OK", saying("{\"a\": 1}", 0.002)};
    });
    ChatServer::s_waitMs = 20;
    ChatServer::s_pretendInternet = QStringLiteral("127.0.0.1:%1").arg(server->serverPort());
    const QString address = QStringLiteral("http://127.0.0.1:%1/v1").arg(server->serverPort());

    // The known ones are off, have a page for their keys, and cannot be given another address.
    int away = 0;
    for (const AiService &one : AiServices::all()) {
        CHECK(!one.name.isEmpty() && QUrl(one.url).isValid());
        if (one.isLocal())
            continue;
        ++away;
        CHECK(!one.enabled && !one.canBeAsked() && one.keyPage.startsWith("https://") && one.terms.startsWith("https://") && one.url.startsWith("https://") && one.needsKey);
        CHECK(!AiServices::refusal(one).isEmpty());
    }
    CHECK(away == 6);
    AiService openai = AiServices::byId("openai");
    openai.url = "https://elsewhere.example/v1";
    AiServices::save(openai);
    CHECK(AiServices::byId("openai").url == "https://api.openai.com/v1");

    AiService own = AiServices::add("Played", address);
    CHECK(own.isOwn && own.id == "own-1" && own.needsKey && !own.isLocal() && !own.canBeAsked());
    ChatServer chat;
    ChatServer::Settings settings;
    settings.setService(own);
    settings.model = "seer-2";
    ChatServer::Request request;
    request.images = {QImage(64, 48, QImage::Format_RGB32)};
    request.prompt = "What is it?";
    request.schema = QJsonObject{{"type", "object"}, {"properties", QJsonObject{{"a", QJsonObject{{"type", "integer"}, {"minimum", 0}}}, {"b", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}}, {"maxItems", 3}}}}}, {"required", QJsonArray{"a"}}};
    const auto ask = [&](const ChatServer::Settings &with) {
        ChatServer::Answer got;
        bool there = false;
        chat.ask(with, request, [&](const ChatServer::Answer &a) { got = a; there = true; });
        CHECK(QTest::qWaitFor([&there] { return there; }, 10000));
        return got;
    };
    // Off; on without a key; with a wrong key; locked; for agents.
    CHECK(ask(settings).error.contains("switched off") && asked.isEmpty());
    own.enabled = true;
    AiServices::save(own);
    CHECK(ask(settings).error.contains("no key") && asked.isEmpty());
    KeyStore::write(own.id, "sk-wrong");
    CHECK(ask(settings).error.contains("did not accept the key") && asked.size() == 1);
    KeyStore::write(own.id, "sk-right");
    AiServices::setLocked(true);
    CHECK(ask(settings).error.contains("locked") && asked.size() == 1);
    AiServices::setLocked(false);
    AiServices::setAgentAtWork(true);
    CHECK(ask(settings).error.contains("agents") && asked.size() == 1);
    own.forAgents = true;
    AiServices::save(own);
    CHECK(ask(settings).ok());
    AiServices::setAgentAtWork(false);
    // What it did not know is left out, and not tried again.
    CHECK(refusals == 1 && ask(settings).ok() && refusals == 1);
    const QJsonObject sent = asked.last().body;
    CHECK(!sent.contains("temperature") && !sent.contains("chat_template_kwargs") && sent["max_tokens"].toInt() > 1024);
    const QJsonObject schema = sent["response_format"]["json_schema"]["schema"].toObject();
    CHECK(schema["required"].toArray().size() == 2 && schema["additionalProperties"] == false && !schema["properties"]["a"].toObject().contains("minimum") && !schema["properties"]["b"].toObject().contains("maxItems"));
    // The wanted form is said in words as well where nobody promises to hold to a schema.
    const auto promptOf = [](const QJsonObject &body) { return body["messages"].toArray().last()["content"].toArray().last()["text"].toString(); };
    CHECK(promptOf(sent).contains("fits this schema"));
    for (const auto &[id, inWords] : {std::pair("anthropic", true), std::pair("openrouter", true), std::pair("openai", false), std::pair("gemini", false), std::pair("ollama", false)}) {
        ChatServer::Settings with;
        with.setService(AiServices::byId(id));
        with.model = "m";
        const QJsonObject body = QJsonDocument::fromJson(ChatServer::body(with, request)).object();
        CHECK(body.contains("response_format") && promptOf(body).contains("fits this schema") == inWords);
    }
    ChatServer::Settings plain = settings;
    plain.model = "plain";
    CHECK(ask(plain).ok() && asked.last().body["messages"].toArray().last()["content"].toArray().last()["text"].toString().contains("fits this schema"));
    // Several at once with a model that is new: each of them is asked again without it.
    ChatServer::Settings fresh = settings;
    fresh.model = "seer-3";
    int answers = 0, good = 0;
    refusals = 0;
    for (int i = 0; i < 4; ++i)
        chat.ask(fresh, request, [&](const ChatServer::Answer &a) { ++answers; good += a.ok(); });
    CHECK(QTest::qWaitFor([&answers] { return answers == 4; }, 10000) && good == 4 && refusals == 4);
    CHECK(ask(fresh).ok() && refusals == 4);
    // Busy: again after a while, but not for ever.
    busy = 2;
    qsizetype before = asked.size();
    ChatServer::Answer got = ask(settings);
    CHECK(got.ok() && asked.size() - before == 3 && got.tokensRead == 1100 && std::abs(got.cost - 0.002) < 1e-9);
    busy = 100;
    before = asked.size();
    CHECK(ask(settings).error.contains("limit") && asked.size() - before == 6);
    busy = 0;
    // Locked in the middle of a run: nothing more goes out.
    busy = 1;
    bool there = false;
    before = asked.size();
    chat.ask(settings, request, [&](const ChatServer::Answer &a) { got = a; there = true; });
    CHECK(QTest::qWaitFor([&] { return asked.size() > before; }, 5000));
    AiServices::setLocked(true);
    CHECK(QTest::qWaitFor([&there] { return there; }, 5000) && got.error.contains("locked") && asked.size() - before == 1);
    AiServices::setLocked(false);
    busy = 0;
    testSpending(chat, settings, request, [&asked] { return asked.size(); });
    // Cancelled: nothing is told.
    there = false;
    ChatCall *call = chat.ask(settings, request, [&](const ChatServer::Answer &) { there = true; });
    CHECK(call);
    call->cancel();
    QTest::qWait(150);
    CHECK(!there);

    // Its models: only those that see, with prices.
    QVector<ChatServer::Model> models;
    chat.describeModels(settings, [&](const QVector<ChatServer::Model> &all, const QString &) { models = all; });
    CHECK(QTest::qWaitFor([&models] { return !models.isEmpty(); }, 5000) && models.size() == 2 && models[0].id == "curious" && models[0].note.contains("learn") && models[1].id == "seer-2");
    if (models.size() == 2) {
        const double price = ChatServer::priceOf(models[1], 1000, 1280);
        std::printf("     1000 images at a dollar a million tokens: %.2f dollars\n", price);
        CHECK(price > 2.0 && price < 6.0 && ChatServer::priceOf(models[0], 1000, 1280) < 0);
    }
    // The key is in no settings file, and goes with the service.
    for (const QString &key : QSettings().allKeys())
        CHECK(!QSettings().value(key).toString().contains("sk-"));
    AiServices::remove(own.id);
    CHECK(!AiServices::byId(own.id).isValid() && KeyStore::read(own.id).isEmpty());
    // On the internet only with https.
    ChatServer::s_pretendInternet.clear();
    AiService open = AiServices::add("Open", "http://example.com/v1");
    open.enabled = true;
    AiServices::save(open);
    CHECK(AiServices::refusal(open).contains("https"));
    AiServices::remove(open.id);
    // Settings of earlier versions had only an address.
    ChatServer::Settings old;
    old.url = "http://localhost:11434/v1/";
    CHECK(old.target().id == "ollama");
    old.url = "http://workstation:9000/v1";
    CHECK(old.target().isLocal() && old.target().url == old.url && ChatServer::mayAsk(old));
}

static void testFindRun()
{
    std::printf("-- boxes and classes by a model\n");
    using namespace VlmFinder;
    CHECK(formOf("gemini-3.5-flash") == Form::Google && formOf("gemma4:12b") == Form::Google && formOf("qwen3-vl:8b") == Form::Qwen && formOf("qwen/qwen-3.8-plus") == Form::Qwen && formOf("gpt-6") == Form::Asked);
    CHECK(warningFor("gemini-3.5-flash").isEmpty() && !warningFor("gpt-6").isEmpty());
    const QStringList classes{"car", "traffic light"};
    const QSize size(2000, 1000);
    QString problem;
    QVector<Prediction> found = readBoxes(R"({"objects": [{"box_2d": [100, 200, 300, 400], "label": "car"}, {"box_2d": [100, 201, 300, 400], "label": "Car"}, {"box_2d": [500, 0, 600, 50], "label": "traffic lights"},
        {"box_2d": [300, 200, 100, 400], "label": "car"}, {"box_2d": [0, 0, 1500, 10], "label": "car"}, {"box_2d": [0, 0, 10, 10], "label": "dog"}]})", size, classes, "m", &problem);
    CHECK(found.size() == 2 && found[0].box == QRectF(400, 100, 400, 200) && found[1].modelClassName == "traffic light" && problem.contains("2 box") && problem.contains("1 object"));
    found = readBoxes("```json\n[{\"bbox_2d\": [100, 200, 300, 400], \"label\": \"a car\"}]\n```", size, classes, "m", &problem);
    CHECK(found.size() == 1 && found[0].box == QRectF(200, 200, 400, 200) && problem.isEmpty());
    CHECK(readBoxes("There are two cars.", size, classes, "m", &problem).isEmpty() && !problem.isEmpty());
    bool unread = true;
    CHECK(readBoxes("{\"objects\": []}", size, classes, "m", &problem, &unread).isEmpty() && problem.isEmpty() && !unread);
    CHECK(readBoxes("[]", size, classes, "m", &problem, &unread).isEmpty() && problem.isEmpty() && !unread);
    // Cut off for want of room, or with a mistake in the middle: the objects that are whole count.
    for (const char *broken : {R"({"objects": [{"box_2d": [100, 200, 300, 400], "label": "car"}, {"box_2d": [500, 0, 600, 50], "label": "traffic light"}, {"box_2d": [700, 1)",
                               R"({"objects": [{"box_2d": [100, 200, 300, 400], "label": "car"}, {"box_2d": [1, 2, "label": "car"}, {"box_2d": [500, 0, 600, 50], "label": "traffic light"}]})",
                               R"([{"box_2d": [100, 200, 300, 400], "label": "car"}, {"box_2d": [500, 0, 600, 50], "label": "traffic light"}, {"box_2d": [70)"}) {
        found = readBoxes(broken, size, classes, "m", &problem, &unread);
        CHECK(found.size() == 2 && found[0].box == QRectF(400, 100, 400, 200) && found[1].modelClassName == "traffic light" && !problem.isEmpty() && !unread);
    }
    found = readBoxes(R"([{"bbox_2d": [100, 200, 300, 400], "label": "car"}, {"bbox_2d": [1)", size, classes, "m", &problem, &unread);
    CHECK(found.size() == 1 && !problem.isEmpty() && !unread);
    for (const char *nothing : {R"({"objects": [{"box_2d": [1, 2)", "A car [on the left].", R"({"error": "no"})", ""})
        CHECK(readBoxes(nothing, size, classes, "m", &problem, &unread).isEmpty() && !problem.isEmpty() && unread);
    CHECK(boxesRequest(QImage(10, 10, QImage::Format_RGB32), classes, "at night", Form::Google).prompt.contains("ymin") && boxesRequest(QImage(10, 10, QImage::Format_RGB32), classes, "", Form::Qwen).prompt.contains("x1"));
    CHECK(readClasses(R"({"classes": ["Traffic Light"]})", classes, true, &problem) == QStringList{"traffic light"} && readClasses(R"({"classes": ["car", "traffic light"]})", classes, true, &problem).isEmpty() && !problem.isEmpty());
    CHECK(readClasses(R"({"classes": []})", classes, true, &problem, &unread).isEmpty() && !unread && readClasses("A car.", classes, true, &problem, &unread).isEmpty() && unread);

    QTemporaryDir folder;
    for (int i = 0; i < 6; ++i)
        QImage(200, 100, QImage::Format_RGB32).save(folder.filePath(QStringLiteral("i%1.png").arg(i)));
    Project project;
    QString error;
    CHECK(project.openFolder(folder.path(), &error));
    PredictionStore store;
    QObject parent;
    QList<Asked> asked;
    bool broken = false;
    QByteArray instead;
    QTcpServer *server = playedService(&parent, &asked, [&](const Asked &one) -> QPair<QByteArray, QByteArray> {
        if (broken)
            return {"500 No", R"({"error": {"message": "out of memory"}})"};
        if (!instead.isEmpty())
            return {"200 OK", instead};
        const QString prompt = one.body["messages"].toArray().last()["content"].toArray().last()["text"].toString();
        return {"200 OK", saying(prompt.contains("whole image") ? R"({"classes": ["night"]})" : R"({"objects": [{"bbox_2d": [100, 100, 500, 500], "label": "car"}]})")};
    });
    VlmFindRun run(&project, &store);
    VlmFindRun::Setup setup;
    setup.server.url = QStringLiteral("http://127.0.0.1:%1/v1").arg(server->serverPort());
    setup.server.model = "qwen3-vl:8b";
    setup.classes = classes;
    QSignalSpy done(&run, &VlmFindRun::finished);
    CHECK(run.start({0, 1, 2, 3, 4, 5}, setup, &error) && !run.start({0}, setup, &error));
    CHECK(done.wait(10000) && run.summary().images == 6 && run.summary().found == 6 && run.summary().error.isEmpty() && store.allPredictions(5).size() == 1 && store.allPredictions(5)[0].box == QRectF(20, 10, 80, 40));
    // An answer that cannot be read says nothing about the image: what waits there stays.
    instead = saying("One car [on the left].");
    CHECK(run.start({0, 1}, setup, &error) && done.wait(10000) && run.summary().failed == 2 && run.summary().problems.size() == 2 && store.allPredictions(0).size() == 1);
    // One that was cut off gives what it had until then.
    instead = saying(R"({"objects": [{"bbox_2d": [0, 0, 500, 500], "label": "car"}, {"bbox_2d": [500, 500, 1000, 1000], "label": "car"}, {"bbox_2d": [5)").replace("\"stop\"", "\"length\"");
    CHECK(run.start({0}, setup, &error) && done.wait(10000) && run.summary().failed == 0 && run.summary().problems.value(0).contains("room") && store.allPredictions(0).size() == 2);
    instead.clear();
    CHECK(run.start({0}, setup, &error) && done.wait(10000) && store.allPredictions(0).size() == 1);
    setup.boxes = false;
    setup.classes = QStringList{"day", "night"};
    instead = saying("At night.");
    CHECK(run.start({0, 1}, setup, &error) && done.wait(10000) && run.imageClasses().isEmpty() && run.summary().failed == 2);
    // Many in a row: the rest is not asked, and not paid for.
    setup.server.atOnce = 1;
    asked.clear();
    CHECK(run.start({0, 1, 2, 3, 4, 5}, setup, &error) && done.wait(10000) && run.summary().images == 5 && run.summary().error.contains("could not be read") && asked.size() == 5);
    setup.server.atOnce = 2;
    instead.clear();
    CHECK(run.start({0, 1}, setup, &error) && done.wait(10000) && run.imageClasses().value(1) == QStringList{"night"} && store.allPredictions(0).size() == 1);
    broken = true;
    CHECK(run.start({0, 1, 2, 3, 4, 5}, setup, &error) && done.wait(20000) && run.summary().error.contains("out of memory") && run.summary().images < 6);
    broken = false;
    CHECK(run.start({0, 1, 2, 3, 4, 5}, setup, &error));
    run.stop();
    CHECK(!run.isRunning() && run.summary().stopped);
    QTest::qWait(100);
    CHECK(run.imageClasses().isEmpty());
    setup.classes.clear();
    CHECK(!run.start({0}, setup, &error) && !error.isEmpty());
}

// The project is locked while a service is being asked about its images.
static void testCheckRun()
{
    std::printf("-- a check by a service that must not be asked any more\n");
    QTemporaryDir folder;
    for (int i = 0; i < 9; ++i)
        QImage(60, 40, QImage::Format_RGB32).save(folder.filePath(QStringLiteral("i%1.png").arg(i)));
    Project project;
    QString error;
    CHECK(project.openFolder(folder.path(), &error));
    QObject parent;
    QList<Asked> asked;
    bool locks = true;
    // An answer that cannot be read is asked for again, and that is refused by then.
    QTcpServer *server = playedService(&parent, &asked, [&](const Asked &) -> QPair<QByteArray, QByteArray> {
        if (locks)
            AiServices::setLocked(true);
        return {"200 OK", saying("I see nothing.")};
    });
    ChatServer::s_pretendInternet = QStringLiteral("127.0.0.1:%1").arg(server->serverPort());
    AiService own = AiServices::add("Checker", QStringLiteral("http://127.0.0.1:%1/v1").arg(server->serverPort()));
    own.enabled = true;
    AiServices::save(own);
    KeyStore::write(own.id, "sk-right");
    VlmCheckRun run(&project);
    VlmCheckRun::Setup setup;
    setup.first.setService(own);
    setup.first.model = "seer-2";
    setup.options.labels = false;
    setup.options.images = true;
    QSignalSpy done(&run, &VlmCheckRun::finished);
    CHECK(run.start({0, 1, 2, 3, 4, 5, 6, 7, 8}, setup, &error));
    CHECK((!done.isEmpty() || done.wait(10000)) && !run.isRunning() && run.summary().error.contains("locked") && run.summary().failed == 5);
    CHECK(asked.size() <= setup.first.atOnce);
    AiServices::setLocked(false);
    // One that never answers in the form asked for is not asked about everything.
    locks = false;
    asked.clear();
    done.clear();
    CHECK(run.start({0, 1, 2, 3, 4, 5, 6, 7, 8}, setup, &error));
    CHECK((!done.isEmpty() || done.wait(10000)) && run.summary().error.contains("could not be read") && run.summary().failed == 5 && asked.size() <= 12);
    AiServices::remove(own.id);
    ChatServer::s_pretendInternet.clear();
}

// A model server on a thread of its own, as ServerDetector waits for it. It fetches the
// image as real ones do, and finds one box, one outline and one turned box.
class ModelServerThread : public QThread
{
public:
    quint16 port = 0;
    QSize seen;
    QByteArray config;
    bool strangerRefused = false;
    QSemaphore ready;
    std::atomic_bool ended{false};

    static QByteArray talk(const QUrl &url)
    {
        QTcpSocket socket;
        socket.connectToHost(url.host(), quint16(url.port()));
        if (!socket.waitForConnected(3000))
            return {};
        socket.write("GET " + url.path().toUtf8() + " HTTP/1.1\r\nHost: x\r\n\r\n");
        QByteArray got;
        while (socket.waitForReadyRead(3000) || socket.bytesAvailable() > 0)
            got += socket.readAll();
        return got;
    }

    void run() override
    {
        QTcpServer server;
        server.listen(QHostAddress::LocalHost);
        port = server.serverPort();
        ready.release();
        while (!ended) {
            if (!server.waitForNewConnection(50))
                continue;
            std::unique_ptr<QTcpSocket> socket(server.nextPendingConnection());
            QByteArray got;
            qsizetype end = -1, length = 0;
            while ((end < 0 || got.size() < end + 4 + length) && socket->waitForReadyRead(3000)) {
                got += socket->readAll();
                if (end < 0 && (end = got.indexOf("\r\n\r\n")) >= 0)
                    length = got.toLower().mid(got.toLower().indexOf("content-length:") + 15).split('\r').first().trimmed().toInt();
            }
            QByteArray body = R"({"status": "UP", "model_class": "Seer"})";
            if (got.startsWith("POST /ml/predict")) {
                const QJsonObject asked = QJsonDocument::fromJson(got.mid(end + 4)).object();
                config = asked["label_config"].toString().toUtf8();
                const QUrl url(asked["tasks"].toArray()[0].toObject()["data"].toObject()["image"].toString());
                QUrl other = url;
                other.setPath("/other.jpg");
                strangerRefused = talk(other).startsWith("HTTP/1.0 404");
                const QByteArray image = talk(url);
                seen = QImage::fromData(image.mid(image.indexOf("\r\n\r\n") + 4)).size();
                body = R"({"results": [{"score": 0.5, "result": [
                    {"type": "rectanglelabels", "score": 0.9, "value": {"x": 10, "y": 20, "width": 30, "height": 40, "rotation": 0, "rectanglelabels": ["Car"]}},
                    {"type": "polygonlabels", "score": 0.8, "value": {"points": [[50, 50], [60, 50], [60, 70]], "polygonlabels": ["dog"]}},
                    {"type": "rectanglelabels", "score": 0.7, "value": {"x": 50, "y": 50, "width": 20, "height": 10, "rotation": 90, "rectanglelabels": ["car"]}},
                    {"type": "rectanglelabels", "score": 0.1, "value": {"x": 1, "y": 1, "width": 5, "height": 5, "rectanglelabels": ["car"]}},
                    {"type": "choices", "value": {"choices": ["night"]}}]}]})";
            }
            socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            while (socket->bytesToWrite() > 0 && socket->waitForBytesWritten(2000)) { }
            socket->disconnectFromHost();
        }
    }
};

static void testModelServer()
{
    std::printf("-- a model of one's own as a server\n");
    ModelServerThread server;
    server.start();
    server.ready.acquire();
    QTemporaryDir folder;
    ServerDetector::Address address;
    address.url = QStringLiteral("http://127.0.0.1:%1/ml/").arg(server.port);
    address.classNames = QStringList{"car", "dog"};
    QString error, model;
    const QString file = folder.filePath("server.json");
    CHECK(ServerDetector::write(file, address, &error) && ServerDetector::read(file).classNames == address.classNames);
    CHECK(ServerDetector::look(address.url, &model, &error) && model == "Seer");
    CHECK(!ServerDetector::look("http://127.0.0.1:9", &model, &error) && !error.isEmpty() && !ServerDetector::look("http://8.8.8.8:9090", &model, &error) && error.contains("network"));
    CHECK(ServerDetector::labelConfig({"", {"a \"b\" <c>"}, true}).contains("PolygonLabels") && ServerDetector::labelConfig({"", {"a \"b\" <c>"}, true}).contains("&quot;b&quot; &lt;c&gt;"));
    ModelSpec spec;
    spec.family = "server";
    spec.displayName = "seer";
    const std::unique_ptr<Detector> detector = Detector::forModel(spec);
    error.clear();
    CHECK(detector->load(spec, file, address.classNames, &error));
    DetectorOptions options;
    const QVector<Detection> found = detector->detect(cv::Mat(500, 1000, CV_8UC3, cv::Scalar(20, 90, 160)), options, &error);
    CHECK(error.isEmpty() && found.size() == 3 && server.seen == QSize(1000, 500) && server.strangerRefused && server.config.contains("<Label value=\"car\"/>"));
    if (found.size() == 3) {
        CHECK(found[0].className == "car" && found[0].classIndex == 0 && found[0].box == QRectF(100, 100, 300, 200));
        CHECK(found[1].className == "dog" && found[1].polygon.size() == 3 && found[1].polygon[1] == QPointF(600, 250));
        // Turned by 90 degrees about its first corner: it hangs down on the left.
        CHECK(found[2].isTurned() && QLineF(found[2].box.topLeft(), QPointF(450, 250)).length() < 0.01 && QLineF(found[2].box.bottomRight(), QPointF(500, 450)).length() < 0.01);
    }
    CHECK(detector->warning().contains("1 result"));
    server.ended = true;
    server.wait();
    CHECK(detector->detect(cv::Mat(50, 50, CV_8UC3), options, &error).isEmpty() && !error.isEmpty());

    // The example that goes with the program, when there is a Python with Pillow.
    const QString python = qEnvironmentVariable("PYTHON");
    QProcess check;
    check.start(python.isEmpty() ? QStringLiteral("python3") : python, {"-c", "import PIL"});
    if (!check.waitForFinished(20000) || check.exitCode() != 0) {
        std::printf("   the example is left out: no Python with Pillow\n");
        return;
    }
    QFile example(TestPaths::project() + "/resources/modelserver/model_server.py");
    CHECK(example.exists());
    QProcess run;
    run.start(python.isEmpty() ? QStringLiteral("python3") : python, {example.fileName(), "19090"});
    const QString there = "http://127.0.0.1:19090";
    bool up = false;
    for (int i = 0; i < 40 && !up; ++i) {
        QTest::qWait(150);
        up = ServerDetector::look(there, &model, &error);
    }
    CHECK(up && model == "MyModel");
    address.url = there;
    CHECK(ServerDetector::write(file, address, &error) && detector->load(spec, file, address.classNames, &error));
    cv::Mat scene(300, 400, CV_8UC3, cv::Scalar(30, 30, 30));
    cv::rectangle(scene, cv::Rect(100, 50, 80, 60), cv::Scalar(250, 250, 250), cv::FILLED);
    error.clear();
    const QVector<Detection> bright = detector->detect(scene, options, &error);
    std::printf("     the example found %d: %s\n", int(bright.size()), qPrintable(error));
    CHECK(bright.size() == 1 && std::abs(bright[0].box.x() - 100) < 3 && std::abs(bright[0].box.width() - 80) < 6 && bright[0].className == "car");
    run.kill();
    run.waitForFinished();
}

static void testImageMaker()
{
    std::printf("-- new training images\n");
    QTemporaryDir folder;
    QImage picture(300, 200, QImage::Format_RGB888);
    picture.fill(QColor(200, 40, 40));
    CHECK(QDir().mkpath(folder.filePath("src")) && picture.save(folder.filePath("src/a.png")) && picture.save(folder.filePath("src/b.png")));
    Project project;
    QString error;
    CHECK(project.openFolder(folder.filePath("src"), &error));
    const int car = project.labelSchema().addClass("car", Qt::red);
    FrameAnnotations labels;
    labels.addShape(AnnoShape::makePolygon({{100, 60}, {180, 60}, {180, 120}, {100, 120}}, car));
    project.setAnnotations(0, labels);
    // The area around: white, but for the object and a margin.
    const QImage area = ImageMaker::areaAround(labels, picture.size(), 8);
    CHECK(area.pixelColor(140, 90).red() == 0 && area.pixelColor(95, 90).red() == 0 && area.pixelColor(80, 90).red() == 255 && area.pixelColor(5, 5).red() == 255);
    CHECK(ImageMaker::sizeFor({1920, 1080}) == QSize(1024, 576) && ImageMaker::sizeFor({300, 200}) == QSize(320, 256));
    QObject parent;
    QList<Asked> asked;
    bool broken = false;
    QTcpServer *server = playedService(&parent, &asked, [&](const Asked &one) -> QPair<QByteArray, QByteArray> {
        if (broken)
            return {"503 No", R"({"error": "No current model is configured", "code": "model_not_loaded"})"};
        QImage painted(one.body["width"].toInt(), one.body["height"].toInt(), QImage::Format_RGB32);
        painted.fill(QColor(10, 10, 200));
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        painted.save(&buffer, "PNG");
        return {"200 OK", QJsonDocument(QJsonObject{{"images", QJsonArray{QString::fromLatin1(png.toBase64())}}, {"parameters", QJsonObject()}, {"info", ""}}).toJson()};
    });
    ImageMaker maker;
    QVector<ImageMaker::Made> made;
    QObject::connect(&maker, &ImageMaker::made, &parent, [&](const ImageMaker::Made &one) { made.append(one); });
    QSignalSpy done(&maker, &ImageMaker::finished);
    ImageMaker::Setup setup;
    setup.url = QStringLiteral("http://127.0.0.1:%1/").arg(server->serverPort());
    setup.prompts = QStringList{"a snowy road", "fog"};
    setup.negative = "car";
    setup.each = 2;
    CHECK(maker.start(project, {0, 1}, setup, &error) && !maker.start(project, {0}, setup, &error) && done.wait(20000) && done.last().at(0).toString().isEmpty());
    CHECK(made.size() == 4 && asked.size() == 4 && asked[0].head.contains("/sdapi/v1/img2img") && asked[0].body["mask"].toString().size() > 20 && asked[0].body["negative_prompt"] == "car" && asked[3].body["prompt"] == "fog");
    if (made.size() == 4) {
        const QImage &one = made[0].image;
        CHECK(one.size() == QSize(300, 200) && one.pixelColor(140, 90) == QColor(200, 40, 40) && one.pixelColor(101, 61) == QColor(200, 40, 40) && one.pixelColor(20, 20).blue() > 190 && one.pixelColor(20, 20).red() < 20);
        CHECK(made[0].labels.shapes().size() == 1 && made[0].labels.hasTag("ai-MADE") && made[0].seed != made[1].seed);
    }
    CHECK(ImageMaker::save(project, made, setup, folder.filePath("new"), &error) && !ImageMaker::save(project, made, setup, folder.filePath("new"), &error));
    Project kept;
    CHECK(kept.loadProject(folder.filePath("new/project.json")).ok && kept.frameCount() == 4 && kept.resolvedShapes(0).size() == 1 && std::as_const(kept).annotationsAt(0).hasTag("AI-made"));
    CHECK(QFile::exists(folder.filePath("new/HOW_THESE_WERE_MADE.txt")));
    // Only for training, whatever is asked for.
    ExportOptions options;
    options.valSplit = 0.5;
    const SplitPlan plan = planSplit(kept, {0, 1, 2, 3}, options);
    CHECK(plan.parts.count(DatasetPart::Train) == 4 && plan.record.frames.size() == 4 && !plan.notes.isEmpty());
    FrameAnnotations real = std::as_const(kept).annotationsAt(0);
    real.setTags({});
    kept.setAnnotations(0, real);
    kept.setAnnotations(1, real);
    const SplitPlan mixed = planSplit(kept, {0, 1, 2, 3}, options);
    CHECK(mixed.parts.count(DatasetPart::Val) == 1 && mixed.parts[2] == DatasetPart::Train && mixed.parts[3] == DatasetPart::Train);
    // From words, and what goes wrong.
    setup.surroundings = false;
    setup.each = 1;
    made.clear();
    CHECK(maker.start(project, {}, setup, &error) && done.wait(20000) && made.size() == 2 && made[0].labels.isEmpty() && made[0].image.size() == QSize(768, 512) && asked.last().head.contains("txt2img"));
    broken = true;
    CHECK(maker.start(project, {}, setup, &error) && done.wait(20000) && done.last().at(0).toString().contains("No current model"));
    setup.url = "https://api.example.com";
    CHECK(!maker.start(project, {}, setup, &error) && !error.isEmpty());
}
