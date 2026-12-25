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

static void testCarried(const QString &r)
{
    std::printf("-- what a merge and an export with changes take along\n");
    testCompleteStays(r + "/complete");
    testJoinedInSize(r + "/joined");
}
