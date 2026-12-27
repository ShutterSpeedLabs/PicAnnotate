#ifndef TRAININGFORMATS_H
#define TRAININGFORMATS_H

#include "datasetformat.h"

#include <QVector>

#include <memory>

// Formats that training programs read directly: Hugging Face's picture folder and Parquet, chats
// as LLaVA has them, boxes with free words for grounding models, and videos of masks as DAVIS
// has them.
namespace TrainingFormats {

QVector<std::shared_ptr<IDatasetFormat>> all();

} // namespace TrainingFormats

#endif // TRAININGFORMATS_H
