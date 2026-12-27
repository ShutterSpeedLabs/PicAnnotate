// Recordings: reading, seeing, marking, writing down by a played speech server, files in and
// out, and speaking instead of typing.
#include "ai/transcriber.h"
#include "io/soundexport.h"
#include "io/soundsamples.h"
#define private public
#include "ui/dictation.h"
#include "ui/soundview.h"
#include "ui/soundwindow.h"
#undef private

#include <QPointer>
#include <QProcess>


// Tones of 440 and 3000 Hz with silence between: 0.5 to 1.5, 2.5 to 3, 4 to 5 seconds.
static SoundSamples tones(double seconds = 6.0)
{
    SoundSamples out;
    out.values.resize(int(seconds * SoundSamples::kRate));
    for (int i = 0; i < out.values.size(); ++i) {
        const double t = double(i) / SoundSamples::kRate;
        const bool low = t >= 0.5 && t < 1.5, high = (t >= 2.5 && t < 3.0) || (t >= 4.0 && t < 5.0);
        out.values[i] = qint16((low || high ? 12000 * std::sin(2 * M_PI * (low ? 440 : 3000) * t) : 0) + (i * 7919 % 41) - 20);
    }
    return out;
}

static void testSamples(const QString &tmp)
{
    std::printf("-- recordings: numbers and pictures\n");
    const SoundSamples sound = tones();
    QString error;
    const SoundSamples again = SoundSamples::fromWav(sound.wav(), &error);
    CHECK(error.isEmpty() && again.values == sound.values);
    CHECK(SoundSamples::fromWav(sound.wav(1.0, 2.0), &error).values == sound.values.mid(16000, 16000) && SoundSamples::fromWav("RIFFxxxxWAVE", &error).isEmpty() && !error.isEmpty());
    // Two channels of 24 bits at 48 kHz become one at 16.
    QByteArray wide("RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0\x80\xBB\0\0\0\x65\x04\0\x06\0\x18\0data\0\0\0\0", 44);
    QByteArray body;
    for (int i = 0; i < 48000; ++i) {
        const int value = int(4000000 * std::sin(2 * M_PI * 440 * i / 48000.0));
        for (int c = 0; c < 2; ++c) { body += char(value & 255); body += char((value >> 8) & 255); body += char((value >> 16) & 255); }
    }
    qToLittleEndian<quint32>(quint32(body.size()), wide.data() + 40);
    error.clear();
    const SoundSamples narrow = SoundSamples::fromWav(wide + body, &error);
    CHECK(error.isEmpty() && std::abs(narrow.values.size() - 16000) <= 1 && *std::max_element(narrow.values.begin(), narrow.values.end()) > 14500 && *std::max_element(narrow.values.begin(), narrow.values.end()) < 16500);
    const QVector<QPair<double, double>> loud = sound.loudParts();
    CHECK(loud.size() == 3 && std::abs(loud[0].first - 0.5) < 0.12 && std::abs(loud[0].second - 1.5) < 0.15 && std::abs(loud[2].first - 4.0) < 0.12);
    const QImage picture = sound.spectrogram(0, 6, QSize(600, 160));
    const auto bright = [&](double t, double hertz) { return qGray(picture.pixel(int(t / 6 * 600), std::clamp(159 - int(hertz / 8000 * 160), 0, 159))); };
    CHECK(picture.size() == QSize(600, 160) && bright(1.0, 440) > bright(1.0, 3000) + 60 && bright(4.5, 3000) > bright(4.5, 440) + 60 && bright(3.5, 3000) < 80);
    const auto outline = sound.outline(0, 6, 60);
    CHECK(outline.size() == 60 && outline[10].second > 0.3f && outline[20].second < 0.01f);

    // Through Qt, when this build has it: the same file with another name is no plain WAV to us.
    QFile file(tmp + "/tone.wav");
    CHECK(file.open(QIODevice::WriteOnly) && file.write(sound.wav()) > 0);
    file.close();
    SoundLoader loader;
    SoundSamples loaded;
    bool there = false;
    QObject::connect(&loader, &SoundLoader::loaded, &loader, [&](const SoundSamples &samples, const QString &why) { loaded = samples; error = why; there = true; });
    loader.load(file.fileName());
    CHECK(QTest::qWaitFor([&there] { return there; }, 10000) && loaded.values == sound.values);
    there = false;
    loader.load(tmp + "/nothing.mp3");
    CHECK(QTest::qWaitFor([&there] { return there; }, 10000) && !error.isEmpty());
    // A damaged one: the answer comes after load() has returned, and it does come.
    { QFile bad(tmp + "/damaged.mp3"); CHECK(bad.open(QIODevice::WriteOnly) && bad.write(QByteArray(5000, 'x')) == 5000); }
    there = false;
    loader.load(tmp + "/damaged.mp3");
    CHECK(!there && QTest::qWaitFor([&there] { return there; }, 10000) && !error.isEmpty());
    // An MP3 that ffmpeg made, where there is one.
    QProcess ffmpeg;
    ffmpeg.start("ffmpeg", {"-y", "-loglevel", "error", "-i", file.fileName(), tmp + "/tone.mp3"});
    if (ffmpeg.waitForFinished(20000) && ffmpeg.exitCode() == 0 && SoundLoader::canDecode()) {
        there = false;
        loader.load(tmp + "/tone.mp3");
        CHECK(QTest::qWaitFor([&there] { return there; }, 20000));
        std::printf("     an MP3: %.2f s %s\n", loaded.seconds(), qPrintable(error));
        CHECK(std::abs(loaded.seconds() - 6.0) < 0.2 && loaded.loudParts().size() == 3);
    } else {
        std::printf("     MP3 left out: no ffmpeg here to make one\n");
    }
}

