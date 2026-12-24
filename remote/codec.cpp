#include "codec.h"

#include <QtEndian>

#include <algorithm>

QJsonArray RemoteCodec::fromPoints(const QVector<QPointF> &points)
{
    QJsonArray out;
    for (const QPointF &p : points) {
        out.append(p.x());
        out.append(p.y());
    }
    return out;
}

QVector<QPointF> RemoteCodec::toPoints(const QJsonValue &json)
{
    const QJsonArray numbers = json.toArray();
    QVector<QPointF> out;
    out.reserve(numbers.size() / 2);
    for (qsizetype i = 0; i + 1 < numbers.size(); i += 2)
        out.append(QPointF(numbers.at(i).toDouble(), numbers.at(i + 1).toDouble()));
    return out;
}

QJsonArray RemoteCodec::fromRect(const QRectF &rect)
{
    return rect.isNull() ? QJsonArray() : QJsonArray{rect.x(), rect.y(), rect.width(), rect.height()};
}

QRectF RemoteCodec::toRect(const QJsonValue &json)
{
    const QJsonArray numbers = json.toArray();
    return numbers.size() == 4 ? QRectF(numbers.at(0).toDouble(), numbers.at(1).toDouble(), numbers.at(2).toDouble(), numbers.at(3).toDouble()) : QRectF();
}

QJsonArray RemoteCodec::fromRects(const QVector<QRectF> &rects)
{
    QJsonArray out;
    for (const QRectF &rect : rects)
        out.append(fromRect(rect));
    return out;
}

QVector<QRectF> RemoteCodec::toRects(const QJsonValue &json)
{
    QVector<QRectF> out;
    for (const QJsonValue &one : json.toArray())
        out.append(toRect(one));
    return out;
}

QJsonObject RemoteCodec::fromDetection(const Detection &d)
{
    QJsonObject out{{"box", fromRect(d.box)}, {"class", d.classIndex}, {"name", d.className}, {"score", double(d.score)}};
    if (!d.polygon.isEmpty())
        out.insert(QStringLiteral("polygon"), fromPoints(d.polygon));
    if (d.isTurned()) {
        out.insert(QStringLiteral("turned"), fromRect(d.turned));
        out.insert(QStringLiteral("rotation"), d.rotation);
    }
    if (!d.keypoints.isEmpty()) {
        out.insert(QStringLiteral("keypoints"), fromPoints(d.keypoints));
        QJsonArray scores;
        for (float score : d.keypointScores)
            scores.append(double(score));
        out.insert(QStringLiteral("keypoint_scores"), scores);
    }
    return out;
}

Detection RemoteCodec::toDetection(const QJsonObject &json)
{
    Detection d;
    d.box = toRect(json[QStringLiteral("box")]);
    d.classIndex = json[QStringLiteral("class")].toInt(-1);
    d.className = json[QStringLiteral("name")].toString();
    d.score = float(json[QStringLiteral("score")].toDouble());
    d.polygon = toPoints(json[QStringLiteral("polygon")]);
    d.turned = toRect(json[QStringLiteral("turned")]);
    d.rotation = json[QStringLiteral("rotation")].toDouble();
    d.keypoints = toPoints(json[QStringLiteral("keypoints")]);
    for (const QJsonValue &score : json[QStringLiteral("keypoint_scores")].toArray())
        d.keypointScores.append(float(score.toDouble()));
    return d;
}

QJsonObject RemoteCodec::fromOptions(const DetectorOptions &options)
{
    QJsonArray filter;
    QList<int> classes(options.classFilter.cbegin(), options.classFilter.cend());
    std::sort(classes.begin(), classes.end());
    for (int one : std::as_const(classes))
        filter.append(one);
    QJsonArray examples;
    for (const DetectionExample &one : options.examples) {
        examples.append(QJsonObject{{"box", fromRect(one.box)}, {"others", fromRects(one.others)}, {"class", one.classIndex},
                                    {"name", one.className}, {"counter", one.counter}});
    }
    return {{"confidence", double(options.confidenceThreshold)}, {"nms", double(options.nmsThreshold)}, {"most", options.maxDetections},
            {"epsilon", options.polygonEpsilon}, {"classes", filter}, {"phrases", QJsonArray::fromStringList(options.phrases)}, {"examples", examples}};
}

