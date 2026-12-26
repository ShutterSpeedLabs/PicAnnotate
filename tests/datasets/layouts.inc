// Folders that no format describes: labels among the images, every image in several versions,
// a folder for each recording, and names that hide which frames belong together.
static void city(const QString &r, const QStringList &recordings, int frames, const QByteArray &label = "0 0.5 0.5 0.2 0.4\n2 0.25 0.5 0.1 0.2\n")
{
    for (const QString &rec : recordings) {
        const QString date = rec.section('/', -1).remove("_done");
        for (int i = 0; i < frames; ++i) {
            const QString name = QString("frameIndex_%1_%2").arg(i * 10).arg(date);
            img(r + "/" + rec + "/annotations/" + name + ".jpg");
            put(r + "/" + rec + "/annotations/" + name + ".txt", i % 3 ? label : QByteArray("\n"));
            img(r + "/" + rec + "/16BitTransformed/" + name + ".png", 64, 48, QImage::Format_Grayscale16);
        }
        for (int i = 0; i < frames * 4; ++i)
            img(r + "/" + rec + QString("/16BitFrames/frameIndex_%1_%2.png").arg(i * 5).arg(date), 64, 48, QImage::Format_Grayscale16);
        put(r + "/" + rec + "/weather.txt", "rain\n");
    }
}

