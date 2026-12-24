#ifndef REMOTECODEC_H
#define REMOTECODEC_H

#include "../ai/detector.h"
#include "../ai/samsegmenter.h"
#include "../ai/samvideo.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointF>
#include <QRectF>
#include <QVector>

// What models take and give, as JSON. Every number comes out as it went in: JSON writes as
// many digits as it takes to read the same number again.
namespace RemoteCodec {

QJsonArray fromPoints(const QVector<QPointF> &points);
QVector<QPointF> toPoints(const QJsonValue &json);
QJsonArray fromRect(const QRectF &rect);                // empty for none
QRectF toRect(const QJsonValue &json);
QJsonArray fromRects(const QVector<QRectF> &rects);
QVector<QRectF> toRects(const QJsonValue &json);

QJsonObject fromDetection(const Detection &detection);
Detection toDetection(const QJsonObject &json);
// Without the images of examples, which go beside it.
QJsonObject fromOptions(const DetectorOptions &options);
DetectorOptions toOptions(const QJsonObject &json);

QJsonObject fromPrompt(const SamSegmenter::Prompt &prompt);
SamSegmenter::Prompt toPrompt(const QJsonObject &json);
QJsonObject fromResult(const std::optional<SamSegmenter::Result> &result);
std::optional<SamSegmenter::Result> toResult(const QJsonObject &json);
QJsonObject fromOutcome(const SamVideo::Outcome &outcome);
SamVideo::Outcome toOutcome(const QJsonObject &json);

QByteArray fromFloats(const QVector<float> &values);
QVector<float> toFloats(const QByteArray &bytes);

} // namespace RemoteCodec

#endif // REMOTECODEC_H
