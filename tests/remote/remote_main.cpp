// Heavy work on another computer. The other computer is this same program, started as a
// helper: everything goes through a second process, as it does through SSH.
//
//   test_remote                      all of it, without SSH
//   test_remote ssh HOST PACKAGE     the same through a real SSH server: sets PicAnnotate up
//                                    there from PACKAGE, uses it, and takes it away again
//   test_remote installer HOST FILE  only the setting up and the taking away, with an installer
#include "../crashtrace.h"
#include "testpaths.h"

#include "ai/aiservices.h"
#include "ai/autoannotator.h"
#include "ai/chatserver.h"
#include "ai/clipclassifier.h"
#include "ai/detector.h"
#include "ai/gputrials.h"
#include "ai/imageclassifier.h"
#include "ai/modeldownload.h"
#include "ai/modelmanager.h"
#include "ai/predictionstore.h"
#include "ai/samsegmenter.h"
#include "ai/samvideo.h"
#include "ai/scorerun.h"
#include "ai/textreader.h"
#include "ai/trainrun.h"
#include "core/fileio.h"
#include "core/activity.h"
#include "core/framesource.h"
#include "core/project.h"
#include "io/datasetdetector.h"
#include "io/datasetlayout.h"
#include "io/datasetrecipe.h"
#include "io/formatregistry.h"
#include "io/frameexporter.h"
#include "io/qualitycheck.h"
#include "mcp/mcpaccess.h"
#include "mcp/mcphost.h"
#include "mcp/mcpserver.h"
#include "picannotate.h"
#include "remote/codec.h"
#include "remote/computerfacts.h"
#include "remote/helper.h"
#include "remote/helperfiles.h"
#include "remote/helperimages.h"
#include "remote/relay.h"
#include "remote/helperdisk.h"
#include "remote/helperparts.h"
#include "remote/remotedisk.h"
#include "remote/remoteparts.h"
#include "remote/remoteweb.h"
#include "remote/remotework.h"
#include "remote/remoteimages.h"
#include "remote/remotemodel.h"
#include "remote/remotesetup.h"
#include "remote/remotetraining.h"
#include "remote/remotetunnel.h"
#include "remote/wire.h"
#include "remote/workplace.h"
#include "trackers/cvimageconvert.h"
#include "ui/annotationgraphicsview.h"
#include "ui/computersdialog.h"
#include "ui/filechooser.h"
#include "ui/partsdialog.h"
#include "ui/pythondialog.h"
#include "ai/cudasetup.h"
#include "ai/pythondesk.h"
#include "ai/pythonfinder.h"
#include "ai/graphicscards.h"
#include "ui/placestatus.h"
#include "ui/thumbnails.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSemaphore>
#include <QSettings>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>

#include <opencv2/imgproc.hpp>

#include <atomic>
#include <cstdio>

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %d  %s\n", __LINE__, #c); std::fflush(stdout); } } while (0)

// Where the time goes is worth knowing for every part.
struct Part
{
    explicit Part(const char *name) : name(name) { std::printf("-- %s\n", name); std::fflush(stdout); clock.start(); }
    ~Part() { std::printf("   %.1f s\n", clock.elapsed() / 1000.0); std::fflush(stdout); }
    const char *name;
    QElapsedTimer clock;
};

// Runs something off the window's thread, as the program does, and keeps that one alive.
template <typename Work>
static void away(Work work)
{
    QThread *thread = QThread::create(work);
    thread->start();
    while (!thread->wait(5))
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    delete thread;
}

static bool waitFor(const std::function<bool()> &what, int ms) { return QTest::qWaitFor(what, ms); }

static QByteArray contentOf(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

static void write(const QString &path, const QByteArray &bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size());
}

// ---- without a second program -----------------------------------------------------------------

static void testWire()
{
    Part part("messages as bytes");
    RemoteMessage one{{{"op", "x"}, {"text", QString::fromUtf8("हिन्दी \n\"")}}, {QByteArray("abc\0def", 7), QByteArray(), QByteArray(300000, 'q')}};
    const QByteArray bytes = RemoteWire::packed(one) + RemoteWire::packed({{{"op", "y"}}, {}});
    RemoteWire wire;
    QVector<RemoteMessage> got;
    // In pieces of every size, as they come out of a connection.
    for (qsizetype at = 0, size = 1; at < bytes.size(); at += size, size = size * 3 % 7919 + 1) {
        wire.feed(bytes.mid(at, size));
        while (const auto message = wire.next())
            got.append(*message);
    }
    CHECK(got.size() == 2 && got[0].head == one.head && got[0].parts == one.parts && got[1].head["op"].toString() == "y" && !wire.isBroken());
    wire.feed("Welcome to Ubuntu 24.04\n");
    CHECK(!wire.next() && wire.isBroken());
    wire.reset();
    QByteArray huge = RemoteWire::packed(one);
    huge[4] = char(0x7f);     // a head of two gigabytes
    huge[7] = char(0x7f);
    wire.feed(huge);
    CHECK(!wire.next() && wire.isBroken());
}

static void testCommands()
{
    Part part("commands for the shells there");
    RemoteComputer c;
    c.id = "computer-9";
    c.name = "Workstation";
    c.host = "workstation";
    CHECK(RemoteComputers::problem(c).isEmpty());
    // Options of ssh can run programs; no address may be one.
    for (const char *bad : {"", "-oProxyCommand=calc", "a b", "a;b", "$(id)", "a`b`", "a'b"}) {
        c.host = bad;
        CHECK(!RemoteComputers::problem(c).isEmpty());
    }
    for (const char *good : {"192.168.1.20", "fe80::1%eth0", "ws_1.lan", "[::1]"}) {
        c.host = good;
        CHECK(RemoteComputers::problem(c).isEmpty());
    }
    c.host = "workstation";
    for (const char *bad : {"-l", "a;b", "a\"b", "x$y"}) {
        c.user = bad;
        CHECK(!RemoteComputers::problem(c).isEmpty());
    }
    c.user = "Anna Maria";
    CHECK(RemoteComputers::problem(c).isEmpty() && c.address() == "Anna Maria@workstation");
    const QStringList arguments = RemoteComputers::sshArguments(c, "uname");
    CHECK(arguments.indexOf("--") == arguments.size() - 3 && arguments.contains("BatchMode=yes") && arguments.last() == "uname" && !arguments.contains("-p"));
    c.port = 2222;
    CHECK(RemoteComputers::sshArguments(c, "x").contains("2222"));
    c.system = "linux";
    c.shell = "sh";
    CHECK(RemoteComputers::commandLine(c, "/home/it's/PicAnnotate", {"--helper-connect"}) == "'/home/it'\\''s/PicAnnotate' --helper-connect");
    c.system = "windows";
    c.shell = "cmd";
    CHECK(RemoteComputers::commandLine(c, "C:\\Users\\A B\\PicAnnotate.exe", {"--helper-connect"}) == "\"C:\\Users\\A B\\PicAnnotate.exe\" --helper-connect");
    c.shell = "powershell";
    CHECK(RemoteComputers::commandLine(c, "C:\\Users\\O'Neil\\PicAnnotate.exe", {"--helper-connect"}) == "& 'C:\\Users\\O''Neil\\PicAnnotate.exe' --helper-connect");

    // The key's way there: no shell on the way, here or there, may find anything in it to change.
    c.user = "anna";
    const QString allow = RemoteComputers::byHand(c, true).section(QStringLiteral("anna@workstation "), 1);
    const QString encoded = allow.section(QLatin1Char(' '), -1);
    CHECK(allow.startsWith("powershell ") && allow.contains(" -EncodedCommand ") && !allow.contains('$') && !allow.contains('"') && !allow.contains('\'') && !allow.contains('%') && !allow.contains('|') && allow.size() < 8000);
    const QByteArray wide = QByteArray::fromBase64(encoded.toLatin1());
    const QString text = QString::fromUtf16(reinterpret_cast<const char16_t *>(wide.constData()), wide.size() / 2);
    CHECK(text.contains("$HOME+'\\.ssh\\authorized_keys'") && text.contains("administrators_authorized_keys") && text.contains("*S-1-5-32-544:F") && text.contains("[Console]::In"));
    c.system = "linux";
    CHECK(RemoteComputers::byHand(c, true).contains("cat >> ~/.ssh/authorized_keys"));
    c.system = "windows";

    QString code;
    const auto explained = [&](const char *said) { RemoteLink::explain(said, c, &code); return code; };
    CHECK(explained("Host key verification failed.") == "stranger");
    CHECK(explained("@@@ WARNING: REMOTE HOST IDENTIFICATION HAS CHANGED! @@@\nHost key verification failed.") == "changed");
    CHECK(explained("anna@ws: Permission denied (publickey,password).") == "key");
    CHECK(explained("ssh: Could not resolve hostname ws: No such host is known.") == "address");
    CHECK(explained("ssh: connect to host ws port 22: Connection refused") == "no-server");
    CHECK(explained("ssh: connect to host ws port 22: Connection timed out") == "unreachable");
    CHECK(explained("sh: 1: /home/a/PicAnnotate: not found") == "missing");
    CHECK(explained("'\"C:\\x.exe\"' is not recognized as an internal or external command") == "missing");
    CHECK(explained("client_loop: send disconnect: Broken pipe") == "gone");

    const RemoteSetup::Version version = RemoteSetup::read("PicAnnotate 0.1.0, Qt 6.11.0, OpenCV\r\ncard: Intel Graphics\r\ncard: NVIDIA GeForce RTX 5090, 32 GB\r\nmodels run on: CPU\r\nhelper: 1\r\n");
    CHECK(version.version == "0.1.0" && version.helper == 1 && version.card.startsWith("NVIDIA"));
    CHECK(RemoteSetup::read("qt.qpa.xcb: could not connect to display").helper == 0);
    CHECK(HelperFiles::isBelow("a/b.txt") && !HelperFiles::isBelow("../a") && !HelperFiles::isBelow("a/../../b") && !HelperFiles::isBelow("/etc/passwd") && !HelperFiles::isBelow("C:/x")
          && !HelperFiles::isBelow("a\\b") && !HelperFiles::isBelow("") && !HelperFiles::isBelow("a//b"));
}

// The public half of a key is easily chosen in place of the private one, and no key may ever
// be written over.
static void testKeys(const QString &root)
{
    Part part("keys");
    const QString key = root + "/keys/id_mine";
    write(key, "private");
    write(key + ".pub", "public");
    write(root + "/keys/lonely.pub", "public");
    write(root + "/keys/half", "private");
    CHECK(RemoteComputers::privateKeyFile(key + ".pub") == key && RemoteComputers::privateKeyFile(key) == key && RemoteComputers::privateKeyFile(QString()).isEmpty());
    CHECK(RemoteComputers::privateKeyFile(root + "/keys/lonely.pub") == root + "/keys/lonely.pub");
    RemoteComputer c;
    c.host = "ws";
    c.keyFile = root + "/keys/lonely.pub";
    CHECK(RemoteComputers::problem(c).contains("public half"));
    c.keyFile = key + ".pub";
    c = RemoteComputers::add(c);
    c = RemoteComputers::byId(c.id);          // one that was kept by an earlier version
    CHECK(c.keyFile == key && RemoteComputers::problem(c).isEmpty() && RemoteComputers::publicKeyFile(c) == key + ".pub");
    CHECK(RemoteComputers::sshArguments(c, "x").contains(QDir::toNativeSeparators(key)) && RemoteComputers::byHand(c, true).contains("id_mine.pub"));
    // Nothing is opened and nothing is made where only the private half is there.
    c.keyFile = root + "/keys/half";
    QString error, code;
    CHECK(!RemoteComputers::openTerminal(c, true, &error) && error.contains("ssh-keygen -y") && contentOf(root + "/keys/half") == "private");
    RemoteLink::explain("Load key \"x\": invalid format\nanna@ws: Permission denied (publickey).", c, &code);
    CHECK(code == "key-file");
    RemoteLink::explain("@ WARNING: UNPROTECTED PRIVATE KEY FILE! @\nLoad key \"x\": bad permissions\nPermission denied (publickey).", c, &code);
    CHECK(code == "key-open");
    RemoteComputers::remove(c.id);
}

