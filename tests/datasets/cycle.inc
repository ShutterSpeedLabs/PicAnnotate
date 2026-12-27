// "cycle OUT FOLDER...": opens each folder, exports it to every format, opens each export again and
// says what did not come back. For real datasets, by hand.
static double overlap(const QRectF &a, const QRectF &b)
{
    if (near(a, b, 1.5)) return 1.0;
    const QRectF both = a.intersected(b); const double i = std::max(0.0, both.width()) * std::max(0.0, both.height()), all = a.width() * a.height() + b.width() * b.height() - i;
    return all > 0 ? i / all : 0.0;
}

static QRectF wholeBox(const Project &p, int f, const AnnoShape &s) { return s.type() == ShapeType::Skeleton ? SkeletonBox::of(s, p.frameSize(f)) : s.boundingRect(); }

static void cycle(const QString &out, const QString &folder)
{
    const auto l = load(folder); std::printf("### %s: %s, %d frames %s\n", qPrintable(folder), qPrintable(l->format), l->p.frameCount(), qPrintable(l->opened.error)); if (!l->opened.ok) return;
    Project &p = l->p; QStringList whole;
    const int frames = p.frameCount(), step = std::max(1, frames / 300);
    const auto kind = [](const AnnoShape &s) { return s.type() == ShapeType::Rect && std::abs(s.rotation()) > 0.01 ? 9 : int(s.type()); };
    const QVector<std::pair<DatasetTask, const char *>> tasks{{DatasetTask::Detection, "detection"}, {DatasetTask::Segmentation, "segmentation"}, {DatasetTask::Keypoints, "keypoints"}, {DatasetTask::OrientedDetection, "oriented"}, {DatasetTask::Classification, "classes"}};
    for (const auto &format : FormatRegistry::allFormats()) {
        if (!format->supportsExport()) continue;
        QSet<DatasetTask> can = format->supportedTasks(); if (can.isEmpty() || (format->id() != "coco" && format->id() != "yolo" && can.size() > 1)) can = {can.contains(DatasetTask::Detection) || can.isEmpty() ? DatasetTask::Detection : *can.begin()};
        for (const auto &[task, name] : tasks) {
            if (!can.contains(task)) continue;
            const QString what = format->id() + (can.size() > 1 ? QString("-") + name : QString()), to = out + "/" + QFileInfo(folder).fileName() + "/" + what + "/1/2/3/x"; QDir(to).removeRecursively();
            ExportOptions o; o.outputDir = to; o.task = task; o.valSplit = 0.2; o.emptyFrames = ExportOptions::EmptyFrames::All; QElapsedTimer clock; clock.start();
            const IoReport report = format->exportDataset(p, o); const qint64 took = clock.elapsed();
            if (!report.ok) { std::printf("   %s NO: %s\n", qPrintable(what), qPrintable(report.error.left(150))); continue; }
            if (took > 200 + frames * 60) std::printf("   %s took %.1f s\n", qPrintable(what), took / 1000.0);
            if (!format->supportsImport() && !what.startsWith("hf_") && what != "odvg") continue;
            const auto again = load(to); if (!again->opened.ok) { std::printf("   %s does not open again (%s): %s %s\n", qPrintable(what), qPrintable(again->format), qPrintable(again->read.error), qPrintable(again->opened.error)); QDir(to).removeRecursively(); continue; }
            QHash<QString, QVector<int>> byStem; for (int f = 0; f < again->p.frameCount(); ++f) byStem[QFileInfo(again->p.frameLabel(f)).completeBaseName().toLower()].append(f);
            QHash<QString, int> names; for (int f = 0; f < frames; ++f) ++names[QFileInfo(p.frameLabel(f)).completeBaseName().toLower()];
            QMap<QString, int> n; for (int f = 0; f < frames; f += step) {
                const QString stem = QFileInfo(p.frameLabel(f)).completeBaseName().toLower(); if (names.value(stem) > 1) { ++n["same name"]; continue; }
                const auto shapes = p.resolvedShapes(f); if (!byStem.contains(stem)) { ++n[shapes.isEmpty() ? "empty images gone" : "images gone"]; n["shapes gone"] += int(shapes.size()); continue; }
                auto left = again->p.resolvedShapes(byStem.value(stem).first()); const auto &before = std::as_const(p).annotationsAt(f), &after = std::as_const(again->p).annotationsAt(byStem.value(stem).first());
                n["classes of images"] += int(before.imageClasses().size()); n["classes of images back"] += int(after.imageClasses().size()); n["texts"] += int(before.texts().size()); n["texts back"] += int(after.texts().size());
                for (const AnnoShape &s : shapes) { double best = 0; int at = -1; for (int k = 0; k < left.size(); ++k) { const double o = overlap(wholeBox(p, f, s), wholeBox(again->p, byStem.value(stem).first(), left.at(k))) + (cls(p, s) == cls(again->p, left.at(k)) ? 0.01 : 0.0) + (kind(s) == kind(left.at(k)) ? 0.005 : 0.0); if (o > best) { best = o; at = k; } }
                    if (best < 0.5) { ++n["lost"]; continue; } const AnnoShape t = left.takeAt(at); ++n["found"]; n["place"] += best >= 0.95; n["class"] += cls(p, s) == cls(again->p, t); n["kind"] += kind(s) == kind(t); n["points"] += s.points().size() == t.points().size(); }
                n["extra"] += int(left.size()); }
            QStringList say; for (const char *k : {"same name", "images gone", "empty images gone", "shapes gone", "lost", "extra"}) if (n.value(k)) say << QString("%1 %2").arg(k).arg(n.value(k));
            for (const char *k : {"place", "class", "kind", "points"}) if (n.value(k) != n.value("found")) say << QString("%1 %2/%3").arg(k).arg(n.value(k)).arg(n.value("found"));
            for (const char *k : {"classes of images", "texts"}) if (n.value(k)) say << QString("%1 %2, back %3").arg(k).arg(n.value(k)).arg(n.value(QString(k) + " back"));
            if (format->id() != again->format && format->supportsImport()) say << "opened as " + again->format; if (again->p.frameCount() != frames) say << QString("%1 of %2 frames").arg(again->p.frameCount()).arg(frames);
            QDir(to).removeRecursively();
            if (say.isEmpty()) whole << what; else std::printf("   %s: %s\n", qPrintable(what), qPrintable(say.join(", ")));
        }
    }
    std::printf("   whole: %s\n", qPrintable(whole.join(", ")));
}
