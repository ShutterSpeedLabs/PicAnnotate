// The images of the project that is open: whatever is exported, and wherever to, they stay
// as they are.
#include "../turnedphoto.h"

#include <QProcess>

static QMap<QString, QByteArray> bytesIn(const QString &folder)
{
    QMap<QString, QByteArray> all;
    for (const QFileInfo &file : QDir(folder).entryInfoList({"*.png", "*.jpg"}, QDir::Files)) {
        QFile f(file.absoluteFilePath());
        all.insert(file.fileName(), f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray());
    }
    return all;
}

// Another way to a folder. False where this computer cannot make one.
static bool makeLink(const QString &link, const QString &folder)
{
#ifdef Q_OS_WIN
    QProcess::execute("cmd", {"/c", "mklink", "/J", QDir::toNativeSeparators(link), QDir::toNativeSeparators(folder)});
    return QFileInfo::exists(link);
#else
    return QFile::link(folder, link);
#endif
}

static void testOwnImages(const QString &r)
{
    std::printf("-- the images of the project are left alone\n");
    struct Kind { const char *format, *images; };
    for (const Kind &kind : {Kind{"yolo", "images/train"}, Kind{"coco", "images"}, Kind{"voc", "JPEGImages"}, Kind{"labelme", ""}, Kind{"paligemma", "images"}}) {
        const IDatasetFormat *format = FormatRegistry::formatById(kind.format);
        const QString base = r + "/" + kind.format, images = QDir::cleanPath(base + "/" + kind.images), link = base + "_link";
        for (int i = 0; i < 4; ++i)
            img(images + QString("/Im%1.png").arg(i));
        const QMap<QString, QByteArray> before = bytesIn(images);
        Project p; QString e;
        CHECK(format && p.openFolder(images, &e) && p.frameCount() == 4);
        if (!format)
            continue;
        const int car = p.labelSchema().addClass("car", Qt::red);
        for (int f = 0; f < 4; ++f) { FrameAnnotations a; a.addShape(AnnoShape::makeRect(QRectF(5 + f, 6, 20, 15), car)); a.setBoxesComplete(true); p.setAnnotations(f, a); }
        QStringList ways{base};
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
        ways << r + "/" + QString(kind.format).toUpper();
#endif
        const bool linked = makeLink(link, base);
        if (linked)
            ways << link;
        else
            std::printf("     no link could be made here\n");
        for (const QString &way : ways) {
            ExportOptions options;
            options.outputDir = way;
            options.replacePreviousExport = true;
            for (const QString &path : format->filesReplacedByExport(p, options))
                CHECK(!before.contains(QFileInfo(path).fileName()));

            // Another name for a class: every image would be written anew under its own name.
            DatasetRecipe rename;
            rename.rename = {{"car", "vehicle"}};
            IoReport out = DatasetTransform::exportWith(*format, p, options, rename);
            CHECK(!out.ok && out.error == FrameExporter::ownImagesText());
            CHECK(bytesIn(images) == before);

            // Mirrored copies have names of their own; at most they lie beside the images.
            DatasetRecipe mirror;
            mirror.copies = 2;
            out = DatasetTransform::exportWith(*format, p, options, mirror);
            CHECK(out.ok || out.error == FrameExporter::ownImagesText());
            QMap<QString, QByteArray> after = bytesIn(images);
            for (auto it = before.constBegin(); it != before.constEnd(); ++it)
                CHECK(after.value(it.key()) == it.value());
            for (const QString &name : after.keys()) {
                if (!before.contains(name))
                    QFile::remove(images + "/" + name);
            }

            // Without a change they serve as they are, and only the labels are new.
            CHECK(format->exportDataset(p, options).ok && bytesIn(images) == before);
        }
        // What an earlier export left still goes, except where that is not looked for.
        img(images + "/left over.png");
        ExportOptions options;
        options.outputDir = base;
        const QStringList old = format->filesReplacedByExport(p, options).filter("left over");
        CHECK(old.size() == (QString(kind.format) == "coco" ? 0 : 1));
        if (linked) {
#ifdef Q_OS_WIN
            QDir().rmdir(link);
#else
            QFile::remove(link);
#endif
        }
        CHECK(before.size() == 4 && QFile::exists(images + "/Im0.png"));
    }

    // One image under the name of another one: refused, for a second name of the folder too.
    const QString images = r + "/two";
    img(images + "/a.png"); img(images + "/b.png");
    const QMap<QString, QByteArray> before = bytesIn(images);
    Project p; QString e;
    CHECK(p.openFolder(images, &e));
    CHECK(!FrameExporter::writeFrameImage(p, 0, images + "/b.png", &e) && e == FrameExporter::ownImagesText() && bytesIn(images) == before);
    CHECK(!FrameExporter::writeFrameImage(p, 0, images + "/../two/b.png", &e) && FrameExporter::writeFrameImage(p, 0, images + "/a.png", &e) && bytesIn(images) == before);
    // An older file that is none of them makes room.
    img(r + "/out/a.png", 10, 10);
    CHECK(FrameExporter::writeFrameImage(p, 0, r + "/out/a.png", &e) && bytesIn(r + "/out").value("a.png") == before.value("a.png"));

    // One that cannot be reached is no success, whether its place is free or not.
    CHECK(QFile::remove(images + "/b.png"));
    e.clear();
    CHECK(!FrameExporter::writeFrameImage(p, 1, r + "/out/b.png", &e) && !e.isEmpty() && !QFile::exists(r + "/out/b.png"));
}

// Photos of a phone lie on their side and ask to be turned; not every program does it.
static void testTurnedPhotos(const QString &r)
{
    std::printf("-- photos that ask to be turned are written upright\n");
    const QString images = r + "/src";
    QDir().mkpath(images);
    CHECK(writeTurnedPhoto(images + "/phone.jpg") && !isUprightPhoto(images + "/phone.jpg"));
    img(images + "/plain.jpg");
    CHECK(FrameExporter::asksForTurn(images + "/phone.jpg") && !FrameExporter::asksForTurn(images + "/plain.jpg"));
    const QMap<QString, QByteArray> before = bytesIn(images);
    Project p; QString e;
    CHECK(p.openFolder(images, &e));
    const int car = p.labelSchema().addClass("car", Qt::red);
    for (int f = 0; f < p.frameCount(); ++f) { FrameAnnotations a; a.addShape(AnnoShape::makeRect(QRectF(5, 6, 20, 15), car)); p.setAnnotations(f, a); }
    for (const char *format : {"yolo", "coco"}) {
        ExportOptions options;
        options.outputDir = r + "/" + format;
        CHECK(FormatRegistry::formatById(format)->exportDataset(p, options).ok);
        const QString written = options.outputDir + (QString(format) == "yolo" ? "/images/train" : "/images");
        CHECK(isUprightPhoto(written + "/phone.jpg") && bytesIn(written).value("plain.jpg") == before.value("plain.jpg"));
    }
    // A merge with hard links, too: only the photo needs a file of its own.
    CHECK(p.save(r + "/p.json", &e));
    QVector<DatasetMerge::Source> sources(1);
    CHECK(DatasetMerge::look(r + "/p.json", &sources[0], &e));
    DatasetMerge::Options options;
    options.link = true;
    Project merged;
    CHECK(DatasetMerge::merge(sources, r + "/merged", options, &merged).ok && isUprightPhoto(r + "/merged/images/phone.jpg") && bytesIn(images) == before);
}
