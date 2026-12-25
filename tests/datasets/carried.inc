// What a merge and an export with changes take along from the project, and what they must not.

// A picture that looks like no other one.
static void speckle(const QString &path, int seed, const QSize &size = {160, 120})
{
    std::mt19937 random(quint32(seed) * 7919u + 11u);
    QImage image(160, 120, QImage::Format_RGB32);
    image.fill(QColor(90, 100, 110));
    {
        QPainter p(&image);
        for (int k = 0; k < 25; ++k) {
            const int x = int(random() % 150), y = int(random() % 110), w = 8 + int(random() % 30), h = 8 + int(random() % 30);
            p.fillRect(x, y, w, h, QColor::fromRgb(random() | 0xff000000u));
        }
    }
    QDir().mkpath(QFileInfo(path).path());
    CHECK((size == image.size() ? image : image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)).save(path));
}

static int imageNamed(const Project &p, const QString &name)
{
    for (int i = 0; i < p.frameCount(); ++i) {
        if (QFileInfo(p.frameLabel(i)).fileName() == name)
            return i;
    }
    return -1;
}

static void testCompleteStays(const QString &r)
{
    // An image that is only half labelled is not complete because it was copied.
    QString e;
    Project a, b;
    for (int i = 0; i < 4; ++i)
        speckle(r + QString("/a/im%1.png").arg(i), i);
    speckle(r + "/b/second.png", 2);
    speckle(r + "/b/third.png", 3);
    CHECK(a.openFolder(r + "/a", &e) && b.openFolder(r + "/b", &e));
    const int car = a.labelSchema().addClass("car", Qt::red), same = b.labelSchema().addClass("car", Qt::red);
    for (int f = 0; f < 2; ++f) {
        FrameAnnotations labels;
        labels.setImageSize({160, 120});
        labels.addShape(AnnoShape::makeRect(QRectF(10, 10, 40, 30), car));
        labels.setBoxesComplete(f == 1);
        a.setAnnotations(f, labels);
    }
    {
        // Nobody has labelled this one in the first project; the third is nowhere labelled.
        FrameAnnotations labels;
        labels.setImageSize({160, 120});
        labels.addShape(AnnoShape::makeRect(QRectF(60, 20, 30, 30), same));
        labels.setBoxesComplete(true);
        b.setAnnotations(imageNamed(b, "second.png"), labels);
    }
    CHECK(a.save(r + "/a.json", &e) && b.save(r + "/b.json", &e));
    QVector<DatasetMerge::Source> sources(2);
    CHECK(DatasetMerge::look(r + "/a.json", &sources[0], &e) && DatasetMerge::look(r + "/b.json", &sources[1], &e));
    Project merged;
    const DatasetMerge::Result result = DatasetMerge::merge(sources, r + "/merged", {}, &merged);
    CHECK(result.ok && result.doubled == 2 && merged.frameCount() == 4);
    const auto complete = [](const Project &p, const QString &name) { return p.annotationsAt(imageNamed(p, name)).boxesComplete(); };
    CHECK(!complete(merged, "im0.png") && complete(merged, "im1.png") && complete(merged, "im2.png") && !complete(merged, "im3.png"));

    DatasetRecipe recipe;
    recipe.rename = {{"car", "vehicle"}};
    recipe.copies = 1;
    Project changed;
    CHECK(DatasetTransform::prepare(a, {}, recipe, r + "/changed", &changed).ok && changed.frameCount() == 4);
    for (const char *copy : {"1", "2"})
        CHECK(!complete(changed, QString("im0_%1.png").arg(copy)) && complete(changed, QString("im1_%1.png").arg(copy)));
}

static void testJoinedInSize(const QString &r)
{
    // The same picture, half as large, with a label that the large one lacks.
    QString e;
    Project a, b;
    speckle(r + "/a/large.png", 1, {320, 240});
    speckle(r + "/b/small.png", 1);
    CHECK(a.openFolder(r + "/a", &e) && b.openFolder(r + "/b", &e));
    const int car = a.labelSchema().addClass("car", Qt::red), other = b.labelSchema().addClass("car", Qt::red);
    const auto put = [](Project *p, const QSize &size, const QVector<QRectF> &boxes, int label) {
        FrameAnnotations labels;
        labels.setImageSize(size);
        for (const QRectF &box : boxes)
            labels.addShape(AnnoShape::makeRect(box, label));
        p->setAnnotations(0, labels);
    };
    put(&a, {320, 240}, {{20, 20, 80, 60}}, car);
    put(&b, {160, 120}, {{10, 10, 40, 30}, {100, 50, 30, 40}}, other);
    CHECK(a.save(r + "/a.json", &e) && b.save(r + "/b.json", &e));
    QVector<DatasetMerge::Source> sources(2);
    CHECK(DatasetMerge::look(r + "/a.json", &sources[0], &e) && DatasetMerge::look(r + "/b.json", &sources[1], &e));
    Project merged;
    const DatasetMerge::Result result = DatasetMerge::merge(sources, r + "/merged", {}, &merged);
    const QVector<AnnoShape> shapes = merged.resolvedShapes(0);
    CHECK(result.ok && result.doubled == 1 && result.objects == 2 && merged.frameCount() == 1 && result.notes.size() == 1 && shapes.size() == 2);
    CHECK(near(shapes.value(0).rect(), QRectF(20, 20, 80, 60)) && near(shapes.value(1).rect(), QRectF(200, 100, 60, 80)));
}

