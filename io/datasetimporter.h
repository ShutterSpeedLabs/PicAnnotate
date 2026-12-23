#ifndef DATASETIMPORTER_H
#define DATASETIMPORTER_H

#include "datasetformat.h"

class Project;

// Bridges a format-agnostic ImportedDataset onto a live Project: reconciles the
// imported label ids with the project's own schema, and matches the dataset's
// image names to frame indices.
namespace DatasetImporter {

// Attempts to match against the currently open source first; if nothing lines up
// (or nothing is open), opens the dataset's own image folder. Merges the imported
// classes into the project schema by name, remapping label ids as it goes.
//
// With groupTracks set, annotations sharing a track id are folded into one track
// per object instead of landing as unrelated per-frame shapes.
//
// With openOwnImages the dataset's own images are opened in any case, even if the
// open source happens to have files of the same names.
IoReport apply(Project &project, const ImportedDataset &dataset, bool replaceExisting,
               bool groupTracks = true, bool openOwnImages = false);

// True when apply() would open the dataset's own image folder rather than add to
// the source that is open now, discarding whatever that source holds.
bool opensNewSource(const Project &project, const ImportedDataset &dataset);

} // namespace DatasetImporter

#endif // DATASETIMPORTER_H