static void testSoundFiles(const QString &tmp)
{
    std::printf("-- labels of recordings, in and out\n");
    const QString folder = tmp + "/sounds";
    QDir().mkpath(folder + "/hall");
    for (const char *name : {"a.wav", "b.wav", "hall/a.wav", "c.wav"}) {
        QFile file(folder + '/' + name);
        CHECK(file.open(QIODevice::WriteOnly));
        file.write(tones().wav());
    }
    SoundProject project;
    QString error;
    CHECK(!project.openFolder(tmp + "/versions", &error) && !error.isEmpty());
    CHECK(project.openFolder(folder, &error) && project.count() == 4 && project.file(3).name == "hall/a.wav");
    const int horn = project.classes().addClass("horn", Qt::red);
    project.classes().setClassFields(horn, {ClassField{"far", ClassField::Kind::YesNo, {}, false, {}}});
    const auto mark = [&](double from, double to, int lane, int label, const QString &who, const QString &text, bool draft = false) {
        SoundMark one;
        one.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        one.from = from; one.to = to; one.lane = lane; one.labelId = label; one.speaker = who; one.text = text;
        if (draft) one.origin = TextOrigin::fromModel("whisper");
        return one;
    };
    for (int i : {0, 1, 3}) {
        SoundFile file = project.file(i);
        file.marks = {mark(0.5, 1.5, 0, -1, "Ann", QString("Hello, \"you\" %1.").arg(i)), mark(2.5, 3.0, 1, horn, {}, {}), mark(4.0, 5.0, 0, -1, "Bo B", "a draft", true)};
        file.marks[1].fields = {{"far", true}};
        file.classes = QStringList{"street"};
        file.done = i == 0;
        file.sort();
        project.setFile(i, file);
    }
    project.setFileClasses({"street", "hall"});
    CHECK(project.save(tmp + "/sound.json", &error) && SoundProject::isSoundProject(tmp + "/sound.json") && !SoundProject::isSoundProject(folder + "/a.wav"));
    SoundProject again;
    CHECK(again.load(tmp + "/sound.json", &error) && again.count() == 4 && again.file(0) == project.file(0) && again.file(3).marks[2].origin.isDraft() && again.speakers() == QStringList({"Ann", "Bo B"}) && again.fileClasses().size() == 2);
    // A recording that came later, and one that is gone but has labels.
    CHECK(QFile::rename(folder + "/b.wav", folder + "/d.wav") && again.load(tmp + "/sound.json", &error) && again.count() == 5 && again.indexOf("d.wav") >= 0 && again.file(again.indexOf("b.wav")).marks.size() == 3);
    CHECK(QFile::rename(folder + "/d.wav", folder + "/b.wav"));

    using namespace SoundExport;
    bool ok = false;
    CHECK(clock(3723.4567) == "01:02:03.457" && std::abs(seconds("01:02:03,457", &ok) - 3723.457) < 1e-9 && ok && !(seconds("x", &ok), ok));
    const auto text = [](const QString &path) { QFile f(path); return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString(); };
    for (const FormatInfo &one : formats()) {
        Options options;
        options.folder = tmp + "/soundout/" + one.id;
        options.validation = 0.34;
        const IoReport report = save(project, one.format, options);
        if (!report.ok) std::printf("   %s: %s\n", qPrintable(one.id), qPrintable(report.error));
        CHECK(report.ok && report.frames == 3 && report.notes.size() == (one.format == Format::Rttm ? 0 : 1));
    }
    const QString tsv = text(tmp + "/soundout/cvat/annotations.tsv");
    CHECK(tsv.startsWith("id\tfilename\tsubset\tstart\tstop\tlabel\tsource\tscore\ttranscript\tspeaker\tfar\n1\ta.wav\tdefault\t00:00:00.500\t00:00:01.500\tspeech\tmanual\t1\tHello, \"you\" 0.\tAnn\t\n") && tsv.count('\n') == 10 && tsv.contains("\thorn\t") && !tsv.contains("a draft"));
    CHECK(text(tmp + "/soundout/srt/a.srt") == "1\n00:00:00,500 --> 00:00:01,500\nAnn: Hello, \"you\" 0.\n\n" && QFile::exists(tmp + "/soundout/srt/hall_a.srt"));
    CHECK(text(tmp + "/soundout/rttm/speakers.rttm").startsWith("SPEAKER a 1 0.500 1.000 <NA> <NA> Ann <NA> <NA>\nSPEAKER a 1 4.000 1.000 <NA> <NA> Bo_B"));
    CHECK(text(tmp + "/soundout/audacity/a.txt").startsWith("0.500000\t1.500000\tAnn: Hello, \"you\" 0.\n2.500000\t3.000000\thorn\n"));
    int cut = 0;
    for (const char *part : {"train", "validation"}) cut += int(QDir(tmp + "/soundout/speech/" + part).entryList({"*.wav"}).size());
    CHECK(cut == 3 && QDir(tmp + "/soundout/speech/validation").entryList({"*.wav"}).size() == 1);
    { QFile f(tmp + "/soundout/speech/train/" + QDir(tmp + "/soundout/speech/train").entryList({"*.wav"}).first()); CHECK(f.open(QIODevice::ReadOnly) && std::abs(SoundSamples::fromWav(f.readAll(), &error).seconds() - 1.0) < 0.001); }
    CHECK(text(tmp + "/soundout/speech/train/metadata.csv").contains("\"Hello, \"\"you\"\""));
    // One damaged recording is said, and does not hold up the others for ever.
    {
        const QString some = tmp + "/some damaged";
        QDir().mkpath(some);
        QFile bad(some + "/bad.mp3");
        CHECK(bad.open(QIODevice::WriteOnly) && bad.write(QByteArray(5000, 'x')) == 5000 && QFile::copy(folder + "/a.wav", some + "/good.wav"));
        bad.close();
        SoundProject both;
        CHECK(both.openFolder(some, &error) && both.count() == 2);
        for (int i = 0; i < both.count(); ++i) {
            SoundFile file = both.file(i);
            file.marks = {mark(0.5, 1.5, 0, -1, "Ann", "Hello.")};
            both.setFile(i, file);
        }
        SoundExport::Options options;
        options.folder = tmp + "/soundout/damaged";
        options.validation = 0.0;
        const IoReport report = save(both, Format::SpeechLists, options);
        CHECK(report.ok && report.shapes == 1 && report.warnings.join(' ').contains("bad.mp3"));
    }
    // And back in.
    SoundProject empty;
    CHECK(empty.openFolder(folder, &error) && read(&empty, tmp + "/soundout/cvat/annotations.tsv", &error) == 9);
    CHECK(empty.file(0).marks.size() == 3 && empty.file(0).marks[1].fields.value("far").toString() == "true" && empty.classes().findClassByName("horn") && empty.file(3).marks.size() == 3 && empty.file(0).marks[0].text == "Hello, \"you\" 0.");
    CHECK(empty.openFolder(folder, &error) && read(&empty, tmp + "/soundout/srt/a.srt", &error) == 1 && read(&empty, tmp + "/soundout/rttm/speakers.rttm", &error) == 6 && read(&empty, tmp + "/pairs.csv", &error) == -1);
}

