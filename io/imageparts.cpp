#include "imageparts.h"

#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>
#include <cmath>

namespace {

constexpr double kMostlyInside = 0.5;   // of the object's area
constexpr double kLeastOverlap = 0.1;   // of a part's side
constexpr double kMostOverlap = 0.25;
constexpr double kReach = 0.15;         // of a part's side: how far an edge may move
constexpr int kMostPlaces = 40;         // tried for an edge; hundreds of objects would make it slow

bool isCrowd(const AnnoShape &shape)
{
    return shape.attributes().value(QLatin1String(ShapeAttribute::kCrowd)).toInt() == 1;
}

double areaOf(const QPolygonF &polygon)
{
    double twice = 0.0;
    for (int i = 0; i < polygon.size(); ++i) {
        const QPointF &a = polygon.at(i), &b = polygon.at((i + 1) % polygon.size());
        twice += a.x() * b.y() - b.x() * a.y();
    }
    return std::abs(twice) / 2.0;
}

// `count` areas along a side, each overlapping the next by about `overlap` pixels.
QVector<QPair<int, int>> along(int side, int count, double overlap)
{
    const double length = (side + (count - 1) * overlap) / count;
    QVector<QPair<int, int>> spans;
    for (int i = 0; i < count; ++i) {
        const int from = count == 1 ? 0 : int(std::lround(i * (side - length) / (count - 1)));
        spans.append({from, std::min(side, int(std::lround(from + length)))});
    }
    return spans;
}

QVector<QRect> grid(const QSize &image, int across, int down, double overlapX, double overlapY)
{
    const auto span = [](int side, int count, double wanted) {
        // Wide enough for a small object to be whole in one of two neighbours.
        const double part = double(side) / count;
        return along(side, count, std::clamp(wanted, kLeastOverlap * part, kMostOverlap * part));
    };
    QVector<QRect> areas;
    for (const auto &[top, bottom] : span(image.height(), down, overlapY)) {
        for (const auto &[left, right] : span(image.width(), across, overlapX))
            areas.append(QRect(QPoint(left, top), QSize(right - left, bottom - top)));
    }
    return areas;
}

bool largeEnough(VlmModel model, const QRectF &box, const QRectF &area, int size)
{
    const Vlm::Box normalised{(box.top() - area.top()) / area.height(), (box.left() - area.left()) / area.width(),
                              (box.bottom() - area.top()) / area.height(), (box.right() - area.left()) / area.width()};
    const QSizeF tokens = VlmModels::tokensAcross(model, normalised, area.size().toSize(), size);
    return std::min(tokens.width(), tokens.height()) >= ImageParts::kLeastTokens;
}

struct Object
{
    QRectF box;
    int label = -1;
    bool small = false;      // too small for the model in the whole image
    bool cuttable = false;   // what is mostly inside is kept, see inside()
    bool crowd = false;
};

// What a part is worth for training. One object that is half outside takes the lists
// of its whole class from the part, and the list of everything.
double worth(const QVector<Object> &objects, const QRectF &area, VlmModel model, int size)
{
    QSet<int> unsure;
    int cut = 0;
    for (const Object &object : objects) {
        const QRectF seen = object.box.intersected(area);
        if (seen.width() < 1.0 || seen.height() < 1.0)
            continue;
        if (object.crowd) {
            unsure.insert(object.label);
        } else if (!area.contains(object.box)) {
            ++cut;
            if (!object.cuttable || seen.width() * seen.height() < kMostlyInside * object.box.width() * object.box.height())
                unsure.insert(object.label);
        }
    }
    // As largeEnough(), but worked out once for all of them.
    const QSizeF tokens = VlmModels::tokensAcross(model, {0.0, 0.0, 1.0, 1.0}, area.size().toSize(), size);
    const double leastWidth = ImageParts::kLeastTokens * area.width() / tokens.width();
    const double leastHeight = ImageParts::kLeastTokens * area.height() / tokens.height();
    double sum = (unsure.isEmpty() ? 0.5 : 0.0) - 0.01 * cut;
    for (const Object &object : objects) {
        if (!object.crowd && !unsure.contains(object.label) && area.contains(object.box))
            sum += object.small && object.box.width() >= leastWidth && object.box.height() >= leastHeight ? 1.0 : 0.3;
    }
    return sum;
}

// Moves the edges of `area` that are not the image's own to where they pass between
// objects instead of through them.
QRect settled(const QRect &area, const QVector<Object> &objects, const QSize &image, VlmModel model, int size)
{
    // left, top, right, bottom
    int edges[4] = {area.left(), area.top(), area.left() + area.width(), area.top() + area.height()};
    const int first[4] = {edges[0], edges[1], edges[2], edges[3]};
    const auto rect = [&edges] { return QRect(edges[0], edges[1], edges[2] - edges[0], edges[3] - edges[1]); };
    double best = worth(objects, rect(), model, size);
    for (int round = 0; round < 2; ++round) {
        const double before = best;
        for (int e = 0; e < 4; ++e) {
            const bool across = e % 2 == 0;
            if (first[e] == 0 || first[e] == (across ? image.width() : image.height()))
                continue;
            const int reach = int(kReach * (across ? area.width() : area.height()));
            QSet<int> places{first[e]};
            for (const Object &object : objects) {
                const double from = across ? object.box.left() : object.box.top(), to = across ? object.box.right() : object.box.bottom();
                for (int place : {int(std::floor(from)), int(std::ceil(to))}) {
                    if (std::abs(place - first[e]) <= reach)
                        places.insert(place);
                }
            }
            // The nearest of equally good places, whatever order the set has.
            QVector<int> sorted(places.begin(), places.end());
            std::sort(sorted.begin(), sorted.end(), [&](int a, int b) {
                const int da = std::abs(a - first[e]), db = std::abs(b - first[e]);
                return da != db ? da < db : a < b;
            });
            sorted.resize(std::min<qsizetype>(sorted.size(), kMostPlaces));
            int chosen = edges[e];
            for (int place : std::as_const(sorted)) {
                edges[e] = place;
                const double now = worth(objects, rect(), model, size);
                if (now > best + 1e-9) {
                    best = now;
                    chosen = place;
                }
            }
            edges[e] = chosen;
        }
        if (best <= before + 1e-9)
            break;
    }
    return rect();
}

} // namespace

