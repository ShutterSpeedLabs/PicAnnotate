// Everything that models can suggest, in one run: classes proposed, objects, texts and classes
// of images, paused and gone on with.
static void testSuggest()
{
    std::printf("-- suggest labels: classes proposed, objects, texts, classes of images\n");
    // ---- names, and what they are counted as
    CHECK(ClassProposer::singular("Cars") == "car" && ClassProposer::singular("traffic lights") == "traffic light" && ClassProposer::singular("bus") == "bus" && ClassProposer::singular("Buses") == "bus" && ClassProposer::singular("people") == "person");
    CHECK(ClassProposer::singular("glass") == "glass" && ClassProposer::singular("boxes") == "box" && ClassProposer::singular("berries") == "berry" && ClassProposer::singular("scissors") == "scissors" && ClassProposer::singular("cactus") == "cactus");
    QStringList objects, scenes;
    CHECK(ClassProposer::read(R"({"objects":["Cars","car","Person."],"scene":["Night"]})", &objects, &scenes) && objects == QStringList({"car", "person"}) && scenes == QStringList{"night"});
    CHECK(!ClassProposer::read("no idea", &objects, &scenes));
    const auto counted = ClassProposer::counted({{"car", "person"}, {"car", "dog"}, {"car", "person", "bin"}, {"dog"}});
    CHECK(counted.size() == 3 && counted[0].name == "car" && counted[0].images == 3);
    const auto known = SuggestRun::knownAs({"pedestrian", "cars", "helmet", "person"}, {"person", "car", "dog"});
    CHECK(known.size() == 2 && known.value("person") == "pedestrian" && known.value("car") == "cars");

    // ---- the images, and a server that answers by what it is asked for
    Bench b(50);
    FakeServer server;
    QSet<QString> prompts;
    int boxes = 0, classes = 0, texts = 0, looks = 0;
    server.answer = [&](const QString &, const QJsonObject &body) {
        const QString prompt = promptOf(body);
        QString answer;
        if (prompt.contains("could be marked with a box")) {
            ++looks;
            answer = looks % 2 ? R"({"objects":["helmets","person","ladder"],"scene":["indoor","day"]})" : R"({"objects":["helmet","people"],"scene":["indoor","night"]})";
        } else if (prompt.contains("Detect every instance")) {
            ++boxes;
            answer = R"({"objects":[{"bbox_2d":[100,100,400,500],"label":"helmet"},{"bbox_2d":[500,100,900,900],"label":"person"},{"bbox_2d":[1,1,30,30],"label":"cat"}]})";
        } else if (prompt.contains("indoor")) {
            ++classes;
            answer = R"({"classes":["indoor"],"class":"indoor"})";
        } else {
            ++texts;
            answer = R"({"caption":"Two workers stand in a hall next to a ladder.","questions":[]})";
        }
        prompts.insert(prompt.left(60));
        return FakeServer::Reply{200, FakeServer::chat(answer), 2};
    };
    ChatServer::Settings settings;
    settings.url = server.url();
    settings.model = "seer";
    settings.atOnce = 2;
    QString error;

    ClassProposer proposer(&b.project);
    ClassProposer::Proposal proposal;
    QObject::connect(&proposer, &ClassProposer::finished, [&](const ClassProposer::Proposal &p) { proposal = p; });
    CHECK(ClassProposer::someFrames(b.project, 20).size() == 20 && ClassProposer::someFrames(b.project, 100).size() == 50 && ClassProposer::someFrames(b.project, 5) == QList<int>({5, 15, 25, 35, 45}));
    CHECK(proposer.start(settings, "a building site", 20, &error) && QTest::qWaitFor([&] { return !proposer.isRunning(); }, 20000));
    CHECK(looks == 20 && proposal.images == 20 && proposal.objects.size() == 3 && proposal.objects[0].name == "helmet" && proposal.objects[0].images == 20 && proposal.objects[1].name == "person" && proposal.objects[2].name == "ladder" && proposal.scenes[0].name == "indoor");

    PredictionStore store;
    PredictionController controller(&b.project, &b.annotations, &store);
    SuggestRun run(&b.project, &b.annotations, &store, &controller);
    SuggestRun::Plan plan;
    plan.server = settings;
    plan.finder = SuggestRun::Finder::Seeing;
    plan.classes = QStringList{"helmet", "person"};
    plan.captions = true;
    plan.imageClasses = QStringList{"indoor", "outdoor"};
    QList<int> all;
    for (int i = 0; i < 50; ++i)
        all << i;
    CHECK(!run.start({}, plan, &error) && !error.isEmpty());
    { SuggestRun::Plan none = plan; none.classes.clear(); CHECK(!run.start(all, none, &error) && error.contains("Say which objects")); none = SuggestRun::Plan(); none.objects = false; CHECK(!run.start(all, none, &error)); }
    // ---- ten to try
    CHECK(run.start(all.mid(0, 10), plan, &error) && QTest::qWaitFor([&] { return !run.isRunning(); }, 20000));
    CHECK(run.summary().images == 10 && run.summary().objects == 20 && run.summary().texts == 10 && run.summary().classified == 10 && run.left().isEmpty() && run.summary().error.isEmpty());
    CHECK(store.allPredictions(3).size() == 2 && store.allPredictions(3)[0].modelClassName == "helmet" && store.allPredictions(12).isEmpty() && run.imageClasses().value(4) == QStringList{"indoor"});
    // Suggestions, and no labels.
    CHECK(b.project.totalShapeCount() == 0 && DraftWriter::draftsOn(b.project, 3) == 1 && b.project.annotationsAt(3).imageClasses().isEmpty());
    // ---- the rest, paused after the first batch and gone on with
    bool paused = false;
    const auto stop = QObject::connect(&run, &SuggestRun::progress, [&](const QString &, int done, int total) { if (!paused && done >= 25 && total == 40) { paused = true; run.pause(); } });
    CHECK(run.start(all.mid(10), plan, &error) && QTest::qWaitFor([&] { return !run.isRunning(); }, 20000));
    QObject::disconnect(stop);
    CHECK(run.summary().paused && run.summary().images == 20 && run.left() == all.mid(30));
    CHECK(run.start(run.left(), plan, &error) && QTest::qWaitFor([&] { return !run.isRunning(); }, 20000) && run.left().isEmpty() && run.summary().images == 20);
    CHECK(store.frames().size() == 50 && store.totalCount() == 100);
    int drafts = 0;
    for (int i = 0; i < 50; ++i)
        drafts += DraftWriter::draftsOn(b.project, i);
    CHECK(drafts == 50);    // none twice, although a batch was done again
    // ---- a server that is gone
    server.answer = [](const QString &, const QJsonObject &) { return FakeServer::Reply{500, "{}", 1}; };
    ChatServer::s_waitMs = 1;
    CHECK(run.start(all, plan, &error) && QTest::qWaitFor([&] { return !run.isRunning(); }, 30000) && !run.summary().error.isEmpty() && !run.left().isEmpty());
    // The source changes under it.
    server.answer = [](const QString &, const QJsonObject &) { return FakeServer::Reply{200, FakeServer::chat("{}"), 2000}; };
    CHECK(run.start(all, plan, &error));
    QTest::qWait(30);
    run.abort();
    CHECK(!run.isRunning() && run.left().isEmpty());

    // ---- the window
    settings.save();
    b.project.labelSchema().ensureClass("helmet");
    SuggestDialog dialog(b.project);
    dialog.show();
    auto *list = dialog.findChild<QListWidget *>("suggestClasses");
    CHECK(list->count() == 3 && list->item(2)->text() == "helmet" && dialog.hasComputer());
    dialog.showProposal(proposal);
    CHECK(list->count() == 5 && list->item(3)->text() == "person" && list->item(3)->checkState() == Qt::Checked);
    CHECK(dialog.plan().classes == QStringList({"car", "text", "helmet", "person", "ladder"}) && dialog.plan().finder != SuggestRun::Finder::Detector);
    for (int i : {0, 1, 2, 4})
        list->item(i)->setCheckState(Qt::Unchecked);
    CHECK(dialog.plan().classes == QStringList{"person"});
    CHECK(dialog.trialFrames().size() == 10 || dialog.allFrames().isEmpty());
    if (const QString shots = TestPaths::shots(); !shots.isEmpty()) {
        QTest::qWait(200);
        dialog.grab().save(shots + "/suggest.png");
    }
    SuggestRun::Summary summary;
    summary.images = 10;
    summary.objects = 20;
    dialog.noteFinished({0, 1});
    dialog.showSummary(summary, 0);
    CHECK(!dialog.allFrames().contains(0));
}
