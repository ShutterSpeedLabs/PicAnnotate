#ifndef REMOTEWORK_H
#define REMOTEWORK_H

#include "../io/datasetrecipe.h"
#include "../io/qualitycheck.h"

#include <QJsonObject>
#include <QString>

#include <optional>

struct ExportOptions;

// Large work on images of another computer, done there: the images stay where they are.
namespace RemoteWork {

// As QualityCheck::measureFile() and ImageLikeness::ofFile() do it here, for a path of
// another computer.
QualityCheck::Measures measure(const QString &path);
ImageLikeness likeness(const QString &path);
// How long both wait for a connection that has broken, in milliseconds.
extern int s_patienceMs;

// DatasetTransform::prepare() on the computer that the images are on. `folder` is then one
// there, and has to be deleted when the export is done.
DatasetTransform::Result prepareExport(const Project &project, const ExportOptions &options, const DatasetRecipe &recipe, QString *folder, Project *out);

// What of the options says which images there are and into which part each goes.
QJsonObject fromOptions(const ExportOptions &options);
ExportOptions optionsFrom(const QJsonObject &json);
QJsonObject fromResult(const DatasetTransform::Result &result);
DatasetTransform::Result resultFrom(const QJsonObject &json);

} // namespace RemoteWork

#endif // REMOTEWORK_H
