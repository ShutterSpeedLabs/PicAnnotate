#include "exampledetector.h"

#include "imageblob.h"
#include "onnxpatch.h"

#include <QCryptographicHash>
#include <QHash>
#include <QObject>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace {

// Names of values inside the export of Xenova/owlv2-base-patch16-ensemble.
constexpr const char *kDirections = "/class_head/Div_output_0";
constexpr const char *kBoxes = "pred_boxes";
constexpr int kAsBackground = 20;   // the places most alike that are taken for the background's best

double overlap(const QRectF &a, const QRectF &b)
{
    const QRectF both = a.intersected(b);
    if (both.width() <= 0.0 || both.height() <= 0.0)
        return 0.0;
    const double shared = both.width() * both.height();
    return shared / (a.width() * a.height() + b.width() * b.height() - shared);
}

float dot(const float *a, const float *b, int length)
{
    float sum = 0.0f;
    for (int i = 0; i < length; ++i)
        sum += a[i] * b[i];
    return sum;
}

} // namespace

bool ExampleDetector::load(const ModelSpec &spec, const QString &modelPath, const QStringList &, QString *error)
{
    m_queries.clear();
    m_queriesKey.clear();
    m_side = spec.inputSize.isValid() ? spec.inputSize.width() : 960;
    m_session.setPatch([](const QByteArray &model, QString *why) {
        return OnnxPatch::withOutputs(model, {QLatin1String(kDirections)}, why);
    });
    // The answers of card and processor are compared as directions and boxes, all places
    // together: single places on plain background may turn a little.
    m_session.setComparison([](const QVector<Tensor> &card, const QVector<Tensor> &processor) {
        return OnnxSession::closeOverall(card, processor, 0.1);
    });
    if (!m_session.load(modelPath, m_provider, error))
        return false;
    for (const char *name : {"pixel_values", "input_ids", "attention_mask"}) {
        if (!m_session.inputNames().contains(QLatin1String(name))) {
            if (error)
                *error = QObject::tr("%1 is not an export of OWLv2: it has no input %2.").arg(spec.displayName, QLatin1String(name));
            m_session.unload();
            return false;
        }
    }
    return true;
}

bool ExampleDetector::look(const cv::Mat &bgrImage, Seen *seen, QString *error)
{
    if (bgrImage.empty()) {
        if (error)
            *error = QObject::tr("The frame could not be decoded.");
        return false;
    }
    // Scaled down first and then set into the square: the same picture as the other way
    // round, without a square of a large photograph in memory.
    const int longest = std::max(bgrImage.cols, bgrImage.rows);
    const double scale = double(m_side) / longest;
    const cv::Size size(std::max(1, int(std::lround(bgrImage.cols * scale))), std::max(1, int(std::lround(bgrImage.rows * scale))));
    cv::Mat resized, square(m_side, m_side, CV_8UC3, cv::Scalar(128, 128, 128));
    cv::resize(bgrImage, resized, size, 0, 0, scale < 1.0 ? cv::INTER_AREA : cv::INTER_LINEAR);
    resized.copyTo(square(cv::Rect(0, 0, std::min(m_side, size.width), std::min(m_side, size.height))));
    const Tensor pixels = ImageBlob::toNchwFloat(square, /*swapRedBlue=*/true, 255.0, cv::Scalar(0.48145466, 0.4578275, 0.40821073),
                                                 cv::Scalar(0.26862954, 0.26130258, 0.27577711));
    // The text half wants something too; nobody reads what it says.
    const Tensor words = Tensor::fromInt64s({1, 16}, std::vector<qint64>(16, 1));
    QVector<Tensor> outputs;
    if (!m_session.run({{QStringLiteral("pixel_values"), pixels}, {QStringLiteral("input_ids"), words}, {QStringLiteral("attention_mask"), words}},
                       {QLatin1String(kDirections), QLatin1String(kBoxes)}, &outputs, error))
        return false;
    const Tensor &directions = outputs.at(0);
    const Tensor &boxes = outputs.at(1);
    if (directions.rank() != 3 || boxes.rank() != 3 || boxes.dim(2) != 4 || directions.dim(1) != boxes.dim(1)) {
        if (error)
            *error = QObject::tr("The detector gave an answer of an unknown shape.");
        return false;
    }
    seen->places = int(directions.dim(1));
    seen->length = int(directions.dim(2));
    seen->directions = directions.f32;
    seen->boxes.clear();
    seen->boxes.reserve(seen->places);
    const QRectF whole(0, 0, bgrImage.cols, bgrImage.rows);
    for (int i = 0; i < seen->places; ++i) {
        float *direction = seen->directions.data() + size_t(i) * size_t(seen->length);
        const float length = std::sqrt(std::max(1e-12f, dot(direction, direction, seen->length)));
        for (int k = 0; k < seen->length; ++k)
            direction[k] /= length;
        const float *box = boxes.f32.data() + size_t(i) * 4;
        const QRectF place((double(box[0]) - double(box[2]) / 2) * longest, (double(box[1]) - double(box[3]) / 2) * longest,
                           double(box[2]) * longest, double(box[3]) * longest);
        seen->boxes.append(place.intersected(whole));
    }
    return true;
}

