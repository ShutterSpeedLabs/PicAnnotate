#include "datasetdetector.h"

#include "customformat.h"
#include "datasetlayout.h"
#include "formatregistry.h"
#include "nuimagesformat.h"

#include <QDir>

#include <algorithm>

namespace {

// Guesses below this are worth offering, not worth making.
constexpr int kLikely = 30;

QVector<DatasetSource> sourcesIn(const FolderScan &scan)
{
    QVector<DatasetSource> found;
    for (const IDatasetFormat *format : FormatRegistry::importFormats())
        found += format->detect(scan);
    // Formats that the user has set up, or that came with the dataset. They were made for files
    // that are read wrongly, or not at all, without them.
    QVector<DatasetLayout> own = DatasetLayouts::all();
    std::reverse(own.begin(), own.end());
    if (const std::optional<DatasetLayout> beside = DatasetLayouts::besideOf(scan.root()))
        own.prepend(*beside);
    QVector<CustomFormat> tried;
    for (const DatasetLayout &layout : std::as_const(own)) {
        if (!layout.custom || tried.contains(*layout.custom))
            continue;
        tried.append(*layout.custom);
        if (const std::optional<DatasetSource> source = CustomFormats::sourceFor(scan, *layout.custom, layout.name))
            found.append(*source);
    }
    std::stable_sort(found.begin(), found.end(), [](const DatasetSource &a, const DatasetSource &b) {
        return a.confidence > b.confidence;
    });
    return found;
}

bool anyLikely(const QVector<DatasetSource> &sources)
{
    return std::any_of(sources.begin(), sources.end(),
                       [](const DatasetSource &source) { return source.confidence >= kLikely; });
}

} // namespace

namespace DatasetDetector {

bool Result::hasLabels() const
{
    return anyLikely(sources);
}

Result detect(const QString &given, const FolderScan::Progress &progress, int levels)
{
    Result result;
    // One of the folders with the tables of nuImages: its images lie beside it.
    const QString whole = levels > 0 ? NuImages::datasetOf(given) : QString();
    const QString folder = whole.isEmpty() ? given : whole;
    const std::shared_ptr<FolderScan> inside = FolderScan::read(folder, progress);
    if (!inside)
        return result;
    result.scan = inside;
    result.sources = sourcesIn(*inside);
    if (!whole.isEmpty()) {
        const QString name = QDir(given).dirName();
        std::stable_partition(result.sources.begin(), result.sources.end(), [&](const DatasetSource &one) { return one.files == QStringList{name}; });
    }
    if (result.hasLabels())
        return result;
    if (inside->imageCount() == 0) {
        // Parquet has its images inside.
        if (!inside->files(QStringLiteral("parquet")).isEmpty()) {
            if (const std::optional<CustomFormats::Suggestion> own = CustomFormats::suggest(*inside, progress); own && own->isUsable())
                result.sources.append(own->source);
        }
        return result;
    }

    // Labels of a kind that nobody has told the program about yet. In the folder itself they come
    // before known ones beside it, which may belong to another export of the same images.
    const std::optional<CustomFormats::Suggestion> own = CustomFormats::suggest(*inside, progress);
    if (own && own->isUsable() && own->source.confidence >= kLikely) {
        result.sources.insert(0, own->source);
        return result;
    }

    const std::shared_ptr<FolderScan> around = FolderScan::readWithLabelsBeside(folder, levels, progress);
    const QVector<DatasetSource> sources = around ? sourcesIn(*around) : QVector<DatasetSource>();
    if (anyLikely(sources)) {
        result.scan = around;
        result.sources = sources;
        return result;
    }
    if (own && own->isUsable())
        result.sources.append(own->source);
    return result;
}

ImportOptions optionsFor(const Result &result, const DatasetSource &source, const QString &imageVersion)
{
    ImportOptions options;
    options.path = result.scan->root();
    options.scan = result.scan;
    options.source = source;
    options.imageVersion = imageVersion;
    return options;
}

} // namespace DatasetDetector
