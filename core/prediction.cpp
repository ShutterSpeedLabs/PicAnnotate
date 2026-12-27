#include "prediction.h"

#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>
#include <cmath>

namespace {

// To a hundredth of a pixel: a batch run makes hundreds of thousands of numbers.
double rounded(double value)
{
    return std::round(value * 100.0) / 100.0;
}

} // namespace

AnnoShape Prediction::toShape(int resolvedLabelId) const
{
    AnnoShape shape = hasPolygon()   ? AnnoShape::makePolygon(points, resolvedLabelId)
                      : isSkeleton() ? AnnoShape::makeSkeleton(points, resolvedLabelId, visibility)
                                     : AnnoShape::makeRect(box, resolvedLabelId);
    if (type == ShapeType::Rect && std::abs(rotation) > 0.05 && points.size() == 2) {
        shape = AnnoShape::makeRect(QRectF(points.at(0), points.at(1)).normalized(), resolvedLabelId);
        shape.setRotation(rotation);
    }

    shape.setSource(ShapeSource::Predicted);
    shape.setAttribute(QLatin1String(kConfidenceAttribute), static_cast<double>(score));
    if (!modelId.isEmpty())
        shape.setAttribute(QLatin1String(kModelAttribute), modelId);

    // Keep what the model called it even after the shape is bound to a project
    // class. The two can legitimately differ once someone renames a class, and
    // the original is the only record of what the model actually said.
    if (!modelClassName.isEmpty())
        shape.setAttribute(QStringLiteral("modelClass"), modelClassName);

    return shape;
}

QVector<QPointF> Prediction::turnedCorners() const
{
    if (type != ShapeType::Rect || std::abs(rotation) <= 0.05 || points.size() != 2)
        return {};
    AnnoShape shape = AnnoShape::makeRect(QRectF(points.at(0), points.at(1)).normalized(), -1);
    shape.setRotation(rotation);
    return shape.rotatedRectCorners();
}

QJsonObject Prediction::toJson() const
{
    QJsonObject json{{"class", modelClassName},
                     {"score", std::round(double(score) * 10000.0) / 10000.0},
                     {"box", QJsonArray{rounded(box.x()), rounded(box.y()), rounded(box.width()), rounded(box.height())}}};
    if (modelClassIndex >= 0)
        json["index"] = modelClassIndex;
    if (!modelId.isEmpty())
        json["model"] = modelId;
    if (!track.isEmpty())
        json["track"] = track;
    if (hasPolygon()) {
        QJsonArray outline;
        for (const QPointF &point : points) {
            outline.append(rounded(point.x()));
            outline.append(rounded(point.y()));
        }
        json["outline"] = outline;
    }
    if (isSkeleton()) {
        QJsonArray list;
        for (int i = 0; i < points.size(); ++i)
            list.append(QJsonArray{rounded(points.at(i).x()), rounded(points.at(i).y()), visibility.value(i, int(PointVisibility::Visible))});
        json["points"] = list;
    } else if (type == ShapeType::Rect && std::abs(rotation) > 0.05 && points.size() == 2) {
        const QRectF turned = QRectF(points.at(0), points.at(1)).normalized();
        json["turned"] = QJsonArray{rounded(turned.x()), rounded(turned.y()), rounded(turned.width()), rounded(turned.height()), rounded(rotation)};
    }
    return json;
}

