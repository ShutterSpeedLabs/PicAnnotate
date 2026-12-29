// Drafts by a vision-language model, against a small server made up here, and the
// text reader on pictures of text. With PICANNOTATE_LLM_URL and PICANNOTATE_LLM_MODEL
// set, "drafts real" asks a real one.
#include "testpaths.h"

#include "ai/aiservices.h"
#include "ai/answerrun.h"
#include "ai/chatserver.h"
#include "ai/classproposer.h"
#include "ai/predictioncontroller.h"
#include "ai/suggestrun.h"
#include "ui/suggestdialog.h"
#include <QComboBox>
#include <QListWidget>
#include <QPushButton>
#include "ai/draftprompts.h"
#include "ai/draftwriter.h"
#include "ai/imagemaker.h"
#include "ai/keystore.h"
#include "ai/serverdetector.h"
#include "ai/modelmanager.h"
#include "ai/textquestions.h"
#include "ai/textreader.h"
#include "core/textproject.h"
#include "io/textexport.h"
#include "ui/textwindow.h"
#include "ai/vlmcheck.h"
#include "ai/vlmfinder.h"
#include "ai/predictionstore.h"
#include "core/annotationcontroller.h"
#include "core/project.h"
#include "trackers/cvimageconvert.h"

#include "io/datasetformat.h"
#include "io/splitplanner.h"

#include <opencv2/imgproc.hpp>

#include <QApplication>
#include <QBuffer>
#include <QAction>
#include <QPlainTextEdit>
#include <QProcess>
#include <QSemaphore>
#include <QThread>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QSettings>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QUndoStack>

#include <atomic>
#include <cstdio>
#include <functional>

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %d  %s\n", __LINE__, #c); } } while (0)

// Answers like Ollama does, with what `answer` says.
class FakeServer : public QTcpServer
{
public:
    struct Reply { int status = 200; QByteArray body; int afterMs = 5; };
    std::function<Reply(const QString &path, const QJsonObject &body)> answer;
    int requests = 0, open = 0, mostAtOnce = 0;

    FakeServer()
    {
        CHECK(listen(QHostAddress::LocalHost));
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = nextPendingConnection()) {
                auto *received = new QByteArray;
                connect(socket, &QObject::destroyed, this, [received] { delete received; });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, received] { read(socket, received); });
            }
        });
    }
    QString url() const { return QStringLiteral("http://127.0.0.1:%1/v1").arg(serverPort()); }

    static QByteArray chat(const QString &content, const QString &reason = "stop")
    {
        return QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{
            {"message", QJsonObject{{"role", "assistant"}, {"content", content}}}, {"finish_reason", reason}}}}}).toJson();
    }

private:
    void read(QTcpSocket *socket, QByteArray *received)
    {
        received->append(socket->readAll());
        const qsizetype head = received->indexOf("\r\n\r\n");
        if (head < 0)
            return;
        qsizetype length = 0;
        for (const QByteArray &line : received->left(head).split('\n')) {
            if (line.toLower().startsWith("content-length:"))
                length = line.mid(15).trimmed().toLongLong();
        }
        if (received->size() < head + 4 + length)
            return;
        const QString path = QString::fromLatin1(received->split(' ').value(1));
        const QJsonObject body = QJsonDocument::fromJson(received->mid(head + 4, length)).object();
        received->clear();
        ++requests;
        mostAtOnce = std::max(mostAtOnce, ++open);
        const Reply reply = answer(path, body);
        QTimer::singleShot(reply.afterMs, socket, [socket, reply] {
            socket->write("HTTP/1.1 " + QByteArray::number(reply.status) + " x\r\nContent-Type: application/json\r\nContent-Length: "
                          + QByteArray::number(reply.body.size()) + "\r\nConnection: close\r\n\r\n" + reply.body);
            socket->disconnectFromHost();
        });
        QTimer::singleShot(reply.afterMs, this, [this] { --open; });
    }
};

static QString promptOf(const QJsonObject &body)
{
    for (const QJsonValue &message : body["messages"].toArray()) {
        if (message["role"].toString() == "user") {
            for (const QJsonValue &part : message["content"].toArray()) {
                if (part["type"].toString() == "text")
                    return part["text"].toString();
            }
        }
    }
    return QString();
}

static void testServerRules()
{
    std::printf("-- images only go to a server of one's own\n");
    for (const char *url : {"http://localhost:11434/v1", "http://127.0.0.1:8080/v1", "http://[::1]:1234/v1", "http://192.168.1.20:11434/v1",
                            "http://10.0.0.5/v1", "http://172.16.4.4/v1", "http://workstation:11434/v1", "http://gpu.local/v1", "https://box.lan/v1"})
        CHECK(ChatServer::isLocal(QUrl(url)));
    for (const char *url : {"http://3627734734/v1", "http://0xd83ad6ce/v1", "http://0330.072.0326.0316/v1", "http://[::ffff:8.8.8.8]/v1", "http://localhost@example.com/v1", "http://example.com./v1",
                            "https://api.openai.com/v1", "http://8.8.8.8/v1", "http://172.32.0.1/v1", "http://example.com", "ftp://localhost/v1", "",
                            "localhost:11434", "http://localhost.evil.com/v1", "http://2130706433.example/v1", "file:///c:/x"}) {
        QString why;
        CHECK(!ChatServer::isLocal(QUrl(url), &why) && !why.isEmpty());
    }
    ChatServer server;
    ChatServer::Settings away;
    away.url = "https://api.openai.com/v1";
    away.model = "m";
    ChatServer::Answer got;
    // A refusal comes later, as an answer does: never while one is still asking.
    bool there = false;
    CHECK(server.ask(away, ChatServer::Request(), [&](const ChatServer::Answer &a) { got = a; there = true; }) && !there);
    CHECK(QTest::qWaitFor([&there] { return there; }, 5000) && !got.ok());
    there = false;
    server.ask(away, ChatServer::Request(), [&](const ChatServer::Answer &) { there = true; })->cancel();
    QTest::qWait(50);
    CHECK(!there);
}

