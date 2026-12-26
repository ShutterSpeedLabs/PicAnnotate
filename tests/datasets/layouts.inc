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
