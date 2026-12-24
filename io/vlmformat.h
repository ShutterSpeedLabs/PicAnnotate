#ifndef VLMFORMAT_H
#define VLMFORMAT_H

#include "datasetformat.h"
#include "vlmmodels.h"

// Fine-tuning datasets for vision-language models, as JSON Lines plus the
// images:
//
//   images/<file>              every exported frame
//   train.jsonl, val.jsonl,    one training sample per line
//   test.jsonl
//   train_<model>.py, ...      a starter training script, when asked for
//
// PaliGemma and Florence-2 samples are {"image", "prefix", "suffix", "task"}, the
// layout PaliGemma's fine-tuning examples use. Those of the chat models (Gemma 4,
// Qwen, InternVL) are {"messages": [user turn with the image and prompt, assistant
// turn with the answer], "task"}, which Hugging Face's chat templates take.
// vlmmodels.h has what differs between the models themselves.
//
// For Qwen and InternVL the same samples can be written once more, in the layout
// LLaMA-Factory and ms-swift read (messages_train.jsonl ... and dataset_info.json).
//
// Records come from shapes (detection, segmentation, keypoints), from text on
// shapes (referring phrases, region text) and from text about the image
// (captions, questions, OCR); ExportOptions::vlm picks which.
class VlmFormat : public IDatasetFormat
{
public:
    using Model = VlmModel;

    explicit VlmFormat(Model model);

    QString id() const override;
    QString displayName() const override;
    QString description() const override;

    bool supportsExport() const override { return true; }
    bool supportsImport() const override { return false; }
    QSet<DatasetTask> supportedTasks() const override;
    bool writesEveryTask() const override { return true; }
    bool importsDirectory() const override { return true; }

    Model model() const { return m_model; }
    static bool hasOtherTrainers(Model model) { return model == Model::Qwen || model == Model::InternVl; }

    IoReport exportDataset(const Project &project, const ExportOptions &options) const override;
    QStringList filesReplacedByExport(const Project &project,
                                      const ExportOptions &options) const override;
    IoReport importDataset(const ImportOptions &options, ImportedDataset *out) const override;

private:
    Model m_model;
};

#endif // VLMFORMAT_H
