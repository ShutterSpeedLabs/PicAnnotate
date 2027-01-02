// Folders of the other computer: looking, reading, writing, copying, projects, exports, and
// the window for opening and saving. The other computer is this one in truth, so what is
// "there" can be looked at from both sides. Everything is in a temporary folder.

static bool samePixels(const QImage &a, const QImage &b)
{
    return !a.isNull() && a.convertToFormat(QImage::Format_RGB32) == b.convertToFormat(QImage::Format_RGB32);
}

static bool reachIt()
{
    return waitFor([] {
        if (theLink()->state() != RemoteLink::State::Ready)
            theLink()->connectNow();
        return theLink()->state() == RemoteLink::State::Ready;
    }, 40000);
}

// What must never be deleted from another computer. Only asked about; nothing is deleted.
static void testProtection(const QString &root)
{
    Part part("what is never deleted");
    const QString home = QDir::homePath();
    CHECK(HelperDisk::isProtected(home, true) && HelperDisk::isProtected(home, false) && HelperDisk::isProtected(home + "/", true) && HelperDisk::isProtected(home + "/x/..", true));
    CHECK(HelperDisk::isProtected(QFileInfo(home).absolutePath(), true) && HelperDisk::isProtected(QDir::rootPath(), true) && HelperDisk::isProtected("", true) && HelperDisk::isProtected("relative", true));
    CHECK(HelperDisk::isProtected(QDir::rootPath() + "somewhere", false) && !HelperDisk::isProtected(home + "/some folder", true) && !HelperDisk::isProtected(home + "/some folder", false));
    CHECK(!HelperDisk::isProtected(root + "/x", false));
    // Of a link only the link goes, not what it leads to.
    write(root + "/kept/file.txt", "kept");
    write(root + "/going/deep/file.txt", "x");
    write(root + "/going/only read.txt", "x");
    CHECK(QFile::setPermissions(root + "/going/only read.txt", QFile::ReadUser | QFile::ReadOwner));
#ifdef Q_OS_WIN
    CHECK(QProcess::execute("cmd", {"/c", "mklink", "/J", QDir::toNativeSeparators(root + "/going/link"), QDir::toNativeSeparators(root + "/kept")}) == 0);
#else
    CHECK(QFile::link(root + "/kept", root + "/going/link"));
#endif
    CHECK(QFile::exists(root + "/going/link/file.txt") && HelperDisk::removeAll(root + "/going"));
    CHECK(!QFileInfo::exists(root + "/going") && contentOf(root + "/kept/file.txt") == "kept");
}

