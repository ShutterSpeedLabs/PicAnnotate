// The formats that training programs read: written, and looked at again.
static QByteArray contentOf(const QString &path) { QFile f(path); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); }

// An object behind a pole is in two pieces there, and still the same one.
static void testTracksInPieces(const QString &r)
{
    std::printf("-- tracks of objects in pieces\n");
    const QString masks = r + "/pieces/Annotations/480p/walk/";
    QDir().mkpath(masks);
    const auto paint = [](QImage *mask, const QRect &at, int number) {
        for (int y = at.top(); y <= at.bottom(); ++y)
            for (int x = at.left(); x <= at.right(); ++x)
                mask->setPixel(x, y, uint(number));
    };
    for (int i = 0; i < 5; ++i) {
        img(r + QString("/pieces/JPEGImages/480p/walk/%1.jpg").arg(i, 5, 10, QChar('0')), 160, 120);
        QImage mask(160, 120, QImage::Format_Indexed8);
        mask.setColorTable({qRgb(0, 0, 0), qRgb(128, 0, 0), qRgb(0, 128, 0)});
        mask.fill(0);
        if (i == 2) {        // the first one, once in two pieces
            paint(&mask, QRect(20, 10, 12, 30), 1);
            paint(&mask, QRect(44, 10, 12, 30), 1);
        } else {
            paint(&mask, QRect(20, 10, 36, 30), 1);
        }
        paint(&mask, QRect(90, 60, 14, 20), 2);      // the other one always
        paint(&mask, QRect(116, 60, 14, 20), 2);
        CHECK(mask.save(masks + QString("%1.png").arg(i, 5, 10, QChar('0'))));
    }
    // Every object of every frame, by the number of its track.
    const auto objects = [](const Project &p) {
        QMap<int, QVector<QRectF>> found;
        for (int f = 0; f < p.frameCount(); ++f) {
            const QVector<AnnoShape> shapes = p.resolvedShapes(f);
            for (const ImageObject &one : ImageObject::of(shapes))
                found[one.track()].append(one.box(QSize(160, 120)));
        }
        return found;
    };
    const auto right = [](const QMap<int, QVector<QRectF>> &found) {
        if (found.size() != 2 || found.contains(-1))
            return false;
        const auto near = [](const QRectF &a, const QRectF &b) { return std::abs(a.left() - b.left()) < 2.5 && std::abs(a.right() - b.right()) < 2.5 && std::abs(a.top() - b.top()) < 2.5 && std::abs(a.bottom() - b.bottom()) < 2.5; };
        int one = 0, other = 0;
        for (const QVector<QRectF> &boxes : found) {
            one += int(std::count_if(boxes.cbegin(), boxes.cend(), [&](const QRectF &b) { return near(b, QRectF(20, 10, 36, 30)); }));
            other += int(std::count_if(boxes.cbegin(), boxes.cend(), [&](const QRectF &b) { return near(b, QRectF(90, 60, 40, 20)); }));
            if (boxes.size() != 5)
                return false;
        }
        return one == 5 && other == 5;
    };
    auto d = load(r + "/pieces");
    CHECK(d->format == "davis" && d->opened.ok && d->p.frameCount() == 5 && right(objects(d->p)));
    // The one that is whole now and then has a track, which pauses where it is in pieces.
    CHECK(d->p.tracks().trackCount() == 1 && d->p.resolvedShapes(2).size() == 4 && d->p.resolvedShapes(1).size() == 3);
    int most = -1;
    for (int id : objects(d->p).keys())
        most = std::max(most, id);
    CHECK(d->p.nextTrackId() > most);
    // The formats with tracks give each object one number on all frames.
    for (const char *format : {"mot", "mots", "davis", "coco", "bdd100k"}) {
        ExportOptions o;
        o.outputDir = r + "/pieces_" + format;
        o.emptyFrames = ExportOptions::EmptyFrames::All;
        o.task = QLatin1String(format) == QLatin1String("coco") || QLatin1String(format) == QLatin1String("bdd100k") ? DatasetTask::Segmentation : o.task;
        const IoReport report = FormatRegistry::formatById(format)->exportDataset(d->p, o);
        CHECK(report.ok);
        auto again = load(o.outputDir);
        const bool good = right(objects(again->p));
        CHECK(good);
        if (!good) {
            const auto found = objects(again->p);
            std::printf("   %s as %s:", format, qPrintable(again->format));
            for (auto it = found.cbegin(); it != found.cend(); ++it)
                std::printf(" %d x%d", it.key(), int(it->size()));
            std::printf("  %s\n", qPrintable(report.warnings.join(' ')));
        }
    }
    CHECK(contentOf(r + "/pieces_mot/walk/gt/gt.txt").count('\n') == 10);
    // Kept in a project file, and a new track gets another number.
    QString error;
    CHECK(d->p.save(r + "/pieces.json", &error));
    Project kept;
    CHECK(kept.load(r + "/pieces.json", &error) && right(objects(kept)) && kept.tracks().nextTrackId() > most);
}

