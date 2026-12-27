// Label files of kinds that somebody made up: the same objects written in many ways, found out
// without being told, and compared with what they were made from.
struct Thing { QRectF box; QString name; };
static QVector<QVector<Thing>> things(int images, int w, int h)
{
    // By rule, so that every run is the same; no box is as wide as it is far to the right.
    quint32 seed = 7; const auto next = [&seed](int below) { seed = seed * 1103515245u + 12345u; return int((seed >> 16) % quint32(below)); };
    const QStringList names{"car", "person", "traffic light"}; QVector<QVector<Thing>> all;
    for (int i = 0; i < images; ++i) { QVector<Thing> one; for (int k = 0; k < 2 + i % 3; ++k) { const int bw = 20 + next(w / 4), bh = 16 + next(h / 4); one.append({QRectF(next(w - bw), next(h - bh), bw, bh), names[(i + k) % 3]}); } all.append(one); }
    return all;
}
static QByteArray json(const QJsonValue &v) { return v.isArray() ? QJsonDocument(v.toArray()).toJson() : QJsonDocument(v.toObject()).toJson(); }
static QJsonArray four(double a, double b, double c, double d) { return {a, b, c, d}; }

struct Way { const char *name; std::function<void(const QString &r, const QVector<QVector<Thing>> &t)> write; bool classes = true; double off = 0.6; };
static QString nameOf(int i) { return QString("shot_%1").arg(i, 3, 10, QChar('0')); }

