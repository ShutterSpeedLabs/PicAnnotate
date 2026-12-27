#ifndef FORMATREGISTRY_H
#define FORMATREGISTRY_H

#include "datasetformat.h"

#include <QVector>

// The single place new dataset formats get registered. Everything else — the
// import and export dialogs included — discovers formats through here, so adding
// Pascal VOC or Label Studio JSON later means one new entry and no UI changes.
namespace FormatRegistry {

QVector<const IDatasetFormat *> allFormats();
QVector<const IDatasetFormat *> exportFormats();
QVector<const IDatasetFormat *> importFormats();

const IDatasetFormat *formatById(const QString &id);

// Says in the report of an export how many images had classes that the format has no place for.
void sayWhatIsNotHeld(const IDatasetFormat &format, const Project &project, const ExportOptions &options, IoReport *report);

} // namespace FormatRegistry

#endif // FORMATREGISTRY_H
