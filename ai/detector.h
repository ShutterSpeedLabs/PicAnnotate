#ifndef DETECTOR_H
#define DETECTOR_H

#include "inferencetypes.h"
#include "modelspec.h"
#include "tensor.h"

#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <opencv2/core.hpp>

#include <memory>

struct DetectorOptions
{
    float confidenceThreshold = 0.25f;
    float nmsThreshold = 0.45f;
    int maxDetections = 300;

    // Douglas-Peucker tolerance as a fraction of contour perimeter, for
    // turning a mask into a polygon. Larger means fewer points.
    double polygonEpsilon = 0.002;

    // Only keep these model class indices. Empty keeps everything.
    QSet<int> classFilter;

    // What to look for, for models that find by text. The others ignore it.
    QStringList phrases;
};

// A model that finds objects in an image. YOLO, D-FINE and Grounding DINO differ in
// what goes in and what comes out; everything around them does not have to know.
//
// Not thread-safe: whoever runs one on a thread owns it.
class Detector
{
public:
    virtual ~Detector() = default;

    // The right one for a model, by its family. Never null.
    static std::unique_ptr<Detector> forModel(const ModelSpec &spec);

    // Where the next load() puts the network. Where the card cannot be used it is the
    // processor, see activeProvider().
    virtual void setProvider(ExecutionProvider provider) = 0;
    virtual ExecutionProvider activeProvider() const = 0;

    virtual bool load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error) = 0;

    // Runs on a BGR image and returns detections in that image's pixel coordinates.
    // Empty with `error` set on failure; empty without one means nothing was found.
    virtual QVector<Detection> detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error) = 0;

protected:
    // The image stretched to `size` as a 1x3xHxW tensor of RGB, 0 to 1 and then, when
    // `normalise` is set, by ImageNet's mean and deviation. What the DETR family takes.
    static Tensor stretched(const cv::Mat &bgrImage, const cv::Size &size, bool normalise);

    // A box as these models give it, middle and size as parts of the image, in pixels and
    // not beyond its edges.
    static QRectF boxFrom(const float *box, const cv::Size &image);
};

#endif // DETECTOR_H
