#ifndef VLMMODELS_H
#define VLMMODELS_H

#include "vlmrecords.h"

#include <QList>
#include <QSizeF>
#include <QString>

#include <optional>

// The vision-language models a dataset can be written for.
enum class VlmModel { PaliGemma, Gemma4, Qwen, InternVl, Florence2 };

// What the export, the dataset check and the windows need to know about each of
// them: how it wants a sample worded, what it can be asked at all, and how it
// sees an image. A new model is one more case in here.
namespace VlmModels {

QList<VlmModel> all();
QString id(VlmModel model);      // "paligemma", "qwen" ...: for files and agents
QString name(VlmModel model);
std::optional<VlmModel> fromId(const QString &id);

// Chat models take a list of messages; the others a prompt and an answer.
bool isChat(VlmModel model);

// Whether the model has a way to answer such a task. Outlines and keypoints are
// left out for models that have none, rather than made up.
bool canDo(VlmModel model, Vlm::Task task);
// Florence-2 reads and writes English only.
bool knows(VlmModel model, const QString &language);

// A class name or phrase as the model's syntax can hold it.
QString cleanName(VlmModel model, const QString &name);

struct Sample
{
    QString system;   // chat models only, mostly empty
    QString prompt;
    QString answer;
};

// `segTokens` are PaliGemma's mask codes, see PaliGemmaSyntax::suffix(). Nothing
// when the record cannot be written for this model.
std::optional<Sample> write(VlmModel model, const Vlm::Record &record,
                            const QVector<QVector<int>> &segTokens = {});

// ---- how it sees an image -----------------------------------------------------

// The sizes to choose from: pixels a side for PaliGemma and Florence-2, tokens per
// image for Gemma 4 and Qwen, tiles per image for InternVL.
QVector<int> imageSizes(VlmModel model);
int defaultImageSize(VlmModel model);
QString imageSizeText(VlmModel model, int size);   // "448 px", "1024 image tokens"

// How many of the tokens the image becomes a box spans, across and down.
QSizeF tokensAcross(VlmModel model, const Vlm::Box &box, const QSize &image, int size);
int tokenPixels(VlmModel model);   // a token covers this many pixels a side, after resizing

// The longest text the model is used to at that image size, in tokens; 0 where
// that is no concern. `isLimit`: it cannot take more at all.
int longestText(VlmModel model, int size, bool *isLimit = nullptr);

// About how many tokens a text has.
int tokensOf(const QString &text);

} // namespace VlmModels

#endif // VLMMODELS_H