static void testLayouts(const QString &r)
{
    std::printf("-- unusual folders\n");
    const QStringList recordings{"Denmark/Copenhagen/2019-11-26_18.32.07_done", "Denmark/Copenhagen/2019-11-27_09.06.54_done", "Germany/Berlin/2019-11-16_23.08.04_done",
                                 "Poland/Warsaw/2019-12-19_20.37.04_done", "Poland/Szczecin/2019-11-15_19.45.59_done"};
    city(r + "/city", recordings, 12);
    auto l = load(r + "/city");
    CHECK(l->format == "yolo" && l->found.sources[0].labelFileCount == 60);
    CHECK(l->set.versions == QStringList({".", "16BitFrames", "16BitTransformed"}) && l->set.version == ".");
    CHECK(l->p.frameCount() == 60 && l->set.missingImages == 0 && l->read.shapes == 80);
    CHECK(l->p.framePath(0).endsWith(".jpg") && l->p.framePath(0).contains("/annotations/"));
    l = load(r + "/city", 0, "16BitTransformed"); CHECK(l->p.frameCount() == 60 && l->read.shapes == 80 && l->p.framePath(0).contains("/16BitTransformed/"));
    l = load(r + "/city", 0, "16BitFrames"); CHECK(l->p.frameCount() == 60 && l->read.shapes == 80 && l->p.framePath(7).contains("/16BitFrames/"));
    // One recording alone, and one city.
    l = load(r + "/city/" + recordings[2]); CHECK(l->p.frameCount() == 12 && l->set.version == "." && l->set.versions.size() == 3);
    l = load(r + "/city/Denmark"); CHECK(l->p.frameCount() == 24 && l->set.version == ".");
    // A recording is never cut in two by a split.
    l = load(r + "/city");
    ExportOptions o; o.valSplit = 0.2; QList<int> all; for (int i = 0; i < 60; ++i) all << i;
    const auto whole = [&](const Project &p, const std::function<QString(const QString &)> &recordingOf) {
        const SplitPlan plan = planSplit(p, all, o); QMap<QString, QSet<int>> seen; int val = 0;
        for (int i = 0; i < 60; ++i) { seen[recordingOf(p.frameLabel(i))].insert(int(plan.parts[i])); val += plan.parts[i] == DatasetPart::Val; }
        return val == 12 && std::all_of(seen.begin(), seen.end(), [](const QSet<int> &s) { return s.size() == 1; }); };
    CHECK(whole(l->p, [](const QString &n) { return n.section('_', -2); }));
    // The same with all recordings in one folder: the date in the name tells them apart.
    for (const QString &rec : recordings) for (int i = 0; i < 12; ++i) { const QString n = QString("/flat/frameIndex_%1_%2").arg(i * 10).arg(rec.section('/', -1).remove("_done")); img(r + n + ".jpg"); put(r + n + ".txt", "1 0.5 0.5 0.2 0.4\n"); }
    l = load(r + "/flat"); CHECK(l->p.frameCount() == 60 && whole(l->p, [](const QString &n) { return n.section('_', -2); }));
    // Letters by chance after the number do not make a video of each frame.
    for (int v = 0; v < 5; ++v) for (int i = 0; i < 12; ++i) img(r + QString("/chance/video-%1-frame-%2-%3.jpg").arg(QChar('a' + v)).arg(i, 6, 10, QChar('0')).arg(QChar('A' + i * 2) + QString("x%1q").arg(v * 31 + i * 7)));
    { Project p; QString e; CHECK(p.openFolder(r + "/chance", &e)); CHECK(whole(p, [](const QString &n) { return n.section('-', 0, 1); })); }

    // Versions beside folders of labels, one pair for each recording.
    for (const char *rec : {"a1", "b2", "c3"}) for (int i = 0; i < 4; ++i) { const QString n = QString("%1_%2").arg(rec).arg(i); img(r + "/pairs/" + rec + "/rgb/" + n + ".jpg"); img(r + "/pairs/" + rec + "/ir/" + n + ".png", 64, 48, QImage::Format_Grayscale8); put(r + "/pairs/" + rec + "/labels/" + n + ".txt", "0 0.5 0.5 0.2 0.4\n"); }
    l = load(r + "/pairs"); CHECK(l->set.versions == QStringList({"ir", "rgb"}) && l->p.frameCount() == 12 && l->read.shapes == 12);
    l = load(r + "/pairs", 0, "rgb"); CHECK(l->set.version == "rgb" && l->p.frameCount() == 12 && l->p.framePath(11).endsWith("rgb/c3_3.jpg"));
    // The kind outside, the recordings below it.
    for (const char *kind : {"rgb", "ir", "labels"}) for (const char *rec : {"cam1", "cam2", "cam3"}) for (int i = 0; i < 4; ++i) { const QString n = QString("/kinds/%1/%2/%3").arg(kind, rec).arg(i); if (*kind == 'l') put(r + n + ".txt", "0 0.5 0.5 0.2 0.4\n"); else img(r + n + ".jpg"); }
    l = load(r + "/kinds", 0, "ir"); CHECK(l->set.versions == QStringList({"ir", "rgb"}) && l->set.version == "ir" && l->p.frameCount() == 12);
    // Every recording has an image 1: that of the next one is no version of it.
    for (const char *rec : {"r1", "r2"}) for (int i = 0; i < 4; ++i) { img(r + QString("/same/%1/%2.%3").arg(rec).arg(i).arg(*rec && rec[1] == '1' ? "jpg" : "png")); put(r + QString("/same/%1/%2.txt").arg(rec).arg(i), "0 0.5 0.5 0.2 0.4\n"); }
    l = load(r + "/same"); CHECK(l->set.versions.isEmpty() && l->p.frameCount() == 8 && l->read.shapes == 8);
    // Drawn masks beside the label files are not what was labelled.
    for (int i = 0; i < 4; ++i) { img(r + QString("/masks/images/%1.jpg").arg(i)); img(r + QString("/masks/annotations/%1.png").arg(i), 64, 48, QImage::Format_Grayscale8); put(r + QString("/masks/annotations/%1.txt").arg(i), "0 0.5 0.5 0.2 0.4\n"); }
    l = load(r + "/masks"); CHECK(l->format == "yolo" && l->p.frameCount() == 4 && l->p.framePath(0).contains("/images/"));
}

