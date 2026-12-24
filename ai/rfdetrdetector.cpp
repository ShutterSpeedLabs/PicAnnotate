#include "rfdetrdetector.h"

#include "imageblob.h"
#include "maskoutline.h"

#include <QObject>
#include <QSet>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

namespace {

float sigmoid(float value)
{
    return 1.0f / (1.0f + std::exp(-std::clamp(value, -60.0f, 60.0f)));
}

double overlap(const QRectF &a, const QRectF &b)
{
    const QRectF both = a.intersected(b);
    if (both.width() <= 0.0 || both.height() <= 0.0)
        return 0.0;
    const double shared = both.width() * both.height();
    return shared / (a.width() * a.height() + b.width() * b.height() - shared);
}

// How sure the points are, as RF-DETR's own code puts it together with the object's score:
// the wider the places a point may be at, the less the object counts.
float withPoints(float score, const float *points, int count, int depth)
{
    constexpr float kWeight = 0.2f;
    if (depth < 7 || count == 0)
        return score;
    double sum = 0.0, weights = 0.0;
    for (int i = 0; i < count; ++i) {
        const float *p = points + i * depth;
        const double first = std::exp(-2.0 * double(p[4])), second = std::exp(-2.0 * double(p[6]));
        const double trace = first + second + double(p[5]) * double(p[5]) * first * second;
        const double weight = double(sigmoid(p[2]));
        sum += weight * trace;
        weights += weight;
    }
    if (weights <= 0.0 || sum <= 0.0)
        return score;
    return sigmoid(float(std::log(std::max(1e-12, double(score))) - double(kWeight) * std::log(sum / weights)));
}

} // namespace

bool RfDetrDetector::load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error)
{
    m_session.unload();
    m_session.setComparison([](const QVector<Tensor> &card, const QVector<Tensor> &processor) {
        // Their order hangs on the last digits: what is found has to agree.
        return card.size() >= 2 && processor.size() >= 2 && OnnxSession::sameObjects(card.at(1), card.at(0), processor.at(1), processor.at(0));
    });
    if (!m_session.load(modelPath, m_provider, error))
        return false;
    const QStringList outputs = m_session.outputNames();
    const bool converted = outputs.contains(QLatin1String("pred_boxes"));
    m_boxes = converted ? QStringLiteral("pred_boxes") : QStringLiteral("dets");
    m_labels = converted ? QStringLiteral("logits") : QStringLiteral("labels");
    if (!outputs.contains(m_boxes) || !outputs.contains(m_labels) || m_session.inputNames().isEmpty()) {
        if (error)
            *error = QObject::tr("%1 is not an export of RF-DETR: it has the outputs %2.").arg(spec.displayName, outputs.join(QStringLiteral(", ")));
        m_session.unload();
        return false;
    }
    m_input = m_session.inputNames().first();
    m_masks = outputs.contains(QLatin1String("masks")) ? QStringLiteral("masks") : QString();
    m_keypoints = outputs.contains(QLatin1String("keypoints")) ? QStringLiteral("keypoints") : QString();
    // The file itself knows its size best.
    const QVector<qint64> shape = m_session.inputShapes().value(0);
    if (shape.size() == 4 && shape.at(2) > 0 && shape.at(3) > 0)
        m_inputSize = cv::Size(int(shape.at(3)), int(shape.at(2)));
    else if (spec.inputSize.isValid())
        m_inputSize = cv::Size(spec.inputSize.width(), spec.inputSize.height());
    m_layout.classNames = classNames;
    m_layout.pointsOfClass = spec.pointsOfClass;
    m_layout.turned = spec.turnedBoxes;
    m_layout.places.clear();
    if (spec.labelSetId == QLatin1String("coco80")) {
        // COCO numbers its 80 classes 1 to 90; these were given up on the way.
        static const QSet<int> kGone{12, 26, 29, 30, 45, 66, 68, 69, 71, 83};
        for (int id = 1; id <= 90; ++id) {
            if (!kGone.contains(id))
                m_layout.places.append(id);
        }
    }
    return true;
}

QVector<Detection> RfDetrDetector::detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error)
{
    if (bgrImage.empty()) {
        if (error)
            *error = QObject::tr("The frame could not be decoded.");
        return {};
    }
    // Without averaging, unlike the others here: the network is trained on images made
    // smaller this way.
    cv::Mat resized;
    cv::resize(bgrImage, resized, m_inputSize, 0, 0, cv::INTER_LINEAR);
    const Tensor pixels = ImageBlob::toNchwFloat(resized, /*swapRedBlue=*/true, 255.0, cv::Scalar(0.485, 0.456, 0.406), cv::Scalar(0.229, 0.224, 0.225));
    QStringList wanted{m_boxes, m_labels};
    if (!m_masks.isEmpty())
        wanted << m_masks;
    if (!m_keypoints.isEmpty())
        wanted << m_keypoints;
    QVector<Tensor> outputs;
    if (!m_session.run({{m_input, pixels}}, wanted, &outputs, error))
        return {};
    const Tensor &boxes = outputs.at(0), &logits = outputs.at(1);
    if (logits.rank() != 3 || boxes.rank() != 3 || boxes.dim(2) != 4 || logits.dim(1) != boxes.dim(1)) {
        if (error)
            *error = QObject::tr("The detector gave an answer of an unknown shape.");
        return {};
    }
    const Tensor *masks = m_masks.isEmpty() ? nullptr : &outputs.at(2);
    const Tensor *points = m_keypoints.isEmpty() ? nullptr : &outputs.at(m_masks.isEmpty() ? 2 : 3);
    return decode(boxes, logits, masks, points, bgrImage.size(), m_layout, options);
}

