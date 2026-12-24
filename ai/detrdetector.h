#ifndef DETRDETECTOR_H
#define DETRDETECTOR_H

#include "detector.h"
#include "onnxsession.h"

// Detectors of the DETR kind that Hugging Face's exports share, D-FINE and RT-DETR:
//
//   in   pixel_values  [1, 3, 640, 640]   RGB from 0 to 1, the image stretched
//   out  logits        [1, N, classes]    before the sigmoid
//        pred_boxes    [1, N, 4]          middle and size, as parts of the image
//
// They pick their boxes themselves, so there is no overlap to sort out afterwards.
class DetrDetector : public Detector
{
public:
    void setProvider(ExecutionProvider provider) override { m_provider = provider; }
    ExecutionProvider activeProvider() const override { return m_session.activeProvider(); }
    bool load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error) override;
    QVector<Detection> detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error) override;

private:
    OnnxSession m_session;
    ExecutionProvider m_provider = ExecutionProvider::Cpu;
    QStringList m_classNames;
    cv::Size m_inputSize{640, 640};
};

#endif // DETRDETECTOR_H