// Recordings without a sound in them that is worth reading: for what the window does with marks.
static QString quietFolder(const QString &tmp, const QString &name, int count)
{
    const QString folder = tmp + '/' + name;
    QDir().mkpath(folder);
    for (int i = 0; i < count; ++i) {
        QFile file(folder + QString("/r%1.wav").arg(i));
        CHECK(file.open(QIODevice::WriteOnly) && file.write(tones(1.0).wav()) > 0);
    }
    return folder;
}

static void testMarkFields(const QString &tmp)
{
    std::printf("-- recordings: fields of a class\n");
    SoundWindow window;
    CHECK(window.openFolder(quietFolder(tmp, "quiet-fields", 1)) && window.current() == 0);
    const int horn = window.project().classes().addClass("horn", Qt::red);
    window.project().classes().setClassFields(horn, {ClassField{"count", ClassField::Kind::Number, {}, false, {}}, ClassField{"far", ClassField::Kind::YesNo, {}, false, {}},
                                                     ClassField{"where", ClassField::Kind::Text, {}, false, "far = yes"}});
    const auto now = [&window] { return std::as_const(window).project().file(window.current()).marks; };
    const auto editor = [&window](const QString &name) {
        for (QWidget *one : std::as_const(window.m_fieldWidgets)) {
            if (one->property("field").toString() == name) return one;
        }
        return static_cast<QWidget *>(nullptr);
    };
    window.addMark(0.1, 0.4, 0);
    window.m_class->setCurrentIndex(window.m_class->findData(horn));
    emit window.m_class->activated(window.m_class->currentIndex());
    CHECK(now().size() == 1 && now()[0].labelId == horn && window.m_fieldWidgets.size() == 2);
    // An editor is still in use while it says that it has a new value: it has to outlive that.
    const QPointer<QLineEdit> count = qobject_cast<QLineEdit *>(editor("count"));
    CHECK(!count.isNull());
    if (count) {
        count->setText("5");
        emit count->editingFinished();
    }
    CHECK(!count.isNull() && now()[0].fields.value("count").toDouble() == 5.0 && editor("count") == count && count->text() == "5");
    const QPointer<QComboBox> far = qobject_cast<QComboBox *>(editor("far"));
    CHECK(!far.isNull());
    if (far) {
        far->setCurrentIndex(1);
        emit far->activated(1);
    }
    CHECK(!far.isNull() && now()[0].fields.value("far").toBool() && editor("where") && window.m_fieldWidgets.size() == 3);
    // Another mark without a class has no fields; back at the first they are as before.
    const QString first = now()[0].id;
    window.addMark(0.6, 0.9, 1);
    CHECK(window.m_fieldWidgets.isEmpty() && now().size() == 2);
    window.selectMark(first);
    CHECK(window.m_fieldWidgets.size() == 3 && static_cast<QLineEdit *>(editor("count"))->text() == "5" && static_cast<QComboBox *>(editor("far"))->currentIndex() == 1);
}