static void testComputers()
{
    Part part("the list of computers");
    RemoteComputer c;
    c.host = "ws";
    c.ports = {8000, 9000};
    const RemoteComputer one = RemoteComputers::add(c), two = RemoteComputers::add(c);
    CHECK(one.id == "computer-1" && two.id == "computer-2" && one.name == "ws" && RemoteComputers::all().size() == 2);
    RemoteComputer changed = two;
    changed.name = "Two";
    changed.program = "/x";
    RemoteComputers::save(changed);
    CHECK(RemoteComputers::byId("computer-2").name == "Two" && RemoteComputers::byId("computer-2").isSetUp() && RemoteComputers::byId("computer-2").ports == QList<int>({8000, 9000}));
    // Its servers are offered, and count as the user's own network.
    int found = 0;
    for (const AiService &service : AiServices::all())
        found += service.id.startsWith("computer-") ? 1 : 0;
    CHECK(found == 3 && AiServices::byId("computer-2-ollama").isLocal() && AiServices::refusal(AiServices::byId("computer-2-ollama")).isEmpty());
    CHECK(AiServices::byId("computer-2-ollama").url == "http://computer-2.picannotate.local:11434/v1");
    CHECK(!ChatServer::isLocal(QUrl("http://computer-7.picannotate.local:11434/v1")));
    RemoteComputers::remove("computer-1");
    RemoteComputers::remove("computer-2");
    CHECK(RemoteComputers::all().isEmpty());
}

static void testCodec()
{
    Part part("numbers come out as they went in");
    Detection d;
    d.box = QRectF(1.0 / 3.0, 2.0e-17, 1234.5678901234567, 9.0);
    d.classIndex = 7;
    d.className = QString::fromUtf8("गाड़ी");
    d.score = 0.1f;
    d.polygon = {{0.1, 0.2}, {1.0 / 7.0, 3.0}, {5, 6}};
    d.keypoints = {{1.1, 2.2}};
    d.keypointScores = {0.3f};
    d.turned = QRectF(1, 2, 3, 4);
    d.rotation = 33.3;
    const Detection back = RemoteCodec::toDetection(QJsonDocument::fromJson(QJsonDocument(RemoteCodec::fromDetection(d)).toJson()).object());
    CHECK(back.box == d.box && back.box.y() == d.box.y() && back.classIndex == 7 && back.className == d.className && back.score == d.score && back.polygon == d.polygon);
    CHECK(back.keypoints == d.keypoints && back.keypointScores == d.keypointScores && back.turned == d.turned && back.rotation == d.rotation);
    DetectorOptions o;
    o.confidenceThreshold = 0.123f;
    o.nmsThreshold = 0.456f;
    o.maxDetections = 17;
    o.polygonEpsilon = 0.0017;
    o.classFilter = {3, 5};
    o.phrases = {"red car", "dog"};
    o.examples.append({cv::Mat(), QRectF(1, 2, 3, 4), {QRectF(5, 6, 7, 8)}, 2, "cat", true});
    const DetectorOptions p = RemoteCodec::toOptions(RemoteCodec::fromOptions(o));
    CHECK(p.confidenceThreshold == o.confidenceThreshold && p.nmsThreshold == o.nmsThreshold && p.maxDetections == 17 && p.polygonEpsilon == o.polygonEpsilon && p.classFilter == o.classFilter && p.phrases == o.phrases);
    CHECK(p.examples.size() == 1 && p.examples[0].box == o.examples[0].box && p.examples[0].others == o.examples[0].others && p.examples[0].counter && p.examples[0].className == "cat" && p.examples[0].classIndex == 2);
    const QVector<float> floats{0.1f, -1e-30f, 3.0f};
    CHECK(RemoteCodec::toFloats(RemoteCodec::fromFloats(floats)) == floats);
}

// Something with edges and colours that a detector may see things in.
static QImage picture(int seed, QSize size = QSize(640, 480))
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(QColor(120 + seed % 60, 150, 170));
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(0, size.height() * 6 / 10, size.width(), size.height(), QColor(90, 90, 80));
    painter.setBrush(QColor(200, 40, 40));
    painter.drawEllipse(QPointF(180 + seed * 7 % 60, 240), 80, 80);
    painter.setBrush(QColor(40, 150, 60));
    painter.drawRect(400 - seed * 5 % 50, 180, 140, 150);
    painter.setPen(Qt::black);
    painter.setFont(QFont("Arial", 26));
    painter.drawText(QRectF(60, 380, 520, 60), Qt::AlignCenter, QStringLiteral("STATION %1 EXIT").arg(seed));
    return image;
}

static void testImages(const QString &root)
{
    Part part("images on their way");
    const QString path = root + "/one.jpg";
    CHECK(picture(1).save(path, "JPG", 90));
    const QImage read = FileIO::readImage(path);
    const cv::Mat image = qImageToBgrMat(read);
    QString kind;
    const QByteArray plain = RemoteImages::packed(image, false, &kind);
    CHECK(kind == "png");
    RemoteImages::note(read, path);
    const QByteArray packed = RemoteImages::packed(image, false, &kind);
    CHECK(kind == "jpg" && packed == contentOf(path) && packed.size() < plain.size());
    RemoteImages::packed(image, true, &kind);
    CHECK(kind == "png");
    const QString key = RemoteImages::fingerprint(image);
    CHECK(HelperImages::isFingerprint(key) && !HelperImages::isFingerprint("../x") && key != RemoteImages::fingerprint(qImageToBgrMat(picture(2))));
    // A part of another image has gaps between its rows; its fingerprint is that of its pixels.
    const cv::Mat cut = image(cv::Rect(10, 20, 100, 80));
    CHECK(RemoteImages::fingerprint(cut) == RemoteImages::fingerprint(cut.clone()));

    HelperImages images(root + "/images");
    CHECK(images.find(key).empty());
    CHECK(!images.take(key, contentOf(path).left(2000) + "x", "jpg") || !images.find(key).empty());
    CHECK(images.take(key, packed, "jpg") && RemoteImages::fingerprint(images.find(key)) == key);
    CHECK(!images.take(RemoteImages::fingerprint(cut), packed, "jpg"));    // the pixels of another one
    HelperImages later(root + "/images");
    CHECK(RemoteImages::fingerprint(later.find(key)) == key);              // from the disk
    // The oldest ones go.
    const qint64 before = HelperImages::s_mostOnDisk;
    HelperImages::s_mostOnDisk = 60000;
    for (int i = 0; i < 203; ++i) {      // it looks at every 200th
        const cv::Mat small(60, 60, CV_8UC3, cv::Scalar(i, 2 * i, 40));
        cv::Mat noisy = small.clone();
        cv::randu(noisy, 0, 255);
        QString png;
        const QByteArray bytes = RemoteImages::packed(noisy, true, &png);
        CHECK(later.take(RemoteImages::fingerprint(noisy), bytes, png));
    }
    qint64 sum = 0;
    for (const QFileInfo &one : QDir(root + "/images").entryInfoList(QDir::Files))
        sum += one.size();
    CHECK(sum < 60000 + 4 * 12000);
    HelperImages::s_mostOnDisk = before;
}

// ---- the other computer ------------------------------------------------------------------------

static QString g_home;                   // of the helper; empty for a real other computer
static std::function<void()> g_restart;  // ends the helper, so that the next one is new

static void otherComputer(const QString &root)
{
    g_home = root;
    RemoteComputer c;
    c.name = "Workstation";
    c.host = "workstation";
    c.program = QCoreApplication::applicationFilePath();
    c.version = APP_VERSION;
    c.system = "linux";
    c = RemoteComputers::add(c);
    RemoteLink::s_instead = [](const RemoteComputer &there) {
        if (there.name == "Nowhere")
            return QStringList{QStringLiteral("there-is-no-such-program")};
        return QStringList{QCoreApplication::applicationFilePath(), QStringLiteral("--helper-connect")};
    };
    g_restart = [] { CHECK(QProcess::execute(QCoreApplication::applicationFilePath(), {QStringLiteral("--helper-stop")}) == 0); };
    // None of this computer's models is there: whatever is needed has to be sent.
    qputenv("PICANNOTATE_MODELS_HERE", qgetenv("PICANNOTATE_MODELS"));
    qputenv("PICANNOTATE_TEST_PLAIN_HELPER", "1");
}

static RemoteLink *theLink() { return WorkPlace::linkTo(QStringLiteral("computer-1")); }

static void testConnection()
{
    Part part("connecting");
    RemoteLink *link = theLink();
    CHECK(link && link->state() == RemoteLink::State::Off);
    RemoteAnswer hello, strange, size;
    away([&] {
        hello = link->call({{"op", "hello"}});
        strange = link->call({{"op", "nonsense"}});
    });
    CHECK(hello.ok && link->state() == RemoteLink::State::Ready);
    if (!hello.ok)
        std::printf("     %s: %s\n", qPrintable(hello.code), qPrintable(hello.error));
    CHECK(hello.data["protocol"].toInt() == RemoteWire::kProtocol && hello.data["version"].toString() == APP_VERSION && hello.data["disk_free_gb"].toDouble() > 0 && !hello.data["system"].toString().isEmpty());
    CHECK(!strange.ok && strange.code == "op");
    std::printf("     %s\n", QJsonDocument(hello.data).toJson(QJsonDocument::Compact).constData());

    // The connection ends, the helper does not: it is the same one after that.
    const QString folder = hello.data["folder"].toString();
    CHECK(!folder.isEmpty() && folder != RemoteHelper::folder());
    link->disconnectNow();
    CHECK(waitFor([&] { return link->state() == RemoteLink::State::Off; }, 5000));
    QElapsedTimer clock;
    clock.start();
    away([&] { hello = link->call({{"op", "hello"}}); });
    CHECK(hello.ok);
    std::printf("     again in %lld ms\n", clock.elapsed());

    // One that is not there at all: that is said at once, and nothing waits for it.
    {
        RemoteComputer nowhere;
        nowhere.name = nowhere.host = "Nowhere";
        nowhere.program = "/x";
        nowhere = RemoteComputers::add(nowhere);
        WorkPlace::instance().setComputer(nowhere.id);
        ModelSpec spec;
        spec.id = "yolov8n";
        clock.restart();
        QString why;
        away([&] {
            std::unique_ptr<Detector> detector = Detector::forModel(spec);
            CHECK(!detector->load(spec, "remote:yolov8n", {}, &why));
        });
        CHECK(clock.elapsed() < 5000 && !why.isEmpty());
        std::printf("     nowhere: %s\n", qPrintable(why));
        CHECK(WorkPlace::linkTo(nowhere.id)->state() == RemoteLink::State::Failed);
        WorkPlace::instance().setComputer(QString());
        RemoteComputers::remove(nowhere.id);
    }

    // Many questions at the same time, from several threads; each gets its own answer.
    std::atomic_int right{0};
    QList<QThread *> threads;
    for (int t = 0; t < 6; ++t) {
        threads << QThread::create([&, t] {
            for (int i = 0; i < 30; ++i) {
                const QByteArray bytes = QByteArray::number(t * 1000 + i).repeated(200 + i * 50);
                const QString sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
                const RemoteAnswer put = link->call({{"op", "store.put"}, {"files", QJsonArray{sha}}}, {bytes});
                right += put.ok && contentOf(folder + "/store/" + sha.left(2) + "/" + sha) == bytes ? 1 : 0;
            }
        });
        threads.last()->start();
    }
    for (QThread *thread : threads) {
        while (!thread->wait(5))
            QCoreApplication::processEvents();
        delete thread;
    }
    CHECK(right == 180);

    // Bad wishes get nowhere.
    away([&] {
        const QString sha = QString::fromLatin1(QCryptographicHash::hash("evil", QCryptographicHash::Sha256).toHex());
        for (const char *name : {"../../evil.txt", "/evil.txt", "C:/evil.txt", "a/../../b"}) {
            const RemoteAnswer put = link->call({{"op", "put"}, {"to", "models"}, {"name", name}, {"sha256", sha}, {"size", 4}, {"offset", 0}}, {"evil"});
            CHECK(!put.ok && put.code == "path");
        }
        CHECK(link->call({{"op", "put"}, {"to", "models"}, {"name", "x.onnx"}, {"sha256", "../../x"}, {"size", 4}, {"offset", 0}}, {"evil"}).code == "path");
        CHECK(link->call({{"op", "put"}, {"to", "models"}, {"name", "x.onnx"}, {"sha256", sha}, {"size", 4}, {"offset", 0}}, {"good"}).code == "changed");
        CHECK(link->call({{"op", "train.get"}, {"job", "../.."}, {"name", "x"}}).code == "path");
        CHECK(link->call({{"op", "model.fetch"}, {"model", "nonsense"}}).code == "model");
        CHECK(link->call({{"op", "train.start"}, {"job", "good-job"}, {"script", "../../evil.py"}}).code == "path");
        CHECK(link->call({{"op", "tcp.open"}, {"stream", 1}, {"port", 70000}}).code == "port");
    });
}