using Names = QMap<int, QString>;
static QString shown(const Names &names) { QStringList l; for (auto it = names.begin(); it != names.end(); ++it) l << QString("%1=%2").arg(it.key()).arg(it.value()); return l.join(", "); }
struct Text { const char *text; Names names; };
static const QVector<Text> &readmes()
{
    static const QVector<Text> all{
        {"classes:\n0 pedestrian\n1 cyclist\n2 car", {{0, "pedestrian"}, {1, "cyclist"}, {2, "car"}}},
        {"Our thermal set was recorded in 2019 at 30 fps with a FLIR camera, 640x480.\nThe annotation uses numbers: zero stands for a person, 1 is a bicycle, two means a dog.\nPlease cite us.", {{0, "person"}, {1, "bicycle"}, {2, "dog"}}},
        {"Labels (YOLO Darknet format). Class ids: 0-helmet, 1-no helmet, 2-vest, 3-no vest. Images 1920x1080.", {{0, "helmet"}, {1, "no helmet"}, {2, "vest"}, {3, "no vest"}}},
        {"| id | meaning |\n|---|---|\n| 0 | crack |\n| 1 | spalling |\n| 2 | corrosion stain |", {{0, "crack"}, {1, "spalling"}, {2, "corrosion stain"}}},
        {"README\nPhotos of fruit. We labelled apples as 0, bananas as 1 and oranges as 2. Contact: lab@example.org, room 12.", {{0, "apples"}, {1, "bananas"}, {2, "oranges"}}},
        {"Version 3 of the dataset, 1200 images.\ncat: 0\ndog: 1\nrabbit: 2\nbird: 3", {{0, "cat"}, {1, "dog"}, {2, "rabbit"}, {3, "bird"}}},
        {"names = ['truck', 'bus', 'van']\nnc = 3", {{0, "truck"}, {1, "bus"}, {2, "van"}}},
        {"Annotated by students in May 2021. In the txt files the first number is the class. 0: weed; 1: sugar beet. The others are the box.", {{0, "weed"}, {1, "sugar beet"}}},
        {"The dataset has the classes pedestrian, occluded pedestrian, body parts, cyclist and motorcyclist, numbered from 0 in this order.", {{0, "pedestrian"}, {1, "occluded pedestrian"}, {2, "body parts"}, {3, "cyclist"}, {4, "motorcyclist"}}},
        {"This folder holds 500 pictures of a street taken by drone at 80 m. License CC BY 4.0. Do not redistribute.", {}},
        {"CLASS LIST\n(0) solar panel\n(1) hot spot\n(2) broken cell", {{0, "solar panel"}, {1, "hot spot"}, {2, "broken cell"}}},
        {"person=0 rider=1 car=2 truck=3 train=4", {{0, "person"}, {1, "rider"}, {2, "car"}, {3, "truck"}, {4, "train"}}},
        {"Two kinds of defects are marked, scratches (class 0) and dents (class 1). Lighting: 3 lamps.", {{0, "scratches"}, {1, "dents"}}},
        {"weather: rain\ntemperature: 9.5\nspeed: 0", {}},
        {"The label numbers mean: 0 forklift, 1 pallet, 2 worker, 3 shelf", {{0, "forklift"}, {1, "pallet"}, {2, "worker"}, {3, "shelf"}}},
        {"LABELS = {0: 'ripe tomato', 1: 'green tomato'}", {{0, "ripe tomato"}, {1, "green tomato"}}},
        {"We thank all helpers. A nurse checked every image. Ids start with zero: polyp is zero, ulcer is one, bleeding is two.", {{0, "polyp"}, {1, "ulcer"}, {2, "bleeding"}}},
        {"id;name\n0;drone\n1;airplane\n2;helicopter\n3;bird", {{0, "drone"}, {1, "airplane"}, {2, "helicopter"}, {3, "bird"}}},
        {"Photos were taken from 2 to 4 pm in 3 cities. No people were harmed.", {}},
        {"Class 0 = pothole (any size). Class 1 = manhole cover. All images are 1280 x 720 and blurred for privacy.", {{0, "pothole"}, {1, "manhole cover"}}},
        {"There are four kinds of ships, in the order of their numbers from 0: tanker, container ship, ferry, sailing boat.", {{0, "tanker"}, {1, "container ship"}, {2, "ferry"}, {3, "sailing boat"}}},
        {"fire -> 0\nsmoke -> 1", {{0, "fire"}, {1, "smoke"}}},
        {"Die Klassen: 0 Fussgaenger, 1 Radfahrer, 2 Auto", {{0, "Fussgaenger"}, {1, "Radfahrer"}, {2, "Auto"}}},
        {"sensor: FLIR Tau2\nlens: 19 mm\nframes: 5030", {}},
        {"In this set 0 marks healthy leaves, 1 marks rust and 2 marks mildew. Split: 80/20.", {{0, "healthy leaves"}, {1, "rust"}, {2, "mildew"}}},
        {"train: images/train\nval: images/val\nnc: 2\nnames:\n  0: knife\n  1: scissors", {{0, "knife"}, {1, "scissors"}}},
        // Not in the trials that the rules were made with.
        {"names:\n- boat\n- buoy\n- harbour wall\n", {{0, "boat"}, {1, "buoy"}, {2, "harbour wall"}}},
        {"1. Cow\n2. Sheep\n3. Goat\n", {{1, "Cow"}, {2, "Sheep"}, {3, "Goat"}}},
        {"{\"0\": \"open door\", \"1\": \"closed door\"}", {{0, "open door"}, {1, "closed door"}}},
        {"The camera ran at 25 fps, exposure 10 ms, for 3 days in 2 forests.", {}},
        {"File list:\nimage_001.jpg 1\nimage_002.jpg 0\nimage_003.jpg 1\n", {}},
        {"0 0.5 0.5 0.2 0.1\n1 0.2 0.3 0.1 0.1\n", {}},
        {"0 = \u092a\u0948\u0926\u0932\n1 = \u0915\u093e\u0930\n", {{0, "\u092a\u0948\u0926\u0932"}, {1, "\u0915\u093e\u0930"}}}};
    return all;
}