static const QVector<Way> &ways()
{
    static const int W = 640, H = 480;
    const auto objects = [](const QVector<Thing> &one, const std::function<QJsonObject(const Thing &)> &f) { QJsonArray a; for (const Thing &t : one) a << f(t); return a; };
    const auto number = [](const QString &n) { return n == "car" ? 1 : n == "person" ? 2 : 3; };
    static const QVector<Way> all{
        {"json list, corners", [=](const QString &r, const auto &t) { QJsonArray a; for (int i = 0; i < t.size(); ++i) a << QJsonObject{{"file", nameOf(i) + ".jpg"}, {"objects", objects(t[i], [](const Thing &o) { return QJsonObject{{"label", o.name}, {"bbox", four(o.box.left(), o.box.top(), o.box.right(), o.box.bottom())}}; })}}; put(r + "/labels.json", json(a)); }},
        {"json list, corner and size", [=](const QString &r, const auto &t) { QJsonArray a; for (int i = 0; i < t.size(); ++i) a << QJsonObject{{"filename", nameOf(i) + ".jpg"}, {"annotations", objects(t[i], [](const Thing &o) { return QJsonObject{{"category", o.name}, {"box", four(o.box.x(), o.box.y(), o.box.width(), o.box.height())}}; })}}; put(r + "/result.json", json(a)); }},
        {"json by name, own numbers of 1", [=](const QString &r, const auto &t) { QJsonObject a; for (int i = 0; i < t.size(); ++i) a[nameOf(i) + ".jpg"] = objects(t[i], [](const Thing &o) { return QJsonObject{{"cls", o.name}, {"position", QJsonObject{{"cx", o.box.center().x() / W}, {"cy", o.box.center().y() / H}, {"w", o.box.width() / W}, {"h", o.box.height() / H}}}}; }); put(r + "/a.json", json(a)); }},
        {"json per image, sides", [=](const QString &r, const auto &t) { for (int i = 0; i < t.size(); ++i) put(r + "/ann/" + nameOf(i) + ".json", json(QJsonObject{{"width", W}, {"height", H}, {"items", objects(t[i], [](const Thing &o) { return QJsonObject{{"type", o.name}, {"xmin", o.box.left()}, {"ymin", o.box.top()}, {"xmax", o.box.right()}, {"ymax", o.box.bottom()}}; })}})); }},
        {"json per image, lists beside each other", [=](const QString &r, const auto &t) { for (int i = 0; i < t.size(); ++i) { QJsonArray b, l, s; for (const Thing &o : t[i]) { b << four(o.box.left(), o.box.top(), o.box.right(), o.box.bottom()); l << o.name; s << 0.9; } put(r + "/" + nameOf(i) + ".json", json(QJsonObject{{"boxes", b}, {"labels", l}, {"scores", s}})); } }},
        {"json tables that refer to each other", [=](const QString &r, const auto &t) { QJsonArray p, a; int id = 1; for (int i = 0; i < t.size(); ++i) { p << QJsonObject{{"uid", 100 + i}, {"path", "raw/" + nameOf(i) + ".jpg"}}; for (const Thing &o : t[i]) a << QJsonObject{{"id", id++}, {"picture", 100 + i}, {"kind", number(o.name)}, {"rect", four(o.box.x(), o.box.y(), o.box.width(), o.box.height())}}; } put(r + "/db.json", json(QJsonObject{{"pictures", p}, {"marks", a}, {"kinds", QJsonArray{QJsonObject{{"id", 1}, {"name", "car"}}, QJsonObject{{"id", 2}, {"name", "person"}}, QJsonObject{{"id", 3}, {"name", "traffic light"}}}}})); }},
        {"json, names of classes by number", [=](const QString &r, const auto &t) { QJsonArray a; for (int i = 0; i < t.size(); ++i) a << QJsonObject{{"image", nameOf(i) + ".jpg"}, {"dets", objects(t[i], [&](const Thing &o) { return QJsonObject{{"class_id", number(o.name)}, {"bbox", four(o.box.x(), o.box.y(), o.box.width(), o.box.height())}}; })}}; put(r + "/x.json", json(QJsonObject{{"classes", QJsonObject{{"1", "car"}, {"2", "person"}, {"3", "traffic light"}}}, {"data", a}})); }},
        {"json, thousandths from the top", [=](const QString &r, const auto &t) { QJsonArray a; for (int i = 0; i < t.size(); ++i) a << QJsonObject{{"image", nameOf(i) + ".jpg"}, {"objects", objects(t[i], [](const Thing &o) { return QJsonObject{{"label", o.name}, {"box_2d", four(std::round(o.box.top() / H * 1000), std::round(o.box.left() / W * 1000), std::round(o.box.bottom() / H * 1000), std::round(o.box.right() / W * 1000))}}; })}}; put(r + "/g.json", json(a)); }, true, 1.1},
        {"json, images by a part of their names", [=](const QString &r, const auto &t) { QJsonArray a; const auto id = [](int i) { return QString("Qk%1zWx").arg(i * 7919, 6, 36, QChar('a')); }; for (int i = 0; i < t.size(); ++i) { CHECK(QFile::rename(r + "/images/" + nameOf(i) + ".jpg", r + "/images/vid-" + id(i) + "-frame-" + nameOf(i) + ".jpg")); a << QJsonObject{{"frameId", id(i)}, {"video", "a8f3kk2"}, {"annotations", objects(t[i], [](const Thing &o) { return QJsonObject{{"labels", QJsonArray{o.name}}, {"boundingBox", QJsonObject{{"x", o.box.x()}, {"y", o.box.y()}, {"w", o.box.width()}, {"h", o.box.height()}}}}; })}}; } put(r + "/index.json", json(QJsonObject{{"datasetName", "x"}, {"frames", a}})); }},
        {"json, corners as points", [=](const QString &r, const auto &t) { QJsonArray a; for (int i = 0; i < t.size(); ++i) a << QJsonObject{{"img", nameOf(i) + ".jpg"}, {"regions", objects(t[i], [](const Thing &o) { return QJsonObject{{"tag", o.name}, {"topLeft", QJsonObject{{"x", o.box.left()}, {"y", o.box.top()}}}, {"bottomRight", QJsonObject{{"x", o.box.right()}, {"y", o.box.bottom()}}}}; })}}; put(r + "/p.json", json(a)); }},
        {"jsonl", [=](const QString &r, const auto &t) { QByteArray a; for (int i = 0; i < t.size(); ++i) for (const Thing &o : t[i]) a += QJsonDocument(QJsonObject{{"image_path", "images/" + nameOf(i) + ".jpg"}, {"class", o.name}, {"x", o.box.x()}, {"y", o.box.y()}, {"w", o.box.width()}, {"h", o.box.height()}}).toJson(QJsonDocument::Compact) + "\n"; put(r + "/all.jsonl", a); }},
        {"yaml", [=](const QString &r, const auto &t) { QByteArray a = "# made by hand\nversion: 1\nimages:\n"; for (int i = 0; i < t.size(); ++i) { a += "  - file: " + nameOf(i).toUtf8() + ".jpg\n    objects:\n"; for (const Thing &o : t[i]) a += QString("      - label: %1\n        bbox: [%2, %3, %4, %5]\n").arg(o.name).arg(o.box.left()).arg(o.box.top()).arg(o.box.right()).arg(o.box.bottom()).toUtf8(); } put(r + "/labels.yaml", a); }},
        {"yaml per image", [=](const QString &r, const auto &t) { for (int i = 0; i < t.size(); ++i) { QByteArray a = "objects:\n"; for (const Thing &o : t[i]) a += QString("- {name: \"%1\", x1: %2, y1: %3, x2: %4, y2: %5}\n").arg(o.name).arg(o.box.left()).arg(o.box.top()).arg(o.box.right()).arg(o.box.bottom()).toUtf8(); put(r + "/y/" + nameOf(i) + ".yml", a); } }},
        {"xml, one file", [=](const QString &r, const auto &t) { QByteArray a = "<?xml version=\"1.0\"?><set>"; for (int i = 0; i < t.size(); ++i) { a += "<photo src=\"" + nameOf(i).toUtf8() + ".jpg\">"; for (const Thing &o : t[i]) a += QString("<mark class=\"%1\" left=\"%2\" top=\"%3\" width=\"%4\" height=\"%5\"/>").arg(o.name).arg(o.box.x()).arg(o.box.y()).arg(o.box.width()).arg(o.box.height()).toUtf8(); a += "</photo>"; } put(r + "/marks.xml", a + "</set>"); }},
        {"xml per image", [=](const QString &r, const auto &t) { for (int i = 0; i < t.size(); ++i) { QByteArray a = "<page><thing-list>"; for (const Thing &o : t[i]) a += QString("<thing><what>%1</what><rect><x1>%2</x1><y1>%3</y1><x2>%4</x2><y2>%5</y2></rect></thing>").arg(o.name).arg(o.box.left()).arg(o.box.top()).arg(o.box.right()).arg(o.box.bottom()).toUtf8(); put(r + "/x/" + nameOf(i) + ".xml", a + "</thing-list></page>"); } }},
        {"csv with heads", [=](const QString &r, const auto &t) { QByteArray a = "filename,width,height,class,xmin,ymin,xmax,ymax\n"; for (int i = 0; i < t.size(); ++i) for (const Thing &o : t[i]) a += QString("%1.jpg,640,480,%2,%3,%4,%5,%6\n").arg(nameOf(i), o.name).arg(o.box.left()).arg(o.box.top()).arg(o.box.right()).arg(o.box.bottom()).toUtf8(); put(r + "/train_labels.csv", a); }},
        {"csv without heads", [=](const QString &r, const auto &t) { QByteArray a; for (int i = 0; i < t.size(); ++i) for (const Thing &o : t[i]) a += QString("img/%1.jpg,%2,%3,%4,%5,%6\n").arg(nameOf(i)).arg(o.box.left()).arg(o.box.top()).arg(o.box.right()).arg(o.box.bottom()).arg(o.name).toUtf8(); put(r + "/retina.csv", a); }},
        {"csv, a box in one cell", [=](const QString &r, const auto &t) { QByteArray a = "image_id;bbox;source\n"; for (int i = 0; i < t.size(); ++i) for (const Thing &o : t[i]) a += QString("%1;[%2, %3, %4, %5];%6\n").arg(nameOf(i)).arg(o.box.x()).arg(o.box.y()).arg(o.box.width()).arg(o.box.height()).arg(o.name).toUtf8(); put(r + "/wheat.csv", a); }},
        {"tsv", [=](const QString &r, const auto &t) { QByteArray a = "image\tlabel\tleft\ttop\twidth\theight\n"; for (int i = 0; i < t.size(); ++i) for (const Thing &o : t[i]) a += QString("%1.jpg\t%2\t%3\t%4\t%5\t%6\n").arg(nameOf(i), o.name).arg(o.box.x()).arg(o.box.y()).arg(o.box.width()).arg(o.box.height()).toUtf8(); put(r + "/t.tsv", a); }},
        {"words of another language", [=](const QString &r, const auto &t) { QByteArray a = "fichier;espece;gauche;haut;largeur;hauteur\n"; for (int i = 0; i < t.size(); ++i) for (const Thing &o : t[i]) a += QString("%1.jpg;%2;%3;%4;%5;%6\n").arg(nameOf(i), o.name).arg(o.box.x()).arg(o.box.y()).arg(o.box.width()).arg(o.box.height()).toUtf8(); put(r + "/releve.csv", a); }},
        {"txt per image, the class last", [=](const QString &r, const auto &t) { for (int i = 0; i < t.size(); ++i) { QByteArray a; for (const Thing &o : t[i]) a += QString("%1 %2 %3 %4 %5\n").arg(o.box.left()).arg(o.box.top()).arg(o.box.right()).arg(o.box.bottom()).arg(number(o.name)).toUtf8(); put(r + "/gt/" + nameOf(i) + ".txt", a); } }, false}};
    return all;
}

