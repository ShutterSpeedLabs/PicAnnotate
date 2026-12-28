// Which Pythons and which CUDA a computer has: made up here, one of every kind.

static void putFile(const QString &path, const QByteArray &text = "x")
{
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly) && file.write(text) == text.size());
}

// The program and the packages where this system has them.
static QString madePython(const QString &folder, bool conda, const char *version, const QStringList &packages)
{
#ifdef Q_OS_WIN
    const QString python = folder + (conda ? "/python.exe" : "/Scripts/python.exe"), place = folder + "/Lib/site-packages/";
    if (conda)
        putFile(folder + "/Scripts/pip.exe");
#else
    const QString python = folder + "/bin/python3", place = folder + "/lib/python3.12/site-packages/";
#endif
    putFile(python);
    if (conda)
        putFile(folder + "/conda-meta/python-" + version + "-h7ce57fb_100.json", "{}");
    else
        putFile(folder + "/pyvenv.cfg", QByteArray("home = /usr/bin\nversion = ") + version + "\n");
    for (const QString &one : packages) {
        QDir().mkpath(place + one.section('=', 0, 0));
        if (one.contains('='))
            QDir().mkpath(place + one.section('=', 0, 0) + "-" + one.section('=', 1, 1) + ".dist-info");
    }
    return python;
}

static QJsonObject asked(const QJsonObject &question, QString *error = nullptr, bool there = false)
{
    QJsonObject answer;
    QString why;
    bool told = false;
    if (there)
        theLink()->ask(question, {}, qApp, [&](const RemoteAnswer &a) { answer = a.data; why = a.ok ? QString() : a.error; told = true; }, 60000);
    else
        PythonDesk::instance().answer(question, qApp, [&](const QJsonObject &a, const QString &e) { answer = a; why = e; told = true; });
    CHECK(waitFor([&] { return told; }, 60000));
    if (error)
        *error = why;
    else
        CHECK(why.isEmpty());
    return answer;
}

static QJsonObject foundAt(const QJsonObject &answer, const QString &python)
{
    for (const QJsonValue &one : answer["found"].toArray()) {
        if (one["path"].toString().compare(python, Qt::CaseInsensitive) == 0)
            return one.toObject();
    }
    return {};
}