// A large file whose sending breaks off goes on where it was.
static void testFiles(const QString &root)
{
    Part part("a file that breaks off");
    RemoteLink *link = theLink();
    QByteArray bytes(24 << 20, Qt::Uninitialized);
    QRandomGenerator(5).fillRange(reinterpret_cast<quint32 *>(bytes.data()), bytes.size() / 4);
    const QString path = root + "/large.bin";
    write(path, bytes);
    const QString sha = sha256OfFile(path);
    CHECK(sha == QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()));
    bool first = true, second = true, cut = false;
    QString error;
    qint64 began = -1;
    QElapsedTimer clock;
    away([&] {
        first = sendRemoteFile(link, path, "store", QString(), sha, [&](qint64 done, qint64) { return done < (10 << 20); }, &error);
        clock.start();
        second = sendRemoteFile(link, path, "store", QString(), sha, [&](qint64 done, qint64) {
            if (began < 0)
                began = done;
            if (done == (16 << 20) && !std::exchange(cut, true))
                link->disconnectNow();     // and once more in the middle
            return true;
        }, &error);
    });
    CHECK(!first && second && began >= (10 << 20));
    if (!second)
        std::printf("     %s\n", qPrintable(error));
    std::printf("     the rest at %.0f MB/s\n", 14.0 * 1000 / std::max<qint64>(1, clock.elapsed()));
    CHECK(contentOf(link->about()["folder"].toString() + "/store/" + sha.left(2) + "/" + sha) == bytes);
}

// What was connected once may come back: a laptop that wakes up does not know the name yet, and a
// computer that starts again refuses at first. One that nobody has seen has a wrong name.
static void testComingBack(const QString &root)
{
    Part part("a computer that comes back");
    // As ssh fails: something is said, and it ends.
    const auto failing = [](const QString &said) {
#ifdef Q_OS_WIN
        return QStringList{QStringLiteral("cmd"), QStringLiteral("/c"), QStringLiteral("echo %1 1>&2").arg(said)};
#else
        return QStringList{QStringLiteral("sh"), QStringLiteral("-c"), QStringLiteral("echo '%1' >&2; exit 255").arg(said)};
#endif
    };
    const auto instead = RemoteLink::s_instead;
    const auto codeOf = [&](RemoteLink *link, const char *said) {
        const QStringList command = failing(QLatin1String(said));
        RemoteLink::s_instead = [command](const RemoteComputer &) { return command; };
        if (link->state() != RemoteLink::State::Off)
            link->disconnectNow();
        CHECK(waitFor([&] { return link->state() == RemoteLink::State::Off; }, 5000));
        RemoteAnswer answer;
        away([&] { answer = link->call({{"op", "hello"}}); });
        CHECK(!answer.ok);
        return answer.code;
    };
    RemoteLink *link = theLink();
    CHECK(!link->about().isEmpty());
    CHECK(codeOf(link, "ssh: Could not resolve hostname workstation: Name or service not known") == "gone" && link->mayComeBack());
    CHECK(codeOf(link, "ssh: connect to host workstation port 22: Connection refused") == "gone" && link->mayComeBack());
    CHECK(codeOf(link, "anna@workstation: Permission denied (publickey).") == "refused" && !link->mayComeBack());
    RemoteComputer sleeper;
    sleeper.name = sleeper.host = "Sleeper";
    sleeper.program = "/x";
    sleeper = RemoteComputers::add(sleeper);
    CHECK(codeOf(WorkPlace::linkTo(sleeper.id), "ssh: Could not resolve hostname sleeper: Name or service not known") == "refused");
    RemoteComputers::remove(sleeper.id);

    // A file waits for it, however often it is tried in vain, and goes on.
    const QByteArray bytes = QByteArray("comes back ").repeated(1000);
    write(root + "/waits.bin", bytes);
    const QString sha = sha256OfFile(root + "/waits.bin");
    auto left = std::make_shared<std::atomic_int>(6);
    const QStringList command = failing(QStringLiteral("ssh: Could not resolve hostname workstation: Name or service not known"));
    RemoteLink::s_instead = [left, command, instead](const RemoteComputer &there) { return --*left >= 0 ? command : instead(there); };
    link->disconnectNow();
    CHECK(waitFor([&] { return link->state() == RemoteLink::State::Off; }, 5000));
    bool sent = false;
    QString error;
    away([&] { sent = sendRemoteFile(link, root + "/waits.bin", "store", QString(), sha, {}, &error); });
    CHECK(sent && *left < 0);
    RemoteLink::s_instead = instead;

    // By the clock, and anew after something has arrived.
    const int usual = std::exchange(RemotePatience::s_ms, 60);
    RemoteAnswer gone, changed;
    gone.code = "gone";
    changed.code = "changed";
    RemotePatience patience;
    CHECK(patience.lasts(gone) && !patience.lasts(changed));
    QThread::msleep(100);
    CHECK(!patience.lasts(gone));
    patience.arrived();
    CHECK(patience.lasts(gone));
    RemotePatience::s_ms = usual;
}

// How fast files travel; only when it is asked for: "test_remote speed".
static void testSpeed(const QString &root)
{
    Part part("speed");
    QByteArray bytes(200 << 20, Qt::Uninitialized);
    QRandomGenerator(9).fillRange(reinterpret_cast<quint32 *>(bytes.data()), bytes.size() / 4);
    const QString path = root + "/speed.bin";
    write(path, bytes);
    RemoteLink *link = theLink();
    away([&] {
        QElapsedTimer clock;
        clock.start();
        const QString sha = sha256OfFile(path);
        const qint64 hashed = clock.restart();
        QString error;
        CHECK(sendRemoteFile(link, path, "store", QString(), sha, {}, &error));
        const qint64 sent = clock.restart();
        for (int i = 0; i < 200; ++i)
            link->call({{"op", "put.look"}, {"to", "store"}, {"sha256", sha}, {"size", 200 << 20}});
        const qint64 asked = clock.restart();
        for (int i = 0; i < 40; ++i)
            link->call({{"op", "nonsense"}}, {bytes.left(1 << 20)});
        const qint64 pieces = clock.elapsed();
        std::printf("     fingerprint %.0f MB/s, sending %.0f MB/s, a question %.1f ms, a question with 1 MB %.1f ms\n", 209715.0 / std::max<qint64>(1, hashed), 209715.0 / std::max<qint64>(1, sent), asked / 200.0,
                    pieces / 40.0);
    });
}

static bool same(const QVector<Detection> &a, const QVector<Detection> &b)
{
    if (a.size() != b.size())
        return false;
    for (qsizetype i = 0; i < a.size(); ++i) {
        if (a[i].box != b[i].box || a[i].score != b[i].score || a[i].classIndex != b[i].classIndex || a[i].className != b[i].className || a[i].polygon != b[i].polygon || a[i].keypoints != b[i].keypoints
            || a[i].turned != b[i].turned)
            return false;
    }
    return true;
}

static void goThere() { WorkPlace::instance().setComputer(QStringLiteral("computer-1")); }
static void comeBack() { WorkPlace::instance().setComputer(QString()); }

// The path a model has for whoever loads it, asked on the window's thread as the program does.
static QString pathOf(const QString &id) { return ModelManager::instance().localPath(id); }

// Models of a few kilobytes that are part of the tests: these run everywhere.
static void testTinyModels(const QString &root)
{
    Part part("tiny models of one's own, there and here");
    ModelManager &manager = ModelManager::instance();
    QString error;
    const auto own = [&](const char *id, const char *file, const char *family, ModelTask task, const std::function<void(ModelSpec &)> &more = {}) {
        ModelSpec spec;
        spec.id = id;
        spec.displayName = id;
        spec.family = family;
        spec.task = task;
        spec.runtime = ModelRuntime::OnnxRuntime;
        spec.fileName = QString::fromLatin1(id) + ".onnx";
        if (more)
            more(spec);
        CHECK(manager.registry().addUserModel(spec, &error));
        manager.setUserPath(id, TestPaths::data(QStringLiteral("detectors/") + file));
        return spec;
    };
    const ModelSpec outlines = own("tiny-outlines", "rfdetr_outlines.onnx", "rfdetr", ModelTask::Segmentation);
    const ModelSpec points = own("tiny-points", "rfdetr_keypoints.onnx", "rfdetr", ModelTask::Detection, [](ModelSpec &spec) { spec.pointsOfClass = {3, 2}; });
    const ModelSpec classes = own("tiny-classes", "classes.onnx", "classes", ModelTask::Classification);
    const cv::Mat image(720, 960, CV_8UC3, cv::Scalar(20, 30, 220));
    DetectorOptions options;

    const auto look = [&](const ModelSpec &spec, const QStringList &names, const QString &path) {
        QVector<Detection> found;
        std::unique_ptr<Detector> detector = Detector::forModel(spec);
        QString why;
        const bool ok = detector->load(spec, path, names, &why);
        if (ok)
            found = detector->detect(image, options, &why);
        if (!why.isEmpty())
            std::printf("     %s\n", qPrintable(why));
        CHECK(ok && why.isEmpty() && !found.isEmpty());
        return found;
    };
    const auto classify = [&](const QString &path, QStringList *names) {
        ImageClassifier classifier;
        QString why;
        CHECK(classifier.load(classes, path, {"red", "green", "blue"}, &why));
        *names = classifier.classNames();
        const QVector<float> shares = classifier.classify(image, &why);
        CHECK(shares.size() == 3 && why.isEmpty());
        return shares;
    };
    QStringList namesHere, namesThere;
    const QVector<Detection> outlinesHere = look(outlines, {"car", "bus"}, pathOf("tiny-outlines")), pointsHere = look(points, {"person", "sign"}, pathOf("tiny-points"));
    const QVector<float> sharesHere = classify(pathOf("tiny-classes"), &namesHere);

    goThere();
    const QString a = pathOf("tiny-outlines"), b = pathOf("tiny-points"), c = pathOf("tiny-classes");
    away([&] {
        CHECK(same(look(outlines, {"car", "bus"}, a), outlinesHere));
        CHECK(same(look(points, {"person", "sign"}, b), pointsHere));
        CHECK(classify(c, &namesThere) == sharesHere && namesThere == namesHere);
        // What is no model says so there as it does here.
        ImageClassifier wrong;
        QString why;
        CHECK(!wrong.load(classes, a, {}, &why) && !why.isEmpty());
        // A file that nobody told about is not sent.
        CHECK(!wrong.load(classes, root + "/large.bin", {}, &why) && !why.isEmpty());
    });
    comeBack();
}

