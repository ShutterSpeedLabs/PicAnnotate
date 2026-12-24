#ifndef SAM3DETECTOR_H
#define SAM3DETECTOR_H

#include "cliptokenizer.h"
#include "detector.h"
#include "onnxsession.h"

#include <QHash>

// Finds whatever is asked for in words with SAM 3, and gives its outline as well.
// (Carion et al., "SAM 3: Segment Anything with Concepts", 2025.)
//
// Three networks in one folder:
//
//   vision     the image, 1008 x 1008   -> what is where, in three sizes, once per image
//   text       one phrase, 32 pieces    -> 32 x 256 numbers, once per phrase
//   detector   both                     -> 200 candidates with score, box and mask, and
//                                          whether there is any at all in the image
//
// The last answer counts: asked for an elephant, the candidates alone would take a cat for
// one. Phrases are asked one by one, as the model was trained.
class Sam3Detector : public Detector
{
public:
    void setProvider(ExecutionProvider provider) override { m_provider = provider; }
    ExecutionProvider activeProvider() const override { return m_vision.activeProvider(); }
    bool load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error) override;
    QVector<Detection> detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error) override;

    // The candidates of one answer that count, in pixels of `image`. Public for tests.
    static QVector<Detection> read(const Tensor &logits, const Tensor &boxes, const Tensor &presence, const Tensor &masks,
                                   const QSize &image, float threshold, double polygonEpsilon);

private:
    bool textOf(const QString &phrase, Tensor *features, Tensor *mask, QString *error);

    OnnxSession m_vision, m_text, m_detector;
    ExecutionProvider m_provider = ExecutionProvider::Cpu;
    ClipTokenizer m_words;
    QHash<QString, QPair<Tensor, Tensor>> m_phrases;   // they are the same for every image of a run
};

#endif // SAM3DETECTOR_H