static ShapeText wordsOf(const QString &text, ShapeText::Kind kind)
{
    ShapeText out;
    out.kind = kind;
    out.text = text;
    return out;
}

static void testTextsOfCopies(const QString &r)
{
    QString e;
    Project p;
    for (int i = 0; i < 6; ++i)
        speckle(r + QString("/src/im%1.png").arg(i), i);
    CHECK(p.openFolder(r + "/src", &e));
    const int man = p.labelSchema().addClass("man", Qt::red), sign = p.labelSchema().addClass("sign", Qt::blue);
    ImageClassSet classes;
    const int night = classes.schema.addClass("night", Qt::black);
    p.setImageClasses(classes);
    QuestionWordings wordings;
    wordings.set(BoxQuestion::Count, "en", {"Say how many {classes} there are."});
    p.setQuestionWordings(wordings);
    for (int f = 0; f < 6; ++f) {
        FrameAnnotations a;
        AnnoShape left = AnnoShape::makeRect(QRectF(50, 40, 30, 40), man), board = AnnoShape::makeRect(QRectF(85, 45, 30, 20), sign);
        left.setText(wordsOf("the man on the left", ShapeText::Kind::Description));
        board.setText(wordsOf("STOP", ShapeText::Kind::Words));
        a.addShape(left);
        a.addShape(board);
        a.setLinks({{left.ref(), board.ref(), "holds"}});
        ImageText caption;
        caption.text = "A man on the left of a sign.";
        a.setTexts({caption});
        a.setImageClasses({night});
        a.setFields({{"place", "Pune"}});
        a.setBoxesComplete(f != 3);
        p.setAnnotations(f, a);
    }

    // Mirrored, the man is on the right and the sign cannot be read; darker, all stays true.
    DatasetRecipe recipe;
    recipe.copies = 12;
    recipe.brightness = 0.2;
    int mirrored = 0, same = 0;
    for (const DatasetTransform::Sample &sample : DatasetTransform::samplesOf(p, 0, DatasetPart::Train, recipe)) {
        CHECK(sample.shapes.size() == 2 && sample.links.size() == 1);
        if (sample.shapes.size() != 2 || sample.links.size() != 1)
            continue;
        CHECK(sample.links[0].from == sample.shapes[0].ref() && sample.links[0].to == sample.shapes[1].ref());
        const bool changed = !sample.sameView;
        CHECK(sample.shapes[0].text().isEmpty() == changed && sample.shapes[1].text().isEmpty() == changed);
        ++(changed ? mirrored : same);
    }
    CHECK(mirrored > 0 && same > 0 && mirrored + same == 13);
    recipe = DatasetRecipe();
    recipe.columns = 2;
    for (const DatasetTransform::Sample &sample : DatasetTransform::samplesOf(p, 0, DatasetPart::Train, recipe)) {
        for (const AnnoShape &shape : sample.shapes)
            CHECK(shape.text().isEmpty());
    }

    // Four in one picture: the class, the fields and "complete" of the first say nothing of it.
    recipe = DatasetRecipe();
    recipe.copies = 1;
    recipe.mosaic = 1.0;
    Project out;
    const DatasetTransform::Result made = DatasetTransform::prepare(p, {}, recipe, r + "/four", &out);
    CHECK(made.ok && made.images == 6 && made.copies == 6 && out.questionWordings() == wordings);
    for (int f = 0; f < 6; ++f) {
        const FrameAnnotations &whole = std::as_const(out).annotationsAt(imageNamed(out, QString("im%1_1.png").arg(f)));
        const FrameAnnotations &four = std::as_const(out).annotationsAt(imageNamed(out, QString("im%1_2.png").arg(f)));
        CHECK(whole.imageClasses().size() == 1 && whole.fields().value("place") == "Pune" && whole.texts().size() == 1 && whole.links().size() == 1 && whole.boxesComplete() == (f != 3));
        CHECK(four.imageClasses().isEmpty() && four.fields().isEmpty() && four.texts().isEmpty());
        CHECK(f != 3 || !four.boxesComplete());
        for (const AnnoShape &shape : four.shapes())
            CHECK(shape.text().isEmpty());
    }

    // Every image counts its objects of several pieces from 1: four cars, not one.
    for (int f = 0; f < 6; ++f) {
        FrameAnnotations a;
        for (double x : {30.0, 80.0}) {
            AnnoShape piece = AnnoShape::makeRect(QRectF(x, 40, 30, 40), man);
            piece.setAttribute(QLatin1String(ShapeAttribute::kObjectGroup), QStringLiteral("1"));
            a.addShape(piece);
        }
        p.setAnnotations(f, a);
    }
    recipe.copies = 4;
    int pieces = 0;
    QMap<QString, int> perObject;
    for (const DatasetTransform::Sample &sample : DatasetTransform::samplesOf(p, 0, DatasetPart::Train, recipe, {0, 1, 2, 3, 4, 5})) {
        perObject.clear();
        for (const AnnoShape &shape : sample.shapes)
            ++perObject[shape.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString()];
        pieces += int(sample.shapes.size());
        CHECK(std::all_of(perObject.cbegin(), perObject.cend(), [](int count) { return count <= 2; }));
    }
    CHECK(pieces > 10);
}

