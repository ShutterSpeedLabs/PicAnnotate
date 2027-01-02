#include "formatregistry.h"

#include "../core/project.h"
#include "classificationformat.h"
#include "cocoformat.h"
#include "customformat.h"
#include "cvatformat.h"
#include "dotaformat.h"
#include "imagesonlyformat.h"
#include "labelmeformat.h"
#include "labelstudioformat.h"
#include "maskformat.h"
#include "moreformats.h"
#include "motformat.h"
#include "nuimagesformat.h"
#include "scalabelformat.h"
#include "trainingformats.h"
#include "vlmformat.h"
#include "vocformat.h"
#include "yoloformat.h"

#include <memory>

namespace {

const QVector<std::shared_ptr<IDatasetFormat>> &registeredFormats()
{
    static const QVector<std::shared_ptr<IDatasetFormat>> formats = QVector<std::shared_ptr<IDatasetFormat>>{
        std::make_shared<CocoFormat>(),
        std::make_shared<YoloFormat>(),
        std::make_shared<VocFormat>(),
        std::make_shared<LabelMeFormat>(),
        std::make_shared<MaskFormat>(),
        std::make_shared<ClassificationFormat>(),
        std::make_shared<MotFormat>(),
        std::make_shared<DotaFormat>(),
        std::make_shared<ScalabelFormat>(),
        std::make_shared<NuImagesFormat>(),
        std::make_shared<CvatFormat>(),
        std::make_shared<LabelStudioFormat>(),
    } + MoreFormats::all() + TrainingFormats::all() + QVector<std::shared_ptr<IDatasetFormat>>{
        CustomFormats::format(),
        std::make_shared<ImagesOnlyFormat>(),
        std::make_shared<VlmFormat>(VlmFormat::Model::PaliGemma),
        std::make_shared<VlmFormat>(VlmFormat::Model::Gemma4),
        std::make_shared<VlmFormat>(VlmFormat::Model::Qwen),
        std::make_shared<VlmFormat>(VlmFormat::Model::InternVl),
        std::make_shared<VlmFormat>(VlmFormat::Model::Florence2),
    };
    return formats;
}

} // namespace

namespace FormatRegistry {

QVector<const IDatasetFormat *> allFormats()
{
    QVector<const IDatasetFormat *> result;
    for (const auto &format : registeredFormats())
        result.append(format.get());
    return result;
}

QVector<const IDatasetFormat *> exportFormats()
{
    QVector<const IDatasetFormat *> result;
    for (const auto &format : registeredFormats()) {
        if (format->supportsExport())
            result.append(format.get());
    }
    return result;
}

QVector<const IDatasetFormat *> importFormats()
{
    QVector<const IDatasetFormat *> result;
    for (const auto &format : registeredFormats()) {
        if (format->supportsImport())
            result.append(format.get());
    }
    return result;
}

const IDatasetFormat *formatById(const QString &id)
{
    for (const auto &format : registeredFormats()) {
        if (format->id() == id)
            return format.get();
    }
    return nullptr;
}

void sayWhatIsNotHeld(const IDatasetFormat &format, const Project &project, const ExportOptions &options, IoReport *report)
{
    static const QSet<QString> kHold{"classification", "labelme", "bdd100k", "cvat", "labelstudio", "supervisely", "labelbox", "hf_folder", "hf_parquet"};
    static const QSet<QString> kHoldTexts{"labelstudio", "hf_folder", "hf_parquet", "llava", "paligemma", "gemma4", "qwen", "internvl", "florence2"};
    if (!report->ok)
        return;
    int classes = 0, texts = 0;
    for (auto it = project.storedFrames().constBegin(); it != project.storedFrames().constEnd(); ++it) {
        if (it->isLeftOut())
            continue;
        classes += !it->imageClasses().isEmpty();
        texts += !it->texts().isEmpty();
    }
    const auto names = [](const QStringList &ids) {
        QStringList out;
        for (const QString &id : ids) {
            if (const IDatasetFormat *one = formatById(id))
                out << one->displayName();
        }
        return out.join(QStringLiteral(", "));
    };
    if (classes > 0 && !kHold.contains(format.id())) {
        report->warn(QStringLiteral("%1 image(s) have classes of the whole image, which %2 has no place for. Formats that hold them are %3.")
                         .arg(classes).arg(format.displayName(), names({"classification", "hf_folder", "labelstudio"})));
    }
    if (texts > 0 && !kHoldTexts.contains(format.id())) {
        report->warn(QStringLiteral("%1 image(s) have captions or questions, which %2 has no place for. Formats that hold them are %3, and those for vision-language models.")
                         .arg(texts).arg(format.displayName(), names({"llava", "hf_folder", "labelstudio"})));
    }
}

} // namespace FormatRegistry