// The text of one mark comes back later, when another mark or recording may be shown.
static void testOneMarkWritten(const QString &tmp)
{
    std::printf("-- recordings: one mark written down\n");
    SoundWindow window;
    CHECK(window.openFolder(quietFolder(tmp, "quiet-part", 2)) && window.current() == 0);
    const auto marks = [&window](int index) { return std::as_const(window).project().file(index).marks; };
    window.addMark(0.1, 0.4, 0);
    window.addMark(0.5, 0.9, 0);
    const QString asked = marks(0)[0].id;
    window.m_text->setPlainText("by hand");
    window.takeMark();
    window.m_partAt = 0;
    window.m_partMark = asked;
    emit window.m_transcriber->partWritten("from the model", "en", QString());
    CHECK(marks(0)[0].text == "from the model" && marks(0)[0].origin.isDraft() && marks(0)[1].text == "by hand" && window.m_text->toPlainText() == "by hand");
    // Another recording is shown.
    window.goTo(1);
    window.addMark(0.1, 0.4, 0);
    emit window.m_transcriber->partWritten("once more", "en", QString());
    CHECK(marks(0)[0].text == "once more" && marks(1).size() == 1 && marks(1)[0].text.isEmpty());
    window.goTo(0);
    window.selectMark(asked);
    window.m_text->clearFocus();
    window.removeMark();
    CHECK(marks(0).size() == 1);
    emit window.m_transcriber->partWritten("too late", "en", QString());
    CHECK(marks(0).size() == 1 && marks(0)[0].text == "by hand");
}