// The models that come with the program, as far as they are here.
static bool isHere(const char *id)
{
    if (!ModelManager::instance().pathHere(id).isEmpty())
        return true;
    std::printf("   left out: %s is not here\n", id);
    return false;
}

static void testDetectors(const QString &root)
{
    Part part("detectors, SAM, CLIP and the reader give the same there as here");
    ModelManager &manager = ModelManager::instance();
    QVector<cv::Mat> images;
    for (int i = 0; i < 4; ++i) {
        const QString path = root + QStringLiteral("/street %1.jpg").arg(i);
        CHECK(picture(i).save(path, "JPG", 92));
        const QImage image = FileIO::readImage(path);
        RemoteImages::note(image, path);
        images << qImageToBgrMat(image);
    }
    const auto timed = [](const char *what, const std::function<void()> &work) {
        QElapsedTimer clock;
        clock.start();
        away(work);
        std::printf("     %s: %lld ms\n", what, clock.elapsed());
    };

    if (isHere("dfine-s")) {
        const ModelSpec spec = *manager.registry().model("dfine-s");
        const QStringList names = manager.registry().classNamesFor(spec);
        DetectorOptions options;
        options.confidenceThreshold = 0.05f;
        QVector<QVector<Detection>> here, there;
        const auto all = [&](const QString &path, QVector<QVector<Detection>> *to) {
            std::unique_ptr<Detector> detector = Detector::forModel(spec);
            QString why;
            CHECK(detector->load(spec, path, names, &why));
            for (const cv::Mat &image : images)
                to->append(detector->detect(image, options, &why));
            CHECK(why.isEmpty());
        };
        timed("D-FINE here", [&, path = pathOf("dfine-s")] { all(path, &here); });
        goThere();
        timed("D-FINE there, with sending it", [&, path = pathOf("dfine-s")] { all(path, &there); });
        CHECK(here.size() == 4 && there.size() == 4 && !here[0].isEmpty());
        for (int i = 0; i < 4; ++i)
            CHECK(same(here[i], there[i]));
        there.clear();
        timed("D-FINE there, once more", [&, path = pathOf("dfine-s")] { all(path, &there); });
        CHECK(same(here[3], there[3]));
        // Now it is known to be there. Wait for the list.
        CHECK(waitFor([] { return WorkPlace::modelsThere().contains("dfine-s"); }, 10000));
        // One in two files as well: the network, and its weights beside it.
        if (isHere("sam2.1-tiny-decoder")) {
            pathOf("sam2.1-tiny-decoder");
            QString why;
            away([&] { CHECK(RemoteModels::send(theLink(), "sam2.1-tiny-decoder", &why)); });
            CHECK(waitFor([] { return WorkPlace::modelsThere().contains("sam2.1-tiny-decoder"); }, 10000));
            if (!why.isEmpty() || !WorkPlace::modelsThere().contains("sam2.1-tiny-decoder"))
                std::printf("     %s; there: %s\n", qPrintable(why), qPrintable(WorkPlace::modelsThere().values().join(' ')));
        }
        comeBack();
    }

    if (isHere("mobile-sam-encoder")) {
        SamSegmenter::Config config;
        QString why;
        const auto clicks = [&](QVector<SamSegmenter::Result> *to, const std::function<void()> &between) {
            SamSegmenter sam;
            QString error;
            CHECK(sam.load(config, &error) && sam.isReady() && !sam.hasImage());
            SamSegmenter::Prompt ball, box;
            ball.positivePoints = {{190, 240}};
            box.box = QRectF(385, 170, 150, 170);
            for (int i = 0; i < 2; ++i) {
                CHECK(sam.setImage(images[i], &error) && sam.hasImage());
                for (const SamSegmenter::Prompt &prompt : {ball, box}) {
                    const auto result = sam.segment(prompt, SamSegmenter::kHandTolerance, &error);
                    CHECK(result && result->isValid());
                    to->append(result.value_or(SamSegmenter::Result()));
                    if (between && i == 1)
                        between();
                }
                const auto outline = sam.outlineOf(box.box, &error);
                to->append(outline.value_or(SamSegmenter::Result()));
            }
            if (!error.isEmpty())
                std::printf("     %s\n", qPrintable(error));
            sam.clearImage();
            CHECK(!sam.segment(ball, 0.01, &error));
        };
        const auto equal = [](const QVector<SamSegmenter::Result> &a, const QVector<SamSegmenter::Result> &b) {
            bool all = a.size() == b.size() && !a.isEmpty();
            for (qsizetype i = 0; all && i < a.size(); ++i)
                all = a[i].polygon == b[i].polygon && a[i].box == b[i].box && a[i].score == b[i].score;
            return all;
        };
        manager.use("mobile-sam-encoder");
        CHECK(SamSegmenter::resolveConfig(&config, &why));
        QVector<SamSegmenter::Result> here, there, broken, restarted;
        timed("SAM here", [&] { clicks(&here, {}); });
        goThere();
        CHECK(SamSegmenter::resolveConfig(&config, &why));
        timed("SAM there, with sending it", [&] { clicks(&there, {}); });
        CHECK(equal(here, there));
        // A connection that breaks between two clicks, and a helper that is a new one.
        timed("SAM with a broken connection", [&] { clicks(&broken, [] { theLink()->disconnectNow(); }); });
        CHECK(equal(here, broken));
        timed("SAM with a helper that is started anew", [&] { clicks(&restarted, g_restart); });
        CHECK(equal(here, restarted));
        comeBack();
    }

    if (isHere("clip-vit-b32-image-int8")) {
        QString why;
        ClipClassifier::Config config;
        const auto words = [&](QVector<ClipClassifier::Score> *scores, QVector<float> *image, QVector<float> *name, bool restart) {
            ClipClassifier clip;
            QString error;
            CHECK(clip.load(config, &error) && clip.isReady());
            CHECK(clip.setCandidates({{3, "a red ball"}, {5, "a green box"}, {6, "  "}}, &error) && clip.candidates().size() == 2);
            if (restart)
                g_restart();
            *scores = clip.classifyRegion(images[0], QRectF(100, 160, 160, 160), &error);
            *image = clip.embedImage(images[1], &error).value_or(QVector<float>());
            *name = clip.embedClassName("a dog", &error).value_or(QVector<float>());
            CHECK(error.isEmpty() && scores->size() == 2 && image->size() > 100 && name->size() == image->size());
        };
        QVector<ClipClassifier::Score> a, b;
        QVector<float> ai, bi, an, bn;
        CHECK(ClipClassifier::resolveConfig(&config, &why));
        timed("CLIP here", [&] { words(&a, &ai, &an, false); });
        goThere();
        CHECK(ClipClassifier::resolveConfig(&config, &why));
        timed("CLIP there, with sending it", [&] { words(&b, &bi, &bn, true); });
        CHECK(ai == bi && an == bn && a.size() == b.size());
        for (qsizetype i = 0; i < std::min(a.size(), b.size()); ++i)
            CHECK(a[i].labelId == b[i].labelId && a[i].className == b[i].className && a[i].similarity == b[i].similarity && a[i].probability == b[i].probability && a[i].confidence == b[i].confidence);
        comeBack();
    }

    if (isHere("ppocrv5-text-finder") && isHere("ppocrv5-text-reader-devanagari")) {
        const auto read = [&](const TextReader::Config &config) {
            TextReader reader;
            QString error;
            CHECK(reader.load(config, &error) && reader.isLoaded());
            const QVector<TextReader::Line> lines = reader.read(images[2], {}, &error);
            CHECK(error.isEmpty());
            return lines;
        };
        const auto config = [] {
            TextReader::Config c;
            c.finderPath = pathOf("ppocrv5-text-finder");
            c.readerPath = pathOf("ppocrv5-text-reader-devanagari");
            c.lettersPath = QFileInfo(c.readerPath).absolutePath() + "/ppocrv5-text-reader-devanagari.yml";
            return c;
        };
        QVector<TextReader::Line> here, there;
        timed("reading here", [&, c = config()] { here = read(c); });
        goThere();
        timed("reading there", [&, c = config()] { there = read(c); });
        CHECK(!here.isEmpty() && here.size() == there.size() && TextReader::joined(here) == TextReader::joined(there) && here[0].corners == there[0].corners && here[0].score == there[0].score);
        std::printf("     it reads: %s\n", TextReader::joined(there).toUtf8().constData());
        comeBack();
    }

    if (isHere("edgetam-video")) {
        const auto follow = [&](const QString &path, const std::function<void()> &between, QString *error) {
            SamVideo video;
            SamVideo::Config config;
            config.modelId = "edgetam-video";
            config.path = path;
            QVector<SamVideo::Outcome> all;
            CHECK(video.load(config, error));
            video.begin(4);
            for (int i = 0; i < 4 && error->isEmpty(); ++i) {
                SamVideo::Outcome outcome;
                CHECK(video.look(images[i], error) || !error->isEmpty());
                if (error->isEmpty() && i == 0)
                    CHECK(video.add(QRectF(100, 160, 160, 160), {}, &outcome, error) && video.objects() == 1);
                else if (error->isEmpty())
                    video.follow(0, &outcome, error);
                all << outcome;
                if (between && i == 1)
                    between();
            }
            return all;
        };
        QVector<SamVideo::Outcome> here, there, broken;
        QString one, two, three;
        timed("following here", [&, path = pathOf("edgetam-video")] { here = follow(path, {}, &one); });
        goThere();
        const QString path = pathOf("edgetam-video");
        timed("following there, with sending it", [&] { there = follow(path, {}, &two); });
        const auto equal = [&](const QVector<SamVideo::Outcome> &b) {
            bool all = here.size() == b.size() && here.size() == 4;
            for (qsizetype i = 0; all && i < 4; ++i)
                all = here[i].outline == b[i].outline && here[i].box == b[i].box && here[i].sure == b[i].sure && here[i].visible == b[i].visible;
            return all;
        };
        CHECK(one.isEmpty() && two.isEmpty() && equal(there) && here[2].visible);
        // Nothing is counted twice when a question is asked again.
        timed("following with a broken connection", [&] { broken = follow(path, [] { theLink()->disconnectNow(); }, &two); });
        CHECK(two.isEmpty() && equal(broken));
        // What it remembered of a video cannot be brought back; that is said.
        timed("following with a helper that is started anew", [&] { follow(path, g_restart, &three); });
        CHECK(three.contains("anew"));
        comeBack();
    }
}

// A run over a project as the window does it, with sending ahead.
static void testRun(const QString &root)
{
    if (ModelManager::instance().pathHere("dfine-s").isEmpty())
        return;
    Part part("a run over images");
    const QString folder = root + "/run";
    QDir().mkpath(folder);
    for (int i = 0; i < 12; ++i)
        CHECK(picture(i + 20).save(folder + QStringLiteral("/%1.jpg").arg(i, 2, 10, QChar('0')), "JPG", 92));
    Project project;
    QString error;
    CHECK(project.openFolder(folder, &error));
    ModelManager::instance().use("dfine-s");
    const auto run = [&](int breakAt) {
        PredictionStore store;
        AutoAnnotator annotator(&project, &store);
        QString problem;
        bool over = false;
        int done = 0;
        QObject::connect(&annotator, &AutoAnnotator::progress, &annotator, [&](int now) {
            if (now == breakAt && done < now)
                theLink()->disconnectNow();
            done = now;
        });
        QObject::connect(&annotator, &AutoAnnotator::finished, &annotator, [&](int, int, const QString &why) { problem = why; over = true; });
        annotator.detectorOptions().confidenceThreshold = 0.05f;
        QList<int> frames;
        for (int i = 0; i < 12; ++i)
            frames << i;
        QElapsedTimer clock;
        clock.start();
        CHECK(annotator.runOnFrames(frames, &error));
        CHECK(waitFor([&] { return over; }, 180000) && problem.isEmpty());
        if (!problem.isEmpty())
            std::printf("     %s\n", qPrintable(problem));
        std::printf("     12 images in %lld ms\n", clock.elapsed());
        QVector<QRectF> boxes;
        for (int i = 0; i < 12; ++i) {
            for (const Prediction &one : store.allPredictions(i))
                boxes << one.box;
        }
        return boxes;
    };
    const QVector<QRectF> here = run(-1);
    goThere();
    const QVector<QRectF> there = run(-1), broken = run(5);
    CHECK(!here.isEmpty() && here == there && here == broken);
    comeBack();
}