Prediction Prediction::fromJson(const QJsonObject &json)
{
    Prediction one;
    one.modelClassName = json["class"].toString();
    one.modelClassIndex = json["index"].toInt(-1);
    one.modelId = json["model"].toString();
    one.track = json["track"].toString();
    one.score = float(json["score"].toDouble());
    const QJsonArray box = json["box"].toArray();
    one.box = QRectF(box.at(0).toDouble(), box.at(1).toDouble(), box.at(2).toDouble(), box.at(3).toDouble());
    const QJsonArray outline = json["outline"].toArray();
    if (outline.size() >= 6) {
        one.type = ShapeType::Polygon;
        for (int i = 0; i + 1 < outline.size(); i += 2)
            one.points.append(QPointF(outline.at(i).toDouble(), outline.at(i + 1).toDouble()));
    } else if (const QJsonArray list = json["points"].toArray(); !list.isEmpty()) {
        one.type = ShapeType::Skeleton;
        for (const QJsonValue &point : list) {
            one.points.append(QPointF(point.toArray().at(0).toDouble(), point.toArray().at(1).toDouble()));
            one.visibility.append(std::clamp(point.toArray().at(2).toInt(int(PointVisibility::Visible)), 0, 2));
        }
    } else if (const QJsonArray turned = json["turned"].toArray(); turned.size() == 5) {
        const QRectF rect(turned.at(0).toDouble(), turned.at(1).toDouble(), turned.at(2).toDouble(), turned.at(3).toDouble());
        one.points = {rect.topLeft(), rect.bottomRight()};
        one.rotation = turned.at(4).toDouble();
    } else {
        one.points = {one.box.topLeft(), one.box.bottomRight()};
    }
    return one;
}

QJsonObject ProjectPredictions::toJson() const
{
    QJsonObject json;
    QJsonObject byFrame;
    for (auto it = frames.constBegin(); it != frames.constEnd(); ++it) {
        QJsonArray list;
        for (const Prediction &one : it.value())
            list.append(one.toJson());
        byFrame[QString::number(it.key())] = list;
    }
    json["frames"] = byFrame;

    QJsonArray runs;
    for (auto it = lookedAt.constBegin(); it != lookedAt.constEnd(); ++it) {
        QList<int> sorted(it.value().cbegin(), it.value().cend());
        std::sort(sorted.begin(), sorted.end());
        // As stretches [first, last]: a run mostly takes all frames in order.
        QJsonArray stretches;
        for (int i = 0; i < sorted.size();) {
            int last = i;
            while (last + 1 < sorted.size() && sorted.at(last + 1) == sorted.at(last) + 1)
                ++last;
            stretches.append(QJsonArray{sorted.at(i), sorted.at(last)});
            i = last + 1;
        }
        runs.append(QJsonObject{{"by", it.key()}, {"looked_at", stretches}});
    }
    if (!runs.isEmpty())
        json["runs"] = runs;
    return json;
}

ProjectPredictions ProjectPredictions::fromJson(const QJsonObject &json, const std::function<int(int)> &mapFrame)
{
    ProjectPredictions out;
    const QJsonObject byFrame = json["frames"].toObject();
    for (auto it = byFrame.constBegin(); it != byFrame.constEnd(); ++it) {
        bool ok = false;
        const int saved = it.key().toInt(&ok);
        const int frame = ok ? mapFrame(saved) : -1;
        if (frame < 0)
            continue;
        QVector<Prediction> list;
        const QJsonArray entries = it.value().toArray();
        for (const QJsonValue &entry : entries) {
            const Prediction one = Prediction::fromJson(entry.toObject());
            if (one.box.isValid())
                list.append(one);
        }
        if (!list.isEmpty())
            out.frames.insert(frame, list);
    }
    const QJsonArray runs = json["runs"].toArray();
    for (const QJsonValue &run : runs) {
        QSet<int> looked;
        const QJsonArray stretches = run["looked_at"].toArray();
        for (const QJsonValue &stretch : stretches) {
            // A file that somebody edited must not keep us counting for ever.
            const int first = std::max(0, stretch.toArray().at(0).toInt());
            const int last = std::min(stretch.toArray().at(1).toInt(-1), first + 10000000);
            for (int saved = first; saved <= last; ++saved) {
                const int frame = mapFrame(saved);
                if (frame >= 0)
                    looked.insert(frame);
            }
        }
        if (!looked.isEmpty())
            out.lookedAt.insert(run["by"].toString(), looked);
    }
    return out;
}
