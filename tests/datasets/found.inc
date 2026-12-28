// Faults that opening public datasets brought to light.
static void testFoundInPublic(const QString &r)
{
    std::printf("-- what public datasets brought to light\n");
    // A dataset called "...-seg": its photographs are no masks because of that.
    for (const char *s : {"train", "val"}) for (int i = 0; i < 4; ++i) { img(r + QString("/toys-seg/toys-seg/images/%1/%2.jpg").arg(s).arg(i + (*s == 'v') * 10)); put(r + QString("/toys-seg/toys-seg/labels/%1/%2.txt").arg(s).arg(i + (*s == 'v') * 10), "3 0.1 0.1 0.9 0.1 0.5 0.8\n"); }
    auto l = load(r + "/toys-seg"); CHECK(l->format == "yolo" && l->opened.ok && l->p.frameCount() == 8 && l->read.shapes == 8 && l->p.resolvedShapes(0).value(0).type() == ShapeType::Polygon);
    CHECK(DatasetPath::looksLikeMasks("coco-seg/masks") && DatasetPath::looksLikeMasks("images/labels") && !DatasetPath::looksLikeMasks("coco-seg/images/train") && DatasetPath::belowShared("a/b/c", "a/x/c") == "b/c");
    // Without "images" in the way: labels in another folder of a set with such a name.
    for (int i = 0; i < 4; ++i) { img(r + QString("/cars_seg/photo_a/%1.jpg").arg(i)); put(r + QString("/cars_seg/txt/%1.txt").arg(i), "0 0.5 0.5 0.2 0.2\n"); }
    l = load(r + "/cars_seg"); CHECK(l->format == "yolo" && l->opened.ok && l->p.frameCount() == 4);

    // Key points without a data.yaml that says how many.
    const auto pose = [](int points, bool flags) { QString s = "0 0.5 0.5 0.4 0.6"; for (int k = 0; k < points; ++k) s += QString(" %1 %2").arg(0.35 + 0.3 * k / points, 0, 'f', 4).arg(0.3 + 0.4 * k / points, 0, 'f', 4) + (flags ? (k % 3 ? " 2.000000" : " 1.000000") : ""); return (s + "\n").toUtf8(); };
    for (int i = 0; i < 6; ++i) for (const char *s : {"p17", "p4", "p5"}) { img(r + QString("/%1/images/%2.jpg").arg(s).arg(i)); put(r + QString("/%1/labels/%2.txt").arg(s).arg(i), pose(QString(s).mid(1).toInt(), *(s + 1) != '5')); }
    for (const auto &[name, points] : {std::pair("p17", 17), std::pair("p4", 4), std::pair("p5", 5)}) { l = load(r + "/" + name); const auto s = l->p.resolvedShapes(0); CHECK(l->opened.ok && l->read.shapes == 6 && s.value(0).type() == ShapeType::Skeleton && s.value(0).points().size() == points && l->read.toText().contains(QString("it is %1").arg(points))); }

    // Outlines that all have as many points stay outlines, also ten values of them.
    for (int i = 0; i < 6; ++i) { img(r + QString("/five/images/%1.jpg").arg(i)); put(r + QString("/five/labels/%1.txt").arg(i), "0 0.1 0.1 0.8 0.15 0.9 0.6 0.5 0.9 0.12 0.7\n"); }
    l = load(r + "/five"); CHECK(l->read.shapes == 6 && l->p.resolvedShapes(0).value(0).type() == ShapeType::Polygon && l->p.resolvedShapes(0).value(0).points().size() == 5);

    // Turned boxes whose corners were set by hand: all of them boxes. Four corners that are no box stay.
    for (int i = 0; i < 3; ++i) { img(r + QString("/ships/images/%1.png").arg(i), 1000, 1000); put(r + QString("/ships/labels/%1.txt").arg(i), "1 0.50 0.50 0.60 0.60 0.55 0.65 0.45 0.55\n1 0.20 0.20 0.30 0.30 0.25 0.35 0.15 0.25\n1 0.838 0.462 0.837 0.445 0.892 0.445 0.891 0.464\n"); img(r + QString("/kites/images/%1.png").arg(i), 1000, 1000); put(r + QString("/kites/labels/%1.txt").arg(i), "0 0.5 0.1 0.6 0.4 0.5 0.9 0.4 0.4\n0 0.2 0.1 0.3 0.4 0.2 0.9 0.1 0.4\n"); }
    l = load(r + "/ships"); { const auto s = l->p.resolvedShapes(0); CHECK(s.size() == 3 && std::all_of(s.begin(), s.end(), [](const AnnoShape &one) { return one.type() == ShapeType::Rect; }) && std::abs(std::remainder(s.value(0).rotation() - 45.0, 90.0)) < 0.5 && l->read.toText().contains("3 row(s) have corners that are not quite square")); }
    l = load(r + "/kites"); CHECK(l->p.resolvedShapes(0).size() == 2 && l->p.resolvedShapes(0).value(0).type() == ShapeType::Polygon);

    // Create ML: with a hundred boxes on the first image its name comes after the part that is looked at first.
    QByteArray many = "[{\"annotations\":["; for (int i = 0; i < 120; ++i) many += QByteArray(i ? "," : "") + "{\"coordinates\":{\"height\":10,\"width\":8,\"x\":" + QByteArray::number(5 + i % 50) + ",\"y\":20},\"label\":\"plane\"}";
    img(r + "/apple/a.jpg"); put(r + "/apple/_annotations.createml.json", many + "],\"image\":\"a.jpg\"}]"); l = load(r + "/apple"); CHECK(l->format == "createml" && l->read.shapes == 120);

    // Masks that number the people on each image, and masks of classes with "_P" behind the name.
    const auto mask = [](const QString &path, const QVector<QPair<QRect, int>> &areas) { QImage m(64, 48, QImage::Format_Grayscale8); m.fill(0); for (const auto &[area, value] : areas) for (int y = area.top(); y <= area.bottom(); ++y) for (int x = area.left(); x <= area.right(); ++x) m.scanLine(y)[x] = uchar(value); QDir().mkpath(QFileInfo(path).path()); m.save(path); };
    for (int i = 0; i < 6; ++i) { img(r + QString("/walk/PNGImages/p%1.png").arg(i)); QVector<QPair<QRect, int>> people; for (int k = 0; k <= i % 4; ++k) people << qMakePair(QRect(2 + 15 * k, 5, 10, 30), k + 1); mask(r + QString("/walk/PedMasks/p%1_mask.png").arg(i), people); }
    l = load(r + "/walk"); CHECK(l->format == "masks" && l->p.labelSchema().classes().size() == 1 && l->read.shapes == 13 && l->read.toText().contains("each is taken for one object"));
    { const auto both = DatasetDetector::detect(r + "/walk"); CHECK(both.sources.value(1).name.contains("each number a class")); ImportOptions o = DatasetDetector::optionsFor(both, both.sources.value(1)); ImportedDataset d; CHECK(FormatRegistry::formatById("masks")->importDataset(o, &d).ok && d.schema.classes().size() == 4); }
    for (int i = 0; i < 6; ++i) { img(r + QString("/road/images/s%1.png").arg(i)); mask(r + QString("/road/labels/s%1_P.png").arg(i), {{QRect(0, 0, 60, 10), 1}, {QRect(0, 20, 60, 10), 3 + i % 2}}); } put(r + "/road/codes.txt", "Void\nSky\nCar\nRoad\nWall\n");
    l = load(r + "/road"); CHECK(l->format == "masks" && l->read.shapes == 12 && l->p.labelSchema().findClassByName("Sky") && cls(l->p, l->p.resolvedShapes(0).value(1)) == "Road");
    // Three areas on every image are classes.
    for (int i = 0; i < 6; ++i) { img(r + QString("/pets/images/s%1.jpg").arg(i)); mask(r + QString("/pets/trimaps/s%1.png").arg(i), {{QRect(0, 0, 20, 20), 1}, {QRect(25, 0, 10, 20), 2}, {QRect(40, 0, 10, 20), 3}}); }
    l = load(r + "/pets"); CHECK(l->format == "masks" && l->p.labelSchema().classes().size() == 3);

    // ImageNet's folders, COCO's captions and its categories without boxes, the older lines of ICDAR.
    for (const char *s : {"train", "val"}) for (const char *c : {"n02102040", "n03028079", "n03445777"}) for (int i = 0; i < 2; ++i) img(r + QString("/nette/%1/%2/%2_%3%4.jpg").arg(s, c).arg(*s).arg(i));
    l = load(r + "/nette"); CHECK(l->format == "classification" && l->p.imageClasses().schema.classes().size() == 3 && l->p.frameCount() == 12 && l->p.datasetSplit().count(DatasetPart::Val) == 6);
    img(r + "/said/images/a.jpg"); img(r + "/said/images/b.jpg"); put(r + "/said/annotations/captions_train.json", R"({"info":{},"images":[{"id":1,"file_name":"a.jpg","width":64,"height":48},{"id":2,"file_name":"b.jpg","width":64,"height":48}],"annotations":[{"id":1,"image_id":1,"caption":"A dog."},{"id":2,"image_id":1,"caption":"It runs."},{"id":3,"image_id":2,"caption":"A cat."}]})");
    l = load(r + "/said"); CHECK(l->format == "coco" && l->opened.ok && l->p.annotationsAt(0).texts().size() == 2 && l->p.annotationsAt(1).texts().value(0).text == "A cat.");
    img(r + "/shown/images/a.jpg"); put(r + "/shown/annotations/labels.json", R"({"images":[{"id":1,"file_name":"a.jpg","width":64,"height":48}],"categories":[{"id":1,"name":"day"},{"id":2,"name":"rain"}],"annotations":[{"id":1,"image_id":1,"category_id":2}]})");
    l = load(r + "/shown"); CHECK(l->opened.ok && l->p.annotationsAt(0).imageClasses().size() == 1 && l->p.imageClasses().schema.findClass(l->p.annotationsAt(0).imageClasses().value(0))->name == "rain");
    for (int i = 0; i < 3; ++i) { img(r + QString("/signs/images/img_%1.jpg").arg(i)); put(r + QString("/signs/gt_img_%1.txt").arg(i), "3 4 40 20 \"EXIT\"\n5 25 50 40 \"NO ENTRY\"\n"); }
    l = load(r + "/signs"); CHECK(l->format == "icdar" && l->read.shapes == 6 && l->p.resolvedShapes(0).value(1).text().text == "NO ENTRY");
    for (int i = 0; i < 3; ++i) { img(r + QString("/web/Images/w%1.jpg").arg(i)); put(r + QString("/web/Annotations/w%1.xml").arg(i), QString("<annotation><filename>w%1.jpg</filename><folder>x</folder><object><name>tree</name><deleted>0</deleted><polygon><username>u</username><pt><x>5</x><y>6</y></pt><pt><x>30</x><y>6</y></pt><pt><x>20</x><y>40</y></pt></polygon></object></annotation>").arg(i).toUtf8()); }
    l = load(r + "/web"); CHECK(l->format == "custom" && l->read.shapes == 3 && l->p.resolvedShapes(0).value(0).type() == ShapeType::Polygon && cls(l->p, l->p.resolvedShapes(0).value(0)) == "tree");

    // Images that are all alike: their height is not the class.
    { QByteArray rows; for (int i = 0; i < 4; ++i) { img(r + QString("/four/w%1.jpg").arg(i), 640, 480); rows += QString(R"({"file_name":"w%1.jpg","width":640,"height":480,"objects":{"bbox":[[50,60,250,340],[150,160,250,140]],"category":["tree","car"]}})").arg(i).toUtf8() + "\n"; } put(r + "/four/metadata.jsonl", rows); l = load(r + "/four"); CHECK(l->format == "custom" && l->read.shapes == 8 && cls(l->p, l->p.resolvedShapes(0).value(0)) == "tree"); }

    // Outlines so fine that a row is longer than what is looked at.
    { QByteArray fine = "0"; for (int k = 0; k < 900; ++k) fine += QString(" %1 %2").arg(0.5 + 0.3 * std::cos(k * 0.007), 0, 'f', 6).arg(0.5 + 0.3 * std::sin(k * 0.007), 0, 'f', 6).toUtf8(); for (int i = 0; i < 3; ++i) { img(r + QString("/fine/images/%1.jpg").arg(i)); put(r + QString("/fine/labels/%1.txt").arg(i), fine + "\n" + fine + "\n"); } l = load(r + "/fine"); CHECK(l->format == "yolo" && l->read.shapes == 6); }

    // People with key points and their boxes in formats that hold only boxes, and classes of images that a format has no place for.
    l = load(r + "/p17"); { const QRectF box = SkeletonBox::of(l->p.resolvedShapes(0).value(0), l->p.frameSize(0)); for (const char *id : {"kitti", "openimages", "createml", "vgg", "vott", "tfrecord", "labelbox", "widerface", "dota", "supervisely", "labelstudio", "bdd100k"}) { ExportOptions o; o.outputDir = r + "/people_" + id; o.task = !std::strcmp(id, "dota") ? DatasetTask::OrientedDetection : DatasetTask::Detection; const IoReport w = FormatRegistry::formatById(id)->exportDataset(l->p, o); const auto back = load(o.outputDir); const bool same = w.ok && back->p.frameCount() == 6 && near(back->p.resolvedShapes(0).value(0).boundingRect(), box, 1.1); if (!same) std::printf("   %s: %s\n", id, qPrintable(w.toText())); CHECK(same); }
      for (const char *id : {"mots", "instancemasks", "cocopanoptic"}) { ExportOptions o; o.outputDir = r + "/masks_" + id; CHECK(FormatRegistry::formatById(id)->exportDataset(l->p, o).error.contains("no outlines")); } }
    l = load(r + "/nette"); { ExportOptions o; o.outputDir = r + "/lost"; IoReport w; w.ok = true; FormatRegistry::sayWhatIsNotHeld(*FormatRegistry::formatById("voc"), l->p, o, &w); CHECK(w.toText().contains("12 image(s) have classes")); IoReport none; none.ok = true; FormatRegistry::sayWhatIsNotHeld(*FormatRegistry::formatById("classification"), l->p, o, &none); CHECK(none.warnings.isEmpty()); }
    l = load(r + "/said"); { ExportOptions o; IoReport w, none; w.ok = none.ok = true; FormatRegistry::sayWhatIsNotHeld(*FormatRegistry::formatById("yolo"), l->p, o, &w); FormatRegistry::sayWhatIsNotHeld(*FormatRegistry::formatById("llava"), l->p, o, &none); CHECK(w.toText().contains("2 image(s) have captions or questions") && none.warnings.isEmpty()); }

    // Two exports of the same images beside each other: each opens with its own labels.
    { QByteArray rows; for (int i = 0; i < 6; ++i) { img(r + QString("/both/hf/train/k%1.jpg").arg(i), 640, 480); rows += QString(R"({"file_name":"k%1.jpg","objects":{"bbox":[[%2,60,250,340]],"category":["mine"]}})").arg(i).arg(50 + i).toUtf8() + "\n"; put(r + QString("/both/labelme/k%1.json").arg(i), QString(R"({"version":"5","flags":{},"shapes":[{"label":"theirs","points":[[1,1],[30,30]],"shape_type":"rectangle","flags":{}}],"imagePath":"k%1.jpg","imageHeight":480,"imageWidth":640})").arg(i).toUtf8()); } put(r + "/both/hf/train/metadata.jsonl", rows); l = load(r + "/both/hf"); CHECK(l->format == "custom" && cls(l->p, l->p.resolvedShapes(0).value(0)) == "mine"); l = load(r + "/both/hf/train"); CHECK(cls(l->p, l->p.resolvedShapes(0).value(0)) == "mine"); }

    // Digits as classes come back from Parquet as they were called, for images and for boxes.
    for (const char *c : {"3", "7"}) for (int i = 0; i < 3; ++i) img(r + QString("/digits/%1/%1_%2.png").arg(c).arg(i)); l = load(r + "/digits"); { ExportOptions o; o.outputDir = r + "/digits_pq"; o.emptyFrames = ExportOptions::EmptyFrames::All; for (const char *f : {"hf_parquet", "hf_folder"}) { l = load(r + "/digits"); o.outputDir = r + "/digits_" + f; CHECK(FormatRegistry::formatById(f)->exportDataset(l->p, o).ok); l = load(o.outputDir); CHECK(l->p.imageClasses().schema.findClassByName("7") && !l->p.imageClasses().schema.findClassByName("class_7")); } }

    // LLaVA is asked about boxes, too, when there is nothing else and the images are complete.
    for (int i = 0; i < 12; ++i) { img(r + QString("/ask/images/%1.jpg").arg(i), 640, 480); QByteArray rows; for (int k = 0; k <= i % 4; ++k) rows += QString("%1 %2 0.%3 0.1 0.2\n").arg((i + k) % 3).arg(0.1 + 0.2 * k).arg(3 + i % 5).toUtf8(); put(r + QString("/ask/labels/%1.txt").arg(i), rows); } put(r + "/ask/classes.txt", "car\ntree\ndog\n");
    l = load(r + "/ask"); { ExportOptions o; o.outputDir = r + "/talk"; const IoReport w = FormatRegistry::formatById("llava")->exportDataset(l->p, o); if (!w.ok) std::printf("   %s\n", qPrintable(w.error)); const QByteArray talk = contentOf(o.outputDir + "/train.json"); CHECK(w.ok && talk.contains("How many") && talk.contains("bounding box coordinate")); }

    // The kinds of images that the window offers can be read.
    for (const char *kind : {"png", "jpg", "bmp", "tif", "webp"}) CHECK(QImageReader::supportedImageFormats().contains(kind));

    // Images that lay inside of files: it is known afterwards whose they are.
    put(r + "/whose/x.tfrecord", "x"); const QStringList from{r + "/whose/x.tfrecord"}; const QString out = TakenOut::folderFor(from); CHECK(TakenOut::make(out, from) && TakenOut::originsOf(out) == from && TakenOut::originsOf(out + "/a/b.jpg") == from && TakenOut::originsOf(r).isEmpty() && TakenOut::originsOf(out + "/../nothing").isEmpty()); QDir(out).removeRecursively();
    { Project p; QString e; CHECK(p.openFolder(r + "/kites/images", &e)); FrameAnnotations f; f.setImageSize(QSize(1000, 1000)); AnnoShape s = AnnoShape::makeRect(QRectF(1, 1, 50, 50), p.labelSchema().ensureClass("a")); f.addShape(s); p.setAnnotations(0, f); ExportOptions o; o.outputDir = r + "/nopoints"; o.task = DatasetTask::Keypoints; const IoReport report = FormatRegistry::formatById("coco")->exportDataset(p, o); CHECK(!report.ok && report.error.contains("no key points")); }
}

// For a look at a real folder: what it opens as.
static void sayOpened(const QString &folder)
{
    const auto l = load(folder); QMap<QString, int> kinds; int labelled = 0;
    for (int f = 0; f < l->p.frameCount(); ++f) { const auto s = l->p.resolvedShapes(f); labelled += !s.isEmpty(); for (const AnnoShape &one : s) ++kinds[QString("type %1, %2 points").arg(int(one.type())).arg(one.type() == ShapeType::Polygon ? -1 : one.points().size())]; }
    std::printf("== %s: %s, %d frames, %d with shapes, %d classes, %s\n", qPrintable(folder), qPrintable(l->format), l->p.frameCount(), labelled, int(l->p.labelSchema().classes().size()), qPrintable(l->opened.error));
    for (auto it = kinds.begin(); it != kinds.end(); ++it) std::printf("   %s: %d\n", qPrintable(it.key()), it.value());
    std::printf("%s\n", qPrintable(l->read.toText().left(1500)));
}