static bool sameThings(const Project &p, const QVector<QVector<Thing>> &t, bool classes, double off, QString *why)
{
    int images = 0;
    for (int i = 0; i < t.size(); ++i) {
        const int f = frame(p, nameOf(i) + ".jpg"); if (f < 0) { *why = "no " + nameOf(i); return false; } ++images;
        const auto shapes = p.resolvedShapes(f); if (shapes.size() != t[i].size()) { *why = QString("%1: %2 of %3 objects").arg(nameOf(i)).arg(shapes.size()).arg(t[i].size()); return false; }
        for (const Thing &o : t[i]) if (std::none_of(shapes.begin(), shapes.end(), [&](const AnnoShape &s) { return near(s.boundingRect(), o.box, off) && (!classes || cls(p, s) == o.name); })) { *why = QString("%1: no %2 at %3,%4 %5x%6 but %7 at %8,%9").arg(nameOf(i), o.name).arg(o.box.x()).arg(o.box.y()).arg(o.box.width()).arg(o.box.height()).arg(cls(p, shapes[0])).arg(shapes[0].boundingRect().x()).arg(shapes[0].boundingRect().y()); return false; }
    }
    return images == p.frameCount() || (*why = "other images too", false);
}

static void testCustoms(const QString &r)
{
    std::printf("-- label files of a kind of their own\n");
    const auto t = things(24, 640, 480);
    int right = 0, at = 0;
    for (const Way &way : ways()) {
        const QString d = r + QString("/way%1").arg(at++);
        for (int i = 0; i < t.size(); ++i) img(d + "/images/" + nameOf(i) + ".jpg", 640, 480);
        way.write(d, t);
        auto l = load(d);
        QString why; const bool ok = l->format == "custom" && l->opened.ok && sameThings(l->p, t, way.classes, way.off, &why);
        right += ok;
        if (!ok) { std::printf("   %s: %s %s\n", way.name, qPrintable(l->format), qPrintable(why)); if (const auto say = CustomFormats::suggest(*l->found.scan)) { std::printf("      %.2f found, %.2f fit, %d objects: %s\n", say->imagesFound, say->boxesFit, say->objects, QJsonDocument(say->format.toJson()).toJson(QJsonDocument::Compact).constData()); for (const auto &f : say->fields) std::printf("      %s: %s\n", qPrintable(f.path.join("/")), qPrintable(f.examples.join(" | "))); } }
    }
    std::printf("   %d of %d ways found out\n", right, int(ways().size()));
    CHECK(right == ways().size());
}