// What is typed for a mark is kept, wherever one goes next.
static void testTypedWords(const QString &tmp)
{
    std::printf("-- recordings: typing\n");
    SoundWindow window;
    window.show();          // the lines of its table have no places before that
    CHECK(QTest::qWaitForWindowExposed(&window));
    CHECK(window.openFolder(quietFolder(tmp, "quiet-typed", 1)) && window.current() == 0);
    const auto now = [&window] { return std::as_const(window).project().file(0).marks; };
    window.addMark(0.1, 0.4, 0);
    window.addMark(0.5, 0.9, 0);
    const QString first = now()[0].id, second = now()[1].id;
    // A click on the other mark, or on its line in the table, right after the last key.
    window.selectMark(first);
    window.m_text->setPlainText("hello world");
    window.selectMark(second);
    CHECK(now()[0].text == "hello world" && now()[1].text.isEmpty() && window.m_view->selected() == second && window.m_text->toPlainText().isEmpty());
    window.m_text->setPlainText("in the table");
    window.m_marks->selectRow(0);
    CHECK(now()[1].text == "in the table" && window.m_view->selected() == first && window.m_text->toPlainText() == "hello world" && window.m_marks->currentRow() == 0);
    window.m_text->setPlainText("before a double click");
    emit window.m_view->markActivated(window.m_view->m_marks.at(1).id);
    CHECK(now()[0].text == "before a double click" && window.m_view->selected() == second);
    window.m_text->setPlainText("before a move");
    emit window.m_view->markMoved(second, 0.55, 0.9, 0);
    CHECK(now()[1].text == "before a move" && now()[1].from == 0.55);
    // A short stop after a space: the space and the cursor stay for the next word.
    window.m_text->setPlainText("hello ");
    window.m_text->moveCursor(QTextCursor::End);
    window.takeMark();
    CHECK(now()[1].text == "hello" && window.m_text->toPlainText() == "hello " && window.m_text->textCursor().position() == 6);
    window.m_text->insertPlainText("world");
    window.takeMark();
    CHECK(now()[1].text == "hello world");
    // Marks from a file that would be written otherwise here: looking at them changes nothing.
    const int horn = window.project().classes().addClass("horn", Qt::red);
    window.project().classes().setClassFields(horn, {ClassField{"far", ClassField::Kind::YesNo, {}, false, {}}});
    SoundFile file = std::as_const(window).project().file(0);
    file.marks[0].text = " with spaces ";
    file.marks[0].speaker = "Bo  B";
    file.marks[0].labelId = horn;
    file.marks[0].fields = {{"far", "true"}};
    file.marks[0].origin = TextOrigin::fromModel("whisper");
    window.setRecording(0, file, "from a file");
    const int steps = window.m_undo->count();
    window.selectMark(first);
    window.selectMark(second);
    CHECK(window.m_undo->count() == steps && now()[0] == file.marks[0] && now()[0].origin.isDraft());
    // Times in the table, before and after the first hour.
    window.addMark(3590.0, 3723.5, 0);
    CHECK(window.m_marks->rowCount() == 3 && window.m_marks->item(2, 0)->text() == "59:50.000" && window.m_marks->item(2, 1)->text() == "01:02:03.500");
}

