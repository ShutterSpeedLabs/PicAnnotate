#ifndef ANNOSHAPE_H
#define ANNOSHAPE_H

#include <QFlags>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVariantMap>

#include "imagetext.h"
#include <QVector>

#include <optional>

class QJsonObject;

// Shape attributes that change what a shape means, so every reader of shapes
// has to know them.
namespace ShapeAttribute {
// Shapes of one class with the same value here are parts of one object, such
// as a car split in two by a pole in front of it.
inline constexpr const char *kObjectGroup = "coco_group";
// 1 for a region covering a crowd of objects rather than one object.
inline constexpr const char *kCrowd = "iscrowd";
}

enum class ShapeType {
    Rect,
    Polygon,
    Polyline,
    Keypoint,
    Skeleton
};

// Bitmask mirror of ShapeType, so a LabelClass can declare which geometries it
// may be used with the way a Label Studio control tag binds a label set to one
// region type (RectangleLabels, PolygonLabels, KeyPointLabels, ...).
enum ShapeTypeFlag {
    NoShapeTypes       = 0x00,
    RectShapeFlag      = 0x01,
    PolygonShapeFlag   = 0x02,
    PolylineShapeFlag  = 0x04,
    KeypointShapeFlag  = 0x08,
    SkeletonShapeFlag  = 0x10,
    AllShapeTypes      = 0x1f
};
Q_DECLARE_FLAGS(ShapeTypeFlags, ShapeTypeFlag)
Q_DECLARE_OPERATORS_FOR_FLAGS(ShapeTypeFlags)

ShapeTypeFlag shapeTypeToFlag(ShapeType type);
QString shapeTypeToString(ShapeType type);
ShapeType shapeTypeFromString(const QString &s);

// COCO's keypoint visibility convention (the `v` in [x, y, v] triplets), reused
// for every point-bearing shape so exporters have a single source of truth.
enum class PointVisibility {
    NotLabeled = 0, // not annotated at all
    Occluded   = 1, // annotated but hidden in the image
    Visible    = 2
};

enum class ShapeSource {
    Manual,
    Tracked,
    Interpolated,

    // Came from a model and was accepted by the user. Kept distinct from Manual
    // so a dataset can still be audited for how much of it a human actually
    // drew — a distinction that disappears the moment predictions are written
    // in as ordinary shapes.
    Predicted
};

// Attribute key holding a model's confidence on a shape accepted from a
// prediction. Stored on the shape rather than alongside it so it survives the
// project save/load round trip.
inline constexpr const char *kConfidenceAttribute = "confidence";

// Attribute key set on a track's shape for frames the track marks occluded
// (present but hidden). Derived from the keyframe flag on every read, so
// exporters with an attribute channel (COCO) carry it without knowing tracks.
inline constexpr const char *kOccludedAttribute = "occluded";

// Attribute key recording which model produced a shape.
inline constexpr const char *kModelAttribute = "model";

// Attribute key preserving the original geometry kind when a format has no
// primitive for it -- a polyline written into a COCO segmentation ring, for
// instance. Formats with an attribute channel round-trip through this; formats
// without one warn instead.
inline constexpr const char *kShapeTypeAttribute = "picannotate_shape";

class AnnoShape
{
public:
    AnnoShape() = default;

    static AnnoShape makeRect(const QRectF &rect, int labelId);

    // The upright rectangle whose four corners these points are, in any order
    // (a closing point repeating the first is allowed); nullopt otherwise.
    // Detection datasets often store each box as a 4-point "segmentation",
    // sometimes in crossed order (top-left, top-right, bottom-left,
    // bottom-right), which drawn as a polygon looks like an hourglass.
    static std::optional<QRectF> rectFromCorners(const QVector<QPointF> &points,
                                                 double tolerance = 0.5);

    // This shape as a box when it is a polygon whose points are a box's
    // corners; id, class, source, attributes, text and lock carry over.
    std::optional<AnnoShape> asBoxIfRectangular(double tolerance = 0.5) const;
    static AnnoShape makePolygon(const QVector<QPointF> &points, int labelId);
    static AnnoShape makePolyline(const QVector<QPointF> &points, int labelId);
    static AnnoShape makeKeypoint(const QPointF &point, int labelId);
    static AnnoShape makeSkeleton(const QVector<QPointF> &points, int labelId,
                                  const QVector<int> &visibilityFlags = QVector<int>());

    ShapeType type() const { return m_type; }
    void setType(ShapeType type) { m_type = type; }

    QVector<QPointF> points() const { return m_points; }
    void setPoints(const QVector<QPointF> &points);

    QRectF rect() const;
    void setRect(const QRectF &rect);

    int labelId() const { return m_labelId; }
    void setLabelId(int labelId) { m_labelId = labelId; }

    int trackId() const { return m_trackId; }
    void setTrackId(int trackId) { m_trackId = trackId; }

    ShapeSource source() const { return m_source; }
    void setSource(ShapeSource source) { m_source = source; }

    // A phrase that picks this shape out, or the words written inside it.
    const ShapeText &text() const { return m_text; }
    void setText(const ShapeText &text) { m_text = text; }

    // Locked shapes can be selected and relabelled but not dragged, reshaped
    // or deleted. Saved in the project file only; exporters never see it.
    bool isLocked() const { return m_locked; }
    void setLocked(bool locked) { m_locked = locked; }

    // Stable identity, needed so an export/import round trip can re-attach a
    // region to the same annotation instead of creating a duplicate.
    QString id() const { return m_id; }
    void setId(const QString &id) { m_id = id; }

    // Per-point visibility. Always the same length as points(); points added
    // without an explicit flag default to Visible.
    QVector<int> visibilityFlags() const { return m_visibility; }
    void setVisibilityFlags(const QVector<int> &flags);
    PointVisibility visibilityAt(int index) const;
    void setVisibilityAt(int index, PointVisibility visibility);
    void cycleVisibilityAt(int index);
    int labeledPointCount() const;

    // Clockwise rotation in degrees about the rect centre. Only meaningful for
    // ShapeType::Rect; other types keep it at 0.
    double rotation() const { return m_rotation; }
    void setRotation(double degrees) { m_rotation = degrees; }
    bool isRotated() const;
    QVector<QPointF> rotatedRectCorners() const;

    QVariantMap attributes() const { return m_attributes; }
    void setAttributes(const QVariantMap &attributes) { m_attributes = attributes; }
    void setAttribute(const QString &key, const QVariant &value) { m_attributes.insert(key, value); }

    // Axis-aligned bounds over every point, rotation-aware for rects. This is
    // what the COCO/YOLO writers use for `bbox`.
    QRectF boundingRect() const;

    QJsonObject toJson() const;
    static AnnoShape fromJson(const QJsonObject &obj);

private:
    void initIdentity();

    ShapeType m_type = ShapeType::Rect;
    QVector<QPointF> m_points;
    QVector<int> m_visibility;
    int m_labelId = -1;
    int m_trackId = -1;
    ShapeSource m_source = ShapeSource::Manual;
    bool m_locked = false;
    ShapeText m_text;
    QString m_id;
    double m_rotation = 0.0;
    QVariantMap m_attributes;
};

#endif // ANNOSHAPE_H
