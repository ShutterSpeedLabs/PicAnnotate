#include "sam3detector.h"

#include "bundledmodels.h"
#include "imageblob.h"
#include "maskoutline.h"

#include <QDir>
#include <QFileInfo>
#include <QObject>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kSide = 1008;
constexpr int kPieces = 32;

float sigmoid(float x)
{
    return 1.0f / (1.0f + std::exp(-x));
}

double overlap(const QRectF &a, const QRectF &b)
{
    const QRectF both = a.intersected(b);
    const double shared = both.isValid() ? both.width() * both.height() : 0.0;
    return shared / std::max(1.0, a.width() * a.height() + b.width() * b.height() - shared);
}

// What a card found, against what the processor found: only what counts as found.
bool sameFinds(const QVector<Tensor> &card, const QVector<Tensor> &processor)
{
    if (card.size() != 4 || processor.size() != 4)
        return false;
    const QSize image(1000, 1000);
    constexpr float kSure = 0.4f, kUnsure = 0.25f;
    const auto covers = [&](const QVector<Tensor> &a, const QVector<Tensor> &b) {
        const QVector<Detection> sure = Sam3Detector::read(a.at(0), a.at(1), a.at(2), a.at(3), image, kSure, 0.01);
        const QVector<Detection> other = Sam3Detector::read(b.at(0), b.at(1), b.at(2), b.at(3), image, kUnsure, 0.01);
        return std::all_of(sure.cbegin(), sure.cend(), [&](const Detection &one) {
            return std::any_of(other.cbegin(), other.cend(), [&](const Detection &that) {
                return overlap(one.box, that.box) > 0.9 && std::fabs(one.score - that.score) < 0.12f;
            });
        });
    };
    return card.at(0).shape == processor.at(0).shape && std::fabs(sigmoid(card.at(2).f32.at(0)) - sigmoid(processor.at(2).f32.at(0))) < 0.1f
           && covers(card, processor) && covers(processor, card);
}

} // namespace

bool Sam3Detector::load(const ModelSpec &spec, const QString &modelPath, const QStringList &, QString *error)
{
    m_phrases.clear();
    for (OnnxSession *one : {&m_vision, &m_text, &m_detector})
        one->unload();   // a file may have been replaced in place
    const QDir folder = QFileInfo(modelPath).dir();
    const auto encoders = [](const QVector<Tensor> &card, const QVector<Tensor> &processor) {
        return OnnxSession::closeOverall(card, processor, 0.08);   // half precision is off by three hundredths
    };
    m_vision.setComparison(encoders);
    m_text.setComparison(encoders);
    m_detector.setComparison(sameFinds);
    QString text;
    for (const char *name : {"text_fp16.onnx", "text_encoder_int4.onnx", "text_encoder.onnx"}) {
        if (text.isEmpty() && folder.exists(QLatin1String(name)))
            text = folder.filePath(QLatin1String(name));
    }
    if (text.isEmpty()) {
        if (error)
            *error = QObject::tr("%1 lacks its part that reads words. Download it again.").arg(spec.displayName);
        return false;
    }
    // The words are cut up as for CLIP, whose lists are built in.
    QString words = folder.exists(QStringLiteral("vocab.json")) ? folder.path() : BundledModels::directory();
    if (!m_words.load(QDir(words).filePath(QStringLiteral("vocab.json")), QDir(words).filePath(QStringLiteral("merges.txt")), error))
        return false;
    if (!m_vision.load(modelPath, m_provider, error) || !m_text.load(text, m_provider, error)
        || !m_detector.load(folder.filePath(QStringLiteral("detector.onnx")), m_provider, error)) {
        for (OnnxSession *one : {&m_vision, &m_text, &m_detector})
            one->unload();
        return false;
    }
    if (!m_detector.inputNames().contains(QLatin1String("features_288"))
        || !m_detector.outputNames().contains(QLatin1String("presence_logits"))) {
        if (error)
            *error = QObject::tr("%1 is not a SAM 3 as this program knows it.").arg(spec.displayName);
        return false;
    }
    return true;
}

bool Sam3Detector::textOf(const QString &phrase, Tensor *features, Tensor *mask, QString *error)
{
    const auto known = m_phrases.constFind(phrase);
    if (known != m_phrases.constEnd()) {
        *features = known->first;
        *mask = known->second;
        return true;
    }
    QVector<qint64> ids = m_words.encode(phrase, kPieces);
    const QVector<qint64> real = m_words.attentionMask(ids);
    // Filled up with the sign for the end, which is what this model saw in training.
    const qint64 end = ids.at(std::max(1, int(std::count(real.cbegin(), real.cend(), 1))) - 1);
    for (int i = 0; i < kPieces; ++i) {
        if (real.at(i) == 0)
            ids[i] = end;
    }
    *mask = Tensor::fromInt64s({1, kPieces}, std::vector<qint64>(real.cbegin(), real.cend()));
    QVector<Tensor> out;
    if (!m_text.run({{QStringLiteral("input_ids"), Tensor::fromInt64s({1, kPieces}, std::vector<qint64>(ids.cbegin(), ids.cend()))},
                     {QStringLiteral("attention_mask"), *mask}},
                    {QStringLiteral("text_features")}, &out, error))
        return false;
    *features = out.first();
    if (m_phrases.size() > 500)
        m_phrases.clear();
    m_phrases.insert(phrase, {*features, *mask});
    return true;
}