// Written as people talk. The rules need not read them, but must not make something up.
static const QVector<Text> &talkative()
{
    static const QVector<Text> all{
        {"Everything with zero as its label is a pothole. Where you see a one, it is a manhole cover.", {{0, "pothole"}, {1, "manhole cover"}}},
        {"We used three numbers. The first, 0, was given to ripe berries. Unripe berries got a 1, and rotten ones a 2.", {{0, "ripe berries"}, {1, "unripe berries"}, {2, "rotten"}}},
        {"Hi all, short note on the labels: when the first column says 0 you are looking at a ship; 1, on the other hand, always marks a harbour crane.", {{0, "ship"}, {1, "harbour crane"}}},
        {"Category numbering follows the paper: we began at 0 with vehicles, then 1 for pedestrians, then 2 for cyclists.", {{0, "vehicles"}, {1, "pedestrians"}, {2, "cyclists"}}},
        {"If you find a 0 in a label file, somebody saw a deer there. A 1 stands for a wild boar, and for foxes we wrote 2.", {{0, "deer"}, {1, "wild boar"}, {2, "foxes"}}},
        {"The camera was mounted 2 m above the road. We drove 14 km on 3 days. Rain on day 2.", {}},
        {"License: free for research. Contact the lab for the 16 bit originals. Version 1.2, 4500 images, 2 cameras.", {}},
        {"In the first column a 0 tells you that the plant is healthy and a 1 that it is sick.", {{0, "healthy"}, {1, "sick"}}}};
    return all;
}

