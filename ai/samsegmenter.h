#ifndef SAMSEGMENTER_H
#define SAMSEGMENTER_H

#include "imageblob.h"
#include "inferencetypes.h"
#include "onnxsession.h"

#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>

#include <opencv2/core.hpp>

#include <optional>

// Segment Anything, split the way the model is meant to be used interactively.
//
// The encoder is expensive (a second for MobileSAM, several for ViT-B on CPU)
// and depends only on the image. The decoder is cheap and depends on the
// prompt. So the encoder runs once per frame and its embedding is held here,
// and every click is a decoder-only pass. Collapsing the two would make each
// click cost a full encode, which is the difference between a usable tool and
// an unusable one.
//
// SAM 2.1 works the same way with other tensors, which load() tells by the graphs:
//
//   encoder  in   pixel_values [1, 3, 1024, 1024], the image stretched, not padded
//            out  image_embeddings.0, .1 and .2, three sizes of one picture
//   decoder  in   those, input_points [1, 1, N, 2], input_labels [1, 1, N] (int64) and
//                 input_boxes [1, 0, 4]: a box goes in as its two corners, as in SAM
//            out  pred_masks [1, 1, 3, 256, 256], iou_scores [1, 1, 3]
//
// So does SAM 3 with an image of 1008 pixels whose values go from -1 to 1.
class SamSegmenter
{
public:
    // How closely an outline follows the mask, as a part of its length: for one that is
    // corrected by hand, and for many that are not.
    static constexpr double kHandTolerance = 0.004;
    static constexpr double kFineTolerance = 0.002;

    // Clicks and an optional box, all in source-image pixel coordinates.
    struct Prompt
    {
        QVector<QPointF> positivePoints;   // "include this"
        QVector<QPointF> negativePoints;   // "exclude this"
        QRectF box;                        // invalid when there is no box prompt

        bool isEmpty() const
        {
            return positivePoints.isEmpty() && negativePoints.isEmpty() && !box.isValid();
        }
    };

    struct Result
    {
        QVector<QPointF> polygon;   // source-image coordinates
        QRectF box;                 // bounds of the mask
        float score = 0.0f;         // SAM's own IoU prediction

        bool isValid() const { return polygon.size() >= 3; }
    };

    // Everything load() needs, resolved on the UI thread. The worker thread
    // gets a copy, so it never reads ModelManager while the UI is changing it.
    struct Config
    {
        QString encoderId;
        QString encoderPath;
        QString decoderId;
        QString decoderPath;
        ExecutionProvider provider = ExecutionProvider::Cpu;
        // Changes whenever any input above does, files replaced in place included.
        QString key() const;
    };

    // Looks up the selected encoder/decoder pair. Warns rather than fails when
    // the two are not declared companions: mismatched exports produce
    // plausible-looking nonsense, not an error. UI thread only.
    static bool resolveConfig(Config *config, QString *error, QString *warning = nullptr);

    // Loads both graphs, replacing whatever was loaded.
    bool load(const Config &config, QString *error);
    void unload();

    // Where the encoder actually runs, which is the CPU when the provider asked
    // for is not in this ONNX Runtime build.
    // The CPU when either half runs there (each may leave the card on its own,
    // see OnnxSession::run()).
    ExecutionProvider activeProvider() const
    {
        return m_decoder.activeProvider() == ExecutionProvider::Cpu ? ExecutionProvider::Cpu
                                                                     : m_encoder.activeProvider();
    }
    bool isReady() const;
    bool isSam2() const { return m_sam2; }

    QString encoderId() const { return m_encoderId; }
    QString decoderId() const { return m_decoderId; }

    // Runs the encoder and keeps the embedding. Everything after this is fast
    // until the image changes.
    bool setImage(const cv::Mat &bgrImage, QString *error);
    bool hasImage() const { return m_hasEmbedding; }
    void clearImage();

    // Decoder-only pass against the cached embedding.
    std::optional<Result> segment(const Prompt &prompt, double polygonEpsilon,
                                  QString *error);

    // The outline of what is in `box`, for boxes nobody watches being traced. Nothing
    // when the mask does not fill the box or runs out of it: then SAM took a part of the
    // object, or its background, for the object.
    std::optional<Result> outlineOf(const QRectF &box, QString *error);

private:
    // Names vary between exports (samexporter, the official script, community
    // re-exports), so each is matched against the graph's declared inputs rather
    // than hard-coded. An export that omits one is handled, not rejected.
    struct DecoderInputs
    {
        QString embeddings;
        QString pointCoords;
        QString pointLabels;
        QString maskInput;
        QString hasMaskInput;
        QString originalSize;   // empty when the export does not take one

        bool isUsable() const
        {
            return !embeddings.isEmpty() && !pointCoords.isEmpty() && !pointLabels.isEmpty();
        }
    };

    bool resolveDecoderInputs(QString *error);

    std::optional<Result> segmentSam2(const Prompt &prompt, double polygonEpsilon, QString *error);

    // Builds the (N, 2) coordinate and (N,) label tensors SAM expects. Labels
    // follow SAM's convention: 1 foreground, 0 background, 2/3 the box corners,
    // -1 a padding point.
    void buildPointTensors(const Prompt &prompt, std::vector<float> *coords,
                           std::vector<float> *labels) const;

    // Turns a decoder mask tensor into a polygon in source coordinates. Handles
    // both export shapes: masks already at the original size, and masks at the
    // model's own 256x256 resolution that still need un-padding and rescaling.
    std::optional<Result> maskToResult(const Tensor &masks, const Tensor &scores,
                                       double polygonEpsilon) const;

    OnnxSession m_encoder;
    OnnxSession m_decoder;
    DecoderInputs m_decoderInputs;

    QString m_encoderId;
    QString m_decoderId;
    QString m_configKey;

    bool m_sam2 = false;               // or SAM 3, which is asked the same way
    int m_side = kEncoderSize;         // of the image that goes in: 1008 for SAM 3
    QVector<NamedTensor> m_features;   // SAM 2.1's three embeddings

    // Cached embedding for the current image, plus the transform used to make
    // it — prompts have to be mapped into the same space.
    Tensor m_embedding;
    bool m_hasEmbedding = false;
    ImageBlob::LetterboxTransform m_transform;
    QSize m_sourceSize;

    // SAM's fixed input resolution and its ImageNet normalisation statistics,
    // in 0-255 RGB.
    static constexpr int kEncoderSize = 1024;
    static constexpr double kMeanR = 123.675;
    static constexpr double kMeanG = 116.28;
    static constexpr double kMeanB = 103.53;
    static constexpr double kStdR = 58.395;
    static constexpr double kStdG = 57.12;
    static constexpr double kStdB = 57.375;
};

#endif // SAMSEGMENTER_H