QVector<Detection> Sam3Detector::read(const Tensor &logits, const Tensor &boxes, const Tensor &presence, const Tensor &masks,
                                      const QSize &image, float threshold, double polygonEpsilon)
{
    QVector<Detection> found;
    const int count = int(logits.f32.size());
    if (boxes.f32.size() != size_t(count) * 4 || presence.f32.empty() || masks.rank() != 4 || masks.dim(1) != count)
        return found;
    const float there = sigmoid(presence.f32.front());
    const int height = int(masks.dim(2)), width = int(masks.dim(3));
    for (int i = 0; i < count; ++i) {
        Detection one;
        one.score = sigmoid(logits.f32[size_t(i)]) * there;
        if (!(one.score >= threshold))
            continue;
        const float *box = boxes.f32.data() + size_t(i) * 4;   // left, top, right, bottom as parts of the image
        const auto along = [](float part, int size) { return std::clamp(double(part), 0.0, 1.0) * size; };
        one.box = QRectF(QPointF(along(box[0], image.width()), along(box[1], image.height())),
                         QPointF(along(box[2], image.width()), along(box[3], image.height())));
        if (one.box.width() < 1.0 || one.box.height() < 1.0)
            continue;
        const cv::Mat mask(height, width, CV_32F, const_cast<float *>(masks.f32.data() + size_t(i) * size_t(width) * size_t(height)));
        // Where the outline does not fit the box, the box is what counts.
        if (const auto outline = MaskOutline::of(mask, image, polygonEpsilon); outline && overlap(outline->box, one.box) > 0.5)
            one.polygon = outline->outline;
        found.append(one);
    }
    std::sort(found.begin(), found.end(), [](const Detection &a, const Detection &b) { return a.score > b.score; });
    return found;
}

QVector<Detection> Sam3Detector::detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error)
{
    if (bgrImage.empty()) {
        if (error)
            *error = QObject::tr("The frame could not be decoded.");
        return {};
    }
    if (options.phrases.isEmpty()) {
        if (error)
            *error = QObject::tr("Write what to look for first, such as \"forklift, yellow helmet\".");
        return {};
    }
    cv::Mat stretched;
    const bool smaller = bgrImage.cols > kSide && bgrImage.rows > kSide;
    cv::resize(bgrImage, stretched, cv::Size(kSide, kSide), 0, 0, smaller ? cv::INTER_AREA : cv::INTER_LINEAR);
    const cv::Scalar half(0.5, 0.5, 0.5);
    // The two exports name the same three maps differently.
    const bool full = m_vision.outputNames().contains(QLatin1String("features_288"));
    const QStringList names = full ? QStringList{"features_288", "features_144", "features_72"}
                                   : QStringList{"fpn_hidden_state_0", "fpn_hidden_state_1", "fpn_hidden_state_2"};
    QVector<Tensor> seen;
    if (!m_vision.run({{QStringLiteral("pixel_values"), ImageBlob::toNchwFloat(stretched, /*swapRedBlue=*/true, 255.0, half, half)}}, names,
                      &seen, error))
        return {};

    QVector<Detection> found;
    for (int k = 0; k < options.phrases.size(); ++k) {
        Tensor features, mask;
        if (options.phrases.at(k).trimmed().isEmpty())
            continue;
        if (!textOf(options.phrases.at(k).trimmed(), &features, &mask, error))
            return {};
        QVector<Tensor> out;
        if (!m_detector.run({{QStringLiteral("features_288"), seen.at(0)},
                             {QStringLiteral("features_144"), seen.at(1)},
                             {QStringLiteral("features_72"), seen.at(2)},
                             {QStringLiteral("text_features"), features},
                             {QStringLiteral("text_mask"), mask}},
                            {QStringLiteral("pred_logits"), QStringLiteral("pred_boxes"), QStringLiteral("presence_logits"),
                             QStringLiteral("pred_masks")},
                            &out, error))
            return {};
        for (Detection one : read(out.at(0), out.at(1), out.at(2), out.at(3), QSize(bgrImage.cols, bgrImage.rows),
                                  options.confidenceThreshold, options.polygonEpsilon)) {
            one.classIndex = k;
            one.className = options.phrases.at(k);
            found.append(one);
        }
    }
    // One object under two phrases that fit it both, or twice under one: the better stays.
    std::sort(found.begin(), found.end(), [](const Detection &a, const Detection &b) { return a.score > b.score; });
    QVector<Detection> kept;
    for (const Detection &one : std::as_const(found)) {
        const bool twice = std::any_of(kept.cbegin(), kept.cend(), [&](const Detection &other) {
            return overlap(one.box, other.box) > (other.classIndex == one.classIndex ? 0.7 : 0.85);
        });
        if (!twice && kept.size() < options.maxDetections)
            kept.append(one);
    }
    return kept;
}
