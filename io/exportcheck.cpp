#include "exportcheck.h"

#include "datasetdetector.h"
#include "frameexporter.h"
#include "imageobjects.h"

#include "../core/project.h"

#include <QCoreApplication>
#include <QHash>

#include <algorithm>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("ExportCheck", text);
}

struct Counts
{
    QStringList order;                 // as the classes come
    QHash<QString, QString> names;     // by what they are compared with
    QHash<QString, int> number;

    void add(const QString &name, int many)
    {
        const QString key = name.simplified().toCaseFolded();
        if (!names.contains(key)) {
            names.insert(key, name);
            order.append(key);
        }
        number[key] += many;
    }
};

void count(const FrameAnnotations &frame, const QVector<AnnoShape> &shapes, const LabelSchema &schema, const LabelSchema &imageClasses, Counts *objects, Counts *images)
{
    for (const ImageObject &one : ImageObject::of(shapes)) {
        const LabelClass *label = schema.findClass(one.first().labelId());
        objects->add(label ? label->name : QString(), 1);
    }
    for (const int id : frame.imageClasses()) {
        if (const LabelClass *label = imageClasses.findClass(id))
            images->add(label->name, 1);
    }
}

} // namespace

bool ExportCheck::Result::isSame() const
{
    return ok && std::all_of(lines.cbegin(), lines.cend(), [](const Line &one) { return one.project == one.written; });
}

QString ExportCheck::Result::text() const
{
    if (!ok)
        return error;
    int project = 0, written = 0, less = 0, more = 0;
    for (const Line &one : lines) {
        project += one.project;
        written += one.written;
        less += one.written < one.project ? 1 : 0;
        more += one.written > one.project ? 1 : 0;
    }
    if (less == 0 && more == 0)
        return tr("Read back: all %1 labels are there, in %2 classes.").arg(project).arg(lines.size());
    return tr("Read back: %1 labels, and the project has %2. Of %3 classes %4 have fewer than the project, and %5 have more.").arg(written).arg(project).arg(lines.size()).arg(less).arg(more);
}

ExportCheck::Result ExportCheck::look(const Project &project, const IDatasetFormat &format, const ExportOptions &options, bool changed,
                                      const std::function<bool(int, int)> &progress)
{
    Result result;
    if (!format.supportsImport()) {
        result.error = tr("PicAnnotate writes this format but does not read it, so it cannot look at what was written.");
        return result;
    }
    Counts mine, mineWhole, theirs, theirsWhole;
    for (const LabelClass &label : project.labelSchema().classes())
        mine.add(label.name, 0);
    const QList<int> frames = framesToExportAnd(project, options, hasImageClasses);
    for (int frame : frames)
        count(project.annotationsAt(frame), project.resolvedShapes(frame), project.labelSchema(), project.imageClasses().schema, &mine, &mineWhole);
    result.images = int(frames.size());

    // As if it were somebody else's: found by its form, and read with the usual reader.
    const DatasetDetector::Result found = DatasetDetector::detect(options.outputDir, progress);
    if (!found.scan) {
        result.error = tr("Stopped.");
        return result;
    }
    const auto source = std::find_if(found.sources.cbegin(), found.sources.cend(), [&format](const DatasetSource &one) { return one.formatId == format.id(); });
    if (source == found.sources.cend()) {
        result.error = tr("The folder does not look like %1 any more. Look at what else lies in it.").arg(format.displayName());
        return result;
    }
    ImportOptions reading;
    reading.path = options.outputDir;
    reading.scan = found.scan;
    reading.source = *source;
    ImportedDataset dataset;
    const IoReport report = format.importDataset(reading, &dataset);
    if (!report.ok) {
        result.error = tr("It could not be read back: %1").arg(report.error);
        return result;
    }
    for (auto it = dataset.byFileName.cbegin(); it != dataset.byFileName.cend(); ++it)
        count(it.value(), it.value().shapes(), dataset.schema, dataset.imageClasses.schema, &theirs, &theirsWhole);
    result.imagesWritten = int(std::max<qsizetype>(dataset.imageFileNames.size(), dataset.byFileName.size()));

    const auto compare = [&result, changed](const Counts &project, const Counts &files, bool whole) {
        // Classes of whole images are only spoken of where the format has a place for them.
        if (whole && files.order.isEmpty())
            return;
        QStringList keys = project.order;
        for (const QString &key : files.order) {
            if (!keys.contains(key))
                keys.append(key);
        }
        for (const QString &key : std::as_const(keys)) {
            Line line;
            line.name = project.names.value(key, files.names.value(key));
            line.project = project.number.value(key);
            line.written = files.number.value(key);
            line.isWhole = whole;
            if (line.project > 0 || line.written > 0 || (!changed && !whole))
                result.lines.append(line);
        }
    };
    compare(mine, theirs, false);
    compare(mineWhole, theirsWhole, true);
    result.ok = true;
    return result;
}