static void testAdvice()
{
    std::printf("-- class names in texts, and what the user says\n");
    int right = 0;
    for (const Text &one : readmes()) {
        const Names got = LayoutAdvice::classNamesIn(QString::fromUtf8(one.text));
        right += got == one.names;
        // Nothing is better than something wrong: a model or the user goes on from there.
        CHECK(got == one.names || got.isEmpty());
        if (got != one.names)
            std::printf("     not read: %s -> %s\n", QString::fromUtf8(one.text).left(70).replace('\n', '|').toUtf8().constData(), shown(got).toUtf8().constData());
    }
    std::printf("     %d of %d texts are read by rules\n", right, int(readmes().size()));
    CHECK(right >= 28);
    for (const Text &one : talkative()) { const Names got = LayoutAdvice::classNamesIn(one.text); CHECK(got == one.names || got.isEmpty()); if (got != one.names && !got.isEmpty()) std::printf("     made up: %s -> %s\n", QString(one.text).left(60).toUtf8().constData(), shown(got).toUtf8().constData()); }

    ImportedDataset set; set.imageDirectory = "/d"; for (const char *r : {"a", "b"}) for (int i = 0; i < 5; ++i) set.imageFileNames << QString("%1/annotations/x%2.jpg").arg(r).arg(i);
    const auto recordings = LayoutAdvice::recordingChoices(set);
    const QStringList versions{".", "16BitFrames", "16BitTransformed"}, colours{"rgb", "ir"};
    struct Said { const char *words; QStringList versions; Names names; QString version; int empty; };
    const QVector<Said> all{
        {"use the JPGs in annotations, 3 is cyclist", versions, {{3, "cyclist"}}, ".", -1}, {"0 = car, 1 = truck, 2 = bus", versions, {{0, "car"}, {1, "truck"}, {2, "bus"}}, "", -1},
        {"empty label files mean nobody is there", versions, {}, "", 1}, {"If a label file is empty we simply have not labelled that picture yet.", versions, {}, "", 0},
        {"not the 16BitFrames, please use 16BitTransformed. class 5 is a scooter rider", versions, {{5, "scooter rider"}}, "16BitTransformed", -1}, {"number four is a motorcyclist", versions, {{4, "motorcyclist"}}, "", -1},
        {"class 0 should be called pedestrian and class 1 dog; empty files: nothing on the image", versions, {{0, "pedestrian"}, {1, "dog"}}, "", 1}, {"rename 7 to baby carriage", versions, {{7, "baby carriage"}}, "", -1},
        {"thank you", versions, {}, "", -1}, {"I want the infrared ones", colours, {}, "ir", -1}, {"8 is an animal, 6 a warm spot and use ir", colours, {{6, "warm spot"}, {8, "animal"}}, "ir", -1},
        {"1 means bicycle and 3 means bus", versions, {{1, "bicycle"}, {3, "bus"}}, "", -1}, {"I need rgb, not ir", colours, {}, "rgb", -1}, {"where the label file is empty nobody has looked yet", versions, {}, "", 0},
        {"empty files: no objects on that picture", versions, {}, "", 1}, {"call class 2 forklift", versions, {{2, "forklift"}}, "", -1}, {"the pictures to use are in annotations", versions, {}, ".", -1},
        {"0: weed, 1: beet, use ir", colours, {{0, "weed"}, {1, "beet"}}, "ir", -1}, {"ok that is fine", versions, {}, "", -1},
        {"class 6 is a hot spot, and if there are no boxes then there is nothing to see", versions, {{6, "hot spot"}}, "", 1}, {"do not use ir", colours, {}, "rgb", -1}, {"the last one, 8, is an animal", versions, {{8, "animal"}}, "", -1},
        {"pedestrian is 0 and cyclist is 3", versions, {{0, "pedestrian"}, {3, "cyclist"}}, "", -1}, {"use the images in 16BitTransformed", versions, {}, "16BitTransformed", -1}, {"take the images beside the labels", versions, {}, ".", -1},
        {"images without boxes are background", versions, {}, "", 1}, {"please take the colour images", colours, {}, "rgb", -1}};
    int understood = 0;
    for (const Said &one : all) {
        const LayoutAdvice::Wish got = LayoutAdvice::understood(QString::fromUtf8(one.words), one.versions, "annotations", recordings);
        const bool ok = got.classNames == one.names && got.version == one.version && (got.emptyIsNothing ? int(*got.emptyIsNothing) : -1) == one.empty && !got.series;
        understood += ok; CHECK(ok);
        if (!ok) std::printf("     \"%s\" -> %s, version \"%s\", empty %d\n", one.words, qPrintable(shown(got.classNames)), qPrintable(got.version), got.emptyIsNothing ? int(*got.emptyIsNothing) : -1);
    }
    std::printf("     %d of %d sentences are understood\n", understood, int(all.size()));
    CHECK(LayoutAdvice::understood("every folder is one recording", versions, "annotations", recordings).series == SeriesRule({SeriesRule::Kind::Folder, 1, 0}));
    CHECK(LayoutAdvice::understood("these are separate photos", versions, "annotations", recordings).series->kind == SeriesRule::Kind::Alone);

    // A model's answer counts only as far as the text bears it out.
    CHECK(LayoutAdvice::checkedAnswer("0 = cow\n1 = sheep\n2 = unicorn\nnone", "We marked cows (0) and sheep (1).") == Names({{0, "cow"}, {1, "sheep"}}));
    CHECK(LayoutAdvice::checkedAnswer("none", "0 cow").isEmpty());
}

