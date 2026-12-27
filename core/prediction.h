#ifndef PREDICTION_H
#define PREDICTION_H

#include "annoshape.h"

#include <QMap>
#include <QSet>
#include <QString>
#include <QVector>

#include <functional>

class QJsonObject;

// One model output waiting for a human decision.
//
// Deliberately not an AnnoShape. A prediction is a *proposal*: it carries a
// confidence, it knows which model made it and what that model called the
// object, and it has not yet been mapped onto the project's label schema.
// Writing model output straight into annotations loses all of that, and with it
// any way to review a batch run — which is the whole point of running one.
struct Prediction
{
    QString id;              // stable within a session, for accept/reject by id

    ShapeType type = ShapeType::Rect;
    QVector<QPointF> points; // rect corners, the polygon ring, or the points of a skeleton
    double rotation = 0.0;   // of a rect about its middle, in degrees
    QVector<int> visibility; // of a skeleton's points, as PointVisibility
    QRectF box;              // always set, even for a polygon: the panel lists by box

    float score = 0.0f;

    // What the *model* called it, and the index in the model's own label set.
    QString modelClassName;
    int modelClassIndex = -1;

    // Resolved project class, or -1 when the model's class has no counterpart in
    // the schema yet. Filled in on accept.
    int labelId = -1;

    QString modelId;         // which model produced this

    // Predictions with the same name here are one object on several frames of a video. They are
    // accepted together, as a track, and rejected together. Empty for one that stands alone.
    QString track;

    bool hasPolygon() const { return type == ShapeType::Polygon && points.size() >= 3; }
    bool isSkeleton() const { return type == ShapeType::Skeleton && !points.isEmpty(); }
    // Of a turned box the four corners, else nothing.
    QVector<QPointF> turnedCorners() const;

    // The shape this becomes when accepted, tagged with its provenance so the
    // dataset can still be audited for how much a human actually drew.
    AnnoShape toShape(int resolvedLabelId) const;

    QJsonObject toJson() const;
    static Prediction fromJson(const QJsonObject &json);
};

// The predictions of a whole project as its file holds them: a section of their own, so
// that what a model said is never taken for what a person drew.
struct ProjectPredictions
{
    QMap<int, QVector<Prediction>> frames;

    // The frames that a run has looked at, those where it found nothing too, by what
    // looked (AutoAnnotator::runKey()). A run that was stopped goes on from here.
    QMap<QString, QSet<int>> lookedAt;

    bool isEmpty() const { return frames.isEmpty() && lookedAt.isEmpty(); }

    QJsonObject toJson() const;
    // `mapFrame` gives a saved frame's number now, or -1 when its image is gone.
    static ProjectPredictions fromJson(const QJsonObject &json, const std::function<int(int)> &mapFrame);
};

#endif // PREDICTION_H