ExampleDetector::Query ExampleDetector::queryFrom(const Seen &seen, const QRectF &box, const QVector<QRectF> &others)
{
    QVector<double> fits(seen.places);
    double best = 0.0;
    std::vector<bool> background(size_t(seen.places), true);
    for (int i = 0; i < seen.places; ++i) {
        fits[i] = overlap(seen.boxes.at(i), box);
        best = std::max(best, fits.at(i));
        background[size_t(i)] = fits.at(i) <= 0.3 && std::none_of(others.begin(), others.end(), [&](const QRectF &other) {
            return overlap(seen.boxes.at(i), other) > 0.3;
        });
    }
    // Small and odd examples have no box that fits them well: the best ones there are, then.
    const double least = best >= 0.5 ? std::max(0.5, 0.75 * best) : 0.9 * best;
    Query query;
    query.background = 2.0f;
    std::vector<float> alike;
    for (int place = 0; place < seen.places; ++place) {
        if (fits.at(place) < least || fits.at(place) <= 0.0)
            continue;
        alike.clear();
        for (int i = 0; i < seen.places; ++i) {
            if (background[size_t(i)])
                alike.push_back(dot(seen.of(i), seen.of(place), seen.length));
        }
        const size_t count = std::min<size_t>(kAsBackground, alike.size());
        float mean = 0.0f;
        if (count > 0) {
            std::partial_sort(alike.begin(), alike.begin() + qsizetype(count), alike.end(), std::greater<float>());
            mean = std::accumulate(alike.begin(), alike.begin() + qsizetype(count), 0.0f) / float(count);
        }
        if (mean < query.background) {
            query.background = mean;
            query.direction.assign(seen.of(place), seen.of(place) + seen.length);
        }
    }
    return query;
}

QVector<ExampleDetector::Query> ExampleDetector::bestOf(QVector<Query> queries)
{
    QHash<int, float> best;
    for (const Query &query : std::as_const(queries)) {
        if (!query.counter && !query.direction.empty())
            best[query.classIndex] = std::max(best.value(query.classIndex, 0.0f), query.standsOut());
    }
    queries.removeIf([&best](const Query &query) {
        return query.direction.empty() || (!query.counter && query.standsOut() < 0.7f * best.value(query.classIndex));
    });
    return queries;
}

QVector<Detection> ExampleDetector::compare(const Seen &seen, const QVector<Query> &queries, const DetectorOptions &options)
{
    QVector<Detection> found;
    for (int i = 0; i < seen.places; ++i) {
        const QRectF &box = seen.boxes.at(i);
        if (box.width() < 1.0 || box.height() < 1.0)
            continue;
        Detection one;
        float unlike = 0.0f;
        one.score = 0.0f;
        for (const Query &query : queries) {
            if (int(query.direction.size()) != seen.length)
                continue;
            const float alike = (dot(seen.of(i), query.direction.data(), seen.length) - query.background) / std::max(0.02f, query.standsOut());
            if (query.counter) {
                unlike = std::max(unlike, alike);
            } else if (alike > one.score) {
                one.score = std::min(1.0f, alike);
                one.classIndex = query.classIndex;
                one.className = query.className;
            }
        }
        if (one.score < options.confidenceThreshold || one.score <= 0.0f || unlike >= one.score)
            continue;
        one.box = box;
        found.append(one);
    }
    std::sort(found.begin(), found.end(), [](const Detection &a, const Detection &b) { return a.score > b.score; });
    QVector<Detection> kept;
    for (const Detection &one : std::as_const(found)) {
        const bool twice = std::any_of(kept.cbegin(), kept.cend(), [&one](const Detection &other) { return overlap(one.box, other.box) > 0.4; });
        if (!twice && kept.size() < options.maxDetections)
            kept.append(one);
    }
    return kept;
}

QVector<Detection> ExampleDetector::detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error)
{
    const bool some = std::any_of(options.examples.begin(), options.examples.end(), [](const DetectionExample &one) { return !one.counter; });
    if (!some) {
        if (error)
            *error = QObject::tr("Show an example first: select an object on the image.");
        return {};
    }
    QCryptographicHash hash(QCryptographicHash::Md5);
    for (const DetectionExample &one : options.examples) {
        hash.addData(QStringLiteral("%1 %2 %3 %4 %5 %6 %7 %8 %9\n").arg(quintptr(one.image.data)).arg(one.image.cols).arg(one.box.x()).arg(one.box.y())
                         .arg(one.box.width()).arg(one.box.height()).arg(one.classIndex).arg(int(one.counter)).arg(one.others.size()).toUtf8());
        hash.addData(one.className.toUtf8());
    }
    const QString key = QString::fromLatin1(hash.result().toHex());
    if (key != m_queriesKey) {
        QVector<Query> queries;
        Seen seen;
        const uchar *lookedAt = nullptr;
        for (const DetectionExample &one : options.examples) {
            // Several examples are often on one image.
            if (one.image.data != lookedAt || seen.places == 0) {
                if (!look(one.image, &seen, error))
                    return {};
                lookedAt = one.image.data;
            }
            Query query = queryFrom(seen, one.box, one.others);
            query.classIndex = one.classIndex;
            query.className = one.className;
            query.counter = one.counter;
            queries.append(query);
        }
        m_queries = bestOf(queries);
        m_queriesKey = key;
    }
    m_warning.clear();
    const bool good = std::any_of(m_queries.cbegin(), m_queries.cend(), [](const Query &one) { return !one.counter && one.standsOut() >= kStandsOut; });
    if (!good)
        m_warning = QObject::tr("The example hardly stands out from what is around it, so much of what is found will be wrong. "
                                "A larger one, seen whole, works better.");
    Seen seen;
    if (!look(bgrImage, &seen, error))
        return {};
    return compare(seen, m_queries, options);
}