// Another project is opened while a server still writes down: nothing of the old one gets into it.
static void testOpenWhileWriting(const QString &tmp)
{
    std::printf("-- recordings: another project while writing down\n");
    // Answers with a text without times, so that every loud part is asked for by itself, and
    // keeps the second part waiting.
    QTcpServer server;
    int asked = 0;
    CHECK(server.listen(QHostAddress::LocalHost));
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (QTcpSocket *socket = server.nextPendingConnection()) {
            auto got = std::make_shared<QByteArray>();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [&asked, socket, got] {
                *got += socket->readAll();
                const qsizetype end = got->indexOf("\r\n\r\n");
                const QByteArray lower = got->left(std::max<qsizetype>(0, end)).toLower();
                const qsizetype at = lower.indexOf("content-length:");
                const int length = at < 0 ? 0 : lower.mid(at + 15).split('\r').first().trimmed().toInt();
                if (end < 0 || got->size() < end + 4 + length) return;
                got->clear();
                if (++asked > 2) return;
                const QByteArray body = R"({"text": "of the old one"})";
                socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            });
        }
    });
    SpeechServer::Settings settings;
    settings.url = QStringLiteral("http://127.0.0.1:%1/v1").arg(server.serverPort());
    settings.model = "asr";
    settings.save();
    {
        const QString old = quietFolder(tmp, "write-old", 0);
        QFile file(old + "/long.wav");
        CHECK(file.open(QIODevice::WriteOnly) && file.write(tones().wav()) > 0);
        file.close();
        SoundWindow window;
        CHECK(window.openFolder(old) && QTest::qWaitFor([&window] { return !window.m_samples.isEmpty(); }, 10000));
        SoundProject other;
        QString error;
        CHECK(other.openFolder(quietFolder(tmp, "write-new", 2), &error));
        window.writeAll(false);
        CHECK(QTest::qWaitFor([&asked] { return asked == 3; }, 15000) && window.m_writing == 0);
        window.m_toWrite << 0;            // and one more to do
        window.take(other, QString());
        CHECK(window.project().count() == 2 && std::as_const(window).project().file(0).marks.isEmpty() && std::as_const(window).project().file(1).marks.isEmpty());
        CHECK(window.m_writing == -1 && window.m_toWrite.isEmpty() && !window.m_transcriber->isRunning() && window.m_write->text() == "Write Down" && !window.isWindowModified());
    }
    QSettings().remove("ai/speechServer");
}