static void testDisk(const QString &root)
{
    Part part("folders there");
    const QString native = QFileInfo(root).canonicalFilePath() + "/disk";
    QDir().mkpath(native + "/images");
    for (int i = 0; i < 6; ++i)
        CHECK(picture(i + 40).save(native + QStringLiteral("/images/i%1.jpg").arg(i), "JPG", 90));
    const QString note = QString::fromUtf8("नोट.txt");
    write(native + "/images/" + note, "first\nsecond\r\nthird");
    write(native + "/images/.hidden", "h");
    const QString there = RemoteDisk::pathFor("computer-1", native);

    // Names.
    CHECK(RemoteDisk::isRemote(there) && RemoteDisk::nativeOf(there) == native && RemoteDisk::computerOf(there) == "computer-1" && there.contains(":/"));
    CHECK(!RemoteDisk::isRemote(native) && !RemoteDisk::isRemote(":/ai/models.json") && !RemoteDisk::isRemote("C:/x") && !RemoteDisk::isRemote("http://x/y") && !RemoteDisk::isRemote("nobody:/x"));
    const QString prefix = there.left(there.indexOf(':'));
    CHECK(RemoteDisk::nativeOf(prefix + ":/C:/Users") == "C:/Users" && RemoteDisk::nativeOf(prefix + ":/C:") == "C:/" && RemoteDisk::nativeOf(prefix + ":") == "/"
          && RemoteDisk::nativeOf(prefix + ":/a/../b//c/") == "/b/c");
    // Names that the other computer sends lead nowhere else, whatever it is.
    for (const char *bad : {"", ".", "..", "../x", "a/../../x", "/etc/x", "a\\..\\..\\x", "..\\x", "a//b"})
        CHECK(!RemoteDisk::isInside(bad, true) && !RemoteDisk::isInside(bad, false));
    CHECK(RemoteDisk::isInside("a/b..c/d.jpg", true) && RemoteDisk::isInside("..a", true) && RemoteDisk::isInside("12:30.jpg", false));
#ifdef Q_OS_WIN
    CHECK(!RemoteDisk::isInside("C:/x", true) && !RemoteDisk::isInside("a.jpg:b", true));
#endif
    CHECK(reachIt());

    // Looking.
    const QDir folder(there + "/images");
    CHECK(folder.exists() && folder.entryList({"*.jpg"}, QDir::Files, QDir::Name).size() == 6 && folder.entryList(QDir::Files, QDir::Name) == QDir(native + "/images").entryList(QDir::Files, QDir::Name) && !QDir(folder.filePath("none")).exists());
    const QFileInfo one(folder.filePath("i2.jpg")), same(native + "/images/i2.jpg");
    CHECK(one.exists() && one.isFile() && !one.isDir() && one.size() == same.size() && one.lastModified() == same.lastModified() && one.suffix() == "jpg" && one.isReadable() && one.isAbsolute());
    CHECK(one.absolutePath() == there + "/images" && one.fileName() == "i2.jpg" && one.completeBaseName() == "i2" && QFileInfo(there).isDir());
    CHECK(QDir(there).relativeFilePath(one.absoluteFilePath()) == "images/i2.jpg");

    // Reading: images, texts, parts of a file.
    CHECK(samePixels(FileIO::readImage(folder.filePath("i3.jpg")), FileIO::readImage(native + "/images/i3.jpg")));
    CHECK(FileIO::imageSize(folder.filePath("i3.jpg")) == QSize(640, 480));
    // Words travel packed, and come out as they were: small, in several pieces, and noise called text.
    {
        QByteArray table, noise;
        for (int i = 0; table.size() < (5 << 20); ++i)
            table += "{\"token\": \"" + QByteArray::number(i * 7919) + "\", \"speed\": 7.25},\n";
        for (int i = 0; i < 300000; ++i)
            noise += char((i * 2654435761u) >> 23);
        write(native + "/packed/table.json", table);
        write(native + "/packed/small.json", table.left(9000));
        write(native + "/packed/noise.txt", noise);
        const auto same = [&](const char *name, const QByteArray &wanted) { QFile file(there + "/packed/" + name); return file.open(QIODevice::ReadOnly) && file.readAll() == wanted; };
        CHECK(same("table.json", table) && same("small.json", table.left(9000)) && same("noise.txt", noise));
    }
    // Many at once: those that are needed, and one that is not there does no harm.
    {
        int asked = 0;
        CHECK(RemoteDisk::learnSizes({folder.filePath("i1.jpg"), folder.filePath("i2.jpg"), folder.filePath("none.jpg")}, [&](int, int) { ++asked; return true; }));
        CHECK(FileIO::imageSize(folder.filePath("i1.jpg")) == QSize(640, 480) && FileIO::imageSize(folder.filePath("i2.jpg")) == QSize(640, 480) && !FileIO::imageSize(folder.filePath("none.jpg")).isValid());
        CHECK(RemoteDisk::learnSizes({folder.filePath("i1.jpg")}));
    }
    // Many small files with one question; what is not there, or lies elsewhere, is not among them.
    {
        for (int i = 0; i < 30; ++i)
            write(native + QStringLiteral("/many/t%1.txt").arg(i), QByteArray::number(i) + (i % 7 ? " 0.5 0.5 0.2 0.2\n" : ""));
        write(native + "/many/none.txt", "");
        write(native + "/many/large.txt", QByteArray(1500000, 'x'));
        QVector<std::optional<QByteArray>> texts;
        CHECK(RemoteDisk::readTogether(RemoteDisk::pathFor("computer-1", native) + "/many", {"t3.txt", "gone.txt", "none.txt", "large.txt", "../i3.jpg", "t7.txt"}, &texts));
        CHECK(texts.size() == 6 && texts[0] == QByteArray("3 0.5 0.5 0.2 0.2\n") && !texts[1] && texts[2] == QByteArray("") && !texts[3] && !texts[4] && texts[5] == QByteArray("7"));
        CHECK(!RemoteDisk::readTogether(RemoteDisk::pathFor("computer-1", native) + "/nowhere", {"a.txt"}, &texts) || !texts.value(0));
        // A whole dataset there, read as the window reads one.
        for (int i = 0; i < 30; ++i) {
            QDir().mkpath(native + "/set");
            CHECK(picture(i).save(native + QStringLiteral("/set/f%1.jpg").arg(i)));
            write(native + QStringLiteral("/set/f%1.txt").arg(i), i % 3 ? "1 0.5 0.5 0.2 0.2\n" : "\n");
        }
        const DatasetDetector::Result found = DatasetDetector::detect(RemoteDisk::pathFor("computer-1", native) + "/set");
        ImportedDataset set;
        const IoReport read = found.sources.isEmpty() ? IoReport() : FormatRegistry::formatById(found.sources.first().formatId)->importDataset(DatasetDetector::optionsFor(found, found.sources.first()), &set);
        CHECK(read.ok && read.shapes == 20 && set.imageFileNames.size() == 30 && set.emptyLabels.size() == 10 && set.emptyLabels.value("f0.jpg") == QSize(640, 480));
    }
    QFile text(folder.filePath(note));
    CHECK(text.open(QIODevice::ReadOnly) && text.readLine() == "first\n" && text.readLine() == "second\r\n" && text.readAll() == "third" && text.atEnd() && text.seek(2) && text.read(3) == "rst");
    text.close();
    QFile none(folder.filePath("none.txt"));
    CHECK(!none.open(QIODevice::ReadOnly) && !none.errorString().isEmpty());
    // Kept here until it changes there.
    CHECK(RemoteDisk::isKept(folder.filePath("i3.jpg")) && !RemoteDisk::isKept(folder.filePath("i5.jpg")));
    QTest::qWait(30);
    CHECK(picture(99).save(native + "/images/i3.jpg", "JPG", 90));
    RemoteDisk::forget(folder.filePath("i3.jpg"));
    CHECK(samePixels(FileIO::readImage(folder.filePath("i3.jpg")), FileIO::readImage(native + "/images/i3.jpg")));
    CHECK(RemoteDisk::thumbnail(folder.filePath("i4.jpg"), QSize(80, 60)).size() == QSize(80, 60));
    CHECK(Thumbnails::load(folder.filePath("i4.jpg"), {}, QSize(80, 60), QRectF(10, 10, 100, 100)).size() == QSize(60, 60) && !RemoteDisk::isKept(folder.filePath("i4.jpg")));
    // Whether it asks to be turned is asked for every image of an export: only its beginning travels.
    CHECK(RemoteDisk::beginning(folder.filePath("i4.jpg"), 3) == QByteArray("\xff\xd8\xff") && !FrameExporter::asksForTurn(folder.filePath("i4.jpg")) && !RemoteDisk::isKept(folder.filePath("i4.jpg")));

    // Writing.
    QFile out(there + "/new.txt");
    CHECK(out.open(QIODevice::WriteOnly) && out.write("one\n") == 4 && !QFile::exists(native + "/new.txt"));
    out.close();
    CHECK(out.error() == QFile::NoError && contentOf(native + "/new.txt") == "one\n" && QFileInfo::exists(there + "/new.txt"));
    CHECK(out.open(QIODevice::Append) && out.write("two\n") == 4);
    out.close();
    CHECK(contentOf(native + "/new.txt") == "one\ntwo\n");
    CHECK(out.open(QIODevice::ReadWrite) && out.seek(4) && out.write("TWO") == 3 && out.seek(0) && out.readAll() == "one\nTWO\n");
    out.close();
    CHECK(contentOf(native + "/new.txt") == "one\nTWO\n");
    QFile denied(there + "/no/such/folder/x.txt");
    CHECK(denied.open(QIODevice::WriteOnly) && denied.write("x") == 1);
    denied.close();
    CHECK(denied.error() != QFile::NoError && !denied.errorString().isEmpty());
    CHECK(FileIO::makePath(there + "/deep/er/still") && FileIO::makePath(there + "/deep/er/still") && QDir(there).mkpath("deep/another") && QFileInfo(native + "/deep/another").isDir() && QFileInfo(native + "/deep/er/still").isDir() && QFileInfo::exists(there + "/deep/er"));
    CHECK(picture(7).save(there + "/deep/p.png") && samePixels(QImage(native + "/deep/p.png"), picture(7)));
    {
        SaveFile file(there + "/deep/safe.json");
        CHECK(file.open(QIODevice::WriteOnly) && file.write("{}") == 2 && !QFile::exists(native + "/deep/safe.json") && file.commit());
        CHECK(contentOf(native + "/deep/safe.json") == "{}" && file.fileName() == there + "/deep/safe.json");
        SaveFile given(there + "/deep/given up.json");
        CHECK(given.open(QIODevice::WriteOnly) && given.write("x") == 1);
    }
    CHECK(!QFile::exists(native + "/deep/given up.json"));

    // More than one piece, in both directions.
    QByteArray large(9 << 20, Qt::Uninitialized);
    QRandomGenerator(3).fillRange(reinterpret_cast<quint32 *>(large.data()), large.size() / 4);
    const QString here = root + "/large here.bin";
    write(here, large);
    QString error;
    CHECK(RemoteDisk::copyFile(here, there + "/large.bin", false, &error) && contentOf(native + "/large.bin") == large);
    CHECK(!RemoteDisk::copyFile(here, there + "/large.bin", false, &error) && error.contains("already"));
    CHECK(FileIO::copyFile(there + "/large.bin", root + "/large back.bin") && contentOf(root + "/large back.bin") == large);
    CHECK(QFileInfo(native + "/large.bin").lastModified().toSecsSinceEpoch() == QFileInfo(here).lastModified().toSecsSinceEpoch());
    CHECK(QDir(native).entryList({".picannotate-*"}, QDir::Files | QDir::Hidden).isEmpty());     // no parts are left

    // Renaming, copying there, and taking away what this test has made.
    CHECK(QFile::rename(there + "/new.txt", there + "/newer.txt") && !QFile::exists(native + "/new.txt") && !QFileInfo::exists(there + "/new.txt") && QFileInfo::exists(there + "/newer.txt"));
    CHECK(!QFile::rename(there + "/newer.txt", there + "/large.bin") && contentOf(native + "/large.bin") == large);
    // Letters in another case: the same file on Windows and Mac, two files on Linux.
    CHECK(QFile::rename(there + "/newer.txt", there + "/Newer.txt") && QDir(native).entryList(QDir::Files).contains("Newer.txt") && QFile::rename(there + "/Newer.txt", there + "/newer.txt"));
#ifdef Q_OS_LINUX
    write(native + "/NEWER.txt", "another one");
    RemoteDisk::forget(there + "/NEWER.txt");
    CHECK(!RemoteDisk::rename(there + "/newer.txt", there + "/NEWER.txt", &error) && contentOf(native + "/NEWER.txt") == "another one");
    // A link stays one when the file behind it is written.
    CHECK(QFile::link(native + "/NEWER.txt", native + "/a link.txt"));
    RemoteDisk::forget(there + "/a link.txt");
    CHECK(RemoteDisk::upload(native + "/newer.txt", there + "/a link.txt", &error) && QFileInfo(native + "/a link.txt").isSymLink() && contentOf(native + "/NEWER.txt") == "one\nTWO\n");
#endif
    CHECK(FileIO::copyFile(there + "/newer.txt", there + "/copy.txt") && contentOf(native + "/copy.txt") == "one\nTWO\n");
    CHECK(QFile::remove(there + "/copy.txt") && !QFile::exists(native + "/copy.txt") && !QFile::exists(there + "/copy.txt"));
    CHECK(!RemoteDisk::remove(there + "/deep", false, false, &error) && QFileInfo(native + "/deep").isDir());     // it is not empty

    // Whole folders, there and back, with a question for what is there already.
    away([&] {
        QString problem;
        int asked = 0;
        const auto never = [&asked](const QString &) { ++asked; return false; };
        CHECK(RemoteDisk::copyInto({there + "/images"}, root + "/taken", never, {}, &problem) && asked == 0);
        CHECK(QDir(root + "/taken/images").entryList(QDir::Files | QDir::Hidden).size() == 8 && contentOf(root + "/taken/images/i1.jpg") == contentOf(native + "/images/i1.jpg"));
        CHECK(RemoteDisk::copyInto({root + "/taken/images", here}, there + "/given", never, {}, &problem) && asked == 0);
        CHECK(QDir(native + "/given/images").entryList(QDir::Files | QDir::Hidden).size() == 8 && contentOf(native + "/given/large here.bin") == large);
        CHECK(RemoteDisk::copyInto({here}, there + "/given", never, {}, &problem) && asked == 1);
        CHECK(RemoteDisk::copyInto({there + "/given/large here.bin"}, there + "/given", never, {}, &problem) && QFile::exists(native + "/given/large here (2).bin"));
        CHECK(!RemoteDisk::copyInto({there + "/given"}, there + "/given/images", never, {}, &problem) && problem.contains("itself"));
        CHECK(!RemoteDisk::places("computer-1", &problem).isEmpty());
        if (!problem.isEmpty() && !problem.contains("itself"))
            std::printf("     %s\n", qPrintable(problem));
    });

    // Links are followed for whoever may only use some folders.
    CHECK(RemoteDisk::real(there + "/images/../images/i1.jpg") == there + "/images/i1.jpg" && RemoteDisk::real(there + "/not/yet/there") == there + "/not/yet/there");
    McpAccess::setAllowedFolders({there + "/images"});
    CHECK(McpAccess::isAllowed(there + "/images/i1.jpg", &error) && McpAccess::isAllowed(there + "/images", &error));
    CHECK(!McpAccess::isAllowed(there + "/given", &error) && !McpAccess::isAllowed(there + "/images/../given/x", &error) && !McpAccess::isAllowed(there + "/images2", &error)
          && !McpAccess::isAllowed(native + "/images", &error));
#ifndef Q_OS_WIN
    CHECK(QFile::link(native + "/given", native + "/images/out"));
    CHECK(!McpAccess::isAllowed(there + "/images/out/x.txt", &error));
    QFile::remove(native + "/images/out");
    // Links to nothing would let a new file be made anywhere.
    CHECK(QFile::link(native + "/not yet.txt", native + "/images/nowhere.txt"));
    McpAccess::setAllowedFolders({there + "/images", native + "/images"});
    CHECK(!McpAccess::isAllowed(there + "/images/nowhere.txt", &error) && !McpAccess::isAllowed(native + "/images/nowhere.txt", &error) && McpAccess::isAllowed(native + "/images/new.txt", &error));
    QFile::remove(native + "/images/nowhere.txt");
#endif
    McpAccess::setAllowedFolders({});

    // Without a connection the window does not stand still.
    theLink()->disconnectNow();
    CHECK(waitFor([] { return theLink()->state() == RemoteLink::State::Off; }, 5000));
    RemoteDisk::forget(there + "/images/i1.jpg");
    QElapsedTimer clock;
    clock.start();
    CHECK(!QFileInfo::exists(there + "/images/i1.jpg") && clock.elapsed() < 1000);
    CHECK(waitFor([&] { RemoteDisk::forget(there + "/images/i1.jpg"); return QFileInfo::exists(there + "/images/i1.jpg"); }, 40000));

    // Another name; projects know the old one.
    RemoteComputer computer = RemoteComputers::byId("computer-1");
    const QString name = computer.name;
    computer.name = "My Box";
    RemoteComputers::save(computer);
    CHECK(RemoteDisk::pathFor("computer-1", "/x") == "my-box:/x" && RemoteDisk::computerOf(there) == "computer-1" && QFileInfo::exists(there + "/images"));
    computer = RemoteComputers::byId("computer-1");
    computer.name = name;
    RemoteComputers::save(computer);

    // The oldest of what is kept goes.
    const qint64 most = RemoteDisk::s_mostKept;
    RemoteDisk::s_mostKept = 200000;
    for (int i = 0; i < 6; ++i)
        CHECK(!FileIO::readImage(there + QStringLiteral("/images/i%1.jpg").arg(i)).isNull());
    RemoteDisk::tidyKept();
    qint64 sum = 0;
    QDirIterator kept(RemoteDisk::keptFolder(), QDir::Files, QDirIterator::Subdirectories);
    while (kept.hasNext()) {
        kept.next();
        sum += kept.fileInfo().size();
    }
    CHECK(sum <= 200000);
    RemoteDisk::s_mostKept = most;
}