ImageParts::Cut ImageParts::cutFor(const Vlm::Frame &frame, VlmModel model, int size, int most)
{
    const QRectF whole(QPointF(0, 0), QSizeF(frame.imageSize));
    QVector<QPair<int, QRectF>> small;
    QVector<Object> objects;
    double widest = 0.0, highest = 0.0;
    for (int i = 0; i < frame.shapes.size(); ++i) {
        const AnnoShape &shape = frame.shapes.at(i);
        const QRectF box = shape.boundingRect().intersected(whole);
        if (box.isEmpty())
            continue;
        const bool tooSmall = shape.type() != ShapeType::Keypoint && !isCrowd(shape) && !largeEnough(model, box, whole, size);
        objects.append({box, shape.labelId(), tooSmall,
                        shape.type() == ShapeType::Polygon || (shape.type() == ShapeType::Rect && qFuzzyIsNull(shape.rotation())),
                        isCrowd(shape)});
        if (!tooSmall)
            continue;
        small.append({i, box});
        widest = std::max(widest, box.width());
        highest = std::max(highest, box.height());
    }
    Cut best;
    if (small.isEmpty() || most < 2)
        return best;

    // From few parts to many, and among as many the ones nearest to a square.
    QVector<QPair<int, int>> grids;
    for (int across = 1; across <= most; ++across) {
        for (int down = 1; down <= most; ++down) {
            if (across * down > 1)
                grids.append({across, down});
        }
    }
    const auto unevenness = [&frame](const QPair<int, int> &g) {
        return std::abs(std::log((double(frame.imageSize.width()) / g.first) / (double(frame.imageSize.height()) / g.second)));
    };
    std::stable_sort(grids.begin(), grids.end(), [&](const QPair<int, int> &a, const QPair<int, int> &b) {
        const int partsA = a.first * a.second, partsB = b.first * b.second;
        return partsA != partsB ? partsA < partsB : unevenness(a) < unevenness(b);
    });

    for (const auto &[across, down] : std::as_const(grids)) {
        Cut cut;
        for (const QRect &place : grid(frame.imageSize, across, down, widest, highest)) {
            const QRect area = settled(place, objects, frame.imageSize, model, size);
            // An object of a class that is not listed here is not learnt from here.
            QSet<int> unsure;
            for (const AnnoShape &shape : inside(frame, area).shapes) {
                if (isCrowd(shape))
                    unsure.insert(shape.labelId());
            }
            bool useful = false;
            for (const auto &[index, box] : std::as_const(small)) {
                if (!unsure.contains(frame.shapes.at(index).labelId()) && QRectF(area).contains(box) && largeEnough(model, box, area, size)) {
                    cut.seen.insert(index);
                    useful = true;
                }
            }
            if (useful)
                cut.areas.append(area);
        }
        // More parts must be worth it: each one is an image to train on.
        if (cut.seen.size() > best.seen.size() + small.size() / 20)
            best = cut;
        if (best.seen.size() == small.size())
            break;
    }
    return best;
}