// ---- training ------------------------------------------------------------------------------------

// Does what the real ones do for PicAnnotate, in a second or two.
static const char kTrainer[] = R"(
import argparse, json, os, sys, time
from pathlib import Path
p = argparse.ArgumentParser()
p.add_argument("--data", type=Path); p.add_argument("--output", type=Path); p.add_argument("--progress", action="store_true")
p.add_argument("--steps", type=int, default=6); p.add_argument("--resume", action="store_true"); p.add_argument("--start-from", type=Path)
a = p.parse_args()
def say(event, **v): print("@@" + json.dumps({"event": event, **v}), flush=True)
a.output.mkdir(parents=True, exist_ok=True)
images = sorted((a.data / "train").glob("*.jpg"))
say("begin", model="Fake", training=len(images), held_out=1, gpu="Test Card", gpu_gb=32)
print("bytes", sum(i.stat().st_size for i in images), flush=True)
if a.start_from: print("begins with", a.start_from.read_text(), flush=True)
first = int((a.output / "last.ckpt").read_text()) if a.resume else 0
say("training", steps=a.steps, step=first)
for step in range(first + 1, a.steps + 1):
    time.sleep(0.25)
    say("step", step=step, steps=a.steps, loss=1.0 / step, seconds=step * 0.25)
    (a.output / "last.ckpt").write_text(str(step))
    if (a.output / "STOP").exists():
        say("stopped", step=step); sys.exit(0)
if (a.data / "fail.txt").exists():
    raise RuntimeError("CUDA out of memory")
(a.output / "checkpoint-6").mkdir(exist_ok=True); (a.output / "checkpoint-6" / "big.bin").write_bytes(b"x" * 1000)
(a.output / "model.onnx").write_bytes(b"model" * 500000); (a.output / "best.pt").write_text("best of all")
(a.output / "model.json").write_text(json.dumps({"name": "Fake", "steps": a.steps}))
say("model", path=str(a.output / "model.json"))
(a.output / "answers_test.jsonl").write_text("{}")
say("answers", path=os.path.abspath(a.output / "answers_test.jsonl"))
say("done", scores=[], detector={"ap": 0.5, "split": "valid"})
)";

static void testTraining(const QString &root)
{
    Part part("a training there");
    const QString python = qEnvironmentVariable("PYTHON");
    if (python.isEmpty()) {
        std::printf("   left out: PYTHON is not set\n");
        return;
    }
    const QString data = root + "/dataset", output = data + "/trained";
    write(data + "/train_detector.py", kTrainer);
    for (int i = 0; i < 40; ++i)
        CHECK((QDir().mkpath(data + "/train"), picture(i).save(data + QString::fromUtf8("/train/%1%2.jpg").arg(i == 7 ? QString::fromUtf8("गाड़ी ") : QString()).arg(i), "JPG", 80)));
    write(data + "/train/large.bin", QByteArray(3 << 20, 'L'));
    goThere();
    CHECK(TrainRun::findPython(true) == "remote:computer-1");
    {
        // Its folder is here; the other computer gets its own copy.
        TrainRun elsewhere;
        TrainRun::Setup setup;
        setup.python = TrainRun::findPython(true);
        setup.output = RemoteDisk::pathFor("computer-1", data + "/trained");
        QString why;
        CHECK(!elsewhere.start(setup, &why) && why.contains("on this computer"));
    }
    QJsonObject found;
    bool told = false;
    TrainRun::examine(TrainRun::findPython(true), qApp, [&](const QJsonObject &what) { found = what; told = true; }, {"torch", "json", "rfdetr"});
    CHECK(waitFor([&] { return told; }, 90000));
    CHECK((g_home.isEmpty() || QFileInfo(found["path"].toString()) == QFileInfo(python)) && !found["path"].toString().isEmpty() && found["missing"].toArray().contains("rfdetr") && !found["missing"].toArray().contains("json"));
    if (found.contains("error"))
        std::printf("     %s\n", qPrintable(found["error"].toString()));

    TrainRun::Setup setup;
    setup.python = TrainRun::findPython(true);
    setup.script = data + "/train_detector.py";
    setup.output = output;
    setup.arguments = QStringList{"--steps", "6"};
    setup.detectors = true;
    QString error;
    const auto until = [](TrainRun &run, int ms = 60000) { return waitFor([&run] { return !run.isActive(); }, ms); };
    {
        TrainRun run;
        CHECK(run.start(setup, &error) && run.isActive() && run.place() == RemoteComputers::byId("computer-1").name);
        bool steps = false;
        QObject::connect(&run, &TrainRun::changed, &run, [&] { steps = steps || run.state() == TrainRun::State::Training; });
        CHECK(until(run) && run.state() == TrainRun::State::Done && steps);
        if (run.state() != TrainRun::State::Done)
            std::printf("     %s\n%s\n", qPrintable(run.error()), qPrintable(run.log()));
        const TrainRun::Progress &p = run.progress();
        CHECK(p.model == "Fake" && p.trainingSamples == 40 && p.loss.size() == 6 && p.step == 6 && p.gpu == "Test Card" && p.detectorScores["ap"].toDouble() == 0.5);
        CHECK(QDir::cleanPath(p.modelPath) == QDir::cleanPath(output + "/model.json") && QFileInfo(p.answersPath).absolutePath() == QFileInfo(output + "/x").absolutePath());
        // All that belongs to the result is here, and what does not is there.
        CHECK(contentOf(output + "/model.onnx") == QByteArray("model").repeated(500000) && QFile::exists(output + "/best.pt") && QFile::exists(output + "/answers_test.jsonl"));
        CHECK(!QFile::exists(output + "/checkpoint-6") && !QFile::exists(output + "/last.ckpt") && TrainRun::canContinue(output));
    }
    const QString job = RemoteTraining::recordIn(output)["job"].toString();
    // Found again as it is, by a program that was started anew.
    {
        TrainRun run;
        CHECK(run.attach(output) && run.state() == TrainRun::State::Done && run.progress().loss.size() == 6);
    }
    // Stopped, looked at by another window, and gone on with. The dataset is there already.
    {
        write(data + "/train/new.jpg", contentOf(data + "/train/1.jpg") + "x");
        setup.arguments = QStringList{"--steps", "60"};
        auto run = std::make_unique<TrainRun>();
        CHECK(run->start(setup, &error));
        CHECK(waitFor([&] { return run->progress().step >= 2; }, 60000));
        run.reset();                                            // the window is closed ...
        theLink()->disconnectNow();                             // ... and the laptop too
        CHECK(waitFor([&] { return theLink()->state() == RemoteLink::State::Off; }, 5000));
        QTest::qWait(700);
        TrainRun again;
        CHECK(again.attach(output) && again.isActive());
        CHECK(waitFor([&] { return again.progress().step >= 5; }, 60000) && again.progress().trainingSamples == 41);
        // Every line of the log came once.
        bool order = true;
        for (qsizetype i = 0; i < again.progress().loss.size(); ++i)
            order = order && again.progress().loss[i].x() == i + 1;
        CHECK(order);
        again.askToStop();
        CHECK(again.state() == TrainRun::State::Stopping && until(again) && again.state() == TrainRun::State::Stopped && TrainRun::canContinue(output));
        CHECK(RemoteTraining::recordIn(output)["job"].toString() == job);
        // It goes on there, whatever is chosen now.
        comeBack();
        setup.python = python;
        setup.arguments = QStringList{"--steps", QString::number(again.progress().step + 2), "--resume"};
        const int before = again.progress().step;
        CHECK(again.start(setup, &error) && until(again) && again.state() == TrainRun::State::Done && again.progress().loss.size() == 2 && again.progress().loss.first().x() == before + 1);
        goThere();
    }
    // One that is begun with a model of the round before, which lies here.
    {
        setup.python = TrainRun::findPython(true);
        setup.arguments = QStringList{"--steps", "2", "--start-from", output + "/best.pt"};
        TrainRun run;
        CHECK(run.start(setup, &error) && until(run) && run.state() == TrainRun::State::Done && run.log().contains("begins with best of all"));
    }
    // One that fails says why.
    {
        write(data + "/fail.txt", "x");
        setup.arguments = QStringList{"--steps", "1"};
        TrainRun run;
        CHECK(run.start(setup, &error) && until(run) && run.state() == TrainRun::State::Failed && run.error().contains("not enough memory"));
        QFile::remove(data + "/fail.txt");
    }
    // Killed at once.
    {
        setup.arguments = QStringList{"--steps", "400"};
        TrainRun run;
        CHECK(run.start(setup, &error) && waitFor([&] { return run.progress().step >= 1; }, 60000));
        // A new version does not come in the middle of a training.
        if (!g_home.isEmpty())
            CHECK(QProcess::execute(QCoreApplication::applicationFilePath(), {"--helper-stop"}) == 5);
        run.kill();
        CHECK(until(run) && run.state() == TrainRun::State::Stopped);
    }
    // The answer to "begin" gets lost: it is found again, by this window or the next one.
    const auto stage = [&output] { return RemoteTraining::recordIn(output)["stage"].toString(); };
    const auto atWork = [&output] {
        RemoteAnswer look;
        away([&] { look = theLink()->call({{"op", "train.look"}, {"job", RemoteTraining::recordIn(output)["job"]}, {"log", 0}}); });
        return look.ok && look.data["running"].toBool();
    };
    {
        setup.arguments = QStringList{"--steps", "300"};
        RemoteTraining::s_loseAnswer = true;
        auto run = std::make_unique<TrainRun>();
        CHECK(run->start(setup, &error) && waitFor([&] { return run->progress().step >= 1; }, 60000) && stage() == "running");
        RemoteTraining::s_loseAnswer = false;
        run.reset();
        // Nor is it disturbed by one that begins the same anew: the data that it reads stays.
        const QJsonObject record = RemoteTraining::recordIn(output);
        QJsonObject forgotten = record;
        forgotten["stage"] = "stopped";
        write(output + "/train_run.json", QJsonDocument(forgotten).toJson());
        TrainRun second;
        CHECK(second.start(setup, &error) && until(second) && second.state() == TrainRun::State::Failed && second.error().contains("at work"));
        CHECK(atWork() && stage() == "running" && RemoteTraining::recordIn(output)["begun"] == record["begun"]);
        TrainRun third;
        CHECK(third.attach(output) && third.isActive() && waitFor([&] { return third.progress().step >= 2; }, 60000));
        third.kill();
        CHECK(until(third) && !atWork());
    }
    // It never got there: that is said, and what was made there before is not taken for its result.
    {
        QJsonObject record = RemoteTraining::recordIn(output);
        record["stage"] = "starting";
        record["begun"] = "never";
        record.remove("asked");
        write(output + "/train_run.json", QJsonDocument(record).toJson());
        TrainRun run;
        CHECK(run.attach(output) && until(run) && run.error().contains("Start it again") && stage() == "sending");
    }
    // Stopped while it begins: nothing goes on there unseen.
    {
        setup.arguments = QStringList{"--steps", "400"};
        TrainRun run;
        CHECK(run.start(setup, &error) && waitFor([&] { return stage() == "starting" || stage() == "running"; }, 60000));
        run.kill();
        CHECK(until(run));
        CHECK(waitFor([&] { return !atWork(); }, 30000));
        QTest::qWait(500);
        CHECK(!atWork());
    }
#ifdef Q_OS_WIN
    // The model cannot take the place of one that is in use: that is said, and it is fetched later.
    {
        setup.arguments = QStringList{"--steps", "1"};
        write(output + "/model.onnx", "the old one");
        QFile inUse(output + "/model.onnx");
        CHECK(inUse.open(QIODevice::ReadOnly));
        TrainRun run;
        CHECK(run.start(setup, &error) && until(run) && run.state() == TrainRun::State::Failed && run.error().contains("model.onnx") && stage() == "running");
        inUse.close();
        CHECK(contentOf(output + "/model.onnx") == "the old one");
        TrainRun again;
        CHECK(again.attach(output) && until(again) && again.state() == TrainRun::State::Done && stage() == "fetched" && contentOf(output + "/model.onnx").startsWith("modelmodel"));
    }
#endif
    // The making of a Python there, without installing anything.
    {
        RemoteAnswer made, look;
        away([&] {
            made = theLink()->call({{"op", "train.environment"}, {"detectors", false}, {"dry", true}});
            for (int i = 0; i < 240 && made.ok; ++i) {
                look = theLink()->call({{"op", "train.look"}, {"job", made.data["job"]}, {"log", 0}});
                if (!look.ok || !look.data["running"].toBool())
                    break;
                QThread::msleep(500);
            }
        });
        CHECK(made.ok && look.ok && look.parts.value(0).contains("\"event\": \"done\""));
        if (!look.parts.value(0).contains("\"done\""))
            std::printf("     %s %s\n     %s\n", qPrintable(made.error), look.parts.value(0).constData(), look.parts.value(1).right(600).constData());
        if (!g_home.isEmpty())
            CHECK(QFile::exists(g_home + "/user/training-env/made-by-helper.txt"));
    }
    comeBack();
    // A training of this computer is not gone on with over there.
    {
        const QString local = root + "/local out";
        write(local + "/train_run.json", R"({"pid": 0, "started": "2020-01-01T00:00:00"})");
        setup.output = local;
        setup.python = "remote:computer-1";
        setup.arguments = QStringList{"--resume"};
        TrainRun run;
        CHECK(!run.start(setup, &error) && error.contains("this computer"));
    }
}

