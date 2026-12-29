#ifndef DETECTOR_H
#define DETECTOR_H

#include "inferencetypes.h"
#include "modelspec.h"
#include "tensor.h"

#include <QRectF>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <opencv2/core.hpp>

#include <memory>

// An object to find more of, for models that find by example.
struct DetectionExample
{
    cv::Mat image;               // the whole image that it is on
    QRectF box;
    QVector<QRectF> others;      // further objects there, which are not background
    int classIndex = 0;          // what is found like it gets this class
    QString className;
    bool counter = false;        // something that must not be taken for one
};

struct DetectorOptions
{
    float confidenceThreshold = 0.25f;
    float nmsThreshold = 0.45f;
    int maxDetections = 300;

    // Looks at large photos in parts as well, for small things in them (see Partwise). By whoever
    // calls the detector: the detectors themselves do not know of it.
    bool inParts = false;

    // Douglas-Peucker tolerance as a fraction of contour perimeter, for
    // turning a mask into a polygon. Larger means fewer points.
    double polygonEpsilon = 0.002;

    // Only keep these model class indices. Empty keeps everything.
    QSet<int> classFilter;

    // What to look for, for models that find by text. The others ignore it.
    QStringList phrases;

    // The same for models that find by example.
    QVector<DetectionExample> examples;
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
    // The family of a file that was added without one, by the names of what the network takes
    // and gives; empty for YOLO, and for what is not known.
    static QString familyOf(const QString &modelPath);
    // Where the next load() puts the network. Where the card cannot be used it is the
    // processor, see activeProvider().
    virtual void setProvider(ExecutionProvider provider) = 0;
    virtual ExecutionProvider activeProvider() const = 0;

    virtual bool load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error) = 0;

    // Runs on a BGR image and returns detections in that image's pixel coordinates.
    // Empty with `error` set on failure; empty without one means nothing was found.
    virtual QVector<Detection> detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error) = 0;
    // The same for an image file that lies on the computer where the model runs.
    virtual QVector<Detection> detectFile(const QString &path, const DetectorOptions &options, QString *error);

    // Something that a person should know about what detect() found last; mostly empty.
    QString warning() const { return m_warning; }

protected:
    QString m_warning;

    // The image stretched to `size` as a 1x3xHxW tensor of RGB, 0 to 1 and then, when
    // `normalise` is set, by ImageNet's mean and deviation. What the DETR family takes.
    static Tensor stretched(const cv::Mat &bgrImage, const cv::Size &size, bool normalise);

    // A box as these models give it, middle and size as parts of the image, in pixels and
    // not beyond its edges.
    static QRectF boxFrom(const float *box, const cv::Size &image);
};

#endif // DETECTOR_H
