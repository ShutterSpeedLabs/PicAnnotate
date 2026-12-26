#ifndef MODELSPEC_H
#define MODELSPEC_H

#include "inferencetypes.h"

#include "../core/keypointtemplate.h"

#include <QMap>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>

class QJsonObject;

// What a model is for. This drives which parts of the UI will offer it, so a
// SAM encoder never shows up in the "detector" combo.
enum class ModelTask {
    Detection,      // boxes only
    Segmentation,   // boxes plus instance masks
    SamEncoder,     // image -> embedding
    SamDecoder,     // embedding + prompts -> mask
    ClipImage,      // image -> embedding
    ClipText,       // token ids -> embedding
    Classification, // crop -> class scores over a fixed label set
    MaskEncoder,    // object mask -> PaliGemma <seg> codes, for dataset export
    TextDetection,  // image + words -> boxes around what the words name
    TextFinder,     // image -> where its lines of text are
    TextReader,     // line of text -> its letters
    SamVideo,       // follows an outline through a video: a SAM with a memory
    ExampleDetection,   // image + objects shown to it -> boxes around those like them
    Language,       // text -> text: reads the readme of a dataset (see SmallTalker)
    Unknown
};

QString modelTaskToString(ModelTask task);
QString modelTaskDisplayName(ModelTask task);
ModelTask modelTaskFromString(const QString &s);

// What can load the file. OpenCvDnn: either will do, ONNX Runtime being the faster and
// OpenCV the one that is always there; the YOLO networks are such. SAM, CLIP and the
// text reader need ONNX Runtime, because their graphs use dynamic shapes and
// operations that cv::dnn does not implement.
enum class ModelRuntime {
    OpenCvDnn,
    OnnxRuntime
};

QString modelRuntimeToString(ModelRuntime runtime);
QString modelRuntimeDisplayName(ModelRuntime runtime);
ModelRuntime modelRuntimeFromString(const QString &s);

// A named class list a model's output indices refer to (COCO-80, ImageNet-1k).
// Stored alongside the models rather than hard-coded, so adding a model trained
// on a different label set is a data change and not a code change.
struct LabelSet
{
    QString id;
    QString displayName;
    QStringList classNames;
    // The points of the classes that have some, by the name of the class.
    QMap<QString, KeypointTemplate> skeletons;

    bool isEmpty() const { return classNames.isEmpty(); }

    QJsonObject toJson() const;
    static LabelSet fromJson(const QJsonObject &obj);
};

// Everything needed to find, fetch, verify and run one model file.
//
// This is a *description*, not a loaded model: a spec exists whether or not the
// file is on disk, which is what lets the Model Manager list models the user
// could have and offer to download them.
struct ModelSpec
{
    QString id;               // stable key, e.g. "yolov8n-seg"
    QString displayName;
    QString description;

    ModelTask task = ModelTask::Unknown;

    // How the model wants to be asked, where a task has several kinds: "detr" (D-FINE),
    // "grounding-dino", "sam2" and "sam3". Empty for the first kind there was: YOLO, SAM.
    QString family;

    ModelRuntime runtime = ModelRuntime::OnnxRuntime;

    QString fileName;         // expected on-disk name, e.g. "yolov8n-seg.onnx"
    QString downloadUrl;      // empty when the model can only be supplied by hand
    QString sha256;           // lower-case hex; empty disables verification
    qint64 downloadBytes = 0; // for the progress bar and the confirmation prompt

    // What to do when there is no download URL — usually the one-line export
    // command that produces this exact file. Most of these models are published
    // as PyTorch checkpoints and have no canonical ONNX build to point at, so
    // telling the user how to make one beats a link that rots.
    QString sourceHint;

    // Fixed network input, or an invalid size when the graph is dynamic.
    QSize inputSize;

    // Id of the LabelSet the model's class indices refer to. Empty for models
    // that emit no classes (SAM, CLIP encoders).
    QString labelSetId;

    // For models that give keypoints: how many each class has, by class index. And whether
    // the outlines stand for turned boxes.
    QVector<int> pointsOfClass;
    bool turnedBoxes = false;
    // For classes of images: whether one image can have several.
    bool severalClasses = false;

    // Pairs an encoder with its decoder. SAM is two files that must come from
    // the same export, and mixing a MobileSAM encoder with a ViT-B decoder
    // produces silent garbage rather than an error, so the pairing is declared.
    QString companionId;

    // Redistribution matters here: Ultralytics YOLO weights are AGPL-3.0, so the
    // manager shows the licence before downloading anything.
    QString license;
    QString licenseUrl;

    // True when the app ships the file itself and no download is needed.
    bool bundled = false;

    // Small files that must sit beside the model, fetched after it into the
    // same folder: CLIP's tokenizer, for one. Checked by SHA-256, or by git blob
    // SHA-1 where the host (Hugging Face, for files outside LFS) publishes only
    // that; the latter needs `bytes`.
    struct ExtraFile
    {
        QString url;
        QString fileName;
        QString sha256;
        QString gitBlobSha1;
        qint64 bytes = 0;
        // Only the `bytes` from here on, when what is wanted is a small part of a large
        // file. -1 for all of it.
        qint64 offset = -1;
    };
    QVector<ExtraFile> extraFiles;

    // The model is in several files, each of which it needs to run.
    bool needsAllFiles() const { return task == ModelTask::SamVideo || family == QLatin1String("sam3"); }

    bool isValid() const { return !id.isEmpty() && !fileName.isEmpty(); }
    bool isDownloadable() const { return !downloadUrl.isEmpty(); }
    // Of the model and its extra files.
    qint64 totalBytes() const
    {
        qint64 sum = downloadBytes;
        for (const ExtraFile &extra : extraFiles)
            sum += extra.bytes;
        return sum;
    }

    QJsonObject toJson() const;
    static ModelSpec fromJson(const QJsonObject &obj);
};

#endif // MODELSPEC_H
