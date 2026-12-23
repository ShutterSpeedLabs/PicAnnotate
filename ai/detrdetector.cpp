#include "detrdetector.h"

#include <QObject>

#include <algorithm>
#include <cmath>

bool DetrDetector::load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error)
{
    m_session.unload();   // the file may have been replaced in place
    if (!m_session.load(modelPath, m_provider, error))
        return false;
    const QStringList outputs = m_session.outputNames();
    if (!m_session.inputNames().contains(QLatin1String("pixel_values")) || !outputs.contains(QLatin1String("logits"))
        || !outputs.contains(QLatin1String("pred_boxes"))) {
        if (error) {
            *error = QObject::tr("%1 is not an export of D-FINE or RT-DETR: it has the outputs %2.")
                         .arg(spec.displayName, outputs.join(QStringLiteral(", ")));
        }
        m_session.unload();
        return false;
    }
    m_classNames = classNames;
    if (spec.inputSize.isValid())
        m_inputSize = cv::Size(spec.inputSize.width(), spec.inputSize.height());
    return true;
}

QVector<Detection> DetrDetector::detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error)
{
    QVector<Detection> found;
    if (bgrImage.empty()) {
        if (error)
            *error = QObject::tr("The frame could not be decoded.");
        return found;
    }
    QVector<Tensor> outputs;
    if (!m_session.run({{QStringLiteral("pixel_values"), stretched(bgrImage, m_inputSize, false)}},
                       {QStringLiteral("logits"), QStringLiteral("pred_boxes")}, &outputs, error)) {
        return found;
    }
    const Tensor &logits = outputs.at(0);
    const Tensor &boxes = outputs.at(1);
    if (logits.rank() != 3 || boxes.rank() != 3 || boxes.dim(2) != 4 || logits.dim(1) != boxes.dim(1)) {
        if (error)
            *error = QObject::tr("The detector gave an answer of an unknown shape.");
        return found;
    }
    const int count = int(logits.dim(1)), classes = int(logits.dim(2));
    for (int i = 0; i < count; ++i) {
        const float *row = logits.f32.data() + size_t(i) * classes;
        // One class to an object: the likeliest of those that are asked for.
        int best = -1;
        for (int c = 0; c < classes; ++c) {
            if ((options.classFilter.isEmpty() || options.classFilter.contains(c)) && (best < 0 || row[c] > row[best]))
                best = c;
        }
        const float score = best < 0 ? 0.0f : 1.0f / (1.0f + std::exp(-row[best]));
        if (score < options.confidenceThreshold)
            continue;
        Detection one;
        one.box = boxFrom(boxes.f32.data() + size_t(i) * 4, bgrImage.size());
        if (one.box.width() < 1.0 || one.box.height() < 1.0)
            continue;
        one.classIndex = best;
        one.className = m_classNames.value(best, QStringLiteral("class %1").arg(best));
        one.score = score;
        found.append(one);
    }
    std::sort(found.begin(), found.end(), [](const Detection &a, const Detection &b) { return a.score > b.score; });
    if (found.size() > options.maxDetections)
        found.resize(options.maxDetections);
    return found;
}
