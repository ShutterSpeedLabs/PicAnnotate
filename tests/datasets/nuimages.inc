// nuImages: tables that point at each other. Made up small, with what the real ones have: boxes
// larger than the outlines, objects in two pieces, with a hole and without a mask, surfaces,
// frames between, two versions, and a table that is cut off.
static QString nuToken(const QString &of) { return QString::fromLatin1(QCryptographicHash::hash(of.toUtf8(), QCryptographicHash::Md5).toHex()); }
static QByteArray nuList(const QVector<QJsonObject> &rows) { QJsonArray a; for (const QJsonObject &r : rows) a.append(r); return QJsonDocument(a).toJson(); }
static QJsonObject nuMask(const std::function<bool(int, int)> &in, int w = 64, int h = 48)
{
    QByteArray m(w * h, 0);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) m[y * w + x] = in(x, y);
    return {{"size", QJsonArray{h, w}}, {"counts", QString::fromLatin1(CocoRle::encodeCompressed(CocoRle::fromMask(m, w, h)).toLatin1().toBase64())}};
}
static void nuVersion(const QString &root, const QString &version, const QStringList &images, bool labels = true)
{
    const QString at = root + "/" + version + "/";
    QVector<QJsonObject> categories, attributes, samples, data, objects, surfaces, poses, sensors, calibrated;
    for (const char *name : {"vehicle.car", "human.pedestrian.adult", "human.pedestrian.child", "animal", "flat.driveable_surface", "vehicle.ego"})
        categories.append({{"token", nuToken(name)}, {"name", name}, {"description", "with \"quotes\", {brackets} and [more"}});
    for (const char *name : {"vehicle.moving", "vehicle.parked", "pedestrian.moving", "vertical_position.on_ground", "vehicle_light.emergency.flashing"})
        attributes.append({{"token", nuToken(name)}, {"name", name}, {"description", ""}});
    for (const char *name : {"CAM_FRONT", "CAM_BACK_LEFT"}) {
        sensors.append({{"token", nuToken(name)}, {"channel", name}, {"modality", "camera"}});
        calibrated.append({{"token", nuToken(QString("c") + name)}, {"sensor_token", nuToken(name)}, {"camera_intrinsic", QJsonArray{QJsonArray{1, 0, 0}}}});
    }
    int n = 0;
    for (const QString &image : images) {      // "CAM_FRONT/name"
        const QString camera = image.section('/', 0, 0);
        const qint64 time = 1533278795447155 + n * 60000000ll;
        const auto add = [&](const QString &file, qint64 when, bool key) {
            data.append({{"token", nuToken(file)}, {"sample_token", nuToken("s" + image)}, {"ego_pose_token", nuToken("p" + file)}, {"calibrated_sensor_token", nuToken("c" + camera)},
                         {"filename", file}, {"fileformat", "jpg"}, {"width", 64}, {"height", 48}, {"timestamp", when}, {"is_key_frame", key}, {"next", ""}, {"prev", ""}});
            poses.append({{"token", nuToken("p" + file)}, {"speed", 7.126 + n}, {"translation", QJsonArray{1, 2, 0}}});
        };
        const QString key = "samples/" + image + ".png";
        img(root + "/" + key);
        for (int k : {-1, 1}) {
            const QString file = QString("sweeps/%1_%2.png").arg(image).arg(k);
            add(file, time + k * 500000, false);
            if (k < 0 || n > 0) img(root + "/" + file);      // one of them was never fetched
        }
        add(key, time, true);
        samples.append({{"token", nuToken("s" + image)}, {"timestamp", time}, {"log_token", nuToken("log")}, {"key_camera_token", nuToken(key)}});
        const auto object = [&](const char *name, const char *what, const QJsonArray &box, const QJsonValue &mask, const QStringList &has) {
            QJsonArray tokens; for (const QString &h : has) tokens.append(nuToken(h));
            objects.append({{"token", nuToken(version + image + name)}, {"sample_data_token", nuToken(key)}, {"category_token", nuToken(what)}, {"attribute_tokens", tokens}, {"bbox", box}, {"mask", mask}});
        };
        if (labels && n == 0) {
            // Its lower half is hidden; the box reaches down to where it stands.
            object("car", "vehicle.car", {10, 10, 30, 40}, nuMask([](int x, int y) { return x >= 10 && x < 30 && y >= 10 && y < 24; }), {"vehicle.parked", "vehicle_light.emergency.flashing"});
            // Behind a pole.
            object("two", "human.pedestrian.adult", {40, 5, 60, 30}, nuMask([](int x, int y) { return y >= 5 && y < 30 && ((x >= 40 && x < 46) || (x >= 50 && x < 60)); }), {"pedestrian.moving"});
            object("box", "human.pedestrian.child", {1, 1, 8, 9}, QJsonValue(), {});
            object("ring", "animal", {36, 32, 50, 46}, nuMask([](int x, int y) { return x >= 36 && x < 50 && y >= 32 && y < 46 && !(x >= 40 && x < 46 && y >= 36 && y < 42); }), {"vertical_position.on_ground"});
            object("none", "vehicle.car", {5, 5, 5, 5}, QJsonValue(), {});
            object("bad", "vehicle.car", {2, 30, 9, 40}, QJsonObject{{"size", QJsonArray{48, 64}}, {"counts", "AAAA"}}, {});
            surfaces.append({{"token", nuToken(version + image + "road")}, {"sample_data_token", nuToken(key)}, {"category_token", nuToken("flat.driveable_surface")}, {"mask", nuMask([](int, int y) { return y >= 42; })}});
            surfaces.append({{"token", nuToken(version + image + "ego")}, {"sample_data_token", nuToken(key)}, {"category_token", nuToken("vehicle.ego")}, {"mask", nuMask([](int x, int y) { return y >= 46 && x > 20; })}});
        }
        ++n;
    }
    put(at + "category.json", nuList(categories)); put(at + "attribute.json", nuList(attributes)); put(at + "sensor.json", nuList(sensors)); put(at + "calibrated_sensor.json", nuList(calibrated));
    put(at + "log.json", nuList({{{"token", nuToken("log")}, {"logfile", "n013-2018-08-03-14-44-49+0800"}, {"vehicle", "n013"}, {"date_captured", "2018-08-03"}, {"location", "singapore-onenorth"}}}));
    put(at + "sample.json", nuList(samples)); put(at + "sample_data.json", nuList(data)); put(at + "ego_pose.json", nuList(poses)); put(at + "object_ann.json", objects.isEmpty() ? "[]" : nuList(objects)); put(at + "surface_ann.json", surfaces.isEmpty() ? "[]" : nuList(surfaces));
}