static void testSpeech(const QString &tmp)
{
    std::printf("-- writing down\n");
    const auto piece = [](double from, double to, const QString &text, const QString &who = {}) { SpeechServer::Piece one; one.from = from; one.to = to; one.text = text; one.speaker = who; return one; };
    QVector<SpeechServer::Piece> said = Transcriber::sentences({piece(0, 0.3, "Hello"), piece(0.35, 0.8, "there."), piece(0.9, 1.2, "How"), piece(1.25, 1.5, "are"), piece(3.0, 3.4, "you")});
    CHECK(said.size() == 3 && said[0].text == "Hello there." && said[1].text == "How are" && said[2].from == 3.0);
    Transcriber::giveSpeakers(&said, {piece(0, 0.85, "", "S1"), piece(0.85, 4, "", "S2")});
    CHECK(said[0].speaker == "S1" && said[2].speaker == "S2");
    const SpeechServer::Answer read = SpeechServer::read(R"({"text": "hi there", "language": "en", "sample_rate": 16000, "words": [{"word": "hi", "start_sample": 8000, "end_sample": 16000}],
        "segments": [{"start_sample": 8000, "end_sample": 24000, "text": "hi there"}], "speaker_turns": [{"start_sample": 0, "end_sample": 24000, "speaker_id": "speaker_0"}]})");
    CHECK(read.ok() && read.pieces.size() == 1 && read.pieces[0].from == 0.5 && read.pieces[0].to == 1.5 && read.pieces[0].speaker == "speaker_0" && read.words[0].text == "hi");
    CHECK(SpeechServer::read(R"({"text": "a", "segments": [{"start": 1.5, "end": 2.5, "text": " b "}]})").pieces[0].to == 2.5 && !SpeechServer::read("oops").ok());

    // A server like audio.cpp's, one like Whisper's, and one that gives the text alone.
    QObject parent;
    QStringList asked;
    QString kind = "details";
    auto *server = new QTcpServer(&parent);
    CHECK(server->listen(QHostAddress::LocalHost));
    QObject::connect(server, &QTcpServer::newConnection, server, [&] {
        while (QTcpSocket *socket = server->nextPendingConnection()) {
            auto got = std::make_shared<QByteArray>();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, got] {
                *got += socket->readAll();
                const qsizetype end = got->indexOf("\r\n\r\n");
                const QByteArray lower = got->left(std::max<qsizetype>(0, end)).toLower();
                const qsizetype at = lower.indexOf("content-length:");
                const int length = at < 0 ? 0 : lower.mid(at + 15).split('\r').first().trimmed().toInt();
                if (end < 0 || got->size() < end + 4 + length) return;
                const QByteArray path = got->split(' ').value(1);
                asked << path;
                CHECK(path.contains("models") || (got->contains("RIFF") && got->contains("name=\"model\"")));
                QByteArray status = "200 OK", body = R"({"data": [{"id": "asr"}, {"id": "voices"}]})";
                if (path.endsWith("/details") && kind != "details") { status = "404 Not Found"; body = "{}"; }
                else if (path.contains("transcriptions") && got->contains("voices"))
                    body = R"({"text": "", "sample_rate": 16000, "speaker_turns": [{"start_sample": 0, "end_sample": 32000, "speaker_id": "A"}, {"start_sample": 32000, "end_sample": 96000, "speaker_id": "B"}]})";
                else if (path.contains("transcriptions"))
                    body = kind == "text" ? QByteArray(R"({"text": "some words"})") : R"({"text": "one two", "language": "en", "segments": [{"start": 0.5, "end": 1.5, "text": "one"}, {"start": 4.0, "end": 5.0, "text": "two"}]})";
                got->clear();
                socket->write("HTTP/1.1 " + status + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            });
        }
    });
    SpeechServer::Settings settings;
    settings.url = QStringLiteral("http://127.0.0.1:%1/v1").arg(server->serverPort());
    settings.model = "asr";
    Transcriber transcriber;
    QVector<SoundMark> marks;
    QString error;
    bool there = false;
    QObject::connect(&transcriber, &Transcriber::written, &parent, [&](const QVector<SoundMark> &all, const QString &why) { marks = all; error = why; there = true; });
    const auto write = [&] { there = false; marks.clear(); asked.clear(); transcriber.write(tones(), settings); CHECK(QTest::qWaitFor([&there] { return there; }, 15000)); };
    write();
    CHECK(error.isEmpty() && marks.size() == 2 && marks[1].text == "two" && marks[1].from == 4.0 && marks[0].origin.isDraft() && marks[0].language == "en" && asked.size() == 1);
    kind = "whisper";
    settings.speakersModel = "voices";
    write();
    CHECK(marks.size() == 2 && marks[0].speaker == "A" && marks[1].speaker == "B" && asked.size() == 4);
    kind = "text";
    settings.speakersModel.clear();
    write();
    CHECK(marks.size() == 3 && marks[2].text == "some words" && std::abs(marks[2].from - 4.0) < 0.15);      // every loud part by itself
    settings.url = "https://api.openai.com/v1";
    write();
    CHECK(marks.isEmpty() && !error.isEmpty() && asked.isEmpty());
    settings.url = QStringLiteral("http://127.0.0.1:%1/v1").arg(server->serverPort());

    // The window: marks with the mouse, undone, written down, saved and opened again.
    kind = "details";
    settings.save();
    SoundWindow window;
    window.show();
    CHECK(window.openFolder(tmp + "/sounds"));
    CHECK(QTest::qWaitFor([&window] { return !window.m_samples.isEmpty(); }, 10000));
    SoundView *view = window.m_view;
    QTest::qWait(120);
    const auto place = [view](double time, int lane) { return QPoint(int(view->xOf(time)), int(view->laneRect(lane).center().y())); };
    const auto drag = [view](const QPoint &from, const QPoint &to) {
        QTest::mousePress(view, Qt::LeftButton, {}, from);
        QMouseEvent move(QEvent::MouseMove, QPointF(to), view->mapToGlobal(QPointF(to)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view, &move);
        QTest::mouseRelease(view, Qt::LeftButton, {}, to);
    };
    const auto now = [&window] { return std::as_const(window).project().file(window.current()).marks; };
    drag(place(0.5, 0), place(1.5, 0));
    CHECK(now().size() == 1 && std::abs(now()[0].from - 0.5) < 0.05 && std::abs(now()[0].to - 1.5) < 0.05 && view->selected() == now()[0].id && window.isWindowModified());
    window.m_text->setPlainText("typed words");
    window.m_speaker->setEditText("Ann");
    window.takeMark();
    CHECK(now()[0].text == "typed words" && now()[0].speaker == "Ann" && !now()[0].origin.isDraft());
    drag(place(1.0, 0), place(1.0, 1) + QPoint(int(view->xOf(1.0) - view->xOf(0.0)), 0));
    CHECK(now()[0].lane == 1 && std::abs(now()[0].from - 1.5) < 0.1);
    window.m_undo->undo();
    CHECK(now()[0].lane == 0 && now()[0].text == "typed words");
    view->setPlayhead(1.0, false);
    window.split();
    CHECK(now().size() == 2 && now()[0].to == 1.0 && now()[1].from == 1.0 && now()[1].text.isEmpty());
    window.m_undo->undo();
    window.cutLoudParts();
    CHECK(now().size() == 3);
    window.m_undo->undo();
    window.writeAll(false);
    CHECK(QTest::qWaitFor([&window] { return window.m_writing < 0; }, 15000));
    CHECK(now().size() == 2 && now()[0].text == "typed words" && now()[1].text == "two" && now()[1].origin.isDraft());   // what a person wrote stays
    window.stepMark(1);
    window.stepMark(1);
    CHECK(window.m_checked->isVisibleTo(&window) && !window.m_checked->isChecked());
    window.m_checked->click();
    CHECK(!now()[1].origin.isDraft());
    QTest::qWait(150);
    keepShot(window, "sound.png");
    CHECK(window.save(tmp + "/window-sound.json") && !window.isWindowModified());
    // A class renamed: a step like the others.
    const int noise = window.m_project.classes().addClass("noise", Qt::red);
    LabelClass wanted = *window.m_project.classes().findClass(noise);
    wanted.name = "bang";
    wanted.color = QColor(Qt::blue);
    window.changeClass(wanted);
    CHECK(window.m_project.classes().findClass(noise)->name == "bang" && window.m_class->findText("bang") > 0 && window.isWindowModified());
    window.m_undo->undo();
    CHECK(window.m_project.classes().findClass(noise)->name == "noise" && window.m_project.classes().findClass(noise)->color == QColor(Qt::red)
          && window.m_class->findText("bang") < 0 && !window.isWindowModified());
    window.m_undo->redo();
    CHECK(window.m_class->findText("bang") > 0);
    window.m_undo->undo();
    window.goTo(1);
    CHECK(window.current() == 1 && window.m_marks->rowCount() == 0);
    CHECK(window.openProject(tmp + "/window-sound.json") && now().size() == 2);
    window.close();

    // Words go where the cursor is.
    QLineEdit line("a red car");
    line.setCursorPosition(5);
    CHECK(Dictation::type(&line, " big \n") && line.text() == "a red big car");
    QPlainTextEdit plain("Hello");
    plain.moveCursor(QTextCursor::End);
    CHECK(Dictation::type(&plain, "there.") && plain.toPlainText() == "Hello there.");
    QLineEdit secret;
    secret.setEchoMode(QLineEdit::Password);
    CHECK(!Dictation::type(&secret, "x") && !Dictation::isTextField(&window));
    QSettings().remove("ai/speechServer");
}