#include "disk.inc"
#include "parts.inc"
#include "pythons.inc"
#include "downloads.inc"

// ---- servers there ----------------------------------------------------------------------------------

static void testTunnel()
{
    Part part("a chat server there");
    // It listens on "that computer" only.
    QTcpServer server;
    CHECK(server.listen(QHostAddress::LocalHost));
    int asked = 0;
    QByteArray body;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        QTcpSocket *socket = server.nextPendingConnection();
        auto *got = new QByteArray;
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, got] {
            *got += socket->readAll();
            const qsizetype end = got->indexOf("\r\n\r\n");
            if (end < 0)
                return;
            static const QRegularExpression length("content-length: (\\d+)", QRegularExpression::CaseInsensitiveOption);
            const qint64 wanted = length.match(QString::fromLatin1(got->left(end))).captured(1).toLongLong();
            if (got->size() - end - 4 < wanted)
                return;
            ++asked;
            body = got->mid(end + 4);
            const QByteArray reply = got->startsWith("GET") ? QByteArray(R"({"data": [{"id": "qwen3-vl:32b"}]})")
                                                            : QByteArray(R"({"choices": [{"message": {"content": "A red ball."}, "finish_reason": "stop"}]})");
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(reply.size()) + "\r\n\r\n" + reply);
            got->clear();
        });
        QObject::connect(socket, &QObject::destroyed, socket, [got] { delete got; });
    });

    ChatServer::Settings settings;
    settings.url = RemoteTunnel::urlFor("computer-1", server.serverPort(), "/v1").toString();
    settings.model = "qwen3-vl:32b";
    CHECK(ChatServer::mayAsk(settings));
    ChatServer chat;
    QStringList models;
    QString error = "?";
    chat.listModels(settings, [&](const QStringList &list, const QString &why) { models = list; error = why; });
    CHECK(waitFor([&] { return error != "?"; }, 20000) && models == QStringList{"qwen3-vl:32b"} && error.isEmpty());
    if (!error.isEmpty())
        std::printf("     %s\n", qPrintable(error));
    // Several at once, each with an image of some hundred kilobytes.
    int answered = 0;
    for (int i = 0; i < 5; ++i) {
        ChatServer::Request request;
        request.prompt = "What is this?";
        request.images << picture(i, QSize(1280, 960));
        chat.ask(settings, request, [&](const ChatServer::Answer &answer) { answered += answer.ok() && answer.text == "A red ball." ? 1 : 0; });
    }
    CHECK(waitFor([&] { return answered == 5; }, 30000) && asked == 6 && body.size() > 20000);
    // A port where nobody is.
    server.close();
    ChatServer::Answer none;
    bool over = false;
    ChatServer::Settings nobody = settings;
    QTcpServer gone;
    CHECK(gone.listen(QHostAddress::LocalHost));
    nobody.url = RemoteTunnel::urlFor("computer-1", gone.serverPort(), "/v1").toString();
    gone.close();
    ChatServer::s_waitMs = 10;
    chat.listModels(nobody, [&](const QStringList &, const QString &why) { none.error = why; over = true; });
    CHECK(waitFor([&] { return over; }, 40000) && !none.error.isEmpty());
    std::printf("     nobody there: %s\n", qPrintable(none.error));
}

// A trial for later, a connection without SSH: can Qt encrypt one with a certificate that was
// made on the spot, and can the other side be known by its fingerprint? Every system has
// another program for it below Qt.
static void testEncryption(const QString &root)
{
    Part part("a trial: an encrypted connection of our own");
    QString openssl = QStandardPaths::findExecutable("openssl");
#ifdef Q_OS_WIN
    if (openssl.isEmpty())
        openssl = QStandardPaths::findExecutable("openssl", {"C:/Program Files/Git/usr/bin", "C:/Program Files/Git/mingw64/bin"});
#endif
    std::printf("     Qt encrypts with: %s (%s)\n", qPrintable(QSslSocket::activeBackend()), qPrintable(QSslSocket::sslLibraryVersionString()));
    if (openssl.isEmpty() || !QSslSocket::supportsSsl()) {
        std::printf("   left out: no openssl to make a certificate with, or no encryption in this Qt\n");
        return;
    }
    const QString key = root + "/tls.key", certificate = root + "/tls.crt";
    QProcess make;
    make.start(openssl, {"req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "3650", "-subj", "/CN=PicAnnotate", "-keyout", key, "-out", certificate});
    CHECK(make.waitForFinished(60000) && QFile::exists(certificate));
    QFile keyFile(key);
    CHECK(keyFile.open(QIODevice::ReadOnly));
    QSslConfiguration mine = QSslConfiguration::defaultConfiguration();
    const QSslCertificate own = QSslCertificate::fromPath(certificate).value(0);
    mine.setLocalCertificate(own);
    mine.setPrivateKey(QSslKey(&keyFile, QSsl::Rsa));
    mine.setPeerVerifyMode(QSslSocket::VerifyNone);
    QSslServer server;
    server.setSslConfiguration(mine);
    CHECK(!own.isNull() && server.listen(QHostAddress::LocalHost));
    // newConnection() comes before the two have agreed, when there is nothing to take yet.
    QObject::connect(&server, &QTcpServer::pendingConnectionAvailable, &server, [&server] {
        while (QTcpSocket *socket = server.nextPendingConnection()) {
            const auto answer = [socket] { socket->write(socket->readAll()); };
            QObject::connect(socket, &QTcpSocket::readyRead, socket, answer);
            // By the time that it is told of, something may have come.
            if (socket->bytesAvailable() > 0)
                answer();
        }
    });
    // The user would carry this fingerprint from one computer to the other, inside the access key.
    const auto echo = [&](const QByteArray &fingerprint) {
        QSslSocket client;
        QSslConfiguration theirs = QSslConfiguration::defaultConfiguration();
        theirs.setPeerVerifyMode(QSslSocket::QueryPeer);       // nobody has signed it; we look ourselves
        client.setSslConfiguration(theirs);
        QByteArray back;
        bool stranger = false;
        QObject::connect(&client, &QSslSocket::sslErrors, &client, [&client](const QList<QSslError> &) { client.ignoreSslErrors(); });
        QObject::connect(&client, &QSslSocket::encrypted, &client, [&] {
            stranger = client.peerCertificate().digest(QCryptographicHash::Sha256) != fingerprint;
            if (stranger)
                client.abort();
            else
                client.write(QByteArray(3 << 20, 'e'));
        });
        QObject::connect(&client, &QSslSocket::readyRead, &client, [&] { back += client.readAll(); });
        client.connectToHostEncrypted("127.0.0.1", server.serverPort());
        waitFor([&] { return back.size() >= (3 << 20) || stranger; }, 20000);
        if (back.isEmpty() && !stranger)
            std::printf("     %s\n", qPrintable(client.errorString()));
        return back;
    };
    CHECK(echo(own.digest(QCryptographicHash::Sha256)) == QByteArray(3 << 20, 'e'));
    CHECK(echo(QByteArray(32, 'x')).isEmpty());
}

// ---- setting it up -----------------------------------------------------------------------------------

// A shell of this computer in the place of one there, in a home folder of its own.
static void shellHere(const QString &home, const QString &shell)
{
    QDir().mkpath(home);
    RemoteSetup::s_instead = [home, shell](QProcess *process, const RemoteComputer &, const QString &command) {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("HOME", home);
        environment.insert("USERPROFILE", QDir::toNativeSeparators(home));
        environment.insert("LOCALAPPDATA", QDir::toNativeSeparators(home + "/AppData/Local"));
        process->setProcessEnvironment(environment);
        process->setWorkingDirectory(home);
#ifdef Q_OS_WIN
        // As its SSH server starts them.
        if (shell == "powershell") {
            process->setProgram("powershell.exe");
            process->setNativeArguments("-NoProfile -c \"" + QString(command).replace("\"", "\\\"") + "\"");
        } else {
            process->setProgram("cmd.exe");
            process->setNativeArguments("/c \"" + command + "\"");
        }
#else
        process->setProgram("/bin/sh");
        process->setArguments({"-c", command});
#endif
    };
}

static void testSetup(const QString &root, const QString &shell)
{
    Part part(shell == "powershell" ? "setting it up, with PowerShell" : "setting it up");
    const QString home = root + "/home " + shell, package = root + "/package";
    shellHere(home, shell);
    RemoteComputer c;
    c.id = "computer-5";
    c.name = "Fresh";
    c.host = "fresh";
    QString error, code;
    CHECK(RemoteSetup::look(&c, &error, &code) && !c.isSetUp());
    if (!error.isEmpty())
        std::printf("     %s: %s\n", qPrintable(code), qPrintable(error));
#ifdef Q_OS_WIN
    CHECK(c.system == "windows" && c.shell == shell);
    const QString program = package + "/PicAnnotate.exe";
#else
    CHECK((c.system == "linux" || c.system == "mac") && c.shell == "sh");
    const QString program = package + "/bin/PicAnnotate";
#endif
    QDir().mkpath(QFileInfo(program).absolutePath());
    if (!QFile::exists(program))
        CHECK(QFile::copy(QCoreApplication::applicationFilePath(), program));
    write(package + "/models/a file with spaces.txt", "content");
    write(package + "/unins000.exe", "not this");
    int steps = 0;
    QString last;
    const auto progress = [&](const QString &text, double) { ++steps; last = text; return true; };
    CHECK(RemoteSetup::install(&c, package, progress, &error));
    if (!error.isEmpty())
        std::printf("     %s\n", qPrintable(error));
    CHECK(c.isSetUp() && c.version == APP_VERSION && c.program.contains("helper-app") && steps >= 3);
    const QString app = home + "/picannotate/helper-app";
    CHECK(contentOf(app + "/models/a file with spaces.txt") == "content" && !QFile::exists(home + "/picannotate/helper-app.new"));
    // Once more, over the one that is there; what is not in the new one goes.
    write(app + "/old.txt", "old");
    CHECK(RemoteSetup::install(&c, package, progress, &error) && !QFile::exists(app + "/old.txt") && c.isSetUp());
    // Cancelled before the end, the one before stays.
    write(package + "/models/large.bin", QByteArray(6 << 20, 'z'));
    RemoteComputer half = c;
    CHECK(!RemoteSetup::install(&half, package, [](const QString &text, double) { return !text.startsWith("Unpacking"); }, &error) && error.contains("Cancelled"));
    CHECK(QFile::exists(app + "/models/a file with spaces.txt") && !QFile::exists(app + "/models/large.bin"));
    QFile::remove(package + "/models/large.bin");
    // What is for another system is not even sent.
    write(root + "/PicAnnotate-0.1.0-mac-arm64.txt", "x");
    CHECK(!RemoteSetup::install(&half, root + "/PicAnnotate-0.1.0-mac-arm64.txt", {}, &error) && error.contains("needs the file"));
    write(home + "/picannotate/mine.txt", "mine");
    CHECK(RemoteSetup::uninstall(&c, true, &error) && !c.isSetUp() && !QFile::exists(app) && contentOf(home + "/picannotate/mine.txt") == "mine");
    CHECK(RemoteSetup::look(&c, &error, &code) && !c.isSetUp());
    RemoteSetup::s_instead = nullptr;
}

// ---- windows -----------------------------------------------------------------------------------------

static void testWindow()
{
    Part part("the window for computers");
    RemoteComputer other;
    other.name = "Laptop";
    other.host = "192.168.1.30";
    other = RemoteComputers::add(other);
    goThere();
    CHECK(waitFor([] { return theLink()->state() == RemoteLink::State::Ready; }, 30000));
    ComputersDialog dialog;
    dialog.show();
    auto *list = dialog.findChild<QListWidget *>("computersList");
    auto *place = dialog.findChild<QComboBox *>("workPlace");
    CHECK(list->count() == 2 && list->currentItem()->text() == "Workstation" && place->count() == 2 && place->currentText() == "Workstation");
    CHECK(dialog.findChild<QLabel *>("computerFacts")->text().contains(APP_VERSION));
    if (const QString shots = TestPaths::shots(); !shots.isEmpty())
        dialog.grab().save(shots + "/computers.png");
    list->setCurrentRow(1);
    CHECK(dialog.findChild<QLineEdit *>("computerHost")->text() == "192.168.1.30");
    // Before it was ever connected nobody knows its system: that is asked, as the way of the key
    // depends on it, and is not taken for known.
    QStringList terminals;
    ComputersDialog::s_terminal = [&terminals](const RemoteComputer &computer, bool allowKey, QString *) { terminals << computer.system + (allowKey ? " key" : ""); return true; };
    for (const char *wanted : {"Windows", "Linux or macOS", "Cancel"}) {
        QTimer answer;
        QObject::connect(&answer, &QTimer::timeout, &answer, [&answer, wanted] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box || box->objectName() != "whichSystem")
                return;
            answer.stop();
            for (QAbstractButton *button : box->buttons()) {
                if (button->text().remove('&') == QLatin1String(wanted))
                    button->click();
            }
        });
        answer.start(20);
        dialog.findChild<QPushButton *>("computerAllow")->click();
    }
    CHECK(terminals == QStringList({"windows key", "linux key"}) && RemoteComputers::byId(other.id).system.isEmpty());
    ComputersDialog::s_terminal = nullptr;
    // An address that cannot be one is not tried.
    dialog.findChild<QPushButton *>("computersAdd")->click();
    CHECK(!dialog.findChild<QLabel *>("computerFacts")->isVisible());     // nothing is known of it yet
    dialog.findChild<QLineEdit *>("computerHost")->setText("-oProxyCommand=x");
    dialog.findChild<QPushButton *>("computerTest")->click();
    CHECK(dialog.findChild<QLabel *>("computerState")->text().contains("not the name") && RemoteComputers::all().size() == 2);
    // "anna@ws" is taken apart.
    dialog.findChild<QLineEdit *>("computerHost")->setText("anna@");
    dialog.findChild<QPushButton *>("computerTest")->click();
    CHECK(RemoteComputers::all().size() == 2);
    if (const QString shots = TestPaths::shots(); !shots.isEmpty())
        dialog.grab().save(shots + "/computers_new.png");
    dialog.close();
    comeBack();
    RemoteComputers::remove(other.id);
}

