#ifndef VLMSYNTAX_H
#define VLMSYNTAX_H

#include "vlmrecords.h"

#include <QString>

// How each model wants a record written. Kept apart from the file handling so
// the exact strings can be checked on their own.

namespace PaliGemmaSyntax {

// "<loc0123>": a normalised coordinate on PaliGemma's 1024-step grid,
// round(v * 1023) as in PaliGemma's own training data.
QString loc(double normalised);

// The four tokens of a box, y before x: ymin, xmin, ymax, xmax.
QString boxTokens(const Vlm::Box &box);

// A class name or phrase as it can appear in a prompt or an answer: PaliGemma
// separates objects with ";" and writes tokens in "<...>", so a name holding
// any of those would be read as something else.
QString cleanName(const QString &name);

// The prompt ("detect car ; bus", "caption hi", "answer en how many?").
QString prefix(const Vlm::Record &record);

// The expected output. For a segmentation record, `segTokens` holds the 16
// codes of each object, in object order; the record cannot be written without
// them. Returns nullopt when the record cannot be expressed, which includes
// words read in the image that hold one of the characters above: changing them
// would teach the model to misread.
std::optional<QString> suffix(const Vlm::Record &record,
                              const QVector<QVector<int>> &segTokens = {});

} // namespace PaliGemmaSyntax

namespace Gemma4Syntax {

// A coordinate on Gemma's 0-1000 grid.
int grid(double normalised);

// The instruction that goes before the prompt in a system message, for the
// tasks Google documents with one; empty for the rest.
QString systemPrompt(const Vlm::Record &record);

// The user's prompt for the record.
QString prompt(const Vlm::Record &record);

// The model's expected answer: plain text, or JSON in a ```json fence for
// answers made of objects.
QString answer(const Vlm::Record &record);

} // namespace Gemma4Syntax

#endif // VLMSYNTAX_H