// Things that are not upright boxes, and files that are not quite right.
static void testCustomMore(const QString &r)
{
    std::printf("-- outlines, points, texts, tracks, broken files\n");
    const auto images = [](const QString &d, int n, int w = 640, int h = 480) { for (int i = 0; i < n; ++i) img(d + "/" + nameOf(i) + ".jpg", w, h); };
    const auto points = [](std::initializer_list<QPointF> list) { QJsonArray a; for (const QPointF &p : list) a << QJsonArray{p.x(), p.y()}; return a; };
    // Outlines as lists of points, and flat; each of another length.
    images(r + "/a", 12);
    for (int i = 0; i < 12; ++i) { QJsonArray a; for (int k = 0; k < 3; ++k) { QJsonArray ring; for (int n = 0; n < 5 + (i + k) % 4; ++n) ring << QJsonArray{100 + 60 * k + 40 * std::cos(n * 6.28 / (5 + (i + k) % 4)), 200 + 50 * std::sin(n * 6.28 / (5 + (i + k) % 4))}; a << QJsonObject{{"label", k ? "leaf" : "stem"}, {"polygon", ring}}; } put(r + "/a/" + nameOf(i) + ".json", json(QJsonObject{{"shapes_found", a}})); }
    auto l = load(r + "/a"); CHECK(l->format == "custom" && l->p.frameCount() == 12 && l->read.shapes == 36); { const auto s = l->p.resolvedShapes(0).value(0); CHECK(s.type() == ShapeType::Polygon && s.points().size() == 5 && near(s.boundingRect(), QRectF(QPointF(67.6, 152.4), QPointF(140, 247.6)), 1.0) && cls(l->p, s) == "stem"); }
    images(r + "/a2", 10);
    { QByteArray a; for (int i = 0; i < 10; ++i) for (int k = 0; k < 2; ++k) { a = QByteArray(); } for (int i = 0; i < 10; ++i) { a.clear(); for (int k = 0; k < 2; ++k) { a += QByteArray::number(k); const int n = 5 + (i + k) % 3; for (int m = 0; m < n; ++m) a += QString(" %1 %2").arg(300 + 100 * std::cos(m * 6.28 / n)).arg(200 + 100 * std::sin(m * 6.28 / n)).toUtf8(); a += "\n"; } put(r + "/a2/" + nameOf(i) + ".txt", a); } }
    l = load(r + "/a2"); CHECK(l->read.shapes == 20 && l->p.resolvedShapes(0).value(0).type() == ShapeType::Polygon && l->p.resolvedShapes(0).value(0).points().size() == 5);
    // Run lengths, as COCO writes them, in a file that is none of COCO.
    images(r + "/b", 4, 64, 48);
    { QJsonArray a; QByteArray mask(64 * 48, 0); for (int y = 10; y < 30; ++y) for (int x = 20; x < 40; ++x) mask[y * 64 + x] = 1; QJsonArray counts; for (quint32 c : CocoRle::fromMask(mask, 64, 48)) counts << int(c); for (int i = 0; i < 4; ++i) a << QJsonObject{{"image", nameOf(i) + ".jpg"}, {"found", QJsonArray{QJsonObject{{"what", "tile"}, {"segmentation", QJsonObject{{"size", QJsonArray{48, 64}}, {"counts", counts}}}}}}}; put(r + "/b/m.json", json(a)); }
    l = load(r + "/b"); CHECK(l->read.shapes == 4 && near(l->p.resolvedShapes(1).value(0).boundingRect(), QRectF(20, 10, 20, 20)));
    // Points by name, and a face with five.
    images(r + "/c", 8);
    { QJsonArray a; for (int i = 0; i < 8; ++i) a << QJsonObject{{"image", nameOf(i) + ".jpg"}, {"people", QJsonArray{QJsonObject{{"joints", QJsonObject{{"head", QJsonArray{100 + i, 50}}, {"left_hand", QJsonArray{60, 120}}, {"right_hand", QJsonArray{150, 125 + i}}}}}}}}; put(r + "/c/pose.json", json(a)); }
    l = load(r + "/c"); CHECK(l->read.shapes == 8 && l->p.resolvedShapes(2).value(0).type() == ShapeType::Skeleton && l->p.resolvedShapes(2).value(0).points().value(0) == QPointF(102, 50)); CHECK(l->p.labelSchema().keypointTemplates().value(0).pointNames == QStringList({"head", "left_hand", "right_hand"}) || l->p.labelSchema().keypointTemplates().size() > 1);
    images(r + "/c2", 8);
    { QJsonArray a; for (int i = 0; i < 8; ++i) a << QJsonObject{{"file", nameOf(i) + ".jpg"}, {"faces", QJsonArray{QJsonObject{{"bbox", four(80, 60, 200, 210)}, {"landmarks", points({{100, 100}, {150, 101}, {125, 130}, {105, 160}, {148.0 + i, 161}})}}}}}; put(r + "/c2/faces.json", json(a)); }
    l = load(r + "/c2"); CHECK(l->read.shapes == 8 && l->p.resolvedShapes(3).value(0).points().size() == 5);
    // Captions, questions, classes of images.
    images(r + "/d", 10);
    { QJsonArray a; for (int i = 0; i < 10; ++i) a << QJsonObject{{"image", nameOf(i) + ".jpg"}, {"caption", QString("A photo of a street with %1 cars in it.").arg(i)}, {"qa", QJsonArray{QJsonObject{{"question", "How many cars?"}, {"answer", i}}, QJsonObject{{"question", "Is it day?"}, {"answer", "yes"}}}}}; put(r + "/d/texts.json", json(a)); }
    l = load(r + "/d"); CHECK(l->format == "custom" && l->p.frameCount() == 10); { const auto x = l->p.annotationsAt(frame(l->p, nameOf(4) + ".jpg")).texts(); CHECK(x.size() == 3 && std::any_of(x.begin(), x.end(), [](const ImageText &t) { return t.kind == ImageText::Kind::Caption && t.text.contains("4 cars"); }) && std::any_of(x.begin(), x.end(), [](const ImageText &t) { return t.kind == ImageText::Kind::Question && t.answer == "4"; })); }
    images(r + "/e", 12); { QByteArray a = "image,label\n"; for (int i = 0; i < 12; ++i) a += (nameOf(i) + ".jpg," + (i % 3 ? "healthy" : "rust") + "\n").toUtf8(); put(r + "/e/list.csv", a); }
    l = load(r + "/e"); CHECK(l->format == "custom" && l->p.frameCount() == 12 && tags(l->p, 0) == QStringList{"rust"} && tags(l->p, 1) == QStringList{"healthy"});
    // Sentences beside the images.
    images(r + "/f", 6); for (int i = 0; i < 6; ++i) put(r + "/f/" + nameOf(i) + ".txt", QString("A dog runs over the wet grass, picture %1 of the series.\n").arg(i).toUtf8());
    l = load(r + "/f"); CHECK(l->format == "custom" && l->p.annotationsAt(2).texts().size() == 1 && l->p.annotationsAt(2).texts()[0].text.endsWith("picture 2 of the series."));
    // Tracks: a row for each object of each frame, with only the number of the frame.
    images(r + "/g", 20); { QByteArray a = "frame,track_id,label,x,y,w,h\n"; for (int i = 0; i < 20; ++i) for (int k = 0; k < 2; ++k) a += QString("%1,%2,boat,%3,%4,80,40\n").arg(i).arg(k + 5).arg(20 + 10 * i + 200 * k).arg(100 + 150 * k).toUtf8(); put(r + "/g/boats.csv", a); }
    l = load(r + "/g"); CHECK(l->format == "custom" && l->p.frameCount() == 20 && l->p.tracks().trackCount() == 2 && near(l->p.resolvedShapes(7).value(0).boundingRect(), QRectF(90, 100, 80, 40)));
    // Turned boxes, in radians.
    images(r + "/h", 10); { QJsonArray a; for (int i = 0; i < 10; ++i) a << QJsonObject{{"image", nameOf(i) + ".jpg"}, {"ships", QJsonArray{QJsonObject{{"cx", 300 + i * 13}, {"cy", 200}, {"w", 100}, {"h", 40}, {"angle", 0.1 * (i + 1)}, {"type", i % 2 ? "ferry" : "tanker"}}}}}; put(r + "/h/s.json", json(a)); }
    l = load(r + "/h"); { const auto s = l->p.resolvedShapes(4).value(0); CHECK(std::abs(s.rotation() - 28.65) < 0.1 && near(s.rect(), QRectF(302, 180, 100, 40)) && cls(l->p, s) == "tanker"); }
    // One file is broken, and one object has no box: the rest is read, both are named, and the images do not count as complete.
    images(r + "/i", 9); for (int i = 0; i < 9; ++i) put(r + "/i/" + nameOf(i) + ".json", i == 3 ? QByteArray("{\"things\": [{\"label\": \"cat\", \"bbox\": [10, 20") : json(QJsonObject{{"things", i == 5 ? QJsonArray{QJsonObject{{"label", "cat"}, {"bbox", four(10, 20, 110, 90)}}, QJsonObject{{"label", "dog"}, {"bbox", "none"}}} : QJsonArray{QJsonObject{{"label", "cat"}, {"bbox", four(10 + i, 20, 110 + 3 * i, 90)}}}}}));
    l = load(r + "/i"); CHECK(l->read.ok && l->read.shapes == 8 && l->p.frameCount() == 9 && l->read.problems.size() == 2); CHECK(l->read.problems.join("\n").contains("shot_003.json") && l->read.problems.join("\n").contains("shot_005.json"));
    CHECK(l->p.annotationsAt(0).boxesComplete() && !l->p.annotationsAt(5).boxesComplete() && !l->p.annotationsAt(3).boxesComplete());

    // Remembered, and known again in another folder; beside the folder it is known on every computer.
    l = load(r + "/a"); DatasetLayout kept = DatasetLayouts::describe(l->found, l->found.sources[0], l->set); kept.name = "Plants"; kept.atOnce = true; QString e;
    CHECK(kept.custom && *kept.custom == *l->found.sources[0].custom); CHECK(DatasetLayouts::save(kept, &e));
    CHECK(DatasetLayouts::all().value(0) == kept && DatasetLayout::fromJson(kept.toJson()) == kept);
    images(r + "/other/set", 12); for (int i = 0; i < 12; ++i) QFile::copy(r + "/a/" + nameOf(i) + ".json", r + "/other/set/" + nameOf(i) + ".json");
    l = load(r + "/other/set"); CHECK(l->found.sources[0].name == "Plants" && l->found.sources[0].confidence > 100 && l->read.shapes == 36);
    CHECK(DatasetLayouts::fitsExactly(kept, DatasetLayouts::describe(l->found, l->found.sources[0], l->set), l->set, l->read));
    // A class that it has not seen is asked about.
    { QFile f(r + "/other/set/shot_004.json"); CHECK(f.open(QIODevice::ReadWrite)); QByteArray t = f.readAll(); t.replace("stem", "root"); f.resize(0); f.write(t); }
    l = load(r + "/other/set"); CHECK(l->found.sources[0].name == "Plants" && !DatasetLayouts::fitsExactly(kept, DatasetLayouts::describe(l->found, l->found.sources[0], l->set), l->set, l->read));
    CHECK(DatasetLayouts::remove("Plants", &e));
    CHECK(DatasetLayouts::besideName(r + "/other/set") == QDir(r + "/other").absoluteFilePath("set.dataset.json") && DatasetLayouts::writeFile(kept, DatasetLayouts::besideName(r + "/other/set"), &e));
    l = load(r + "/other/set"); CHECK(l->found.sources[0].name == "Plants"); CHECK(QDir(r + "/other/set").entryList({"*.dataset.json"}).isEmpty());
    // A small part of the images, with the labels of all of them.
    images(r + "/part", 20); { QJsonArray a; for (int i = 0; i < 300; ++i) { const int k = (i * 37) % 300; a << QJsonObject{{"file", nameOf(k) + ".jpg"}, {"objects", QJsonArray{QJsonObject{{"label", k % 2 ? "cat" : "dog"}, {"bbox", four(300 + k, 200, 80, 90)}}}}}; } put(r + "/part/all.json", json(a)); }
    l = load(r + "/part"); CHECK(l->format == "custom" && l->p.frameCount() == 20 && l->read.shapes == 20 && near(l->p.resolvedShapes(frame(l->p, nameOf(4) + ".jpg")).value(0).boundingRect(), QRectF(304, 200, 80, 90)) && l->set.missingImages == 280);
    // Known kinds stay what they are, and photos with a readme are photos.
    images(r + "/plain", 5); put(r + "/plain/readme.txt", "Holiday 2019, all taken by the lake.\n"); put(r + "/plain/notes.csv", "day;weather\n1;sun\n2;rain\n"); l = load(r + "/plain"); CHECK(!l->found.hasLabels() && l->format == "images");
}

