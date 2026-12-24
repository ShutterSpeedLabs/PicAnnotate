#ifndef RFDETRDETECTOR_H
#define RFDETRDETECTOR_H

#include "detector.h"
#include "onnxsession.h"

// RF-DETR, which PicAnnotate's own training makes, and the ready ones of its makers:
//
//   in   input      [1, 3, H, W]        RGB less ImageNet's mean, the image stretched
//   out  dets       [1, N, 4]           middle and size, as parts of the image
//        labels     [1, N, classes + 1] before the sigmoid; the last one is no class. The
//                                       ready models have COCO's own numbers, 1 to 90 with
//                                       gaps, as places
//        masks      [1, N, h, w]        of the outline models: an object is above zero
//        keypoints  [1, N, K, D]        of the keypoint model: x, y as parts of the image,
//                                       whether it can be found, and how exactly; K is the
//                                       points of every class, one class after the other
//
// The ready models were converted by others, who call the first three pixel_values,
// pred_boxes and logits.
//
// Trained on turned boxes it is an outline model, and the box is the smallest turned one
// around the outline.
class RfDetrDetector : public Detector
{
public:
    void setProvider(ExecutionProvider provider) override { m_provider = provider; }
    ExecutionProvider activeProvider() const override { return m_session.activeProvider(); }
    bool load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error) override;
    QVector<Detection> detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error) override;

    // From the network's answers, for tests. `masks` and `keypoints` may be null.
    struct Layout
    {
        QStringList classNames;
        QVector<int> pointsOfClass;     // how many keypoints each class has
        bool turned = false;
        QVector<int> places;             // the place of each class in the answer; empty: in order
    };
    static QVector<Detection> decode(const Tensor &boxes, const Tensor &logits, const Tensor *masks, const Tensor *keypoints,
                                     const cv::Size &image, const Layout &layout, const DetectorOptions &options);

private:
    OnnxSession m_session;
    ExecutionProvider m_provider = ExecutionProvider::Cpu;
    cv::Size m_inputSize{384, 384};
    QString m_input;
    QString m_boxes;
    QString m_labels;
    QString m_masks;                    // names of the outputs; empty when there are none
    QString m_keypoints;
    Layout m_layout;
};

#endif // RFDETRDETECTOR_H