static void testConfigurations(const QString &r)
{
    std::printf("-- configurations\n");
    QStandardPaths::setTestModeEnabled(true); QDir(DatasetLayouts::folder()).removeRecursively(); QString e;
    const QStringList recordings{"Denmark/Copenhagen/2019-11-26_18.32.07_done", "Germany/Berlin/2019-11-16_23.08.04_done"};
    city(r + "/one", recordings, 6);
    auto l = load(r + "/one"); const DatasetSource source = l->found.sources[0];
    CHECK(DatasetLayouts::leavesOpen(l->set)); CHECK(l->set.emptyLabels.size() == 4 && l->set.emptyLabels.begin().value() == QSize(64, 48));
    const auto choices = LayoutAdvice::recordingChoices(l->set);
    CHECK(choices.size() == 3 && choices[0].recordings == 2 && choices[1].rule.kind == SeriesRule::Kind::Folder && choices[1].rule.above == 1 && choices[1].example == "2019-11-26_18.32.07_done"
          && choices.last().rule.kind == SeriesRule::Kind::Alone && choices.last().recordings == 12);
    if (choices.size() != 3) for (const auto &c : choices) std::printf("     %d %d %d \"%s\"\n", int(c.rule.kind), c.rule.above, c.recordings, qPrintable(c.example));
    DatasetLayout layout = DatasetLayouts::describe(l->found, source, l->set);
    CHECK(layout.format == "yolo" && layout.labels == "annotations/frameindex_#_#-#-#_#.#.#.txt" && layout.versions.size() == 3 && layout.name == "One");
    layout.version = "."; layout.classNames = {{"class_0", "pedestrian"}, {"class_1", "group"}, {"class_2", "cyclist"}}; layout.emptyIsNothing = true; layout.series = choices.value(1).rule;
    CHECK(DatasetLayouts::save(layout, &e) && DatasetLayouts::all() == QVector<DatasetLayout>{layout} && DatasetLayouts::freeName("one") == "one 2");

    // Another city, another year, opened one level lower: known at once.
    city(r + "/two/Paris", {"2023-01-02_08.00.00_done", "2023-01-03_09.00.00_done", "2023-01-04_10.00.00_done"}, 5);
    l = load(r + "/two/Paris"); DatasetLayout here = DatasetLayouts::describe(l->found, l->found.sources[0], l->set);
    CHECK(DatasetLayouts::fit(layout, here, l->set.schema) == DatasetLayouts::Fit::Yes && DatasetLayouts::best(DatasetLayouts::all(), here, l->set.schema) == 0);
    ImportedDataset set = l->set; DatasetLayouts::apply(layout, &set); Project p; CHECK(DatasetImporter::apply(p, set, true, true, true).ok);
    CHECK(p.labelSchema().findClassByName("pedestrian") && p.labelSchema().findClassByName("cyclist") && !p.labelSchema().findClassByName("class_0"));
    int complete = 0; for (int i = 0; i < p.frameCount(); ++i) complete += p.annotationsAt(i).boxesComplete(); CHECK(p.frameCount() == 15 && complete == 15);
    CHECK(p.seriesRule() == layout.series);
    // It is in the project, and an export keeps the recordings whole by it.
    CHECK(p.save(r + "/kept.json", &e)); Project q; CHECK(q.load(r + "/kept.json", &e) && q.seriesRule() == layout.series);
    { ExportOptions o; o.valSplit = 0.33; QList<int> all; for (int i = 0; i < 15; ++i) all << i; const SplitPlan plan = planSplit(q, all, o); QMap<QString, QSet<int>> seen; for (int i = 0; i < 15; ++i) seen[q.frameLabel(i).section('/', 0, 0)].insert(int(plan.parts[i])); CHECK(seen.size() == 3 && plan.parts.count(DatasetPart::Val) == 5); for (const QSet<int> &s : seen) CHECK(s.size() == 1); }
    // Without it, nobody has said that the empty ones are empty.
    CHECK(l->p.annotationsAt(frame(l->p, "frameIndex_0_2023-01-02_08.00.00.jpg")).boxesComplete() == false);

    // More classes than it knows: offered, not used by itself. None of its classes: not at all.
    city(r + "/three", {"2024-01-02_08.00.00_done"}, 5, "4 0.5 0.5 0.2 0.4\n"); l = load(r + "/three"); here = DatasetLayouts::describe(l->found, l->found.sources[0], l->set);
    CHECK(DatasetLayouts::fit(layout, here, l->set.schema) == DatasetLayouts::Fit::Perhaps && DatasetLayouts::best(DatasetLayouts::all(), here, l->set.schema) == -1);
    put(r + "/three/classes.txt", "a\nb\nc\nd\ne\n"); l = load(r + "/three"); here = DatasetLayouts::describe(l->found, l->found.sources[0], l->set); CHECK(DatasetLayouts::fit(layout, here, l->set.schema) == DatasetLayouts::Fit::No);
    // images/ and labels/ with numbers for names, as half of all datasets are: never by itself.
    for (const char *s : {"p", "q"}) for (int i = 0; i < 4; ++i) { img(r + QString("/%1/images/%2.jpg").arg(s).arg(i)); put(r + QString("/%1/labels/%2.txt").arg(s).arg(i), "0 0.5 0.5 0.2 0.4\n"); }
    l = load(r + "/p"); DatasetLayout plain = DatasetLayouts::describe(l->found, l->found.sources[0], l->set); plain.classNames = {{"class_0", "tree"}}; l = load(r + "/q");
    CHECK(DatasetLayouts::fit(plain, DatasetLayouts::describe(l->found, l->found.sources[0], l->set), l->set.schema) == DatasetLayouts::Fit::Perhaps);

    // Two classes become one, and two swap their names.
    set = load(r + "/one")->set; DatasetLayout join; join.classNames = {{"class_0", "person"}, {"class_2", "person"}}; DatasetLayouts::apply(join, &set);
    CHECK(set.schema.classes().size() == 2 && set.schema.findClassByName("person")); { const int id = set.schema.findClassByName("person")->id; int n = 0; for (const FrameAnnotations &f : set.byFileName) for (const AnnoShape &s : f.shapes()) n += s.labelId() == id; CHECK(n == 16); }
    set = load(r + "/one")->set; const int first = set.schema.findClassByName("class_0")->id; join.classNames = {{"class_0", "class_2"}, {"class_2", "class_0"}}; DatasetLayouts::apply(join, &set); CHECK(set.schema.findClassByName("class_2")->id == first && set.schema.classes().size() == 3);

    // Rename, share, delete, and files that are something else.
    CHECK(DatasetLayouts::rename("one", "City: thermal/night", &e) && DatasetLayouts::all().value(0).name == "City: thermal/night"); DatasetLayout second = layout; second.name = "City  thermal_night"; CHECK(DatasetLayouts::save(second, &e) && DatasetLayouts::all().size() == 2);
    CHECK(!DatasetLayouts::rename("City  thermal_night", "city: thermal/night", &e) && !e.isEmpty()); CHECK(!DatasetLayouts::rename("City: thermal/night", "  ", &e));
    CHECK(DatasetLayouts::writeFile(layout, r + "/shared.dataset.json", &e) && DatasetLayouts::readFile(r + "/shared.dataset.json", &e) == layout);
    put(r + "/bad.json", "{\"name\":\"x\"}"); CHECK(!DatasetLayouts::readFile(r + "/bad.json", &e) && e.contains("no dataset configuration")); put(r + "/new.json", "{\"picannotate_dataset\":9,\"name\":\"x\"}"); CHECK(!DatasetLayouts::readFile(r + "/new.json", &e) && e.contains("newer"));
    CHECK(DatasetLayouts::remove("City: thermal/night", &e) && DatasetLayouts::remove("City  thermal_night", &e) && DatasetLayouts::all().isEmpty() && !DatasetLayouts::remove("gone", &e));

    // The texts of a dataset, and none of its label files.
    put(r + "/one/readme.txt", "0 pedestrian, 1 group, 2 cyclist"); l = load(r + "/one"); const QStringList texts = LayoutAdvice::textFilesIn(*l->found.scan, l->found.sources[0]);
    CHECK(!texts.isEmpty() && texts.first().endsWith("/readme.txt") && texts.filter("weather").size() == 2 && texts.filter("frameIndex").isEmpty());
    QStandardPaths::setTestModeEnabled(false);
}

