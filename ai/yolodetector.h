#ifndef YOLODETECTOR_H
#define YOLODETECTOR_H

#include "detector.h"
#include "imageblob.h"
#include "inferencetypes.h"
#include "modelspec.h"
#include "onnxsession.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>

#include <functional>
#include <memory>

// YOLOv8 / YOLO11 detection and instance segmentation. The network runs in ONNX
// Runtime, on an NVIDIA card or on the processor, where it is about three times as
// fast as OpenCV's DNN module. That one takes its place in a build without ONNX
// Runtime. Both give the same raw outputs, and everything after that is shared.
//
// Both generations share one output layout, which is why a single decoder
// handles them:
//
//   detect   output0  [1, 4 + nc, A]              cx cy w h, then class scores
//   segment  output0  [1, 4 + nc + 32, A]         ...plus 32 mask coefficients
//            output1  [1, 32, H/4, W/4]           mask prototypes
//
// Note the transposition relative to YOLOv5: attributes are the *rows* and
// anchors the columns, so the decode reads down columns.
//
// End-to-end (NMS-free) exports — YOLOv10, YOLO26 — instead emit final boxes:
//
//   detect   output0  [1, N, 6]                   x1 y1 x2 y2 score class
//   segment  output0  [1, N, 6 + 32]              ...plus 32 mask coefficients
//
// Models for keypoints and for turned boxes, told by the metadata in the file, have after
// the class scores the points (x y sure for each) or the angle in radians.
//
// with N the export's maximum detection count (300 by default). The layout is
// told apart by whether either axis equals the anchor count for the input size.
//
// Not thread-safe — cv::dnn::Net::forward mutates the net. AutoAnnotator gives
// its worker thread its own instance.
class YoloDetector : public Detector
{
public:
    using Options = DetectorOptions;

    // Where the card cannot be used it is the processor, and note() says why.
    // `openCvOnly` leaves ONNX Runtime out, to compare the two.
    void setProvider(ExecutionProvider provider) override { setProvider(provider, false); }
    void setProvider(ExecutionProvider provider, bool openCvOnly);
    ExecutionProvider activeProvider() const override;
    QString note() const { return m_note; }

    bool load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames,
              QString *error) override;
    void unload();
    bool isLoaded() const { return m_loaded; }

    QString modelPath() const { return m_modelPath; }
    QString modelId() const { return m_modelId; }
    bool producesMasks() const { return m_segmentation; }

    // Number of classes the loaded graph actually predicts, which is not always
    // what the catalogue's label set says — a fine-tuned model reuses the
    // architecture with a different class count. 0 for an end-to-end model
    // with no names in its metadata, whose class count the outputs do not show.
    int classCount() const { return m_classCount; }
    QStringList classNames() const { return m_classNames; }
    bool isEndToEnd() const { return m_endToEnd; }

    // Where the class names came from, for the UI to show: the model file's
    // own metadata, the catalogue, or neither ("class 0", "class 1", ...).
    enum class NameSource { Metadata, Catalogue, Generic };
    NameSource nameSource() const { return m_nameSource; }

    // Runs on a BGR image and returns detections in that image's pixel
    // coordinates. Returns an empty vector and sets `error` on failure; an empty
    // vector with no error simply means nothing was found.
    QVector<Detection> detect(const cv::Mat &bgrImage, const Options &options,
                              QString *error = nullptr) override;

private:
    bool loadOpenCv(const QString &modelPath, QString *error);

    // One pass through the network, wherever it is, for a letterboxed BGR image.
    bool forward(const cv::Mat &letterboxed, std::vector<cv::Mat> *outputs, QString *error);

    // Runs one forward pass on a blank image at load time to learn the real
    // output layout. The alternative is guessing the class count from the
    // catalogue, which silently mis-decodes any fine-tuned model whose class
    // count differs from the label set it was registered against.
    bool probeOutputLayout(QString *error);

    // Splits the raw forward() outputs into the detection head and the optional
    // mask prototypes, identified by rank rather than by position: OpenCV does
    // not promise the order of unconnected output layers.
    bool splitOutputs(const std::vector<cv::Mat> &outputs, cv::Mat *head, cv::Mat *proto,
                      QString *error) const;

    // Reinterprets the head as an (attributes x anchors) matrix, transposing if
    // the export put anchors first.
    cv::Mat headAsAttributeMajor(const cv::Mat &head) const;

    // Boxes, scores and mask coefficients from an end-to-end head. No NMS: the
    // model has already done it.
    QVector<Detection> decodeEndToEnd(const cv::Mat &head, const cv::Mat &proto,
                                      const cv::Mat &bgrImage,
                                      const ImageBlob::LetterboxTransform &transform,
                                      const Options &options) const;

    // Name for a class index, "class N" when the list does not cover it.
    QString classNameFor(int classIndex) const;

    // Mask for one detection, decoded from its coefficients and the prototypes
    // and cropped to its box. Empty when the mask has no foreground.
    QVector<QPointF> decodeMask(const cv::Mat &proto, const float *coefficients,
                                int coefficientCount, const QRectF &boxInNetwork,
                                const ImageBlob::LetterboxTransform &transform,
                                double polygonEpsilon) const;

    cv::dnn::Net m_net;
    std::unique_ptr<OnnxSession> m_session;   // instead of m_net, see setProvider()
    ExecutionProvider m_provider = ExecutionProvider::Cpu;
    bool m_openCvOnly = false;
    QString m_note;
    bool m_loaded = false;
    bool m_segmentation = false;
    bool m_endToEnd = false;
    int m_points = 0;            // keypoints of each object, and numbers for each
    int m_pointNumbers = 0;
    bool m_turned = false;
    // Numbers behind the class scores: of the mask, the points or the angle.
    int extraCount() const { return m_segmentation ? kMaskCoefficients : m_points > 0 ? m_points * m_pointNumbers : m_turned ? 1 : 0; }
    void readPoints(const std::function<float(int)> &number, const ImageBlob::LetterboxTransform &transform, Detection *detection) const;
    NameSource m_nameSource = NameSource::Generic;

    QString m_modelPath;
    QString m_modelId;
    QStringList m_classNames;
    int m_classCount = 0;
    cv::Size m_inputSize{640, 640};

    // Scale from network pixels to prototype pixels, normally 1/4. Read from the
    // prototype tensor rather than assumed, since it is a property of the export.
    double m_protoScale = 0.25;

    static constexpr int kMaskCoefficients = 32;
};

#endif // YOLODETECTOR_H