static void testPlainTree()
{
    std::printf("-- YAML, tables, text in several codes\n");
    QString e;
    const auto yaml = [&](const char *t) { e.clear(); const QJsonValue v = PlainTree::parseYaml(QString::fromUtf8(t), &e); return v.isUndefined() ? QByteArray("? ") + e.toUtf8() : v.isArray() ? QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact) : QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact); };
    CHECK(yaml("a: 1\nb: [x, 2, 'it''s']\nc:\n  - d: 1\n    e: two words # no\n  -\n    d: 2\n") == R"({"a":1,"b":["x",2,"it's"],"c":[{"d":1,"e":"two words"},{"d":2}]})");
    CHECK(yaml("names:\n  0: cat\n  1: \"dog: big\"\ntext: |\n  one\n  two\nlast: {a: [1,\n  2], b: null}\n") == R"({"last":{"a":[1,2],"b":null},"names":{"0":"cat","1":"dog: big"},"text":"one\ntwo"})");
    CHECK(yaml("- - 1\n  - 2\n- a:\n  - x\n  - y\n  b: http://x.org/#1\n") == R"([[1,2],{"a":["x","y"],"b":"http://x.org/#1"}])");
    CHECK(yaml("a: 007\nb: 1e3\nc: 1.50\nd: true\ne: ~\n") == R"({"a":"007","b":1000,"c":1.5,"d":true,"e":null})");
    CHECK(yaml("a: [1, 2\nb: 3\n").startsWith("?")); CHECK(yaml("\ta: 1\n").startsWith("?"));
    for (const char *bad : {"{", "- [", "a:\n b\nc", ": :", "- - - - -", "{a: {b: {", "'", "\"", "[[[[[[", "|", "a: |", "-\n-\n -"}) yaml(bad);    // ends, and does not crash
    const auto style = [](const char *t) { const auto s = PlainTree::tableStyleOf(QString::fromUtf8(t)); return s ? QString(s->separator) + (s->heads ? "+" : "-") : QString("none"); };
    CHECK(style("a.jpg,1,2,3,4,cat\nb.jpg,4,5,6,7,dog\n") == ",-" && style("file;x;y\na;1;2\n") == ";+" && style("0 0.5 0.5 0.1 0.1\n1 0.2 0.2 0.1 0.1\n") == " -" && style("name\tlabel\nx1\tcat\nx2\tdog\n") == "\t+" && style("A dog runs over the grass.\nIt is wet.\n") == "none");
    CHECK(PlainTree::cellsOf("a,\"b, c\",\"d \"\"e\"\"\"", ',') == QStringList({"a", "b, c", "d \"e\""}));
    CHECK(PlainTree::textOf(QByteArray("\xff\xfe\x61\x00\x62\x00", 6)) == "ab" && PlainTree::textOf("caf\xe9") == QString::fromUtf8("caf\xc3\xa9") && PlainTree::textOf("\xef\xbb\xbfx") == "x");
    e.clear(); CHECK(PlainTree::parse(PlainTree::Kind::JsonLines, "{\"a\":1}\n{\"a\":\n{\"a\":3}\n", {}, &e).toArray().size() == 2 && e.contains("Line 2"));
}

static void testParquet(const QString &r)
{
    std::printf("-- Parquet and Excel files that other programs wrote\n");
    const QString files = QString(TEST_PROJECT_DIR) + "/tests/datasets/files/"; QString e;
    // As Hugging Face writes it: images inside, lists that belong together, numbered classes with names.
    for (const char *name : {"hf", "gzip", "plain"}) {
        const QString d = r + "/" + name; QDir().mkpath(d); QFile::copy(files + name + ".parquet", d + "/train-00000-of-00001.parquet");
        auto l = load(d); CHECK(l->format == "custom" && l->opened.ok && l->p.frameCount() == 9); if (!l->opened.ok) continue;
        int right = 0, shapes = 0;
        for (int i = 0; i < 9; ++i) { const auto s = l->p.resolvedShapes(i); const int n = i % 3 + (i > 0); shapes += int(s.size()); if (s.size() != n || l->p.frameAt(i).width() != 64) continue; bool ok = true; for (int k = 0; k < n; ++k) ok = ok && near(s[k].boundingRect(), QRectF(2 + 3 * k + 4 * i, 4 + 5 * k, 20 + k, 15.5), 0.01) && cls(l->p, s[k]) == ((i + k) % 2 ? "glove" : "mask"); right += ok; }
        CHECK(right == 9 && shapes == l->read.shapes); CHECK(QDir(d).entryList(QDir::Files).size() == 1);
    }
    { ParquetFile f; CHECK(f.open(files + "zstd.parquet", &e)); QJsonArray rows; e.clear(); CHECK(!f.readGroup(0, {}, &rows, &e) && e.contains("Zstandard")); }
    // Every kind of column, over many pages.
    { ParquetFile f; CHECK(f.open(files + "kinds.parquet", &e) && f.rowCount() == 2800); QJsonArray rows; CHECK(f.readGroup(0, {}, &rows, &e) && rows.size() == 2800); int right = 0; for (int x = 0; x < rows.size(); ++x) { const QJsonObject o = rows[x].toObject(); const QJsonArray deep = o["deep"].toArray(); bool ok = o["n"].toInt() == x && std::abs(o["d"].toDouble() - x / 7.0) < 1e-12 && o["w"].toString() == QString("word%1").arg(x % 50) && (x % 4 == 1 ? !o.contains("flag") : o["flag"].toBool() == (x % 4 != 2)) && deep.size() == x % 3; for (const QJsonValue &one : deep) ok = ok && one["a"].toArray() == QJsonArray({x, x + 1}) && (x % 3 ? one["b"].isUndefined() : one["b"].toString() == "z"); right += ok; } CHECK(right == 2800); }
    // Damaged ones are refused, and nothing more happens.
    { QFile f(files + "hf.parquet"); CHECK(f.open(QIODevice::ReadOnly)); const QByteArray whole = f.readAll(); int ended = 0; for (int i = 0; i < 300; ++i) { QByteArray bad = whole; bad[(i * 7919) % (bad.size() - 8)] = char(i * 37); if (i % 10 == 0) bad.truncate(bad.size() * i / 300); put(r + "/bad.parquet", bad); ParquetFile p; QJsonArray rows; if (p.open(r + "/bad.parquet", &e)) for (int g = 0; g < std::min(3, p.groupCount()); ++g) p.readGroup(g, {}, &rows, &e); ++ended; } CHECK(ended == 300); }
    for (int i = 0; i < 6; ++i) img(r + "/x/" + nameOf(i) + ".jpg", 640, 480); QFile::copy(files + "boxes.xlsx", r + "/x/boxes.xlsx");
    auto l = load(r + "/x"); if (l->read.shapes != 6) { std::printf("   %s: %s\n", qPrintable(l->format), l->found.sources[0].custom ? QJsonDocument(l->found.sources[0].custom->toJson()).toJson(QJsonDocument::Compact).constData() : ""); } CHECK(l->format == "custom" && l->read.shapes == 6 && near(l->p.resolvedShapes(3).value(0).boundingRect(), QRectF(QPointF(13, 20), QPointF(66, 40.5))) && cls(l->p, l->p.resolvedShapes(3).value(0)) == "cat");
}