static void testTrainingFormats(const QString &r)
{
    std::printf("-- Hugging Face, LLaVA, grounding and DAVIS\n");
    const auto t = things(24, 640, 480);
    for (int i = 0; i < 24; ++i) img(r + "/src/" + nameOf(i) + (i % 4 ? ".jpg" : ".png"), 640, 480);
    Project p; QString e; CHECK(p.openFolder(r + "/src", &e));
    for (int i = 0; i < 24; ++i) {
        FrameAnnotations f; f.setImageSize(QSize(640, 480)); f.setBoxesComplete(i % 5 != 0);
        for (int k = 0; k < t[i].size(); ++k) {
            AnnoShape s = k == 1 ? AnnoShape::makePolygon({t[i][k].box.topLeft(), t[i][k].box.topRight(), t[i][k].box.center() + QPointF(0, t[i][k].box.height() / 2)}, -1) : AnnoShape::makeRect(t[i][k].box, -1);
            s.setLabelId(p.labelSchema().ensureClass(t[i][k].name));
            if (k == 0) s.setText({ShapeText::Kind::Description, QString("the %1 number %2").arg(t[i][k].name).arg(i), "en", {}});
            f.addShape(s);
        }
        ImageText caption; caption.text = QString("Street scene %1.").arg(i); ImageText asked; asked.kind = ImageText::Kind::Question; asked.text = "How many things?"; asked.answer = QString::number(t[i].size()); ImageText draft; draft.text = "Nobody has read this."; draft.origin = TextOrigin::fromModel("m");
        f.setTexts({caption, asked, draft}); p.setAnnotations(i, f);
    }
    const auto write = [&](const char *id, const QString &to, double val = 0.25) { const IDatasetFormat *f = FormatRegistry::formatById(id); CHECK(f && f->supportsExport()); ExportOptions o; o.outputDir = r + "/" + to; o.valSplit = val; o.emptyFrames = ExportOptions::EmptyFrames::All; const IoReport report = f->exportDataset(p, o); if (!report.ok) std::printf("   %s: %s\n", id, qPrintable(report.error)); CHECK(report.ok && !report.outputs.isEmpty()); return report; };
    const auto boxOf = [&](int i, int k) { return k == 1 ? QRectF(t[i][k].box) : t[i][k].box; };
    const auto compare = [&](const Project &q, const char *what, bool byName = true) {
        int right = 0; for (int i = 0; i < 24; ++i) { int f = -1; for (int n = 0; n < q.frameCount(); ++n) if (byName ? q.frameLabel(n).contains(nameOf(i)) : true) { f = n; if (byName) break; const auto s = q.resolvedShapes(n); if (s.size() == t[i].size() && near(s[0].boundingRect(), boxOf(i, 0), 0.7)) break; f = -1; }
            if (f < 0) continue; const auto s = q.resolvedShapes(f); bool ok = s.size() == t[i].size(); for (int k = 0; k < t[i].size() && ok; ++k) ok = std::any_of(s.begin(), s.end(), [&](const AnnoShape &one) { return near(one.boundingRect(), boxOf(i, k), 0.7) && cls(q, one) == t[i][k].name; }); right += ok; }
        if (right != 24) std::printf("   %s: %d of 24 images right\n", what, right); return right == 24; };

    // ---- a folder of pictures: our own reader finds out how it is written
    IoReport w = write("hf_folder", "folder"); CHECK(w.warnings.join(' ').contains("24 text(s)"));
    { const QByteArray lines = contentOf(r + "/folder/train/metadata.jsonl"); const QJsonObject one = QJsonDocument::fromJson(lines.split('\n').value(0)).object(); CHECK(lines.count('\n') == 18 && one["file_name"].isString() && one["objects"]["bbox"].toArray().size() == one["objects"]["category"].toArray().size() && one["text"].toString().startsWith("Street") && one["captions"].toArray().size() == 1 && !lines.contains("Nobody")); }
    CHECK(QFileInfo::exists(r + "/folder/validation/metadata.jsonl") && contentOf(r + "/folder/README.md").startsWith("---\n"));
    auto l = load(r + "/folder"); CHECK(l->format == "custom" && l->opened.ok && compare(l->p, "picture folder"));

    // ---- Parquet
    write("hf_parquet", "parquet"); CHECK(!QDir(r + "/parquet/.passing-through").exists());
    { ParquetFile f; QJsonArray rows; CHECK(f.open(r + "/parquet/data/train-00000-of-00001.parquet", &e) && f.rowCount() == 18 && f.readGroup(0, [](const QByteArray &b, qint64, const QString &, const QString &) { return QString::number(b.size()); }, &rows, &e)); const QJsonValue one = rows.at(0); CHECK(one["image"]["bytes"].toString().toInt() > 100 && one["objects"]["category"].toArray().at(0).isString() && one["qa"]["question"].toArray().at(0).toString() == "How many things?" && one["complete"].isBool()); }
    l = load(r + "/parquet"); CHECK(l->format == "custom" && l->opened.ok && l->p.frameCount() == 24 && compare(l->p, "Parquet") && frame(l->p, "005.jpg") >= 0);

    // ---- chats
    w = write("llava", "llava"); { const QJsonArray list = QJsonDocument::fromJson(contentOf(r + "/llava/train.json")).array(); CHECK(list.size() == 18); const QJsonArray talk = list.at(0)["conversations"].toArray(); QByteArray all = contentOf(r + "/llava/train.json"); CHECK(talk.size() >= 4 && talk.size() % 2 == 0 && talk[0]["from"].toString() == "human" && talk[0]["value"].toString().startsWith("<image>\n") && !talk[2]["value"].toString().contains("<image>") && all.contains("bounding box coordinate") && !all.contains("Nobody") && QFileInfo::exists(r + "/llava/" + list.at(0)["image"].toString()) && QFileInfo::exists(r + "/llava/dataset_info.json")); }

    // ---- grounding
    write("odvg", "odvg"); { const QByteArray lines = contentOf(r + "/odvg/train.jsonl"); CHECK(lines.count('\n') == 36); const QJsonObject one = QJsonDocument::fromJson(lines.split('\n').value(1)).object(); const QString said = one["grounding"]["caption"].toString(); CHECK(!said.isEmpty() && said.contains(one["grounding"]["regions"].toArray().at(0)["phrase"].toString())); CHECK(QJsonDocument::fromJson(contentOf(r + "/odvg/label_map.json")).object().size() == 3); }

    // ---- videos of masks: two recordings, an object that leaves and comes back
    for (const char *clip : {"park", "road"}) for (int i = 0; i < 6; ++i) img(r + QString("/clips/%1/%1_%2.jpg").arg(clip).arg(i, 4, 10, QChar('0')), 160, 120);
    Project v; { QStringList names; for (const char *clip : {"park", "road"}) for (int i = 0; i < 6; ++i) names << QString("%1/%1_%2.jpg").arg(clip).arg(i, 4, 10, QChar('0')); CHECK(v.openImageList(r + "/clips", names, &e)); }
    const int dog = v.labelSchema().ensureClass("dog"); for (int clip = 0; clip < 2; ++clip) { AnnoTrack track(clip + 1, dog, ShapeType::Polygon); for (int i = 0; i < 6; ++i) { AnnoShape s = AnnoShape::makePolygon({QPointF(10 + 10 * i, 20), QPointF(40 + 10 * i, 20), QPointF(40 + 10 * i, 60), QPointF(12 + 10 * i, 58)}, dog); s.setTrackId(clip + 1); track.setKeyframe(clip * 6 + i, s, i == 3); } if (clip == 0) track.setKeyframe(6, AnnoShape::makePolygon({QPointF(1, 1), QPointF(9, 1), QPointF(5, 9)}, dog), true); v.tracks().insertTrack(track); }
    { const IDatasetFormat *f = FormatRegistry::formatById("davis"); ExportOptions o; o.outputDir = r + "/davis"; o.emptyFrames = ExportOptions::EmptyFrames::All; const IoReport report = f->exportDataset(v, o); if (!report.ok) std::printf("   %s\n", qPrintable(report.error)); CHECK(report.ok);
      const QImage mask(r + "/davis/Annotations/480p/park/00002.png"); CHECK(mask.format() == QImage::Format_Indexed8 && mask.pixelIndex(45, 40) == 1 && mask.pixelIndex(5, 5) == 0); CHECK(QFileInfo::exists(r + "/davis/JPEGImages/480p/road/00005.jpg")); const QImage gone(r + "/davis/Annotations/480p/park/00003.png"); CHECK(!gone.isNull() && gone.pixelIndex(55, 40) == 0);
      CHECK(contentOf(r + "/davis/ImageSets/2017/train.txt") == "park\nroad\n"); const QJsonObject meta = QJsonDocument::fromJson(contentOf(r + "/davis/meta.json")).object(); CHECK(meta["videos"]["road"]["objects"]["1"]["category"].toString() == "dog" && meta["videos"]["road"]["objects"]["1"]["frames"].toArray().size() == 5); }
    // And back: the same videos, the same objects, by their names.
    { auto d = load(r + "/davis"); CHECK(d->format == "davis" && d->opened.ok && d->p.frameCount() == 12 && d->read.shapes == 10 && d->set.versions.isEmpty()); QSet<int> tracks; int dogs = 0; for (int f = 0; f < d->p.frameCount(); ++f) for (const AnnoShape &s : d->p.resolvedShapes(f)) { tracks.insert(s.trackId()); dogs += cls(d->p, s) == "dog"; } CHECK(tracks.size() == 2 && !tracks.contains(-1) && dogs == 10);
      ExportOptions o; o.outputDir = r + "/davis2"; o.emptyFrames = ExportOptions::EmptyFrames::All; CHECK(FormatRegistry::formatById("davis")->exportDataset(d->p, o).ok); const QImage a(r + "/davis/Annotations/480p/road/00004.png"), b(r + "/davis2/Annotations/480p/road/00004.png"); int other = 0; for (int y = 0; y < a.height(); ++y) for (int x = 0; x < a.width(); ++x) other += b.isNull() || a.pixelIndex(x, y) != b.pixelIndex(x, y); CHECK(other < 40); if (other) std::printf("   %d points of the mask differ of %d, %s\n", other, int(a.width() * a.height()), qPrintable(QString::fromUtf8(contentOf(r + "/davis2/ImageSets/2017/train.txt")).simplified())); }
    { const IoReport none = FormatRegistry::formatById("davis")->exportDataset(l->p, [&] { ExportOptions o; o.outputDir = r + "/none"; return o; }()); CHECK(none.ok || none.error.contains("no outlines")); }
}
