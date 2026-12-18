#ifndef VLMFORMAT_H
#define VLMFORMAT_H

#include "datasetformat.h"

// Fine-tuning datasets for vision-language models, as JSON Lines plus the
// images:
//
//   images/<file>              every exported frame
//   train.jsonl, val.jsonl,    one training sample per line
//   test.jsonl
//   train_<model>.py, ...      a starter training script, when asked for
//
// PaliGemma samples are {"image", "prefix", "suffix"}, the layout PaliGemma's
// fine-tuning examples use. Gemma 4 samples are {"messages": [user turn with
// the image and prompt, assistant turn with the answer], "task"}, the chat
// layout of Google's Gemma 4 vision fine-tuning guide.
//
// Records come from shapes (detection, segmentation, keypoints), from text on
// shapes (referring phrases, region text) and from text about the image
// (captions, questions, OCR); ExportOptions::vlm picks which.
class VlmFormat : public IDatasetFormat
{
public:
    enum class Model { PaliGemma, Gemma4 };

    explicit VlmFormat(Model model);

    QString id() const override;
    QString displayName() const override;
    QString description() const override;

    bool supportsExport() const override { return true; }
    bool supportsImport() const override { return false; }
    QSet<DatasetTask> supportedTasks() const override;
    bool importsDirectory() const override { return true; }

    Model model() const { return m_model; }

    IoReport exportDataset(const Project &project, const ExportOptions &options) const override;
    QStringList filesReplacedByExport(const Project &project,
                                      const ExportOptions &options) const override;
    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;

private:
    Model m_model;
};

#endif // VLMFORMAT_H