static void testRequests()
{
    std::printf("-- what is sent and what is read\n");
    ChatServer::Settings settings;
    settings.model = "seer";
    settings.longestSide = 320;
    ChatServer::Request request;
    QImage image(1000, 500, QImage::Format_ARGB32);
    image.fill(Qt::darkGreen);
    request.images = {image};
    request.system = "sys";
    request.prompt = "look";
    request.schema = QJsonObject{{"type", "object"}};
    request.mostTokens = 77;
    const QJsonObject body = QJsonDocument::fromJson(ChatServer::body(settings, request)).object();
    CHECK(body["model"].toString() == "seer" && body["temperature"].toDouble() == 0 && body["max_tokens"].toInt() == 77);
    CHECK(!body["stream"].toBool(true));
    CHECK(body["response_format"]["type"].toString() == "json_schema");
    CHECK(body["response_format"]["json_schema"]["schema"]["type"].toString() == "object");
    CHECK(body["reasoning_effort"].toString() == "none" && !body["chat_template_kwargs"]["enable_thinking"].toBool(true));
    const QJsonArray messages = body["messages"].toArray();
    CHECK(messages.size() == 2 && messages[0]["role"].toString() == "system" && promptOf(body) == "look");
    const QString data = messages[1]["content"][0]["image_url"]["url"].toString();
    CHECK(data.startsWith("data:image/jpeg;base64,"));
    const QImage sent = QImage::fromData(QByteArray::fromBase64(data.mid(23).toLatin1()));
    CHECK(sent.size() == QSize(320, 160));

    CHECK(ChatServer::read(FakeServer::chat(" hello ")).text == "hello");
    CHECK(ChatServer::read(FakeServer::chat("<think>\nhm {\"a\": 1}\n</think>\n{\"b\": 2}")).text == "{\"b\": 2}");
    CHECK(ChatServer::read(FakeServer::chat("abc", "length")).cutOff);
    CHECK(!ChatServer::read(FakeServer::chat("", "length")).ok() && !ChatServer::read(FakeServer::chat("")).ok());
    CHECK(ChatServer::read(R"({"error": {"message": "no such model"}})").error == "no such model");
    CHECK(ChatServer::read(R"({"error": "plain"})").error == "plain");
    CHECK(!ChatServer::read("<html>").ok() && !ChatServer::read("").ok());
    CHECK(ChatServer::read(R"({"choices":[{"message":{"content":[{"type":"text","text":"in "},{"type":"text","text":"parts"}]}}]})").text == "in parts");
}