QVector<Detection> RfDetrDetector::decode(const Tensor &boxes, const Tensor &logits, const Tensor *masks, const Tensor *keypoints,
                                          const cv::Size &image, const Layout &layout, const DetectorOptions &options)
{
    struct Candidate
    {
        float score;
        int query;
        int classIndex;
    };
    const int count = int(logits.dim(1)), entries = int(logits.dim(2));
    // One slot more than there are classes is that of "nothing". Without names all count.
    const bool places = !layout.places.isEmpty() && layout.places.last() < entries;
    const int classes = places ? int(std::min(layout.places.size(), layout.classNames.size()))
                        : layout.classNames.isEmpty() ? entries : std::min<int>(entries, int(layout.classNames.size()));
    int most = 0;
    for (int points : layout.pointsOfClass)
        most = std::max(most, points);
    const int depth = keypoints && keypoints->rank() == 4 ? int(keypoints->dim(3)) : 0;
    const int pointSlots = depth > 0 ? int(keypoints->dim(2)) : 0;

    QVector<Candidate> candidates;
    for (int i = 0; i < count; ++i) {
        const float *row = logits.f32.data() + size_t(i) * entries;
        for (int c = 0; c < classes; ++c) {
            if (!options.classFilter.isEmpty() && !options.classFilter.contains(c))
                continue;
            float score = sigmoid(row[places ? layout.places.at(c) : c]);
            const int points = layout.pointsOfClass.value(c);
            if (points > 0 && depth >= 7 && (c + 1) * most <= pointSlots)
                score = withPoints(score, keypoints->f32.data() + (size_t(i) * pointSlots + size_t(c) * most) * depth, points, depth);
            if (score >= options.confidenceThreshold)
                candidates.append({score, i, c});
        }
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) { return a.score > b.score; });

    QVector<Detection> found;
    for (const Candidate &one : std::as_const(candidates)) {
        if (found.size() >= options.maxDetections)
            break;
        Detection detection;
        detection.box = boxFrom(boxes.f32.data() + size_t(one.query) * 4, image);
        if (detection.box.width() < 1.0 || detection.box.height() < 1.0)
            continue;
        // One object is one thing: a second class for the same box is left out, and so is
        // the same thing found by two queries.
        if (std::any_of(found.cbegin(), found.cend(), [&](const Detection &other) {
                return overlap(other.box, detection.box) > (other.classIndex == one.classIndex ? 0.8 : 0.95);
            }))
            continue;
        detection.classIndex = one.classIndex;
        detection.className = layout.classNames.value(one.classIndex, QStringLiteral("class %1").arg(one.classIndex));
        detection.score = one.score;
        if (masks && masks->rank() == 4) {
            const int h = int(masks->dim(2)), w = int(masks->dim(3));
            const cv::Mat grid(h, w, CV_32F, const_cast<float *>(masks->f32.data() + size_t(one.query) * size_t(h) * size_t(w)));
            const auto outline = MaskOutline::of(grid, QSize(image.width, image.height), options.polygonEpsilon);
            if (outline && layout.turned) {
                std::vector<cv::Point2f> ring;
                for (const QPointF &point : outline->outline)
                    ring.emplace_back(float(point.x()), float(point.y()));
                if (ring.size() >= 3) {
                    const cv::RotatedRect turned = cv::minAreaRect(ring);
                    detection.setTurned(QPointF(double(turned.center.x), double(turned.center.y)), QSizeF(double(turned.size.width), double(turned.size.height)),
                                        double(turned.angle));
                }
            } else if (outline) {
                detection.polygon = outline->outline;
            }
        }
        const int points = layout.pointsOfClass.value(one.classIndex);
        if (depth >= 3 && points > 0 && (one.classIndex + 1) * most <= pointSlots) {
            const float *p = keypoints->f32.data() + (size_t(one.query) * pointSlots + size_t(one.classIndex) * most) * depth;
            for (int i = 0; i < points; ++i, p += depth) {
                detection.keypoints.append(QPointF(std::clamp(double(p[0]), 0.0, 1.0) * image.width, std::clamp(double(p[1]), 0.0, 1.0) * image.height));
                detection.keypointScores.append(sigmoid(p[2]));
            }
        }
        found.append(detection);
    }
    return found;
}