static void testPythons()
{
    Part part("Pythons on every drive");
    using Kind = PythonFinder::Found::Kind;
    QTemporaryDir drive;
    const QString top = QDir::cleanPath(QFileInfo(drive.path()).canonicalFilePath());
    const QStringList all{"torch=2.15.0+cu134", "torchvision", "transformers", "peft", "accelerate"};
    const QString venv = madePython(top + "/work/a/b/c/project/.venv", false, "3.12.3", all);
    const QString conda = madePython(top + "/PyEnv/testenv", true, "3.14.10", {"torch=2.15.0+cu134", "torchvision"});
    const QString old = madePython(top + "/PyEnv/old one", true, "3.9.2", {});
    const QString base = madePython(top + "/Program/miniconda3", true, "3.14.10", {});
    const QString inner = madePython(top + "/Program/miniconda3/envs/inner", true, "3.12.1", {});
    // What is no Python of anybody: conda's store, templates, packages and Git's own files.
    madePython(top + "/Program/miniconda3/pkgs/python-3.14.10-h7", true, "3.14.10", {});
    madePython(top + "/x/node_modules/y", false, "3.12.3", {});
#ifdef Q_OS_WIN
    const QString program = top + "/Program/Blender 5.3/python/bin/python.exe", plain = top + "/tools/Python312/python.exe";
    putFile(program);
    putFile(plain);
    putFile(top + "/tools/Python312/python3.dll");
    putFile(top + "/tools/Python312/python312.dll");
    putFile(top + "/tools/Python312/Lib/venv/scripts/nt/python.exe");
    putFile(top + "/Microsoft/WindowsApps/python.exe");
#endif
    std::atomic_bool stop{false};
    QStringList found = PythonFinder::search({top}, stop);
    for (const QString &one : {venv, conda, old, base, inner})
        CHECK(found.contains(one));
    CHECK(found.filter("node_modules").isEmpty() && found.filter("pkgs").isEmpty());
    auto one = PythonFinder::look(conda);
    CHECK(one && one->kind == Kind::Conda && one->version == "3.14.10" && one->torch == "2.15.0+cu134" && one->isNewEnough() && one->folder == top + "/PyEnv/testenv");
    CHECK(one && one->lacks(false) == QStringList({"transformers", "peft", "accelerate"}) && one->lacks(true) == QStringList({"rfdetr", "pytorch_lightning", "onnx"}));
    one = PythonFinder::look(venv);
    CHECK(one && one->kind == Kind::Venv && one->version == "3.12.3" && one->lacks(false).isEmpty() && one->folder.endsWith("/.venv"));
    one = PythonFinder::look(old);
    CHECK(one && one->version == "3.9.2" && !one->isNewEnough() && one->torch.isEmpty());
#ifdef Q_OS_WIN
    CHECK(found.contains(program) && found.contains(plain));
    one = PythonFinder::look(program);
    CHECK(one && one->kind == Kind::Program);
    one = PythonFinder::look(plain);
    CHECK(one && one->kind == Kind::Installed && one->version == "3.12");
    CHECK(!PythonFinder::look(top + "/Microsoft/WindowsApps/python.exe") && !PythonFinder::look(top + "/tools/Python312/Lib/venv/scripts/nt/python.exe"));
    // A conda environment finds its libraries by PATH, and nothing of another Python leads it astray.
    qputenv("PYTHONPATH", "x");
    const QProcessEnvironment with = PythonFinder::environment(conda);
    CHECK(with.value("PATH").startsWith(QDir::toNativeSeparators(top + "/PyEnv/testenv;")) && with.value("PATH").contains("testenv\\Library\\bin") && !with.contains("PYTHONPATH") && with.value("PYTHONUTF8") == "1");
    CHECK(!PythonFinder::environment(venv).value("PATH").contains(".venv"));
    qunsetenv("PYTHONPATH");
#endif
    // One that a program has made for itself.
    const QString tool = madePython(top + "/uv/tools/ruff", false, "3.12.3", {});
    CHECK(PythonFinder::look(tool) && PythonFinder::look(tool)->kind == Kind::Program && PythonFinder::look(tool, true)->kind == Kind::Venv);
    // A card counts once, with its newest driver; two that are alike count twice.
    const GraphicsCard old1{"NVIDIA RTX A1000", GraphicsCard::Maker::Nvidia, "31.0.15.5234", QDate(2024, 4, 1)}, new1{"NVIDIA RTX A1000", GraphicsCard::Maker::Nvidia, "32.0.15.9672", QDate(2026, 6, 1)};
    CHECK(GraphicsCards::withoutOldDrivers({old1, new1}).size() == 1 && GraphicsCards::withoutOldDrivers({old1, new1}).first().driver == new1.driver && GraphicsCards::withoutOldDrivers({new1, new1}).size() == 2);
    CHECK(!PythonFinder::look(top + "/nothing/python.exe") && PythonFinder::pythonIn(top + "/PyEnv/testenv") == conda && PythonFinder::pythonIn(top).isEmpty());
    // Stopped before it began: at once, and without a word.
    stop = true;
    CHECK(PythonFinder::search({top}, stop).isEmpty());
    // This computer's own: quick, and there is at least one drive.
    QElapsedTimer clock;
    clock.start();
    CHECK(!PythonFinder::drives().isEmpty());
    const QStringList usual = PythonFinder::known();
    std::printf("   the usual places: %d Pythons in %lld ms\n", int(usual.size()), clock.elapsed());

    // The desk: searched, remembered, chosen.
    const QString mine = TrainRun::chosenPython(false), detectorMine = TrainRun::chosenPython(true);
    TrainRun::rememberPython({}, false);
    TrainRun::rememberPython({}, true);
    PythonDesk::s_drives = {top};
    CHECK(foundAt(asked({{"op", "python.list"}}), conda).isEmpty());
    asked({{"op", "python.search"}});
    CHECK(waitFor([] { return !PythonDesk::instance().isBusy(); }, 30000));
    QJsonObject list = asked({{"op", "python.list"}});
    CHECK(!foundAt(list, conda).isEmpty() && !foundAt(list, venv).isEmpty() && !list["searching"].toBool() && !list["searched"].toString().isEmpty());
    CHECK(foundAt(list, conda)["lacks"].toObject()["language"].toArray().size() == 3 && foundAt(list, conda)["kind"].toString() == "conda" && !foundAt(list, old)["enough"].toBool());
    QString error;
    asked({{"op", "python.choose"}, {"detectors", false}, {"path", old}}, &error);
    CHECK(error.contains("3.11"));
    asked({{"op", "python.choose"}, {"detectors", false}, {"path", top + "/x"}}, &error);
    CHECK(error.contains("no Python"));
    // The folder is enough.
    asked({{"op", "python.choose"}, {"detectors", false}, {"path", QDir::toNativeSeparators(top + "/PyEnv/testenv")}});
    CHECK(TrainRun::localPython(false).compare(conda, Qt::CaseInsensitive) == 0 && TrainRun::localPython(true) != conda);
    asked({{"op", "python.unheard"}}, &error);
    CHECK(!error.isEmpty());

    // The window.
    {
        PythonDialog window({}, false);
        window.show();
        auto *tree = window.findChild<QTreeWidget *>("pythonList");
        auto *use = window.findChild<QPushButton *>("pythonUse"), *install = window.findChild<QPushButton *>("pythonInstall");
        CHECK(waitFor([&] { return tree->topLevelItemCount() > 4; }, 20000));
        const auto rowOf = [tree](const QString &text) {
            for (int i = 0; i < tree->topLevelItemCount(); ++i) {
                if (tree->topLevelItem(i)->text(0).contains(text))
                    return tree->topLevelItem(i);
            }
            return static_cast<QTreeWidgetItem *>(nullptr);
        };
        QTreeWidgetItem *test = rowOf("testenv");
        CHECK(test && tree->currentItem() == test && test->font(0).bold() && test->text(4) == "transformers, peft, accelerate" && install->isEnabled());
        CHECK(rowOf(".venv") && rowOf(".venv")->text(4) == "nothing" && rowOf("old one") && rowOf("old one")->text(4).contains("3.11"));
        if (const QString shots = TestPaths::shots(); !shots.isEmpty())
            window.grab().save(shots + "/pythons.png");
        tree->setCurrentItem(rowOf("old one"));
        CHECK(!use->isEnabled() && !install->isEnabled());
#ifdef Q_OS_WIN
        CHECK(!rowOf("Blender"));
        window.findChild<QCheckBox *>("pythonAll")->setChecked(true);
        CHECK(rowOf("Blender") && rowOf("testenv"));
        tree->setCurrentItem(rowOf("Blender"));
        CHECK(!install->isEnabled());
#endif
        // Another kind of training needs other things.
        window.findChild<QComboBox *>("pythonKind")->setCurrentIndex(0);
        CHECK(rowOf("testenv")->text(4) == "rfdetr, pytorch_lightning, onnx");
        window.findChild<QComboBox *>("pythonKind")->setCurrentIndex(1);
        tree->setCurrentItem(rowOf(".venv"));
        CHECK(use->isEnabled() && !install->isEnabled());
        use->click();
        CHECK(waitFor([&] { return window.hasChanged(); }, 10000) && TrainRun::localPython(false).compare(venv, Qt::CaseInsensitive) == 0);
    }
    asked({{"op", "python.choose"}, {"detectors", false}, {"path", ""}});
    CHECK(TrainRun::chosenPython(false).isEmpty());

    // The same questions to the other computer; its trainings then use the chosen one.
    CHECK(waitFor([] { theLink()->connectNow(); return theLink()->state() == RemoteLink::State::Ready; }, 30000));
    asked({{"op", "python.choose"}, {"detectors", true}, {"path", conda}}, nullptr, true);
    list = asked({{"op", "python.list"}}, nullptr, true);
    CHECK(list["used"].toObject()["detectors"].toString().compare(conda, Qt::CaseInsensitive) == 0 && !foundAt(list, conda).isEmpty());
    asked({{"op", "python.choose"}, {"detectors", true}, {"path", ""}}, nullptr, true);
    asked({{"op", "python.choose"}, {"detectors", true}, {"path", top + "/x"}}, &error, true);
    CHECK(error.contains("no Python"));

    PythonDesk::s_drives.clear();
    QSettings().remove("python");
    TrainRun::rememberPython(mine, false);
    TrainRun::rememberPython(detectorMine, true);
}