static void testAnswers()
{
    std::printf("-- answers of a model are checked\n");
    DraftPrompts::Wanted wanted;
    wanted.caption = true;
    wanted.questions = 3;
    ImageText before;
    before.kind = ImageText::Kind::Question;
    before.text = "What colour is the car?";
    before.answer = "Red";
    wanted.written = {before};
    QString problem;
    QVector<ImageText> got = DraftPrompts::readTexts(R"(```json
{"caption": "\"A street with **two** cars.\"", "questions": [
 {"question": "what colour is the CAR ?", "answer": "blue"},
 {"question": "Where is the bus?", "answer": ""},
 {"question": "Is the road wet?", "answer": "Yes, it shines."},
 {"question": "A fourth?", "answer": "too many"}]}
```)", wanted, "seer", &problem);
    CHECK(got.size() == 2);
    CHECK(got.value(0).kind == ImageText::Kind::Caption && got.value(0).text == "A street with two cars.");
    CHECK(got.value(1).text == "Is the road wet?" && got.value(1).answer == "Yes, it shines.");
    CHECK(got.value(1).origin.isDraft() && got.value(1).origin.model == "seer" && got.value(1).origin.date.isValid());
    CHECK(problem.contains("there already") && problem.contains("empty"));

    CHECK(DraftPrompts::readTexts(R"({"caption": "A road", "questions": [{"question": "Is it day?", "reply": "Is it day"}, {"question": "Why?", "reply": "Rain."}]})",
                                  wanted, "seer", &problem).size() == 2);
    CHECK(problem.contains("repeats the question"));
    // The model must ask before it answers: fields are written in the schema's order.
    const QByteArray schema = QJsonDocument(DraftPrompts::textsRequest(QImage(8, 8, QImage::Format_RGB32), wanted).schema).toJson();
    CHECK(schema.contains("\"reply\": {") && schema.indexOf("\"question\": {") < schema.indexOf("\"reply\": {"));

    wanted.language = "hi";
    wanted.written.clear();
    got = DraftPrompts::readTexts(QStringLiteral("{\"caption\": \"A street in English\", \"questions\": [{\"question\": \"कार किस रंग की है?\", "
                                                 "\"answer\": \"लाल\"}, {\"question\": \"बोर्ड पर क्या लिखा है?\", \"answer\": \"STOP\"}]}"), wanted, "seer", &problem);
    CHECK(got.size() == 1 && got.value(0).language == "hi");
    CHECK(problem.contains("Hindi"));
    CHECK(DraftPrompts::readTexts("I cannot help with that.", wanted, "seer", &problem).isEmpty() && !problem.isEmpty());
    CHECK(DraftPrompts::readTexts("{\"caption\": \"cut o", wanted, "seer", &problem).isEmpty() && !problem.isEmpty());

    CHECK(DraftPrompts::inScriptOf("12", "hi") && DraftPrompts::inScriptOf(QStringLiteral("STOP बोर्ड लाल रंग का है"), "hi"));
    CHECK(!DraftPrompts::inScriptOf(QStringLiteral("लाल कार"), "en") && DraftPrompts::inScriptOf(QStringLiteral("Ein grüner Bus"), "de"));

    CHECK(DraftPrompts::readWords(R"({"text": " EXIT  12 \n\n  Gate 4 "})", &problem) == "EXIT 12\nGate 4");
    problem.clear();
    CHECK(DraftPrompts::readWords(R"({"text": ""})", &problem).isEmpty() && problem.isEmpty());
    CHECK(DraftPrompts::readWords(R"({"text": "No text."})", &problem).isEmpty() && problem.isEmpty());
    CHECK(DraftPrompts::readWords(R"({"words": "x"})", &problem).isEmpty() && !problem.isEmpty());
    QStringList loop;
    for (int i = 0; i < 40; ++i)
        loop << "the same";
    CHECK(DraftPrompts::readWords("{\"text\": \"" + loop.join("\\n") + "\"}", &problem).isEmpty() && problem.contains("over and over"));

    QMap<int, QString> phrases = DraftPrompts::readPhrases(R"({"phrases": [
        {"number": 1, "phrase": "the red car on the left."}, {"number": 2, "phrase": "a parked car"}, {"number": 3, "phrase": "A parked car"},
        {"number": 4, "phrase": "the car in the red box"}, {"number": 5, "phrase": "the cardboard box by the door"}, {"number": 9, "phrase": "the sky"},
        {"number": 6, "phrase": "box 6"}, {"number": 7, "phrase": ""}, {"number": 8, "phrase": "numbered item"}]})", 8, "en", &problem);
    CHECK(phrases.size() == 2 && phrases.value(0) == "the red car on the left" && phrases.value(4) == "the cardboard box by the door");
    CHECK(problem.contains("several objects") && problem.contains("numbered boxes") && problem.contains("not asked for"));
    phrases = DraftPrompts::readPhrases(QStringLiteral("{\"phrases\": [{\"number\": 1, \"phrase\": \"बाईं ओर लाल कार।\"}, {\"number\": 2, \"phrase\": \"बॉक्स 2\"}]}"), 2, "hi", &problem);
    CHECK(phrases.size() == 1 && phrases.value(0) == QStringLiteral("बाईं ओर लाल कार"));

    QImage image(300, 200, QImage::Format_RGB32);
    image.fill(Qt::white);
    const QImage marked = DraftPrompts::withNumberedBoxes(image, {QRectF(0, 0, 40, 40), QRectF(260, 150, 39, 49)});
    CHECK(marked.size() == image.size() && marked != image && image.pixelColor(20, 0) == Qt::white);
}

struct Bench
{
    QTemporaryDir dir;
    Project project;
    AnnotationController annotations{&project};
    DraftWriter writer{&project, &annotations};
    int car = -1, sign = -1;

    explicit Bench(int images)
    {
        for (int i = 0; i < images; ++i) {
            QImage image(400, 300, QImage::Format_RGB32);
            image.fill(QColor(40 + i * 5, 90, 120));
            image.save(dir.filePath(QStringLiteral("i%1.png").arg(i, 3, 10, QChar('0'))));
        }
        QString error;
        if (images > 0)
            CHECK(project.openFolder(dir.path(), &error));
        car = project.labelSchema().addClass("car", Qt::red);
        sign = project.labelSchema().addClass("text", Qt::blue);
    }
    void add(int frame, const QVector<AnnoShape> &shapes, bool complete = false)
    {
        FrameAnnotations a = std::as_const(project).annotationsAt(frame);
        for (const AnnoShape &shape : shapes)
            a.addShape(shape);
        a.setImageSize(QSize(400, 300));
        a.setBoxesComplete(complete);
        project.setAnnotations(frame, a);
    }
    bool wait(int ms = 20000)
    {
        QElapsedTimer t;
        t.start();
        while (writer.isRunning() && t.elapsed() < ms)
            QTest::qWait(5);
        return !writer.isRunning();
    }
    QVector<ImageText> texts(int frame) const { return project.annotationsAt(frame).texts(); }
};

static void testRun()
{
    std::printf("-- a run over many images, several at once\n");
    Bench b(12);
    b.add(2, {AnnoShape::makeRect(QRectF(10, 100, 60, 40), b.car), AnnoShape::makeRect(QRectF(300, 100, 60, 40), b.car)}, true);
    CHECK(DraftPrompts::knownFacts(b.project, 2).contains("2 cars") && DraftPrompts::knownFacts(b.project, 2).contains("numbers are right"));
    CHECK(DraftPrompts::knownFacts(b.project, 2).contains("car on the left, car on the right") && DraftPrompts::knownFacts(b.project, 3).isEmpty());
    ImageText mine;
    mine.text = "My own caption";
    FrameAnnotations own = std::as_const(b.project).annotationsAt(4);
    own.setTexts({mine});
    b.project.setAnnotations(4, own);

    FakeServer server;
    int cut = 0, facts = 0, broken = 0;
    server.answer = [&](const QString &path, const QJsonObject &body) -> FakeServer::Reply {
        CHECK(path == "/v1/chat/completions" && body["model"].toString() == "seer");
        const QString prompt = promptOf(body);
        CHECK(prompt.contains("dashcam"));
        // What goes wrong on purpose must not hit image 3, whose answers are counted: which
        // of three requests at once comes first is not the same every time.
        const bool counted = prompt.contains("2 cars");
        facts += counted ? 1 : 0;
        if (prompt.contains("Numbered boxes"))
            return {200, FakeServer::chat(R"({"phrases": [{"number": 1, "phrase": "the car on the left"}, {"number": 2, "phrase": "the car on the right"}]})"), 20};
        if (prompt.contains("Hindi")) {
            if (!counted && ++broken == 3)
                return {500, R"({"error": {"message": "out of memory"}})", 20};
            return {200, FakeServer::chat(QStringLiteral("{\"caption\": \"एक सड़क\", \"questions\": [{\"question\": \"सड़क कैसी है?\", \"answer\": \"सूखी\"}]}")), 20};
        }
        if (!counted && body["max_tokens"].toInt() < 8000 && ++cut == 1)
            return {200, FakeServer::chat("{\"caption\": \"a very", "length"), 20};
        const bool caption = prompt.contains("\"caption\"");
        return {200, FakeServer::chat(caption ? "{\"caption\": \"A road\", \"questions\": [{\"question\": \"Is it day?\", \"answer\": \"Yes\"}]}"
                                              : "{\"questions\": [{\"question\": \"Is it day?\", \"answer\": \"Yes\"}]}"), 20};
    };
    ChatServer::Settings settings;
    settings.url = server.url() + "/";   // a slash too many does no harm
    settings.model = "seer";
    settings.atOnce = 3;
    DraftWriter::Options options;
    options.questions = 1;
    options.phrases = true;
    options.languages = {"en", "hi"};
    options.about = "dashcam";
    QList<int> frames;
    for (int i = 0; i < 12; ++i)
        frames << i;
    int undoBefore = b.annotations.undoStack()->count();
    QSignalSpy finished(&b.writer, &DraftWriter::finished);
    QString error;
    CHECK(b.writer.start(frames, options, settings, &error));
    CHECK(b.writer.isRunning() && !b.writer.start(frames, options, settings, &error) && !error.isEmpty());
    // The user goes on working meanwhile.
    QTest::qWait(1);
    ImageText typed;
    typed.text = "Typed meanwhile";
    FrameAnnotations edited = std::as_const(b.project).annotationsAt(0);
    edited.setTexts({typed});
    b.annotations.setFrameAnnotations(0, edited, "typed");
    CHECK(b.wait() && finished.size() == 1);

    const DraftWriter::Summary so = b.writer.summary();
    std::printf("   %d images, %d texts, %d phrases, %d with problems, %d requests, %d at once\n", so.frames, so.texts, so.phrases, so.failed,
                server.requests, server.mostAtOnce);
    CHECK(so.frames == 12 && so.error.isEmpty() && !so.stopped);
    CHECK(server.mostAtOnce == 3);
    CHECK(facts == 2);                                // English and Hindi for image 3
    CHECK(so.phrases == 2 && so.failed == 1 && so.problems.value(0).contains("out of memory"));
    CHECK(so.texts == 12 * 4 - 1 - 2);                // image 5 has a caption; one Hindi answer failed
    CHECK((b.texts(0).size() == 5 || b.texts(0).size() == 3) && b.texts(0).first().text == "Typed meanwhile" && !b.texts(0).first().origin.isDraft());
    CHECK(b.texts(4).size() == 4 || b.texts(4).size() == 2);
    CHECK(b.texts(4).first().text == "My own caption");
    CHECK(DraftWriter::draftsOn(b.project, 2) == 6);
    CHECK(b.project.annotationsAt(7).status() == ReviewStatus::InProgress && b.project.annotationsAt(7).imageSize() == QSize(400, 300));
    CHECK(b.annotations.undoStack()->count() == undoBefore + 13);

    // Again: there is nothing left to write but what failed.
    const int before = server.requests;
    CHECK(b.writer.start(frames, options, settings, &error) && b.wait());
    CHECK(server.requests == before + 1 && b.writer.summary().texts == 2);

    // Accept, discard and take back.
    CHECK(DraftWriter::acceptDrafts(&b.project, &b.annotations, 2) == 6 && DraftWriter::draftsOn(b.project, 2) == 0);
    CHECK(b.project.annotationsAt(2).texts().first().origin.writer == TextOrigin::Writer::Model);   // who wrote it stays
    CHECK(b.project.annotationsAt(2).shapes().first().text().origin.reviewed);
    b.annotations.undoStack()->undo();
    CHECK(DraftWriter::draftsOn(b.project, 2) == 6);
    CHECK(DraftWriter::discardDrafts(&b.project, &b.annotations, 7) == 4 && b.texts(7).isEmpty());
    CHECK(b.project.annotationsAt(7).status() == ReviewStatus::Unlabeled);
    const int all = DraftWriter::discardDrafts(&b.project, &b.annotations, -1);
    CHECK(all == 12 * 4 - 1 + 2 - 4);
    CHECK(b.texts(0).size() == 1 && b.texts(4).size() == 1 && b.project.annotationsAt(2).shapes().size() == 2);
    CHECK(b.project.annotationsAt(2).shapes().first().text().isEmpty());
    b.annotations.undoStack()->undo();                // one step for all images
    CHECK(b.texts(9).size() == 4);
}

static void testTrouble()
{
    std::printf("-- stopping, and servers that do not answer\n");
    Bench b(10);
    FakeServer server;
    server.answer = [](const QString &, const QJsonObject &) -> FakeServer::Reply {
        return {200, FakeServer::chat(R"({"caption": "A road"})"), 60};
    };
    ChatServer::Settings settings;
    settings.url = server.url();
    settings.model = "seer";
    settings.atOnce = 2;
    DraftWriter::Options options;
    options.questions = 0;
    QList<int> frames;
    for (int i = 0; i < 10; ++i)
        frames << i;
    QString error;
    CHECK(b.writer.start(frames, options, settings, &error));
    CHECK(QTest::qWaitFor([&b] { return b.writer.summary().texts >= 2; }, 20000));
    b.writer.stop();
    CHECK(!b.writer.isRunning() && b.writer.summary().stopped);
    const int written = b.writer.summary().texts;
    QTest::qWait(200);
    int there = 0;
    for (int i = 0; i < 10; ++i)
        there += b.texts(i).size();
    std::printf("   stopped after %d of 10\n", written);
    CHECK(written > 0 && written < 10 && there == written);   // nothing arrives later

    CHECK(b.writer.start(frames, options, settings, &error) && b.wait() && b.writer.summary().texts == 10 - written);

    options.onlyMissing = false;
    settings.url = "http://127.0.0.1:9/v1";
    CHECK(b.writer.start(frames, options, settings, &error) && b.wait(30000));
    CHECK(b.writer.summary().error.contains("No AI server") && b.writer.summary().frames <= 4 && !b.writer.summary().stopped);
    settings.url = server.url();
    server.answer = [](const QString &, const QJsonObject &) -> FakeServer::Reply { return {404, R"({"error": {"message": "model 'seer' not found"}})", 1}; };
    CHECK(b.writer.start(frames, options, settings, &error) && b.wait() && b.writer.summary().error.contains("not found"));
    server.answer = [](const QString &, const QJsonObject &) -> FakeServer::Reply { return {200, FakeServer::chat("Sorry."), 1}; };
    CHECK(b.writer.start(frames, options, settings, &error) && b.wait());
    CHECK(b.writer.summary().error.isEmpty() && b.writer.summary().failed == 10 && b.writer.summary().texts == 0);

    settings.model.clear();
    CHECK(!b.writer.start(frames, options, settings, &error) && error.contains("model"));
    settings.model = "seer";
    settings.url = "https://api.openai.com/v1";
    CHECK(!b.writer.start(frames, options, settings, &error) && (error.contains("own network") || error.contains("switched off")));
    CHECK(!b.writer.start({}, options, settings, &error));

    bool listed = false;
    server.answer = [](const QString &path, const QJsonObject &) -> FakeServer::Reply {
        CHECK(path == "/v1/models");
        return {200, R"({"data": [{"id": "zeta"}, {"id": "alpha"}]})", 1};
    };
    settings.url = server.url();
    ChatServer client;
    client.listModels(settings, [&listed](const QStringList &models, const QString &problem) {
        listed = true;
        CHECK(models == QStringList({"alpha", "zeta"}) && problem.isEmpty());
    });
    CHECK(QTest::qWaitFor([&listed] { return listed; }, 10000));
    bool unloaded = false;
    server.answer = [&unloaded](const QString &path, const QJsonObject &body) -> FakeServer::Reply {
        unloaded = path == "/api/generate" && body["keep_alive"].toInt(-1) == 0 && body["model"].toString() == "seer";
        return {200, "{}", 400};      // a busy computer takes its time
    };
    bool answered = false;
    client.unloadModel(settings, [&answered] { answered = true; });
    CHECK(QTest::qWaitFor([&answered] { return answered; }, 10000) && unloaded);
}

// The same question to two models, and the server goes away in the middle.
static void testTwoAnswers()
{
    std::printf("-- two answers to a question, and a server that goes away\n");
    Bench b(6);
    FakeServer server;
    int asked = 0;
    server.answer = [&asked](const QString &, const QJsonObject &) -> FakeServer::Reply {
        // Six answers of the first model and one of the second: one question has both.
        if (++asked <= 7)
            return {200, FakeServer::chat("A road."), 1};
        return {404, R"({"error": {"message": "model 'seer' not found"}})", 1};
    };
    AnswerRun::Setup setup;
    ChatServer::Settings settings;
    settings.url = server.url();
    settings.model = "seer";
    setup.models = {settings, settings};
    setup.prompts = QStringList{"What is this?"};
    AnswerRun run(&b.project);
    int done = 0;
    bool over = false;
    QObject::connect(&run, &AnswerRun::progress, &run, [&done](int now) { done = now; });
    QObject::connect(&run, &AnswerRun::finished, &run, [&over] { over = true; });
    QString error;
    CHECK(run.start({0, 1, 2, 3, 4, 5}, setup, &error) && run.total() == 12);
    CHECK(QTest::qWaitFor([&over] { return over; }, 20000));
    CHECK(run.comparisons().size() == 1 && done == 10 && run.error().contains("not found"));
}

static QImage page(const QStringList &lines, const QString &family, int pixels, double angle = 0, QColor ink = Qt::black, QColor paper = Qt::white)
{
    QImage image(900, 120 + int(lines.size() * pixels * 1.9), QImage::Format_RGB32);
    image.fill(paper);
    QPainter p(&image);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    QFont font(family);
    font.setPixelSize(pixels);
    p.setFont(font);
    p.setPen(ink);
    p.translate(40, 60);
    p.rotate(angle);
    for (int i = 0; i < lines.size(); ++i)
        p.drawText(QPointF(0, pixels + i * pixels * 1.9), lines.at(i));
    return image;
}

// How much of `want` is right in `got`: 1 for all of it.
static double likeness(const QString &want, const QString &got)
{
    const QString a = want.simplified(), b = got.simplified();
    QVector<int> row(b.size() + 1);
    for (int j = 0; j <= b.size(); ++j)
        row[j] = j;
    for (int i = 1; i <= a.size(); ++i) {
        int corner = row[0];
        row[0] = i;
        for (int j = 1; j <= b.size(); ++j) {
            const int above = row[j];
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, corner + (a[i - 1] == b[j - 1] ? 0 : 1)});
            corner = above;
        }
    }
    return 1.0 - double(row[b.size()]) / std::max<qsizetype>(1, a.size());
}

static TextReader::Line at(double x, double y, double w, double h, const QString &text)
{
    return {{{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}}, text, 0.9};
}

static void testReader(ExecutionProvider provider)
{
    std::printf("-- the text reader (%s)\n", qPrintable(executionProviderDisplayName(provider)));
    // A table row by row; two columns of running text one after the other.
    QVector<TextReader::Line> table{at(300, 12, 60, 20, "30"), at(10, 50, 80, 20, "Town"), at(10, 10, 80, 20, "Age"), at(300, 48, 90, 20, "Pune"),
                                    at(10, 90, 80, 20, "Pin"), at(300, 91, 90, 20, "411")};
    TextReader::sortForReading(&table);
    CHECK(TextReader::joined(table) == "Age 30\nTown Pune\nPin 411");
    QVector<TextReader::Line> columns;
    for (int i = 0; i < 4; ++i) {
        columns << at(420, 10 + i * 30, 380, 20, QString("r%1").arg(i)) << at(10, 11 + i * 30, 380, 20, QString("l%1").arg(i));
    }
    TextReader::sortForReading(&columns);
    CHECK(TextReader::joined(columns) == "l0\nl1\nl2\nl3\nr0\nr1\nr2\nr3");
    CHECK(TextReader::languageOf(QStringLiteral("नमस्ते OK")) == "hi" && TextReader::languageOf("Exit 4") == "en");

    TextReader::Config config;
    config.finderPath = TestPaths::project("bundled-models/ppocrv5-text-finder.onnx");
    config.readerPath = TestPaths::project("bundled-models/ppocrv5-text-reader-devanagari.onnx");
    config.lettersPath = TestPaths::project("bundled-models/ppocrv5-text-reader-devanagari.yml");
    config.provider = provider;
    if (!QFile::exists(config.readerPath)) {
        std::printf("   reading left out: bundled-models/ has no text reader\n");
        return;
    }
    QString error;
    const QStringList letters = TextReader::readLetters(config.lettersPath, &error);
    CHECK(letters.size() == 569 && letters.last() == " " && letters.at(0) == "!" && letters.contains("'") && letters.contains("\\")
          && letters.contains("\"") && letters.contains(QStringLiteral("ह")) && !letters.contains(QString()));
    CHECK(TextReader::readLetters("nowhere.yml", &error).isEmpty() && !error.isEmpty());
    TextReader reader;
    TextReader::Config wrong = config;
    wrong.lettersPath = TestPaths::project("tests/tests.pro");
    CHECK(!reader.load(wrong, &error) && !reader.isLoaded());
    const bool loaded = reader.load(config, &error);
    CHECK(loaded);
    if (!loaded) {
        std::printf("   %s\n", qPrintable(error));
        return;
    }
    CHECK(reader.activeProvider() == provider);

    // Qt does not find this one by itself without a screen.
    QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/Nirmala.ttc"));
    const auto family = [](std::initializer_list<const char *> names, QFontDatabase::WritingSystem system) {
        for (const char *name : names) {
            if (QFontDatabase::families(system).contains(QLatin1String(name)))
                return QString::fromLatin1(name);
        }
        return QFontDatabase::families(system).value(0);
    };
    const QString hindi = family({"Nirmala UI", "Noto Sans Devanagari", "Mangal", "Lohit Devanagari"}, QFontDatabase::Devanagari);
    std::printf("   Hindi font: %s\n", qPrintable(hindi));
    const QString latin = family({"Segoe UI", "Noto Sans", "DejaVu Sans", "Arial"}, QFontDatabase::Latin);
    struct Case { const char *name; QStringList lines; QString font; int pixels; double angle; QColor ink, paper; double least; };
    const QList<Case> cases{
        {"English", {"The quick brown fox jumps", "over 13 lazy dogs.", "Gate 4: EXIT ONLY"}, latin, 36, 0, Qt::black, Qt::white, 0.97},
        {"English, white on red", {"NO PARKING", "9 am to 5 pm"}, latin, 60, 0, Qt::white, QColor(180, 20, 20), 0.95},
        {"English, tilted", {"Speed limit 40 on this road"}, latin, 40, 8, Qt::black, QColor(230, 230, 210), 0.95},
        {"English, small", {"Terms and conditions apply to all orders", "placed before the end of March 2026."}, latin, 17, 0, Qt::black, Qt::white, 0.94},
        {"Hindi", {QStringLiteral("भारत एक विशाल देश है"), QStringLiteral("कृपया लाइन में रहें"), QStringLiteral("प्रवेश द्वार २")}, hindi, 42, 0, Qt::black, Qt::white, 0.88},
        {"Hindi and English", {QStringLiteral("स्टेशन Station"), QStringLiteral("नई दिल्ली New Delhi")}, hindi, 44, 0, Qt::black, QColor(250, 210, 40), 0.88}};
    for (const Case &one : cases) {
        const QImage image = page(one.lines, one.font, one.pixels, one.angle, one.ink, one.paper);
        CHECK(!one.font.isEmpty());
        if (!TestPaths::shots().isEmpty())
            image.save(TestPaths::shots() + QStringLiteral("/reader_%1.png").arg(QString::fromLatin1(one.name).replace(' ', '_')));
        QElapsedTimer t;
        t.start();
        const QVector<TextReader::Line> lines = reader.read(qImageToBgrMat(image), TextReader::Options(), &error);
        const QString got = TextReader::joined(lines);
        const double right = likeness(one.lines.join(' '), QString(got).replace('\n', ' '));
        std::printf("   %-24s %3.0f%% right, %d line(s), %lld ms%s\n", one.name, right * 100, int(lines.size()), t.elapsed(),
                    right < 1 ? qPrintable("   read as: " + QString(got).replace('\n', " / ")) : "");
        CHECK(right >= one.least);
        CHECK(lines.size() == one.lines.size());
        for (const TextReader::Line &line : lines)
            CHECK(line.corners.size() == 4 && line.score > 0.6 && image.rect().adjusted(-1, -1, 1, 1).contains(line.corners.first().toPoint()));
    }
    // Text that runs upwards, as on the spine of a book.
    const QImage upright = page({"Platform seven"}, latin, 40);
    QTransform turn;
    turn.rotate(-90);
    const QVector<TextReader::Line> up = reader.read(qImageToBgrMat(upright.transformed(turn)), TextReader::Options(), &error);
    for (const TextReader::Line &line : up)
        std::printf("   upwards: '%s' %.2f\n", qPrintable(line.text), line.score);
    CHECK(up.size() == 1 && likeness("Platform seven", up.value(0).text) > 0.9);
    turn.rotate(180);
    const QVector<TextReader::Line> down = reader.read(qImageToBgrMat(upright.transformed(turn)), TextReader::Options(), &error);
    CHECK(down.size() == 1 && likeness("Platform seven", down.value(0).text) > 0.9);
    if (up.size() == 1 && down.size() == 1) {   // where reading starts: at the bottom, and at the top
        CHECK(up[0].corners[0].y() > up[0].corners[1].y() && down[0].corners[0].y() < down[0].corners[1].y());
    }
    // Nothing to read is not an error.
    QImage empty(500, 400, QImage::Format_RGB32);
    empty.fill(QColor(90, 120, 90));
    error.clear();
    CHECK(reader.read(qImageToBgrMat(empty), TextReader::Options(), &error).isEmpty() && error.isEmpty());
    CHECK(reader.read(cv::Mat(), TextReader::Options(), &error).isEmpty() && !error.isEmpty());

    // As a draft, with shapes around the lines.
    ModelManager &models = ModelManager::instance();
    models.setUserPath("ppocrv5-text-finder", config.finderPath);
    models.setUserPath("ppocrv5-text-reader-devanagari", config.readerPath);
    CHECK(DraftWriter::readerReady(&error));
    Bench b(2);
    page({"Gate 4: EXIT ONLY", "Mind the step"}, latin, 40).save(b.dir.filePath("i000.png"));
    CHECK(b.project.openFolder(b.dir.path(), &error));
    b.sign = b.project.labelSchema().addClass("text", Qt::blue);
    DraftWriter::Options options;
    options.captions = false;
    options.questions = 0;
    options.words = DraftWriter::Words::Reader;
    options.wordShapes = true;
    options.wordClass = b.sign;
    CHECK(!options.needsServer() && b.writer.start({0, 1}, options, ChatServer::Settings(), &error) && b.wait());
    CHECK(b.writer.summary().texts == 1 && b.writer.summary().shapes == 2 && b.writer.summary().failed == 0);
    const FrameAnnotations &read = std::as_const(b.project).annotationsAt(0);
    CHECK(read.texts().value(0).kind == ImageText::Kind::Ocr && read.texts().value(0).text.contains('\n') && read.texts().value(0).origin.isDraft());
    CHECK(read.shapes().size() == 2 && read.shapes().first().text().kind == ShapeText::Kind::Words && read.shapes().first().source() == ShapeSource::Predicted);
    CHECK(DraftWriter::discardDrafts(&b.project, &b.annotations, 0) == 3 && std::as_const(b.project).annotationsAt(0).shapes().isEmpty());
}

static void testReal()
{
    ChatServer::Settings settings;
    settings.url = qEnvironmentVariable("PICANNOTATE_LLM_URL", "http://localhost:8080/v1");
    settings.model = qEnvironmentVariable("PICANNOTATE_LLM_MODEL", "default");
    settings.atOnce = 1;
    settings.longestSide = qEnvironmentVariableIntValue("PICANNOTATE_LLM_SIDE") > 0 ? qEnvironmentVariableIntValue("PICANNOTATE_LLM_SIDE") : 512;
    std::printf("-- a real model: %s at %s\n", qPrintable(settings.model), qPrintable(settings.url));
    const QStringList names = QDir(TestPaths::flir("images_rgb_val/data")).entryList({"*.jpg"}, QDir::Files);
    if (names.isEmpty()) {
        std::printf("   left out: no FLIR images\n");
        return;
    }
    Bench b(0);
    for (int i = 0; i < 2; ++i)
        QFile::copy(TestPaths::flir("images_rgb_val/data/" + names.at(i * names.size() / 3 + 7)), b.dir.filePath(QString("f%1.jpg").arg(i)));
    QString error;
    CHECK(b.project.openFolder(b.dir.path(), &error));
    DraftWriter::Options options;
    options.questions = 2;
    options.languages = {"en", "hi"};
    options.about = "photos from a car's camera";
    QElapsedTimer t;
    t.start();
    CHECK(b.writer.start({0, 1}, options, settings, &error));
    CHECK(b.wait(500000));
    const DraftWriter::Summary so = b.writer.summary();
    std::printf("   %d texts in %.0f s, error: '%s'\n", so.texts, t.elapsed() / 1000.0, qPrintable(so.error));
    for (const QString &problem : so.problems)
        std::printf("   problem: %s\n", qPrintable(problem));
    for (int f = 0; f < 2; ++f) {
        for (const ImageText &text : b.texts(f))
            std::printf("   [%d %s] %s%s\n", f, qPrintable(text.language), qPrintable(text.text), text.answer.isEmpty() ? "" : qPrintable(" -> " + text.answer));
    }
    CHECK(so.texts >= 4 && so.error.isEmpty());
}

#include "spending.inc"
#include "services.inc"

#include "texts.inc"
#include "suggest.inc"

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("PicAnnotateTest");
    QCoreApplication::setApplicationName("drafts");
    QSettings().clear();
    const QStringList wanted = app.arguments().mid(1);
    if (wanted.isEmpty() || wanted.contains("server")) {
        testServerRules();
        testRequests();
        testAnswers();
        testRun();
        testTrouble();
        testTwoAnswers();
    }
    if (wanted.isEmpty() || wanted.contains("services") || wanted.contains("keys"))
        testKeyStore();
    if (wanted.isEmpty() || wanted.contains("services")) {
        testServices();
        testFindRun();
        testCheckRun();
        testModelServer();
        testImageMaker();
    }
    if (wanted.isEmpty() || wanted.contains("texts"))
        testTexts();
    if (wanted.isEmpty() || wanted.contains("reader"))
        testReader(ExecutionProvider::Cpu);
    if (wanted.contains("reader-webgpu"))
        testReader(ExecutionProvider::WebGpu);
    if (wanted.contains("reader-cuda"))
        testReader(ExecutionProvider::Cuda);
    if (wanted.isEmpty() || wanted.contains("suggest"))
        testSuggest();
    if (wanted.value(0) == "suggest-real")
        testSuggestReal(wanted.value(1));
    if (wanted.value(0) == "texts-real")
        testTextsReal(wanted.value(1));
    if (wanted.contains("real"))
        testReal();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