static std::unique_ptr<Loaded> nuLoad(const QString &dir, const QString &name, const QMap<QString, QStringList> &choose = {})
{
    auto l = std::make_unique<Loaded>();
    l->found = DatasetDetector::detect(dir);
    for (DatasetSource source : std::as_const(l->found.sources)) {
        if (source.formatId != "nuimages" || source.name != name)
            continue;
        for (ImportChoice &one : source.choices) if (choose.contains(one.id)) one.chosen = choose.value(one.id);
        l->format = source.formatId;
        l->read = FormatRegistry::formatById("nuimages")->importDataset(DatasetDetector::optionsFor(l->found, source), &l->set);
        if (l->read.ok) l->opened = DatasetImporter::apply(l->p, l->set, true, true, true);
        return l;
    }
    return l;
}

static void testNuImages(const QString &r)
{
    std::printf("-- nuImages\n");
    const QString root = r + "/nu";
    nuVersion(root, "v1.0-mini", {"CAM_FRONT/a", "CAM_BACK_LEFT/b"});
    nuVersion(root, "v1.0-train", {"CAM_FRONT/a", "CAM_BACK_LEFT/b", "CAM_FRONT/c", "CAM_FRONT/d"});
    nuVersion(root, "v1.0-val", {"CAM_FRONT/e", "CAM_FRONT/f", "CAM_BACK_LEFT/g"});
    nuVersion(root, "v1.0-test", {"CAM_FRONT/h"}, false);

    // ---- what is found: the smallest first, the one without labels last of the single ones
    DatasetDetector::Result found = DatasetDetector::detect(root);
    QStringList names;
    for (const DatasetSource &one : found.sources) if (one.formatId == "nuimages") names << one.name;
    CHECK(names == QStringList({"mini", "val", "train", "test", "train and val", "train, val and test"}));
    CHECK(found.sources.first().formatId == "nuimages" && found.hasLabels() && found.scan->leftAside() == QStringList{"sweeps"} && found.scan->imageCount() == 8);
    // A folder with tables itself.
    found = DatasetDetector::detect(root + "/v1.0-val");
    CHECK(found.sources.first().name == "val" && found.scan->imageCount() == 8);
    CHECK(DatasetDetector::detect(root + "/v1.0-val", {}, 0).sources.isEmpty());      // may not look above

    auto l = nuLoad(root, "mini");
    CHECK(l->read.ok && l->opened.ok && l->p.frameCount() == 2 && l->set.parts.isEmpty());
    const int a = frame(l->p, "a.png"), b = frame(l->p, "b.png");
    const QVector<AnnoShape> shapes = l->p.resolvedShapes(a);
    const auto of = [&](const QString &name) { return std::find_if(shapes.begin(), shapes.end(), [&](const AnnoShape &s) { return s.id() == nuToken("v1.0-miniCAM_FRONT/a" + name); }); };
    CHECK(shapes.size() == 8);      // road, own car, car, person in two, child, animal, and the broken mask as a box
    const AnnoShape car = *of("car");
    CHECK(car.type() == ShapeType::Polygon && near(car.boundingRect(), QRectF(10, 10, 20, 14)) && near(SkeletonBox::of(car, QSize(64, 48)), QRectF(10, 10, 20, 30), 0.01));
    CHECK(car.attributes().value("vehicle") == "parked" && car.attributes().value("vehicle_light.emergency") == "flashing" && cls(l->p, car) == "vehicle.car");
    CHECK(of("box")->type() == ShapeType::Rect && near(of("box")->boundingRect(), QRectF(1, 1, 7, 8)) && of("bad")->type() == ShapeType::Rect);
    const QVector<ImageObject> objects = ImageObject::of(shapes);
    CHECK(objects.size() == 7);
    const auto person = std::find_if(objects.begin(), objects.end(), [](const ImageObject &o) { return o.pieces.size() == 2; });
    CHECK(person != objects.end() && near(person->box(QSize(64, 48)), QRectF(40, 5, 20, 25), 0.01));
    CHECK(MaskPaint::areaOf({of("ring")->points()}) > 155 && MaskPaint::areaOf({of("ring")->points()}) < 165);      // 196 less its hole of 36
    CHECK(shapes.first().labelId() == l->p.labelSchema().findClassByName("flat.driveable_surface")->id);      // under the objects
    CHECK(l->p.labelSchema().findClassByName("vehicle.car")->color == QColor(255, 158, 0) && l->p.labelSchema().findClassByName("vehicle.car")->field("vehicle")->choices == QStringList({"moving", "parked"}));
    CHECK(l->p.annotationsAt(a).boxesComplete() && l->p.annotationsAt(b).boxesComplete() && l->p.resolvedShapes(b).isEmpty());      // looked at, and nothing there
    const QVariantMap facts = l->p.annotationsAt(a).fields();
    CHECK(facts["camera"] == "front" && facts["place"] == "singapore-onenorth" && facts["recorded"] == "2018-08-03 14:46:35" && facts["hour"].toInt() == 14 && facts["car"] == "n013" && facts["speed (m/s)"].toDouble() == 7.13);
    CHECK(l->p.annotationsAt(b).fields()["camera"] == "back left" && l->p.imageClasses().fields.size() == 6 && l->p.imageClasses().field("place")->choices == QStringList{"singapore-onenorth"});
    CHECK(l->read.warnings.join(' ').contains("1 mask(s) could not be read") && l->read.warnings.join(' ').contains("1 object(s) or surface(s) have neither"));

    // ---- what can be chosen
    l = nuLoad(root, "mini", {{"classes", {"official"}}});
    QStringList classes; for (const LabelClass &one : l->p.labelSchema().classes()) classes << one.name;
    CHECK(l->opened.ok && classes == QStringList({"car", "pedestrian"}) && l->p.resolvedShapes(frame(l->p, "a.png")).size() == 5);
    l = nuLoad(root, "mini", {{"cameras", {"CAM_BACK_LEFT"}}});
    CHECK(l->opened.ok && l->p.frameCount() == 1 && l->p.frameLabel(0).endsWith("b.png"));
    CHECK(!nuLoad(root, "mini", {{"cameras", {}}})->read.ok);
    l = nuLoad(root, "mini", {{"more", {"frames_between"}}});
    CHECK(l->opened.ok && l->p.frameCount() == 5);      // one of the four was never fetched
    QStringList order; for (int i = 0; i < l->p.frameCount(); ++i) order << QFileInfo(l->p.frameLabel(i)).completeBaseName();
    CHECK(order == QStringList({"a_-1", "a", "b_-1", "b", "b_1"}) && !l->p.annotationsAt(0).boxesComplete() && l->p.annotationsAt(1).boxesComplete());

    // ---- its parts
    l = nuLoad(root, "train, val and test");
    CHECK(l->opened.ok && l->p.frameCount() == 8 && part(l->p, "a.png") == DatasetPart::Train && part(l->p, "e.png") == DatasetPart::Val && part(l->p, "h.png") == DatasetPart::Test);
    CHECK(!l->p.annotationsAt(frame(l->p, "h.png")).boxesComplete());      // its labels are kept back
    l = nuLoad(root, "test");
    CHECK(l->read.ok && l->opened.ok && l->p.frameCount() == 1 && l->read.shapes == 0);

    // ---- boxes for other formats and for training go around all of the object
    l = nuLoad(root, "mini");
    ExportOptions o; o.outputDir = r + "/nu_coco"; o.task = DatasetTask::Detection;
    CHECK(FormatRegistry::formatById("coco")->exportDataset(l->p, o).ok);
    { QFile f(QDir(o.outputDir + "/annotations").entryInfoList({"*.json"}).value(0).filePath()); CHECK(f.open(QIODevice::ReadOnly)); bool whole = false, two = false;
      for (const QJsonValue &one : QJsonDocument::fromJson(f.readAll())["annotations"].toArray()) { const QJsonArray x = one["bbox"].toArray(); const QRectF q(x[0].toDouble(), x[1].toDouble(), x[2].toDouble(), x[3].toDouble()); whole |= near(q, QRectF(10, 10, 20, 30), 0.01); two |= near(q, QRectF(40, 5, 20, 25), 0.01); } CHECK(whole && two); }
    o.outputDir = r + "/nu_voc"; CHECK(FormatRegistry::formatById("voc")->exportDataset(l->p, o).ok);
    { QFile f(o.outputDir + "/Annotations/a.xml"); CHECK(f.open(QIODevice::ReadOnly)); const QByteArray t = f.readAll(); CHECK(t.contains("<ymax>40</ymax>") && t.contains("<xmin>40</xmin>")); }

    // A detector learns the same boxes.
    { DetectorDataset::Options d; d.task = DetectorDataset::Task::Boxes; const auto both = nuLoad(root, "train and val"); const auto made = DetectorDataset::write(both->p, r + "/nu_train", d); CHECK(made.ok && made.images[0] == 4 && made.images[1] == 3); if (!made.ok) std::printf("     %s\n", qPrintable(made.error));
      bool whole = false; QDirIterator it(r + "/nu_train", {"*.json"}, QDir::Files, QDirIterator::Subdirectories);
      while (it.hasNext()) { QFile f(it.next()); CHECK(f.open(QIODevice::ReadOnly)); for (const QJsonValue &one : QJsonDocument::fromJson(f.readAll())["annotations"].toArray()) { const QJsonArray x = one["bbox"].toArray(); whole |= near(QRectF(x[0].toDouble(), x[1].toDouble(), x[2].toDouble(), x[3].toDouble()), QRectF(10, 10, 20, 30), 0.01); } }
      CHECK(whole); }

    // So do the scores, and the search for mistakes: a model that finds the whole boxes is right.
    {
        QVector<Prediction> seen;
        QVector<DetectionScores::Found> answers;
        for (const ImageObject &o : ImageObject::of(shapes)) {
            if (cls(l->p, o.first()).startsWith("flat.") || cls(l->p, o.first()) == "vehicle.ego") continue;
            Prediction p; p.type = ShapeType::Rect; p.box = o.box(QSize(64, 48)); p.points = {p.box.topLeft(), p.box.bottomRight()}; p.score = 0.9f; p.modelClassName = cls(l->p, o.first());
            seen.append(p);
            DetectionScores::Found f; f.frame = a; f.labelId = o.first().labelId(); f.box = p.box; f.score = 0.9; answers.append(f);
        }
        QSet<int> known; for (const auto &f : answers) known.insert(f.labelId);
        const auto idOf = [&](const QString &name) { const LabelClass *c = l->p.labelSchema().findClassByName(name); return c ? c->id : -1; };
        LabelMistakes::Options exact; exact.leastSide = 4;
        CHECK(seen.size() == 5 && LabelMistakes::onFrame(a, shapes, seen, idOf, known, exact, QSize(64, 48)).isEmpty());
        DetectionScores::Options o; o.classes = known;
        CHECK(DetectionScores::compute(l->p, answers, {a}, o).ap > 0.99);
    }

    // ---- written and read again
    o.outputDir = r + "/nu_again"; o.task = DatasetTask::Segmentation; o.emptyFrames = ExportOptions::EmptyFrames::ReviewedOnly;
    IoReport wrote = FormatRegistry::formatById("nuimages")->exportDataset(l->p, o);
    CHECK(wrote.ok && wrote.frames == 2 && QFile::exists(o.outputDir + "/samples/CAM_BACK_LEFT/b.png") && QFile::exists(o.outputDir + "/v1.0-train/object_ann.json"));
    auto again = nuLoad(o.outputDir, "train");
    CHECK(again->opened.ok && again->p.frameCount() == 2);
    const int a2 = frame(again->p, "a.png");
    QMap<QString, AnnoShape> first, second;
    for (const AnnoShape &s : shapes) first.insert(s.id(), s);
    for (const AnnoShape &s : again->p.resolvedShapes(a2)) second.insert(s.id(), s);
    CHECK(first.keys() == second.keys());
    int same = 0;
    for (auto it = first.constBegin(); it != first.constEnd(); ++it) {
        const AnnoShape &s = it.value(), &t = second[it.key()];
        same += s.type() == t.type() && near(s.boundingRect(), t.boundingRect(), 0.01) && near(SkeletonBox::of(s, QSize(64, 48)), SkeletonBox::of(t, QSize(64, 48)), 0.01) && s.attributes() == t.attributes();
    }
    CHECK(same == first.size());
    CHECK(again->p.annotationsAt(a2).fields()["camera"] == "front" && again->p.annotationsAt(a2).fields()["speed (m/s)"] == facts["speed (m/s)"]);

    // An outline that is moved takes its whole box along; one that is made larger reaches out of it.
    AnnoShape moved = car;
    QVector<QPointF> points = car.points();
    for (QPointF &p : points) p += QPointF(5, 3);
    moved.setPoints(points);
    CHECK(near(SkeletonBox::of(moved, QSize(64, 48)), QRectF(15, 13, 20, 30), 0.01));

    // ---- tables that are cut off, and no images
    { QFile f(root + "/v1.0-mini/object_ann.json"); CHECK(f.open(QIODevice::ReadWrite)); f.resize(f.size() / 2); }
    l = nuLoad(root, "mini");
    CHECK(l->read.ok && l->read.shapes > 0 && l->read.shapes < 8 && l->read.problems.join(' ').contains("v1.0-mini/object_ann.json"));
    QDir(root + "/samples").removeRecursively(); QDir().mkpath(root + "/samples");
    l = nuLoad(root, "val");
    CHECK(!l->read.ok && l->read.error.contains("samples"));
}