static void testInstalledCuda()
{
    Part part("a CUDA that is installed");
    QTemporaryDir made;
    const QString folder = made.path() + "/CUDA/v13.3/bin/x64";
    QDir().mkpath(folder);
    QStringList names;
    for (const CudaSetup::Package &one : CudaSetup::packages())
        names << one.gives;
    if (names.isEmpty())
        return;      // a Mac
    CudaSetup::s_folders = {made.path() + "/nothing", folder};
    const int all = int(CudaSetup::packages().size());
    QSettings().remove("ai/gpu/cudaOnlyOwn");
    CHECK(all == 5 && CudaSetup::lacking().size() == all && CudaSetup::installedFolder().isEmpty() && CudaSetup::installedVersion().isEmpty());
    const qint64 whole = CudaSetup::downloadBytes();
    for (const QString &name : std::as_const(names))
        putFile(folder + '/' + QString(name).replace('*', "3"));
    CHECK(CudaSetup::installedFolder() == folder && CudaSetup::installedVersion() == "13.3");
    QStringList left;
    for (const CudaSetup::Package &one : CudaSetup::lacking())
        left << one.name;
    CHECK(left.size() == 2 && left.join(' ').contains("cuda_ep") && left.join(' ').contains("cudnn") && CudaSetup::downloadBytes() < whole && CudaSetup::downloadBytes() > 400000000);
    // One library of a package is gone: that package is fetched.
    const QStringList blas = CudaSetup::standIns(CudaSetup::packages().at(3), {folder});
    CHECK(blas.size() == 2 && QFile::remove(blas.last()) && CudaSetup::lacking().size() == 3);
    putFile(blas.last());

    // What the fetched part takes from there.
    const QString mine = made.path() + "/gpu/cuda";
    CHECK(CudaSetup::borrowed(mine).isEmpty() && CudaSetup::isWhole(mine));
    putFile(mine + "/borrowed.json", QJsonDocument(QJsonObject{{"files", QJsonArray::fromStringList(blas)}}).toJson());
    CHECK(CudaSetup::borrowed(mine) == blas && CudaSetup::isWhole(mine));
    CHECK(QFile::remove(blas.first()) && !CudaSetup::isWhole(mine));       // that CUDA was taken away
    putFile(blas.first());
    QSettings().setValue("ai/gpu/cudaOnlyOwn", true);                       // or it did not run with it
    CHECK(!CudaSetup::isWhole(mine) && CudaSetup::lacking().size() == all && CudaSetup::downloadBytes() == whole);
    QSettings().remove("ai/gpu/cudaOnlyOwn");
    CudaSetup::s_folders.clear();

    // In words.
    QJsonObject answer = freshUbuntu(true), parts = answer["parts"].toObject();
    parts["cuda"] = QJsonObject{{"state", "missing"}, {"bytes", 5.6e8}, {"installed", "13.3"}, {"folder", "D:/CUDA/v13.3/bin"}, {"whole", false}};
    parts["language"] = QJsonObject{{"state", "missing"}, {"chosen", true}, {"path", "D:/PyEnv/testenv/python.exe"}, {"lacks", QJsonArray{"peft", "accelerate"}}, {"bytes", 8e9}, {"python", true}};
    answer["parts"] = parts;
    const QVector<RemoteParts::Part> said = RemoteParts::from(answer);
    using Way = RemoteParts::Part::Way;
    CHECK(partIn(said, "cuda").state.contains("13.3 is there") && partIn(said, "cuda").about.contains("D:/CUDA") && partIn(said, "cuda").way == Way::Here);
    CHECK(partIn(said, "language").state.contains("peft, accelerate") && partIn(said, "language").way == Way::Not && partIn(said, "language").about.contains("Choose Python") && partIn(said, "detectors").about.contains("Choose Python"));
}