// A project whose images lie there: opened, labelled, saved on both sides, measured, exported.
static void testProjectThere(const QString &root)
{
    Part part("a project with images there");
    const QString native = QFileInfo(root).canonicalFilePath() + "/there/set";
    QDir().mkpath(native);
    for (int i = 0; i < 10; ++i)
        CHECK(picture(i + 60, i == 9 ? QSize(320, 240) : QSize(640, 480)).save(native + QStringLiteral("/f%1.jpg").arg(i), "JPG", 90));
    CHECK(QFile::copy(native + "/f1.jpg", native + "/g1.jpg"));
    const QString there = RemoteDisk::pathFor("computer-1", native);
    CHECK(reachIt());
    QString error;
    Project project, local;
    CHECK(project.openFolder(there, &error) && project.frameCount() == 11 && project.framePath(2) == there + "/f2.jpg" && local.openFolder(native, &error));
    CHECK(samePixels(project.frameAt(2), local.frameAt(2)) && project.frameSize(9) == QSize(320, 240));
    for (Project *p : {&project, &local}) {
        const int thing = p->labelSchema().addClass("thing", Qt::red);
        for (int i = 0; i < 11; ++i) {
            FrameAnnotations a;
            a.addShape(AnnoShape::makeRect(QRectF(20 + i, 30, 100, 80), thing));
            a.setBoxesComplete(true);
            p->setAnnotations(i, a);
        }
    }
    // Beside its images, and here: each finds them, and the one there finds them there too.
    const QString besides = there + "/labels.json", here = root + "/labels here.json";
    CHECK(project.save(besides, &error) && project.save(here, &error));
    const QJsonObject source = QJsonDocument::fromJson(contentOf(native + "/labels.json")).object()["source"].toObject();
    CHECK(source["path"].toString() == native && source["relativePath"].toString() == ".");
    Project again, fromHere, onItself;
    CHECK(again.load(besides, &error) && again.sourcePath() == there && again.totalShapeCount() == 11);
    CHECK(fromHere.load(here, &error) && fromHere.sourcePath() == there && fromHere.totalShapeCount() == 11);
    CHECK(onItself.load(native + "/labels.json", &error) && QFileInfo(onItself.sourcePath()) == QFileInfo(native));
    bool video = true;
    CHECK(Project::sourceIn(besides, &video) == there && !video && Project::sourceIn(here, &video) == there);
    QFile::remove(native + "/labels.json");
    RemoteDisk::forget(besides);
    // The type of a dataset is found out there as here.
    CHECK(DatasetDetector::detect(there).sources.size() == DatasetDetector::detect(native).sources.size());
    // Label files of an unknown kind there, and the file that says how they are read beside the folder.
    {
        QJsonArray list;
        for (int i = 0; i < 6; ++i) {
            QImage(200, 100, QImage::Format_RGB32).save(native + QString("/own%1.png").arg(i));
            list << QJsonObject{{"pic", QString("own%1.png").arg(i)}, {"parts", QJsonArray{QJsonObject{{"label", i % 2 ? "nut" : "bolt"}, {"bbox", QJsonArray{100 + i, 20, 60, 30}}}}}};
        }
        QDir().mkpath(native + "/ownset");
        for (int i = 0; i < 6; ++i)
            QFile::rename(native + QString("/own%1.png").arg(i), native + QString("/ownset/own%1.png").arg(i));
        write(native + "/ownset/marks.json", QJsonDocument(list).toJson());
        const DatasetDetector::Result found = DatasetDetector::detect(there + "/ownset");
        ImportedDataset set;
        CHECK(!found.sources.isEmpty() && found.sources.first().custom);
        const IoReport read = found.sources.isEmpty() ? IoReport() : FormatRegistry::formatById(found.sources.first().formatId)->importDataset(DatasetDetector::optionsFor(found, found.sources.first()), &set);
        CHECK(read.ok && read.shapes == 6 && set.imageFileNames.size() == 6 && set.schema.findClassByName("bolt"));
        if (read.ok) {
            DatasetLayout layout = DatasetLayouts::describe(found, found.sources.first(), set);
            layout.name = "Parts there";
            const QString beside = DatasetLayouts::besideName(there + "/ownset");
            CHECK(RemoteDisk::isRemote(beside) && DatasetLayouts::writeFile(layout, beside, &error) && QFileInfo::exists(native + "/ownset.dataset.json"));
            const DatasetDetector::Result again = DatasetDetector::detect(there + "/ownset");
            CHECK(!again.sources.isEmpty() && again.sources.first().name == "Parts there");
        }
    }

    // Measured there, the numbers are those from here.
    away([&] {
        const QualityCheck::Measures a = QualityCheck::measureFile(there + "/f4.jpg"), b = QualityCheck::measureFile(native + "/f4.jpg");
        CHECK(a.readable && a.size == b.size && a.blur == b.blur && a.dark == b.dark && a.content == b.content && a.like.gradient == b.like.gradient && a.like.tones == b.like.tones);
        const auto c = QualityCheck::run(project, {}), d = QualityCheck::run(local, {});
        CHECK(!d.findings.isEmpty() && c.findings.size() == d.findings.size() && c.find("copies") && d.find("copies") && c.find("copies")->frames() == d.find("copies")->frames());
        for (qsizetype i = 0; i < std::min(c.findings.size(), d.findings.size()); ++i)
            CHECK(c.findings[i].id == d.findings[i].id && c.findings[i].items.size() == d.findings[i].items.size());
    });

    // The connection is lost in the middle: the images are not called broken for that, and
    // nothing wrong is kept for the next check.
    {
        QualityCheck::Options options;
        options.labels = false;
        if (const auto instead = RemoteLink::s_instead) {
            RemoteWork::s_patienceMs = 2000;
            RemoteLink::s_instead = [](const RemoteComputer &) { return QStringList{QStringLiteral("no-such-program")}; };
            theLink()->disconnectNow();
            CHECK(waitFor([] { return theLink()->state() == RemoteLink::State::Off; }, 5000));
            QElapsedTimer clock;
            clock.start();
            away([&] {
                const auto lost = QualityCheck::run(project, options);
                CHECK(lost.measures.isEmpty() && lost.images == 0 && lost.find("not_looked_at") && !lost.find("unreadable"));
            });
            std::printf("     given up after %lld ms\n", clock.elapsed());
            CHECK(clock.elapsed() < 40000);
            RemoteWork::s_patienceMs = 90000;
            RemoteLink::s_instead = instead;
            CHECK(reachIt());
        }
    }

    // An export with changed images: made there, for a folder there and for one here.
    const IDatasetFormat *yolo = FormatRegistry::formatById("yolo");
    CHECK(yolo != nullptr);
    if (yolo) {
        DatasetRecipe recipe;
        recipe.fit = DatasetRecipe::Fit::Pad;
        recipe.size = QSize(200, 200);
        recipe.copies = 1;
        ExportOptions options;
        options.valSplit = 0.2;
        const QString folders[3]{root + "/export local", QFileInfo(native).absolutePath() + "/export there", root + "/export taken here"};
        away([&] {
            const auto made = [&](const Project &from, const QString &to) {
                options.outputDir = to;
                const IoReport report = DatasetTransform::exportWith(*yolo, from, options, recipe);
                if (!report.ok)
                    std::printf("     %s\n", qPrintable(report.error));
                CHECK(report.ok);
                return report;
            };
            const IoReport a = made(local, folders[0]), b = made(project, RemoteDisk::pathFor("computer-1", folders[1])), c = made(project, folders[2]);
            CHECK(a.frames == b.frames && a.frames == c.frames && a.shapes == b.shapes);
        });
        QStringList names[3];
        for (int i = 0; i < 3; ++i) {
            QDirIterator all(folders[i], QDir::Files, QDirIterator::Subdirectories);
            while (all.hasNext()) {
                all.next();
                names[i] << QDir(folders[i]).relativeFilePath(all.filePath());
            }
            names[i].sort();
        }
        CHECK(names[0].size() > 20 && names[0] == names[1] && names[0] == names[2]);
        int equal = 0, images = 0;
        for (const QString &name : std::as_const(names[0])) {
            if (!name.endsWith(".jpg"))
                continue;
            ++images;
            const QByteArray first = contentOf(folders[0] + '/' + name);
            const QByteArray second = contentOf(folders[1] + '/' + name), third = contentOf(folders[2] + '/' + name);
            equal += first == second && first == third ? 1 : 0;
            if ((first != second || first != third) && images - equal < 5)
                std::printf("     %s: %lld here, %lld there, %lld taken\n", qPrintable(name), qint64(first.size()), qint64(second.size()), qint64(third.size()));
        }
        CHECK(images > 10 && equal == images);
        // Nothing of the making is left behind.
        CHECK(QDir(theLink()->about()["folder"].toString() + "/exports").entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty() || g_home.isEmpty());
    }

    // Models run beside the images, and find what they find here; the images are not fetched for it.
    ModelManager &manager = ModelManager::instance();
    if (manager.pathHere("dfine-s").isEmpty())
        return;
    manager.use("dfine-s");
    const auto run = [&](Project *from) {
        PredictionStore store;
        AutoAnnotator annotator(from, &store);
        QString problem;
        bool over = false;
        QObject::connect(&annotator, &AutoAnnotator::finished, &annotator, [&](int, int, const QString &why) { problem = why; over = true; });
        annotator.detectorOptions().confidenceThreshold = 0.05f;
        CHECK(annotator.runOnFrames({3, 4, 5, 6, 7, 8}, &error) && waitFor([&] { return over; }, 180000) && problem.isEmpty());
        if (!problem.isEmpty())
            std::printf("     %s\n", qPrintable(problem));
        QVector<QRectF> boxes;
        for (int i = 3; i < 9; ++i) {
            for (const Prediction &one : store.allPredictions(i))
                boxes << one.box;
        }
        return boxes;
    };
    const QVector<QRectF> own = run(&local);
    goThere();
    const QVector<QRectF> beside = run(&project);
    CHECK(!own.isEmpty() && own == beside && !RemoteDisk::isKept(there + "/f7.jpg"));
    comeBack();
}