DetectorOptions RemoteCodec::toOptions(const QJsonObject &json)
{
    DetectorOptions options;
    options.confidenceThreshold = float(json[QStringLiteral("confidence")].toDouble(options.confidenceThreshold));
    options.nmsThreshold = float(json[QStringLiteral("nms")].toDouble(options.nmsThreshold));
    options.maxDetections = json[QStringLiteral("most")].toInt(options.maxDetections);
    options.polygonEpsilon = json[QStringLiteral("epsilon")].toDouble(options.polygonEpsilon);
    for (const QJsonValue &one : json[QStringLiteral("classes")].toArray())
        options.classFilter.insert(one.toInt());
    for (const QJsonValue &one : json[QStringLiteral("phrases")].toArray())
        options.phrases.append(one.toString());
    for (const QJsonValue &value : json[QStringLiteral("examples")].toArray()) {
        const QJsonObject one = value.toObject();
        DetectionExample example;
        example.box = toRect(one[QStringLiteral("box")]);
        example.others = toRects(one[QStringLiteral("others")]);
        example.classIndex = one[QStringLiteral("class")].toInt();
        example.className = one[QStringLiteral("name")].toString();
        example.counter = one[QStringLiteral("counter")].toBool();
        options.examples.append(example);
    }
    return options;
}

QJsonObject RemoteCodec::fromPrompt(const SamSegmenter::Prompt &prompt)
{
    return {{"in", fromPoints(prompt.positivePoints)}, {"out", fromPoints(prompt.negativePoints)}, {"box", prompt.box.isValid() ? fromRect(prompt.box) : QJsonArray()}};
}

SamSegmenter::Prompt RemoteCodec::toPrompt(const QJsonObject &json)
{
    SamSegmenter::Prompt prompt;
    prompt.positivePoints = toPoints(json[QStringLiteral("in")]);
    prompt.negativePoints = toPoints(json[QStringLiteral("out")]);
    prompt.box = toRect(json[QStringLiteral("box")]);
    return prompt;
}

QJsonObject RemoteCodec::fromResult(const std::optional<SamSegmenter::Result> &result)
{
    if (!result)
        return {{"none", true}};
    return {{"polygon", fromPoints(result->polygon)}, {"box", fromRect(result->box)}, {"score", double(result->score)}};
}

std::optional<SamSegmenter::Result> RemoteCodec::toResult(const QJsonObject &json)
{
    if (json[QStringLiteral("none")].toBool())
        return std::nullopt;
    SamSegmenter::Result result;
    result.polygon = toPoints(json[QStringLiteral("polygon")]);
    result.box = toRect(json[QStringLiteral("box")]);
    result.score = float(json[QStringLiteral("score")].toDouble());
    return result;
}

QJsonObject RemoteCodec::fromOutcome(const SamVideo::Outcome &outcome)
{
    return {{"outline", fromPoints(outcome.outline)}, {"box", fromRect(outcome.box)}, {"sure", double(outcome.sure)}, {"visible", outcome.visible}};
}

SamVideo::Outcome RemoteCodec::toOutcome(const QJsonObject &json)
{
    SamVideo::Outcome outcome;
    outcome.outline = toPoints(json[QStringLiteral("outline")]);
    outcome.box = toRect(json[QStringLiteral("box")]);
    outcome.sure = float(json[QStringLiteral("sure")].toDouble());
    outcome.visible = json[QStringLiteral("visible")].toBool();
    return outcome;
}

QByteArray RemoteCodec::fromFloats(const QVector<float> &values)
{
    QByteArray out(values.size() * 4, Qt::Uninitialized);
    for (qsizetype i = 0; i < values.size(); ++i)
        qToLittleEndian(values.at(i), out.data() + i * 4);
    return out;
}

QVector<float> RemoteCodec::toFloats(const QByteArray &bytes)
{
    QVector<float> out(bytes.size() / 4);
    for (qsizetype i = 0; i < out.size(); ++i)
        out[i] = qFromLittleEndian<float>(bytes.constData() + i * 4);
    return out;
}