// The main window's switch, the agents' tool, and SAM in the window while the work is there.
static void testMainWindow(const QString &root)
{
    Part part("the main window");
    PicAnnotate w;
    w.resize(1400, 900);
    w.show();
    auto *button = w.findChild<QToolButton *>("placeButton");
    CHECK(button && button->isVisible() && button->text().contains("This computer") && button->text().contains(ComputerFacts::name()));
    // Pictures of the bar in all its states, for people to look at.
    const auto bar = [&w](const char *name) {
        if (const QString shots = TestPaths::shots(); !shots.isEmpty()) {
            QTest::qWait(150);
            w.statusBar()->grab().save(shots + "/bar_" + name + ".png");
        }
    };
    bar("here");
    McpHost host(&w, false);
    int id = 0;
    const auto call = [&](const QString &tool, const QJsonObject &args) {
        QJsonObject out;
        bool answered = false;
        host.server()->handle({{"jsonrpc", "2.0"}, {"id", ++id}, {"method", "tools/call"}, {"params", QJsonObject{{"name", tool}, {"arguments", args}}}}, nullptr,
                              [&](const McpServer::Reply &reply) { out = reply.message["result"].toObject(); answered = true; });
        CHECK(waitFor([&answered] { return answered; }, 60000));
        return out;
    };
    host.server()->handle({{"jsonrpc", "2.0"}, {"id", 0}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}, {"clientInfo", QJsonObject{{"name", "robot"}}}}}}, nullptr,
                          [](const McpServer::Reply &) {});
    const auto computers = [&](const QJsonObject &args) { return call("computers", args)["structuredContent"].toObject()["computers"].toArray(); };
    QJsonArray list = computers({});
    CHECK(list.size() == 2 && list.at(0).toObject()["in_use"].toBool() && list.at(1).toObject()["name"].toString() == "Workstation" && !list.at(1).toObject()["in_use"].toBool());
    CHECK(call("computers", {{"use", "computer-8"}})["isError"].toBool() && !WorkPlace::isAway());
    list = computers({{"use", "computer-1"}});
    CHECK(list.at(1).toObject()["in_use"].toBool() && WorkPlace::computerId() == "computer-1");
    CHECK(waitFor([&] { return button->text().contains("Workstation") && theLink()->state() == RemoteLink::State::Ready; }, 30000));
    CHECK(call("list_models", {})["structuredContent"].toObject()["computer"].toString() == "Workstation");
    if (const QString shots = TestPaths::shots(); !shots.isEmpty())
        w.grab().save(shots + "/remote_window.png");
    bar("there");
    Activity::instance().say("test", "D-FINE, image 12 of 400");
    auto *doing = w.findChild<ShortLabel *>("doingNow");
    CHECK(doing->isVisible());
    // Nothing of it is cut off, also in a window that is not wide.
    w.resize(1000, 700);
    CHECK(waitFor([&] { return doing->width() >= doing->sizeHint().width() && button->width() >= button->fontMetrics().horizontalAdvance(button->text()) + 28; }, 3000));
    if (button->width() < button->sizeHint().width() || doing->width() < doing->sizeHint().width())
        std::printf("     %d of %d and %d of %d in %d\n", doing->width(), doing->sizeHint().width(), button->width(), button->sizeHint().width(), w.statusBar()->width());
    bar("working");
    Activity::instance().say("test", QString());
    CHECK(!w.findChild<ShortLabel *>("doingNow")->isVisible());
    // The menu offers both, and the one in use is ticked.
    emit button->menu()->aboutToShow();
    QStringList names, ticked;
    for (const QAction *action : button->menu()->actions()) {
        if (action->isCheckable())
            names << action->text();
        if (action->isChecked())
            ticked << action->text();
    }
    CHECK(names.size() == 2 && names[0].startsWith("This computer, " + ComputerFacts::name()) && ticked.size() == 1 && ticked[0].startsWith("Workstation"));
    // The other computer goes away; the window says so, and comes back by itself.
    theLink()->disconnectNow();
    CHECK(waitFor([&] { return theLink()->state() != RemoteLink::State::Ready; }, 5000));
    bar("gone");
    theLink()->connectNow();
    CHECK(waitFor([&] { return theLink()->state() == RemoteLink::State::Ready; }, 30000));
    // The training window says with which Python: there is one there, or how to get one.
    // Images that lie there, opened by an agent. Its labels are kept on both computers.
    const QString native = QFileInfo(root).canonicalFilePath() + "/in the window", there = RemoteDisk::pathFor("computer-1", native);
    QDir().mkpath(native);
    for (int i = 0; i < 3; ++i)
        CHECK(picture(i + 80).save(native + QStringLiteral("/w%1.jpg").arg(i), "JPG", 90));
    write(native + "/labels.json", "somebody else's");
    McpAccess::setAllowedFolders({root});
    CHECK(call("open_source", {{"path", there}})["isError"].toBool() && call("browse_folder", {{"path", there}})["isError"].toBool());
    McpAccess::setAllowedFolders({root, there});
    CHECK(call("browse_folder", {{"path", there}})["structuredContent"].toObject()["entries"].toArray().size() == 4);
    const QJsonObject opened = call("open_source", {{"path", there}});
    CHECK(!opened["isError"].toBool());
    if (opened["isError"].toBool())
        std::printf("     %s\n", QJsonDocument(opened).toJson(QJsonDocument::Compact).left(400).constData());
    const QString mine = root + "/labels.json";
    const auto save = [&] { return !call("save_project", {{"path", mine}, {"overwrite", true}})["isError"].toBool(); };
    // One of that name is there already, and stays.
    CHECK(save() && waitFor([&] { return QFile::exists(native + "/labels (2).json"); }, 20000) && contentOf(native + "/labels.json") == "somebody else's");
    const auto known = [&] { QSettings settings; settings.beginGroup("projectCopies"); return settings.allKeys().isEmpty() ? QStringList() : settings.value(settings.allKeys().first()).toStringList(); };
    CHECK(waitFor([&] { return known().size() == 2 && known().at(0) == there + "/labels (2).json" && !known().at(1).isEmpty(); }, 10000));
    // The next save renews it.
    const QByteArray first = contentOf(native + "/labels (2).json");
    QFile::remove(native + "/labels (2).json");
    CHECK(save() && waitFor([&] { return contentOf(native + "/labels (2).json").size() == first.size(); }, 20000));
    const QStringList stamp = known();
    QTest::qWait(50);
    // Somebody works on the copy: it is left as it is, and a new one is made beside it.
    waitFor([&] { return known() != stamp; }, 1000);
    write(native + "/labels (2).json", "worked on over there");
    CHECK(save() && waitFor([&] { return QFile::exists(native + "/labels (3).json"); }, 20000) && contentOf(native + "/labels (2).json") == "worked on over there");
    CHECK(waitFor([&] { return known().value(0) == there + "/labels (3).json"; }, 10000));

    // The line breaks: another image is waited for on the canvas, not by the window.
    const QString more = QFileInfo(root).canonicalFilePath() + "/more in the window";
    QDir().mkpath(more);
    for (int i = 0; i < 9; ++i)
        CHECK(picture(i + 30).save(more + QStringLiteral("/m%1.jpg").arg(i), "JPG", 90));
    McpAccess::setAllowedFolders({root, there, RemoteDisk::pathFor("computer-1", more)});
    // Made just now, and the folder above was listed a moment ago.
    RemoteDisk::forget(RemoteDisk::pathFor("computer-1", QFileInfo(more).absolutePath()));
    const QJsonObject openedThere = call("open_source", {{"path", RemoteDisk::pathFor("computer-1", more)}, {"discard_unsaved", true}});
    CHECK(!openedThere["isError"].toBool());
    if (openedThere["isError"].toBool())
        std::printf("     %s\n", QJsonDocument(openedThere).toJson(QJsonDocument::Compact).left(600).constData());
    auto *canvas = w.findChild<AnnotationGraphicsView *>("graphicsView");
    const auto waiting = [&w] { const auto *note = w.findChild<QLabel *>("imageIsComing"); return note && note->isVisible() && note->text().contains("Workstation"); };
    CHECK(canvas && !canvas->displayedImage().isNull() && !waiting());
    const auto instead = RemoteLink::s_instead;
    RemoteLink::s_instead = [](const RemoteComputer &) { return QStringList{QStringLiteral("no-such-program")}; };
    theLink()->disconnectNow();
    CHECK(waitFor([&] { return theLink()->state() != RemoteLink::State::Ready; }, 5000));
    QElapsedTimer clock;
    clock.start();
    // As a click does it; an agent is refused while nobody can say whether the folder is allowed.
    CHECK(QMetaObject::invokeMethod(&w, "onFrameRequested", Q_ARG(int, 7)));
    const qint64 took = clock.elapsed();
    CHECK(waiting() && canvas->displayedImage().isNull() && took < 5000);
    // An agent hears what the matter is, and not that it may not use it.
    const QJsonObject broken = call("get_annotations", {{"frames", QJsonArray{1}}});
    CHECK(broken["isError"].toBool() && QJsonDocument(broken).toJson().contains("connecting again") && QJsonDocument(broken).toJson().contains("Workstation"));
    std::printf("     the window went on after %lld ms\n", took);
    if (const QString shots = TestPaths::shots(); !shots.isEmpty())
        w.grab().save(shots + "/remote_waiting.png");
    RemoteLink::s_instead = instead;
    // One that is just failing swallows the next.
    CHECK(waitFor([] { return theLink()->state() != RemoteLink::State::Connecting; }, 10000));
    theLink()->connectNow();
    CHECK(waitFor([&] { return !waiting() && canvas->displayedImage().size() == QSize(640, 480); }, 30000));
    call("computers", {{"use", "this_computer"}});
    CHECK(!WorkPlace::isAway() && button->text().contains("This computer") && button->text().contains(ComputerFacts::name()));
}