// The language model itself, where its files are: PICANNOTATE_MODELS.
static void testTalker()
{
    QString model; for (const QString &folder : qEnvironmentVariable("PICANNOTATE_MODELS").split(QDir::listSeparator(), Qt::SkipEmptyParts)) if (QFileInfo::exists(folder + "/qwen3-0.6b.onnx")) model = folder;
    if (model.isEmpty()) { std::printf("-- small language model: left out, it is not here\n"); return; }
    std::printf("-- small language model\n");
    BytePieces pieces; QString e; CHECK(pieces.load(model + "/qwen3-0.6b-vocab.json", model + "/qwen3-0.6b-merges.txt", &e));
    // As the model's own tokenizer splits them.
    CHECK(pieces.encode("Hello world, it's 2019!\n\n  a") == QVector<qint64>({9707, 1879, 11, 432, 594, 220, 17, 15, 16, 24, 2219, 220, 264}));
    for (const char *t : {"0 = \u092a\u0948\u0926\u0932, \u00fcber 12.5 \u20ac", "a\r\n\tb  c", "<|im_end|>"}) CHECK(pieces.decode(pieces.encode(QString::fromUtf8(t))) == QString::fromUtf8(t));
    SmallTalker talker; QElapsedTimer clock; clock.start(); CHECK(talker.load(model + "/qwen3-0.6b.onnx", model + "/qwen3-0.6b-vocab.json", model + "/qwen3-0.6b-merges.txt", &e)); if (!e.isEmpty()) std::printf("     %s\n", qPrintable(e));
    std::printf("     loaded in %.1f s\n", clock.restart() / 1000.0); int right = 0, asked = 0;
    // Those that the rules cannot read come first; a few of the others.
    const QVector<Text> hard = talkative().mid(0, 6) << readmes()[16];
    for (const Text &one : hard) { const Names got = talker.classNamesIn(QString::fromUtf8(one.text), {}, &e); ++asked; bool ok = got.keys() == one.names.keys(); for (auto it = got.begin(); ok && it != got.end(); ++it) ok = one.names.value(it.key()).contains(it.value().chopped(1), Qt::CaseInsensitive) || it.value().contains(one.names.value(it.key()).chopped(1), Qt::CaseInsensitive); right += ok; if (!ok) std::printf("     \"%s\" -> %s\n", QString(one.text).left(50).toUtf8().constData(), qPrintable(shown(got))); }
    std::printf("     %d of %d right, %.1f s each\n", right, asked, clock.elapsed() / 1000.0 / asked); CHECK(right >= 5);
    int steps = 0; CHECK(talker.classNamesIn(readmes()[0].text, [&steps] { return ++steps < 3; }, &e).isEmpty() && steps == 3);   // stopped
}