Vlm::Frame ImageParts::inside(const Vlm::Frame &frame, const QRect &area)
{
    Vlm::Frame part;
    part.imageSize = area.size();
    part.boxesComplete = frame.boxesComplete;
    const QRectF edge(area);
    bool wordsCut = false;

    for (const AnnoShape &shape : frame.shapes) {
        const QRectF bounds = shape.boundingRect();
        AnnoShape moved = shape;
        if (moved.text().kind == ShapeText::Kind::Description)
            moved.setText(ShapeText());
        const auto shifted = [&area](QVector<QPointF> points) {
            for (QPointF &p : points)
                p -= area.topLeft();
            return points;
        };

        if (edge.contains(bounds) || (shape.type() == ShapeType::Keypoint && edge.contains(bounds.center()))) {
            const QVector<int> flags = shape.visibilityFlags();
            moved.setPoints(shifted(shape.points()));
            moved.setVisibilityFlags(flags);
            part.shapes.append(moved);
            continue;
        }
        const QRectF seen = bounds.intersected(edge);
        if (seen.width() < 1.0 || seen.height() < 1.0)
            continue;
        wordsCut = wordsCut || !shape.text().isEmpty();

        bool cut = false;
        if (!isCrowd(shape) && shape.type() == ShapeType::Rect && qFuzzyIsNull(shape.rotation())) {
            if (seen.width() * seen.height() >= kMostlyInside * bounds.width() * bounds.height()) {
                moved.setRect(seen.translated(-area.topLeft()));
                cut = true;
            }
        } else if (!isCrowd(shape) && shape.type() == ShapeType::Polygon) {
            const QPolygonF outline(shape.points());
            QPainterPath path;
            path.addPolygon(outline);
            path.closeSubpath();
            QPainterPath window;
            window.addRect(edge);
            const QList<QPolygonF> pieces = path.intersected(window).toSubpathPolygons();
            // In several pieces it would be several objects.
            if (pieces.size() == 1 && areaOf(pieces.first()) >= kMostlyInside * areaOf(outline)) {
                QVector<QPointF> points = pieces.first();
                if (points.size() > 1 && points.first() == points.last())
                    points.removeLast();
                if (points.size() >= 3) {
                    moved.setPoints(shifted(points));
                    cut = true;
                }
            }
        }
        if (!cut) {
            moved = AnnoShape::makeRect(seen.translated(-area.topLeft()), shape.labelId());
            QVariantMap attributes;
            attributes.insert(QLatin1String(ShapeAttribute::kCrowd), 1);
            moved.setAttributes(attributes);
        }
        part.shapes.append(moved);
    }
    // Half a word cannot be read, and leaving it out would teach to pass over it.
    if (wordsCut) {
        for (AnnoShape &shape : part.shapes)
            shape.setText(ShapeText());
    }
    return part;
}