// The window for opening and saving, with the switch between the computers.
// Images there of which each can be held up as long as wanted.
class SlowThere : public FrameSource
{
public:
    explicit SlowThere(const QString &folder) : m_folder(folder) {}
    int frameCount() const override { return 6; }
    QString frameLabel(int index) const override { return QString::number(index); }
    QString framePath(int index) const override { return m_folder + QStringLiteral("/%1.jpg").arg(index); }
    QImage frameAt(int index) const override
    {
        if (index == held) {
            begun = true;
            gate.tryAcquire(1, 8000);
        }
        return picture(index);
    }
    std::atomic_int held{-1};
    mutable std::atomic_bool begun{false};
    mutable QSemaphore gate;

private:
    QString m_folder;
};

// The window does not stand still for an image that is on its way, or whose computer is gone.
static void testLateImages(const QString &root)
{
    Part part("images that come later");
    const QString native = QFileInfo(root).canonicalFilePath() + "/late";
    QDir().mkpath(native);
    for (int i = 0; i < 5; ++i)
        CHECK(picture(i + 20).save(native + QStringLiteral("/l%1.jpg").arg(i), "JPG", 90));
    const QString there = RemoteDisk::pathFor("computer-1", native);
    QElapsedTimer clock;
    bool coming = false;
    {
        FrameCache cache;
        const auto slow = std::make_shared<SlowThere>(there);
        std::atomic_int came{-1};
        cache.setOnArrived([&came](int index) { came = index; });
        cache.setSource(slow);
        // One that is read ahead holds up no other one.
        slow->held = 0;
        cache.prefetch({0});
        CHECK(waitFor([&] { return slow->begun.load(); }, 3000));
        clock.start();
        CHECK(samePixels(cache.frame(1), picture(1)) && clock.elapsed() < 3000);
        slow->gate.release();
        cache.waitForPrefetch();
        CHECK(cache.contains(0));
        CHECK(samePixels(cache.frameSoon(0, 100, &coming), picture(0)) && !coming && samePixels(cache.frameSoon(2, 5000, &coming), picture(2)) && !coming && came == -1);
        // One that takes longer is told about when it is here.
        slow->held = 3;
        clock.start();
        CHECK(cache.frameSoon(3, 50, &coming).isNull() && coming && cache.isAwaited(3) && cache.frame(3).isNull() && clock.elapsed() < 3000 && came == -1);
        slow->gate.release();
        CHECK(waitFor([&] { return came == 3; }, 5000) && !cache.isAwaited(3) && samePixels(cache.frameSoon(3, 0, &coming), picture(3)) && !coming);
        // The window went on to another one meanwhile: nothing is told of the first.
        came = -1;
        slow->held = 4;
        CHECK(cache.frameSoon(4, 50, &coming).isNull() && coming && samePixels(cache.frameSoon(1, 50, &coming), picture(1)) && !coming && !cache.isAwaited(4));
        slow->gate.release();
        cache.waitForPrefetch();
        CHECK(came == -1);
    }

    // The line is down: that is known at once, and the image comes when the line is back.
    CHECK(reachIt());
    Project project;
    QString error;
    CHECK(project.openFolder(there, &error) && samePixels(project.frameAt(0), FileIO::readImage(native + "/l0.jpg")));
    const auto instead = RemoteLink::s_instead;
    if (!instead)
        return;
    RemoteLink::s_instead = [](const RemoteComputer &) { return QStringList{QStringLiteral("no-such-program")}; };
    theLink()->disconnectNow();
    CHECK(waitFor([] { return theLink()->state() == RemoteLink::State::Off; }, 5000));
    std::atomic_int came{-1};
    project.frameCache().setOnArrived([&came](int index) { came = index; });
    clock.start();
    CHECK(project.frameCache().frameSoon(3, 3000, &coming).isNull() && coming && clock.elapsed() < 2500);
    project.prefetchAround(3);
    CHECK(project.frameAt(3).isNull() && project.frameAt(1).isNull() && project.frameCache().isAwaited(3) && clock.elapsed() < 5000);
    RemoteLink::s_instead = instead;
    CHECK(reachIt() && waitFor([&] { return came == 3; }, 20000));
    CHECK(samePixels(project.frameCache().frameSoon(3, 3000, &coming), FileIO::readImage(native + "/l3.jpg")) && !coming);
    // One that is gone there is not waited for.
    QFile::remove(native + "/l1.jpg");
    RemoteDisk::forget(there + "/l1.jpg");
    CHECK(project.frameCache().frameSoon(1, 20000, &coming).isNull() && !coming);
}

