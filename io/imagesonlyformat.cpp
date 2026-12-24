#include "imagesonlyformat.h"

#include "datasetassembler.h"

#include <QDir>

static const QString kAll = QStringLiteral("*");

QVector<DatasetSource> ImagesOnlyFormat::detect(const FolderScan &scan) const
{
    if (scan.imageCount() == 0)
        return {};
    DatasetSource all;
    all.formatId = id();
    all.confidence = 10;
    const int here = int(scan.images().value(QString()).size());
    if (here == 0 || here == scan.imageCount())
        return {all};
    DatasetSource top = all;
    top.name = QStringLiteral("without subfolders");
    top.files = {QString()};
    top.confidence = 11;
    return {top, all};
}

IoReport ImagesOnlyFormat::importDataset(const ImportOptions &given, ImportedDataset *out) const
{
    IoReport report;
    const std::optional<ImportOptions> options = DatasetReading::withDetectedSource(given, *this, &report);
    if (!options)
        return report;
    const FolderScan &scan = *options->scan;

    // Folders with the same file names are versions of the same scenes, such as
    // infrared/ and visible/. Folders with names of their own are simply more
    // images.
    QMap<QString, QStringList> images = scan.images();
    if (options->source.files == QStringList{QString()})
        images = {{QString(), scan.images().value(QString())}};
    QMap<QString, QSet<QString>> stems;
    for (auto it = images.constBegin(); it != images.constEnd(); ++it) {
        QSet<QString> &names = stems[DatasetPath::withoutPart(it.key())];
        for (const QString &name : it.value())
            names.insert(DatasetPath::stemOf(name).toLower());
    }
    QStringList versions;
    if (stems.size() >= 2 && stems.size() <= 12) {
        for (auto a = stems.constBegin(); a != stems.constEnd(); ++a) {
            for (auto b = stems.constBegin(); b != stems.constEnd(); ++b) {
                if (a == b || versions.contains(a.key()))
                    continue;
                const QSet<QString> shared = QSet<QString>(a.value()).intersect(b.value());
                if (shared.size() * 2 >= std::min(a->size(), b->size()))
                    versions.append(a.key());
            }
        }
        QStringList folderNames;
        for (const QString &version : std::as_const(versions))
            folderNames.append(version.section(QLatin1Char('/'), -1));
        // Every video has a frame 1.
        if (DatasetPath::looksLikeSequences(folderNames))
            versions.clear();
        // Which of the two it is cannot always be told: all of them can be had.
        if (!versions.isEmpty())
            versions.append(kAll);
    }
    QString chosen;
    if (!versions.isEmpty()) {
        chosen = versions.first();
        for (const QString &version : std::as_const(versions)) {
            if (version == kAll)
                continue;
            const bool better = DatasetPath::looksLikeMasks(chosen) != DatasetPath::looksLikeMasks(version)
                                    ? DatasetPath::looksLikeMasks(chosen)
                                    : stems.value(version).size() > stems.value(chosen).size();
            if (better)
                chosen = version;
        }
        if (versions.contains(options->imageVersion))
            chosen = options->imageVersion;
        out->versions = versions;
        out->version = chosen;
    }

    out->imageDirectory = scan.root();
    QSet<int> partsSeen;
    for (auto it = images.constBegin(); it != images.constEnd(); ++it) {
        const QString version = DatasetPath::withoutPart(it.key());
        if (chosen != kAll && versions.contains(version) && version != chosen)
            continue;
        const std::optional<DatasetPart> part = DatasetPath::partOf(it.key());
        for (const QString &name : it.value()) {
            const QString path = DatasetPath::join(it.key(), name);
            out->imageFileNames.append(path);
            if (part) {
                out->parts.insert(path, *part);
                partsSeen.insert(int(*part));
            }
        }
    }
    if (partsSeen.size() < 2)
        out->parts.clear();
    const QString common = DatasetPath::commonFolder(out->imageFileNames);
    if (!common.isEmpty()) {
        const int prefix = int(common.size()) + 1;
        out->imageDirectory = scan.absolute(common);
        for (QString &name : out->imageFileNames)
            name = name.mid(prefix);
        QHash<QString, DatasetPart> parts;
        for (auto it = out->parts.constBegin(); it != out->parts.constEnd(); ++it)
            parts.insert(it.key().mid(prefix), it.value());
        out->parts = parts;
    }
    report.frames = 0;
    report.ok = !out->imageFileNames.isEmpty();
    if (!report.ok)
        report.fail(QStringLiteral("There are no images in %1.").arg(QDir::toNativeSeparators(scan.root())));
    return report;
}
