#include "detector.h"

#include "detrdetector.h"
#include "exampledetector.h"
#include "imageblob.h"
#include "onnxmetadata.h"
#include "patientframes.h"
#include "rfdetrdetector.h"
#include "serverdetector.h"
#include "sam3detector.h"
#include "textdetector.h"
#include "yolodetector.h"

#include "../core/fileio.h"
#include "../remote/remotedetector.h"
#include "../trackers/cvimageconvert.h"
#include "../remote/workplace.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>

std::unique_ptr<Detector> Detector::forModel(const ModelSpec &spec)
{
    // A server is asked from here: it is on yet another computer, or on this one.
    if (WorkPlace::isAway() && spec.family != QLatin1String("server"))
        return std::make_unique<RemoteDetector>();
    if (spec.family == QLatin1String("grounding-dino"))
        return std::make_unique<TextDetector>();
    if (spec.family == QLatin1String("owlv2"))
        return std::make_unique<ExampleDetector>();
    if (spec.family == QLatin1String("sam3"))
        return std::make_unique<Sam3Detector>();
    if (spec.family == QLatin1String("server"))
        return std::make_unique<ServerDetector>();
    if (spec.family == QLatin1String("rfdetr"))
        return std::make_unique<RfDetrDetector>();
    if (spec.family == QLatin1String("detr"))
        return std::make_unique<DetrDetector>();
    return std::make_unique<YoloDetector>();
}

QString Detector::familyOf(const QString &modelPath)
{
    const OnnxMetadata::Graph graph = OnnxMetadata::graph(modelPath);
    const auto gives = [&graph](const char *name) { return graph.outputs.contains(QLatin1String(name)); };
    if (gives("dets") && gives("labels"))
        return QStringLiteral("rfdetr");
    // Grounding DINO and OWLv2 give the same, but want words or an example too.
    if (gives("logits") && gives("pred_boxes") && graph.inputs.contains(QLatin1String("pixel_values"))
        && !graph.inputs.contains(QLatin1String("input_ids")) && !graph.inputs.contains(QLatin1String("query_pixel_values")))
        return QStringLiteral("detr");
    return QString();
}

QVector<Detection> Detector::detectFile(const QString &path, const DetectorOptions &options, QString *error)
{
    const QImage image = FileIO::readImage(path);
    if (!image.isNull())
        return detect(qImageToBgrMat(image), options, error);
    if (error)
        *error = PatientFrames::unreadable(path);
    return {};
}

Tensor Detector::stretched(const cv::Mat &bgrImage, const cv::Size &size, bool normalise)
{
    cv::Mat resized;
    // Averaging when it gets smaller: a pole two pixels wide must not fall between.
    const bool smaller = bgrImage.cols > size.width && bgrImage.rows > size.height;
    cv::resize(bgrImage, resized, size, 0, 0, smaller ? cv::INTER_AREA : cv::INTER_LINEAR);
    if (!normalise)
        return ImageBlob::toNchwFloat(resized, /*swapRedBlue=*/true);
    return ImageBlob::toNchwFloat(resized, /*swapRedBlue=*/true, 255.0, cv::Scalar(0.485, 0.456, 0.406),
                                  cv::Scalar(0.229, 0.224, 0.225));
}

QRectF Detector::boxFrom(const float *box, const cv::Size &image)
{
    const double left = std::clamp((box[0] - box[2] / 2.0) * image.width, 0.0, double(image.width));
    const double top = std::clamp((box[1] - box[3] / 2.0) * image.height, 0.0, double(image.height));
    const double right = std::clamp((box[0] + box[2] / 2.0) * image.width, 0.0, double(image.width));
    const double bottom = std::clamp((box[1] + box[3] / 2.0) * image.height, 0.0, double(image.height));
    return QRectF(QPointF(left, top), QPointF(right, bottom));
}