static void testChooser(const QString &root)
{
    Part part("the window for opening and saving");
    const QString native = QFileInfo(root).canonicalFilePath() + "/choose";
    write(native + "/a folder/x.txt", "x");
    write(native + "/img10.jpg", "x");
    write(native + "/img9.jpg", "xx");
    write(native + "/notes.md", "n");
    const QString there = RemoteDisk::pathFor("computer-1", native);
    CHECK(reachIt());
    FileChooser open(nullptr, "Open", native, "Images (*.jpg);;All Files (*)", FileChooser::Wanted::Files);
    open.show();
    auto *view = open.findChild<QTreeView *>("fileView");
    auto *place = open.findChild<QComboBox *>("filePlace");
    auto *name = open.findChild<QLineEdit *>("fileName");
    auto *ok = open.findChild<QPushButton *>("fileOk");
    const auto rows = [view] {
        QStringList list;
        for (int i = 0; i < view->model()->rowCount(); ++i)
            list << view->model()->index(i, 0).data().toString();
        return list;
    };
    CHECK(waitFor([&] { return rows() == QStringList({"a folder", "img9.jpg", "img10.jpg"}); }, 10000) && place->count() == 2 && place->currentIndex() == 0 && !ok->isEnabled());
    // Over to the other computer: into the folder that was used last there.
    QSettings().setValue("fileChooser/last/computer-1", native);
    place->setCurrentIndex(1);
    emit place->activated(1);
    CHECK(waitFor([&] { return open.folder() == there; }, 10000) && rows() == QStringList({"a folder", "img9.jpg", "img10.jpg"}));
    if (const QString shots = TestPaths::shots(); !shots.isEmpty()) {
        QTest::qWait(400);
        open.grab().save(shots + "/chooser.png");
    }
    view->selectionModel()->select(view->model()->index(1, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
    view->selectionModel()->select(view->model()->index(2, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
    CHECK(name->text() == "\"img9.jpg\" \"img10.jpg\"" && ok->isEnabled());
    ok->click();
    CHECK(open.result() == QDialog::Accepted && open.chosen() == QStringList({there + "/img9.jpg", there + "/img10.jpg"}));

    FileChooser folder(nullptr, "Folder", there, {}, FileChooser::Wanted::Folder);
    folder.show();
    CHECK(waitFor([&] { return folder.folder() == there; }, 10000));
    auto *folders = folder.findChild<QTreeView *>("fileView");
    CHECK(folders->model()->rowCount() == 4 && !(folders->model()->flags(folders->model()->index(1, 0)) & Qt::ItemIsEnabled));
    folders->setCurrentIndex(folders->model()->index(0, 0));
    folder.findChild<QPushButton *>("fileOk")->click();
    CHECK(folder.chosen() == QStringList{there + "/a folder"});
    // A whole path, as it is written there, from another folder; one that is not there is said.
    FileChooser typed(nullptr, "Folder", there + "/a folder", {}, FileChooser::Wanted::Folder);
    typed.show();
    CHECK(waitFor([&] { return typed.folder() == there + "/a folder"; }, 10000));
    auto *line = typed.findChild<QLineEdit *>("fileName");
    auto *take = typed.findChild<QPushButton *>("fileOk");
    line->setText(native + "/nothing");
    take->click();
    CHECK(typed.isVisible() && typed.chosen().isEmpty() && typed.findChild<QLabel *>("fileState")->text().contains("no folder"));
    line->setText(native);
    CHECK(take->text() == "Choose \"choose\"");
    take->click();
    CHECK(typed.result() == QDialog::Accepted && typed.chosen() == QStringList{there});

    // Saving: the ending is added.
    FileChooser save(nullptr, "Save", there + "/project.json", "PicAnnotate Project (*.json)", FileChooser::Wanted::NewFile);
    save.show();
    CHECK(waitFor([&] { return save.folder() == there; }, 10000) && save.findChild<QLineEdit *>("fileName")->text() == "project.json");
    save.findChild<QLineEdit *>("fileName")->setText("other");
    save.findChild<QPushButton *>("fileOk")->click();
    CHECK(save.chosen() == QStringList{there + "/other.json"});
    // A name that is not there is said, and the window stays.
    FileChooser wrong(nullptr, "Open", there, {}, FileChooser::Wanted::File);
    wrong.show();
    CHECK(waitFor([&] { return wrong.folder() == there; }, 10000));
    wrong.findChild<QLineEdit *>("fileName")->setText("nothing.jpg");
    wrong.findChild<QPushButton *>("fileOk")->click();
    CHECK(wrong.isVisible() && wrong.findChild<QLabel *>("fileState")->text().contains("no file"));
    wrong.close();

    // Fetching a film can be cancelled: it is not tried once more, and nothing of it is kept.
    write(native + "/films/one.mp4", QByteArray(3 << 20, 'x'));
    const QString film = there + "/films/one.mp4";
    QString why;
    int told = 0;
    CHECK(RemoteDisk::fetch(film, &why, [&told](qint64) { return ++told < 2; }).isEmpty() && told == 2 && !RemoteDisk::isKept(film));
    qint64 last = 0;
    CHECK(!RemoteDisk::fetch(film, &why, [&last](qint64 done) { last = done; return true; }).isEmpty() && last == (3 << 20) && RemoteDisk::isKept(film));
    CHECK(FileChooser::bringHere(nullptr, film) && FileChooser::connectTo(nullptr, film));
}

// The images are there and the model is here: a line that breaks makes a run wait, and not skip them all.
static void testImagesThereModelHere(const QString &root)
{
    const auto instead = RemoteLink::s_instead;
    if (!instead)
        return;     // a real other computer: its line cannot be broken from here
    Part part("the line breaks during a run that needs the images here");
    // Two folders: what was fetched from the first one is here from then on.
    const QString native = QFileInfo(root).canonicalFilePath() + "/there/line", other = native + " two";
    for (const QString &folder : {native, other}) {
        QDir().mkpath(folder);
        for (int i = 0; i < 8; ++i)
            CHECK(picture(i + (folder == other ? 45 : 30)).save(folder + QStringLiteral("/f%1.jpg").arg(i), "JPG", 90));
        write(folder + "/f1.jpg", "this is no image");
    }
    CHECK(reachIt());
    Project project;
    QString error;
    CHECK(project.openFolder(RemoteDisk::pathFor("computer-1", native), &error) && project.frameCount() == 8);

    ModelManager &manager = ModelManager::instance();
    ModelSpec spec;
    spec.id = "tiny-classes";
    spec.displayName = "tiny-classes";
    spec.family = "classes";
    spec.task = ModelTask::Classification;
    spec.runtime = ModelRuntime::OnnxRuntime;
    spec.fileName = "tiny-classes.onnx";
    CHECK(manager.registry().addUserModel(spec, &error));
    manager.setUserPath(spec.id, TestPaths::data("detectors/classes.onnx"));
    manager.use(spec.id);

    static std::atomic_bool s_broken;     // the line is opened on another thread
    s_broken = false;
    RemoteLink::s_instead = [instead](const RemoteComputer &there) { return s_broken ? QStringList{QStringLiteral("no-such-program")} : instead(there); };
    const auto breakLine = [] {
        s_broken = true;
        theLink()->disconnectNow();
        for (int i = 0; i < 500 && theLink()->state() == RemoteLink::State::Ready; ++i)
            QThread::msleep(10);
    };

    ImageClassRun run(&project);
    int done = 0, breakAt = -1;
    bool over = false;
    QString problem;
    QVector<ImageClassRun::Answer> answers;
    QObject::connect(&run, &ImageClassRun::progress, &run, [&](int now) {
        done = now;
        if (now == breakAt)
            breakLine();
    });
    QObject::connect(&run, &ImageClassRun::finished, &run, [&](const QVector<ImageClassRun::Answer> &all, const QString &why) {
        answers = all;
        problem = why;
        over = true;
    });
    const QList<int> all{0, 1, 2, 3, 4, 5, 6, 7};

    // Away and back: every image is looked at, but the one that is damaged.
    breakLine();
    CHECK(theLink()->state() != RemoteLink::State::Ready);
    CHECK(run.start(all, &error));
    CHECK(!waitFor([&] { return over; }, 1200) && done == 0);
    s_broken = false;
    CHECK(waitFor([&] { return over; }, 40000) && problem.isEmpty() && answers.size() == 7 && run.warning().contains('1'));

    // Away for good, after some images: what was found is kept, and the end says why.
    CHECK(reachIt());
    CHECK(project.openFolder(RemoteDisk::pathFor("computer-1", other), &error));
    const int patience = std::exchange(RemoteModel::s_patienceMs, 1000);
    over = false;
    breakAt = 3;
    CHECK(run.start(all, &error));
    CHECK(waitFor([&] { return over; }, 40000) && problem.contains("Workstation") && answers.size() >= 2 && answers.size() < 7);
    std::printf("     %d answers: %s\n", int(answers.size()), qPrintable(problem));

    // Models beside the images: the damaged one is refused there, and the others are looked at.
    RemoteModel::s_patienceMs = 90000;
    s_broken = false;
    CHECK(reachIt());
    over = false;
    breakAt = -1;
    goThere();
    CHECK(run.start(all, &error));
    CHECK(waitFor([&] { return over; }, 60000) && problem.isEmpty() && answers.size() == 7 && run.warning().contains('1'));
    const QString before = manager.selectedModelId(ModelTask::Detection);
    LabelSet names;
    names.id = "tiny-names";
    names.classNames = QStringList{"car", "bus"};
    manager.registry().addUserLabelSet(names);
    spec.id = spec.displayName = "tiny-found";
    spec.family = "rfdetr";
    spec.task = ModelTask::Detection;
    spec.fileName = "tiny-found.onnx";
    spec.labelSetId = names.id;
    CHECK(manager.registry().addUserModel(spec, &error));
    manager.setUserPath(spec.id, TestPaths::data("detectors/rfdetr_outlines.onnx"));
    manager.use(spec.id);
    {
        PredictionStore store;
        AutoAnnotator annotator(&project, &store);
        int looked = -1;
        over = false;
        QObject::connect(&annotator, &AutoAnnotator::finished, &annotator, [&](int frames, int, const QString &why) { looked = frames; problem = why; over = true; });
        CHECK(annotator.runOnFrames(all, &error) && waitFor([&] { return over; }, 60000));
        CHECK(problem.isEmpty() && looked == 7 && annotator.warning().contains('1'));
    }

    // Scores keep what was found until the line was gone for good; of another source there is nothing to keep.
    const int car = project.labelSchema().addClass("car", Qt::red);
    for (int f : all) {
        FrameAnnotations labels;
        labels.addShape(AnnoShape::makeRect(QRectF(100, 100, 200, 200), car));
        project.setAnnotations(f, labels);
    }
    {
        ScoreRun scores(&project);
        ModelRun kept;
        over = false;
        RemoteModel::s_patienceMs = 1000;
        QObject::connect(&scores, &ScoreRun::progress, &scores, [&](int now) {
            if (now == 4)
                breakLine();
        });
        QObject::connect(&scores, &ScoreRun::finished, &scores, [&](const ModelRun &found, const QString &why) { kept = found; problem = why; over = true; });
        ScoreRun::Settings settings;
        settings.frames = all;
        CHECK(scores.start(settings, &error) && waitFor([&] { return over; }, 60000));
        CHECK(!problem.isEmpty() && kept.frames.size() >= 3 && kept.frames.size() < 7);
        s_broken = false;
        CHECK(reachIt());
        over = false;
        CHECK(scores.start(settings, &error));
        scores.abort();
        CHECK(over && kept.isEmpty() && !problem.isEmpty());
    }
    comeBack();
    manager.use(before);
    breakLine();

    // Cancel does not wait for the line.
    over = false;
    breakAt = -1;
    RemoteModel::s_patienceMs = 90000;
    CHECK(run.start({7, 6}, &error));
    run.cancel();
    CHECK(waitFor([&] { return over; }, 5000));

    RemoteModel::s_patienceMs = patience;
    s_broken = false;
    CHECK(reachIt());     // from here on nothing opens the line, so this can be put back
    RemoteLink::s_instead = instead;
}