static void testEnd()
{
    Part part("the end");
    // Somebody waits for an answer while the program closes.
    goThere();
    std::atomic_bool over{false};
    RemoteAnswer answer;
    QThread *thread = QThread::create([&] {
        // Never finished: nobody answers at this port, and the connection is cut below.
        while (!over) {
            answer = theLink() ? theLink()->call({{"op", "hello"}}) : RemoteAnswer();
            if (!answer.ok && answer.code == "closing")
                break;
            if (!theLink())
                break;
        }
    });
    thread->start();
    QTest::qWait(300);
    QElapsedTimer clock;
    clock.start();
    WorkPlace::instance().shutDown();
    CHECK(thread->wait(10000) && clock.elapsed() < 9000);
    over = true;
    delete thread;
    // All that the helper kept goes, and the Python that it made.
    CHECK(QProcess::execute(QCoreApplication::applicationFilePath(), {"--helper-forget", "everything"}) == 0);
    CHECK(!QFile::exists(g_home + "/user/training-env"));
}

// The other computer downloads a model by itself. Needs the internet, so only where a build
// of GitHub's runs.
static void testFetch()
{
    Part part("a model that is downloaded there");
    goThere();
    const QString id = "sam2.1-tiny-decoder";
    QString error;
    CHECK(waitFor([] { return theLink()->state() == RemoteLink::State::Ready; }, 60000));
    ModelDownload *download = ModelManager::instance().startDownload(id, &error);
    CHECK(download != nullptr);
    bool over = false, good = false;
    qint64 most = 0;
    if (download) {
        QObject::connect(download, &ModelDownload::progress, qApp, [&](qint64 received, qint64) { most = std::max(most, received); });
        QObject::connect(download, &ModelDownload::finished, qApp, [&](bool ok, const QString &why) { good = ok; error = why; over = true; });
    }
    CHECK(waitFor([&] { return over; }, 240000) && good && most > 100000);
    if (!good)
        std::printf("     %s\n", qPrintable(error));
    CHECK(waitFor([&] { return WorkPlace::modelsThere().contains(id); }, 20000));
    if (!WorkPlace::modelsThere().contains(id))
        std::printf("     there: %s\n", qPrintable(WorkPlace::modelsThere().values().join(' ')));
    CHECK(ModelManager::instance().isUsable(id));
    comeBack();
}

// ---- through a real server ------------------------------------------------------------------------------

static int throughSsh(const QString &host, const QString &package, const QString &root, bool everything)
{
    std::printf("=== through SSH to %s\n", qPrintable(host));
    RemoteComputer c;
    c.name = "The other one";
    c.host = host;
    c = RemoteComputers::add(c);
    QString error, code;
    CHECK(RemoteSetup::look(&c, &error, &code));
    std::printf("     system %s, shell %s, program %s %s\n     %s\n", qPrintable(c.system), qPrintable(c.shell), qPrintable(c.program), qPrintable(c.version), qPrintable(error));
    {
        Part part("sending PicAnnotate");
        QString last;
        CHECK(RemoteSetup::install(&c, package, [&last](const QString &text, double) { last = text; return true; }, &error));
        std::printf("     %s: %s %s\n     %s\n", qPrintable(last), qPrintable(c.program), qPrintable(c.version), qPrintable(error));
    }
    RemoteComputers::save(c);
    if (!c.isSetUp())
        return 1;
    {
        Part part("the helper there");
        RemoteAnswer hello;
        away([&] { hello = theLink()->call({{"op", "hello"}}, {}, 60000); });
        CHECK(hello.ok);
        std::printf("     %s %s\n", QJsonDocument(hello.data).toJson(QJsonDocument::Compact).constData(), qPrintable(hello.error));
        // It lives on without the connection.
        theLink()->disconnectNow();
        QTest::qWait(3000);
        QElapsedTimer clock;
        clock.start();
        away([&] { hello = theLink()->call({{"op", "hello"}}, {}, 60000); });
        CHECK(hello.ok);
        std::printf("     again in %lld ms\n", clock.elapsed());
#ifdef Q_OS_WIN
        CHECK(hello.data["session"].toInt() != 0);     // with the person at the screen
#endif
    }
    if (everything) {
        testFiles(root);
        testTinyModels(root);
        testTraining(root);
        testTunnel();
        testFetch();
        testDisk(root);
        testProjectThere(root);
        testImagesThereModelHere(root);
        testParts(root);
        testPartsInTruth(root);
    }
    {
        Part part("taking it away");
        theLink()->disconnectNow();
        QTest::qWait(500);
        CHECK(RemoteSetup::uninstall(&c, true, &error) && !c.isSetUp());
        if (!error.isEmpty())
            std::printf("     %s\n", qPrintable(error));
        CHECK(RemoteSetup::look(&c, &error, &code) && !c.program.contains("helper-app"));
    }
    WorkPlace::instance().shutDown();
    return 0;
}

int main(int argc, char **argv)
{
    // The same program is also the one on the other computer, with settings and folders of its own.
    QByteArray wish;
    for (int i = 1; i < argc; ++i) {
        if (QByteArray(argv[i]).startsWith("--"))
            wish = argv[i];
    }
    if (wish.startsWith("--helper") || wish == "--version") {
        QCoreApplication app(argc, argv);
        QCoreApplication::setOrganizationName("PicAnnotateTests");
        QCoreApplication::setApplicationName("RemoteHelper" + qEnvironmentVariable("PICANNOTATE_TEST_NAME"));
        if (wish == "--version") {
            std::printf("PicAnnotate %s, Qt %s\ncard: Test Card\nhelper: %d\n", APP_VERSION, qVersion(), RemoteWire::kProtocol);
            return 0;
        }
        // Models of this computer would be found there too; nothing would have to be sent.
        qunsetenv("PICANNOTATE_MODELS");
        // The Python that is given to the tests is the one for training there.
        if (qEnvironmentVariableIsSet("PYTHON")) {
            qputenv("PICANNOTATE_DETECTOR_PYTHON", qgetenv("PYTHON"));
            qputenv("PICANNOTATE_PYTHON", qgetenv("PYTHON"));
        }
        return wish == "--helper-connect" ? runRelay() : wish == "--helper-stop" ? runHelperStop() : wish == "--helper-forget" ? runHelperForget(app.arguments().contains("everything")) : runHelper();
    }

    watchForCrashes();
#ifdef Q_OS_WIN
    // As where PicAnnotate is installed; here OpenSSL may lie around, which behaves otherwise.
    QSslSocket::setActiveBackend(QStringLiteral("schannel"));
#endif
    QApplication app(argc, argv);
    QApplication::setOrganizationName("PicAnnotateTests");
    // Parts of the tests that run side by side have helpers of their own.
    qputenv("PICANNOTATE_TEST_NAME", app.arguments().value(1).toUtf8());
    QApplication::setApplicationName("RemoteWindow" + app.arguments().value(1));
    QSettings().clear();
    RemoteDisk::install();
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    QTemporaryDir folder;
    const QString root = folder.path();
    RemoteTraining::s_askMs = 200;
    if (const QString how = app.arguments().value(1); how == "ssh" || how == "installer") {
        throughSsh(app.arguments().value(2), app.arguments().value(3), root, how == "ssh");
        std::printf("%d checks, %d failures\n", g_checks, g_failures);
        return g_failures ? 1 : 0;
    }
    qputenv("PICANNOTATE_HOME", (root + "/user").toUtf8());
    const QStringList only = app.arguments().mid(1);
    const auto wanted = [&only](const char *name) { return only.isEmpty() || only.contains(QLatin1String(name)); };

    testWire();
    testCommands();
    testKeys(root);
    testComputers();
    testCodec();
    testImages(root);
    if (wanted("setup"))
        testEncryption(root);
    if (wanted("setup")) {
        qputenv("PICANNOTATE_TEST_PLAIN_HELPER", "1");
        testSetup(root, "cmd");
#ifdef Q_OS_WIN
        testSetup(root, "powershell");
#endif
    }
    otherComputer(root);
    QProcess::execute(QCoreApplication::applicationFilePath(), {"--helper-forget"});    // of a run that was ended
    testConnection();
    testFiles(root);
    testComingBack(root);
    if (only.contains("speed"))
        testSpeed(root);
    if (wanted("models")) {
        testTinyModels(root);
        testDetectors(root);
        testRun(root);
    }
    if (wanted("training"))
        testTraining(root);
    if (wanted("servers"))
        testTunnel();
    if (wanted("disk")) {
        testProtection(root);
        testDisk(root);
        testChooser(root);
        testProjectThere(root);
        testImagesThereModelHere(root);
        testLateImages(root);
    }
    if (wanted("parts")) {
        testPartWords();
        testWeb();
        testDownloads(root);
        testParts(root);
        testPartsWindow();
    }
    if (wanted("pythons")) {
        testInstalledCuda();
        testPythons();
    }
    if (wanted("window")) {
        testWindow();
        testMainWindow(root);
    }
    testEnd();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