static void testImagesWithoutShapes(const QString &r)
{
    // Only classes: that is a dataset too, also with changed images.
    QString e;
    Project p;
    for (int i = 0; i < 4; ++i)
        speckle(r + QString("/src/im%1.png").arg(i), i);
    CHECK(p.openFolder(r + "/src", &e));
    ImageClassSet classes;
    classes.onlyOne = true;
    const int day = classes.schema.addClass("day", Qt::white), night = classes.schema.addClass("night", Qt::black);
    p.setImageClasses(classes);
    for (int f = 0; f < 4; ++f) {
        FrameAnnotations a;
        a.setImageClasses({f < 2 ? day : night});
        p.setAnnotations(f, a);
    }
    DatasetRecipe recipe;
    recipe.fit = DatasetRecipe::Fit::Stretch;
    recipe.size = QSize(64, 64);
    ExportOptions options;
    options.outputDir = r + "/classes";
    IoReport out = DatasetTransform::exportWith(*FormatRegistry::formatById("classification"), p, options, recipe);
    CHECK(out.ok && out.frames == 4 && QImage(r + "/classes/train/night/im3.png").size() == QSize(64, 64));
    recipe.columns = 2;
    options.outputDir = r + "/parts";
    out = DatasetTransform::exportWith(*FormatRegistry::formatById("classification"), p, options, recipe);
    CHECK(out.ok && out.frames == 8);

    // Captions, and an image on which nothing is, for a model that reads images; the chat about
    // two of them stays behind, and that is said.
    p.labelSchema().addClass("car", Qt::red);
    for (int f = 0; f < 4; ++f) {
        FrameAnnotations a;
        ImageText caption;
        caption.text = QString("Picture %1.").arg(f);
        if (f < 3)
            a.setTexts({caption});
        a.setBoxesComplete(f == 3);
        p.setAnnotations(f, a);
    }
    MediaTexts media;
    Conversation chat = Conversation::aboutImages({0, 1});
    chat.turns = {{"What changed?", "The light."}};
    media.conversations << chat;
    p.setMediaTexts(media);
    recipe = DatasetRecipe();
    recipe.grey = true;
    options.outputDir = r + "/captions";
    out = DatasetTransform::exportWith(*FormatRegistry::formatById("paligemma"), p, options, recipe);
    if (!out.ok)
        std::printf("     %s\n", qPrintable(out.error));
    CHECK(out.ok && out.frames >= 3 && QFile::exists(r + "/captions/images/im2.png") && out.notes.join(' ').contains("chat"));
    options.outputDir = r + "/labelme";
    out = DatasetTransform::exportWith(*FormatRegistry::formatById("labelme"), p, options, recipe);
    CHECK(out.ok && out.frames == 3 && !out.notes.join(' ').contains("chat"));
}

static void testCarried(const QString &r)
{
    std::printf("-- what a merge and an export with changes take along\n");
    testCompleteStays(r + "/complete");
    testJoinedInSize(r + "/joined");
    testTextsOfCopies(r + "/texts");
    testImagesWithoutShapes(r + "/bare");
}
