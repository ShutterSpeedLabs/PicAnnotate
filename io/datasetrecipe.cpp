#include "datasetrecipe.h"

#include "../remote/remotedisk.h"
#include "../remote/remotework.h"

#include "datasetformat.h"
#include "datasetimporter.h"
#include "detectordataset.h"
#include "exportloop.h"
#include "frameexporter.h"
#include "splitplanner.h"
#include "vlmformat.h"

#include "../core/project.h"
#include "../core/shapeedits.h"
#include "../trackers/cvimageconvert.h"
#include "../core/fileio.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QPolygonF>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <random>

namespace {

QString tr(const char *text, int n = -1)
{
    return QCoreApplication::translate("DatasetRecipe", text, nullptr, n);
}

constexpr int kGrey = 114;   // what the trainers of detectors use beside an image

double areaOf(const QVector<QPointF> &ring)
{
    double twice = 0.0;
    for (qsizetype i = 0; i < ring.size(); ++i) {
        const QPointF &a = ring.at(i), &b = ring.at((i + 1) % ring.size());
        twice += a.x() * b.y() - a.y() * b.x();
    }
    return std::abs(twice) / 2.0;
}

// Sutherland and Hodgman: one side of the image after the other.
QVector<QPointF> clipped(QVector<QPointF> ring, const QRectF &area)
{
    const auto cut = [&ring](const std::function<double(const QPointF &)> &inside) {
        QVector<QPointF> out;
        for (qsizetype i = 0; i < ring.size(); ++i) {
            const QPointF &a = ring.at(i), &b = ring.at((i + 1) % ring.size());
            const double da = inside(a), db = inside(b);
            if (da >= 0.0)
                out.append(a);
            if ((da >= 0.0) != (db >= 0.0))
                out.append(a + (b - a) * (da / (da - db)));
        }
        ring = out;
    };
    cut([&area](const QPointF &p) { return p.x() - area.left(); });
    cut([&area](const QPointF &p) { return area.right() - p.x(); });
    cut([&area](const QPointF &p) { return p.y() - area.top(); });
    cut([&area](const QPointF &p) { return area.bottom() - p.y(); });
    return ring;
}

// The longest stretch of a line that is inside.
QVector<QPointF> clippedLine(const QVector<QPointF> &line, const QRectF &area)
{
    QVector<QVector<QPointF>> pieces(1);
    for (qsizetype i = 0; i + 1 < line.size(); ++i) {
        const QPointF a = line.at(i), d = line.at(i + 1) - a;
        double from = 0.0, to = 1.0;
        bool any = true;
        for (const auto &[p, q] : {std::pair(-d.x(), a.x() - area.left()), std::pair(d.x(), area.right() - a.x()),
                                   std::pair(-d.y(), a.y() - area.top()), std::pair(d.y(), area.bottom() - a.y())}) {
            if (std::abs(p) < 1e-12)
                any = any && q >= 0.0;
            else if (p < 0.0)
                from = std::max(from, q / p);
            else
                to = std::min(to, q / p);
        }
        if (!any || from >= to) {
            if (!pieces.last().isEmpty())
                pieces.append(QVector<QPointF>());
            continue;
        }
        if (from > 0.0 && !pieces.last().isEmpty())
            pieces.append(QVector<QPointF>());
        if (pieces.last().isEmpty())
            pieces.last().append(a + d * from);
        pieces.last().append(a + d * to);
        if (to < 1.0)
            pieces.append(QVector<QPointF>());
    }
    const auto length = [](const QVector<QPointF> &one) {
        double sum = 0.0;
        for (qsizetype i = 0; i + 1 < one.size(); ++i)
            sum += std::hypot(one.at(i + 1).x() - one.at(i).x(), one.at(i + 1).y() - one.at(i).y());
        return sum;
    };
    return *std::max_element(pieces.cbegin(), pieces.cend(), [&](const auto &a, const auto &b) { return length(a) < length(b); });
}

QImage asRgb(const cv::Mat &bgr)
{
    return QImage(bgr.data, bgr.cols, bgr.rows, qsizetype(bgr.step), QImage::Format_BGR888).copy();
}

struct Random
{
    explicit Random(quint32 seed) : engine(seed) {}
    // The standard leaves its distributions to each library; this gives the same everywhere.
    double share() { return double(engine()) / 4294967296.0; }
    double within(double most) { return (2.0 * share() - 1.0) * most; }
    bool half() { return engine() & 1u; }
    int below(int n) { return n > 0 ? int(engine() % quint32(n)) : 0; }
    std::mt19937 engine;
};

// The image at its new size, and how its pixels moved.
cv::Mat fitted(const cv::Mat &image, const DatasetRecipe &recipe, QTransform *change)
{
    using Fit = DatasetRecipe::Fit;
    if (recipe.fit == Fit::Keep || recipe.size.isEmpty() || image.empty())
        return image;
    const double sx = double(recipe.size.width()) / image.cols, sy = double(recipe.size.height()) / image.rows;
    const auto resize = [&image](int width, int height) {
        cv::Mat out;
        const bool smaller = width < image.cols || height < image.rows;
        cv::resize(image, out, cv::Size(std::max(1, width), std::max(1, height)), 0, 0, smaller ? cv::INTER_AREA : cv::INTER_LINEAR);
        return out;
    };
    if (recipe.fit == Fit::Stretch) {
        *change = QTransform::fromScale(sx, sy);
        return resize(recipe.size.width(), recipe.size.height());
    }
    if (recipe.fit == Fit::Inside) {
        const double s = std::min({1.0, sx, sy});
        const cv::Mat out = resize(qRound(image.cols * s), qRound(image.rows * s));
        *change = QTransform::fromScale(double(out.cols) / image.cols, double(out.rows) / image.rows);
        return out;
    }
    const double s = recipe.fit == Fit::Pad ? std::min(sx, sy) : std::max(sx, sy);
    const cv::Mat scaled = resize(qRound(image.cols * s), qRound(image.rows * s));
    const int left = (recipe.size.width() - scaled.cols) / 2, top = (recipe.size.height() - scaled.rows) / 2;
    cv::Mat out(recipe.size.height(), recipe.size.width(), scaled.type(), cv::Scalar(kGrey, kGrey, kGrey));
    const cv::Rect there(std::max(0, left), std::max(0, top), std::min(scaled.cols, out.cols), std::min(scaled.rows, out.rows));
    scaled(cv::Rect(std::max(0, -left), std::max(0, -top), there.width, there.height)).copyTo(out(there));
    *change = QTransform(double(scaled.cols) / image.cols, 0, 0, double(scaled.rows) / image.rows, left, top);
    return out;
}

void look(cv::Mat *image, const DatasetRecipe &recipe)
{
    if (recipe.evenContrast) {
        cv::Mat lab;
        cv::cvtColor(*image, lab, cv::COLOR_BGR2Lab);
        std::vector<cv::Mat> planes;
        cv::split(lab, planes);
        cv::createCLAHE(2.0, cv::Size(8, 8))->apply(planes[0], planes[0]);
        cv::merge(planes, lab);
        cv::cvtColor(lab, *image, cv::COLOR_Lab2BGR);
    }
    if (recipe.grey) {
        cv::Mat one;
        cv::cvtColor(*image, one, cv::COLOR_BGR2GRAY);
        cv::cvtColor(one, *image, cv::COLOR_GRAY2BGR);
    }
}

bool isGrey(const cv::Mat &image)
{
    cv::Mat small;
    cv::resize(image, small, cv::Size(32, 32), 0, 0, cv::INTER_AREA);
    int most = 0;
    for (int y = 0; y < small.rows; ++y) {
        for (int x = 0; x < small.cols; ++x) {
            const cv::Vec3b p = small.at<cv::Vec3b>(y, x);
            most = std::max({most, std::abs(p[0] - p[1]), std::abs(p[1] - p[2])});
        }
    }
    return most <= 6;
}

// Turns, mirrors and shears about the middle; what comes from beside the image is grey.
cv::Mat varied(const cv::Mat &image, const DatasetRecipe &recipe, Random &random, QTransform *change, QStringList *said, bool *sameView)
{
    const double w = image.cols, h = image.rows;
    QTransform t;
    double newW = w, newH = h;
    if (recipe.mirror && random.half()) {
        t *= QTransform(-1, 0, 0, 1, w, 0);
        *said << tr("mirrored");
        *sameView = false;
    }
    if (recipe.upsideDown && random.half()) {
        t *= QTransform(1, 0, 0, -1, 0, h);
        *said << tr("upside down");
        *sameView = false;
    }
    if (recipe.quarterTurns) {
        const int quarters = random.below(4);
        for (int i = 0; i < quarters; ++i) {
            t *= QTransform(0, 1, -1, 0, newH, 0);
            std::swap(newW, newH);
        }
        if (quarters > 0) {
            *said << tr("turned by %1 degrees").arg(90 * quarters);
            *sameView = false;
        }
    }
    const double turn = recipe.turn > 0.0 ? random.within(recipe.turn) : 0.0;
    const double shearX = recipe.shear > 0.0 ? std::tan(random.within(recipe.shear) * M_PI / 180.0) : 0.0;
    const double shearY = recipe.shear > 0.0 ? std::tan(random.within(recipe.shear) * M_PI / 180.0) : 0.0;
    if (turn != 0.0 || shearX != 0.0 || shearY != 0.0) {
        QTransform about;
        about.translate(newW / 2, newH / 2);
        about.rotate(turn);
        about.shear(shearX, shearY);
        about.translate(-newW / 2, -newH / 2);
        t *= about;
        if (std::abs(turn) >= 0.5)
            *said << tr("turned by %1 degrees").arg(turn, 0, 'f', 0);
        // By a little, what was on the left is there still.
        if (std::abs(turn) > 20.0)
            *sameView = false;
    }
    if (recipe.crop > 0.0) {
        const double keep = 1.0 - random.share() * std::min(0.9, recipe.crop);
        const double cw = newW * keep, ch = newH * keep;
        const double left = random.share() * (newW - cw), top = random.share() * (newH - ch);
        t *= QTransform(1.0 / keep, 0, 0, 1.0 / keep, -left / keep, -top / keep);
        if (keep < 0.95) {
            *said << tr("cut to %1 %").arg(100.0 * keep, 0, 'f', 0);
            *sameView = false;
        }
    }
    *change = t;
    if (t.isIdentity())
        return image.clone();
    // OpenCV counts from the middle of a pixel, labels from its corner.
    const QTransform centred = QTransform::fromTranslate(0.5, 0.5) * t * QTransform::fromTranslate(-0.5, -0.5);
    const cv::Mat matrix = (cv::Mat_<double>(2, 3) << centred.m11(), centred.m21(), centred.m31(), centred.m12(), centred.m22(), centred.m32());
    cv::Mat out;
    cv::warpAffine(image, out, matrix, cv::Size(int(std::lround(newW)), int(std::lround(newH))), cv::INTER_LINEAR, cv::BORDER_CONSTANT, cv::Scalar(kGrey, kGrey, kGrey));
    return out;
}

void light(cv::Mat *image, const DatasetRecipe &recipe, Random &random, bool grey, QStringList *said)
{
    if (recipe.brightness > 0.0 || recipe.contrast > 0.0) {
        const double more = recipe.brightness > 0.0 ? random.within(recipe.brightness) : 0.0;
        const double steep = recipe.contrast > 0.0 ? std::exp(random.within(recipe.contrast)) : 1.0;
        image->convertTo(*image, -1, steep, 128.0 * (1.0 - steep) + 255.0 * more * 0.5);
        if (std::abs(more) > 0.05)
            *said << (more > 0 ? tr("brighter") : tr("darker"));
    }
    if (recipe.colour > 0.0 && !grey) {
        cv::Mat hsv;
        cv::cvtColor(*image, hsv, cv::COLOR_BGR2HSV);
        const int hue = int(std::lround(random.within(recipe.colour) * 18.0));
        const double strong = std::exp(random.within(recipe.colour));
        for (int y = 0; y < hsv.rows; ++y) {
            for (int x = 0; x < hsv.cols; ++x) {
                cv::Vec3b &p = hsv.at<cv::Vec3b>(y, x);
                p[0] = uchar((p[0] + hue + 180) % 180);
                p[1] = cv::saturate_cast<uchar>(p[1] * strong);
            }
        }
        cv::cvtColor(hsv, *image, cv::COLOR_HSV2BGR);
    }
    if (recipe.blur > 0.0) {
        const double sigma = random.share() * recipe.blur;
        if (sigma > 0.3) {
            cv::GaussianBlur(*image, *image, cv::Size(), sigma);
            *said << tr("blurred");
        }
    }
    if (recipe.noise > 0.0) {
        cv::Mat noise(image->size(), CV_16SC(image->channels()));
        cv::RNG generator(random.engine());
        generator.fill(noise, cv::RNG::NORMAL, 0.0, 40.0 * recipe.noise * random.share());
        if (grey) {
            // The same in all three, or a grey image gets colours.
            std::vector<cv::Mat> planes;
            cv::split(noise, planes);
            cv::merge(std::vector<cv::Mat>(size_t(image->channels()), planes[0]), noise);
        }
        cv::add(*image, noise, *image, cv::noArray(), image->type());
    }
    for (int i = 0; i < recipe.holes; ++i) {
        const int w = std::max(2, int(image->cols * (0.04 + 0.12 * random.share()))), h = std::max(2, int(image->rows * (0.04 + 0.12 * random.share())));
        const cv::Rect hole(random.below(std::max(1, image->cols - w)), random.below(std::max(1, image->rows - h)), w, h);
        (*image)(hole & cv::Rect(0, 0, image->cols, image->rows)).setTo(cv::Scalar(kGrey, kGrey, kGrey));
    }
}

} // namespace

// ---- the recipe -----------------------------------------------------------------------------

QString DatasetRecipe::summary() const
{
    QStringList parts;
    if (!leaveOut.isEmpty())
        parts << tr("without %1").arg(leaveOut.join(QStringLiteral(", ")));
    if (!rename.isEmpty()) {
        QStringList names;
        for (auto it = rename.constBegin(); it != rename.constEnd(); ++it)
            names << tr("%1 as %2").arg(it.key(), it.value());
        parts << names.join(QStringLiteral(", "));
    }
    if (cuts())
        parts << tr("cut into %1 x %2 parts").arg(columns).arg(rows);
    const QString pixels = QStringLiteral("%1 x %2").arg(size.width()).arg(size.height());
    switch (fit) {
    case Fit::Keep:    break;
    case Fit::Stretch: parts << tr("stretched to %1").arg(pixels); break;
    case Fit::Pad:     parts << tr("fitted into %1 with grey beside it").arg(pixels); break;
    case Fit::Inside:  parts << tr("at most %1").arg(pixels); break;
    case Fit::Crop:    parts << tr("cropped to %1").arg(pixels); break;
    }
    if (grey)
        parts << tr("in grey");
    if (evenContrast)
        parts << tr("contrast evened");
    if (copies > 0)
        parts << tr("%n changed copies of each training image", copies);
    return parts.isEmpty() ? tr("Nothing is changed.") : parts.join(QStringLiteral("; ")) + QLatin1Char('.');
}

QJsonObject DatasetRecipe::toJson() const
{
    static const char *const fits[] = {"keep", "stretch", "pad", "inside", "crop"};
    QJsonObject names;
    for (auto it = rename.constBegin(); it != rename.constEnd(); ++it)
        names.insert(it.key(), it.value());
    return {{"rename", names}, {"leave_out", QJsonArray::fromStringList(leaveOut)}, {"fit", fits[int(fit)]}, {"width", size.width()}, {"height", size.height()},
            {"columns", columns}, {"rows", rows}, {"overlap", overlap}, {"empty_parts", emptyParts}, {"grey", grey}, {"even_contrast", evenContrast},
            {"copies", copies}, {"mirror", mirror}, {"upside_down", upsideDown}, {"quarter_turns", quarterTurns}, {"turn", turn}, {"shear", shear},
            {"crop", crop}, {"brightness", brightness}, {"contrast", contrast}, {"colour", colour}, {"blur", blur}, {"noise", noise}, {"holes", holes},
            {"mosaic", mosaic}, {"least_visible", leastVisible}, {"seed", qint64(seed)}};
}

DatasetRecipe DatasetRecipe::fromJson(const QJsonObject &json)
{
    DatasetRecipe r;
    const QJsonObject names = json["rename"].toObject();
    for (auto it = names.constBegin(); it != names.constEnd(); ++it) {
        if (!it.value().toString().simplified().isEmpty())
            r.rename.insert(it.key(), it.value().toString().simplified());
    }
    for (const QJsonValue &one : json["leave_out"].toArray())
        r.leaveOut << one.toString();
    r.fit = Fit(std::max<qsizetype>(0, QStringList({"keep", "stretch", "pad", "inside", "crop"}).indexOf(json["fit"].toString())));
    r.size = QSize(std::clamp(json["width"].toInt(640), 16, 16384), std::clamp(json["height"].toInt(640), 16, 16384));
    r.columns = std::clamp(json["columns"].toInt(1), 1, 20);
    r.rows = std::clamp(json["rows"].toInt(1), 1, 20);
    const auto number = [&json](const char *key, double usual, double most) { return std::clamp(json[QLatin1String(key)].toDouble(usual), 0.0, most); };
    r.overlap = number("overlap", 0.1, 0.8);
    r.emptyParts = json["empty_parts"].toBool();
    r.grey = json["grey"].toBool();
    r.evenContrast = json["even_contrast"].toBool();
    r.copies = std::clamp(json["copies"].toInt(), 0, 50);
    r.mirror = json["mirror"].toBool(true);
    r.upsideDown = json["upside_down"].toBool();
    r.quarterTurns = json["quarter_turns"].toBool();
    r.turn = number("turn", 0, 180);
    r.shear = number("shear", 0, 45);
    r.crop = number("crop", 0, 0.9);
    r.brightness = number("brightness", 0, 1);
    r.contrast = number("contrast", 0, 1);
    r.colour = number("colour", 0, 1);
    r.blur = number("blur", 0, 20);
    r.noise = number("noise", 0, 1);
    r.holes = std::clamp(json["holes"].toInt(), 0, 50);
    r.mosaic = number("mosaic", 0, 1);
    r.leastVisible = number("least_visible", 0.3, 1);
    r.seed = quint32(json["seed"].toInteger(1));
    return r;
}

// ---- a shape after a change --------------------------------------------------------------------

std::optional<AnnoShape> DatasetTransform::moved(const AnnoShape &shape, const QTransform &t, const QSizeF &size, double leastVisible, const QList<int> &mirrored)
{
    const QRectF area(QPointF(0, 0), size);
    const bool straight = (std::abs(t.m12()) < 1e-9 && std::abs(t.m21()) < 1e-9) || (std::abs(t.m11()) < 1e-9 && std::abs(t.m22()) < 1e-9);
    const double along = std::hypot(t.m11(), t.m12()), across = std::hypot(t.m21(), t.m22());
    const bool alike = std::abs(along - across) < 1e-6 * std::max(along, across) && std::abs(t.m11() * t.m21() + t.m12() * t.m22()) < 1e-6 * along * across;
    const bool flips = t.determinant() < 0.0;
    AnnoShape out = shape;
    const auto cutOff = [&out](double left) {
        if (left < 0.98)
            out.setAttribute(QLatin1String(kTruncatedAttribute), true);
    };
    const auto enough = [leastVisible](double left) { return left > 0.0 && left >= leastVisible; };

    switch (shape.type()) {
    case ShapeType::Rect:
    case ShapeType::Ellipse: {
        const QRectF rect = shape.rect();
        if (shape.type() == ShapeType::Rect && !shape.isRotated()) {
            QRectF box = t.mapRect(rect).normalized();
            if (!straight) {
                // Around the four corners of a turned box there is far too much room. The
                // object fills its box about like an ellipse does, so around that.
                const double w = rect.width() / 2, h = rect.height() / 2;
                const QPointF middle = t.map(rect.center());
                const double halfW = std::hypot(w * t.m11(), h * t.m21()), halfH = std::hypot(w * t.m12(), h * t.m22());
                box = QRectF(middle.x() - halfW, middle.y() - halfH, 2 * halfW, 2 * halfH);
            }
            const QRectF inside = box.intersected(area);
            const double left = box.width() * box.height() > 0.0 ? std::max(0.0, inside.width()) * std::max(0.0, inside.height()) / (box.width() * box.height()) : 0.0;
            if (!enough(left) || inside.width() < 1.0 || inside.height() < 1.0)
                return std::nullopt;
            out.setRect(inside);
            cutOff(left);
            return out;
        }
        if (alike) {
            const QPointF middle = t.map(rect.center());
            const QSizeF now(rect.width() * along, rect.height() * along);
            const double by = std::atan2(t.m12(), t.m11()) * 180.0 / M_PI;
            out.setRect(QRectF(middle.x() - now.width() / 2, middle.y() - now.height() / 2, now.width(), now.height()));
            out.setRotation(std::remainder((flips ? -shape.rotation() : shape.rotation()) + (flips ? by + 180.0 : by), 360.0));
            const QVector<QPointF> ring = out.outline();
            const double whole = areaOf(ring), left = whole > 0.0 ? areaOf(clipped(ring, area)) / whole : 0.0;
            if (!enough(left))
                return std::nullopt;
            cutOff(left);
            return out;
        }
        // Stretched or sheared it is neither any more: as an outline.
        out = shape.plain();
        if (out.type() == ShapeType::Rect) {
            AnnoShape ring = AnnoShape::makePolygon(shape.rotatedRectCorners(), shape.labelId());
            for (auto it = shape.attributes().constBegin(); it != shape.attributes().constEnd(); ++it)
                ring.setAttribute(it.key(), it.value());
            ring.setTrackId(shape.trackId());
            ring.setSource(shape.source());
            ring.setText(shape.text());
            out = ring;
        }
        return moved(out, t, size, leastVisible, mirrored);
    }
    case ShapeType::Polygon: {
        QVector<QPointF> ring = t.map(QPolygonF(shape.points()));
        QVector<QPointF> curve;
        for (const QPointF &handle : shape.curve())
            curve.append(t.map(handle) - t.map(QPointF(0, 0)));
        const QRectF around = QPolygonF(shape.isCurved() ? QPolygonF(AnnoShape::flattened(ring, curve, true)) : QPolygonF(ring)).boundingRect();
        if (area.contains(around)) {
            out.setPoints(ring);
            out.setCurve(curve);
            return out;
        }
        if (shape.isCurved())
            ring = AnnoShape::flattened(ring, curve, true);
        const QVector<QPointF> inside = clipped(ring, area);
        const double whole = areaOf(ring), left = whole > 0.0 ? areaOf(inside) / whole : 0.0;
        if (inside.size() < 3 || !enough(left))
            return std::nullopt;
        out.setCurve({});
        out.setPoints(inside);
        cutOff(left);
        return out;
    }
    case ShapeType::Polyline: {
        QVector<QPointF> curve;
        for (const QPointF &handle : shape.curve())
            curve.append(t.map(handle) - t.map(QPointF(0, 0)));
        const QVector<QPointF> line = t.map(QPolygonF(shape.points()));
        const QVector<QPointF> flat = shape.isCurved() ? AnnoShape::flattened(line, curve, false) : line;
        if (area.contains(QPolygonF(flat).boundingRect())) {
            out.setPoints(line);
            out.setCurve(curve);
            return out;
        }
        const QVector<QPointF> inside = clippedLine(flat, area);
        if (inside.size() < 2)
            return std::nullopt;
        out.setCurve({});
        out.setPoints(inside);
        return out;
    }
    case ShapeType::Keypoint:
    case ShapeType::Skeleton: {
        QVector<QPointF> points = t.map(QPolygonF(shape.points()));
        QVector<int> seen = shape.visibilityFlags();
        while (seen.size() < points.size())
            seen.append(int(PointVisibility::Visible));
        if (flips) {
            for (qsizetype i = 0; i + 1 < mirrored.size(); i += 2) {
                const int a = mirrored.at(i), b = mirrored.at(i + 1);
                if (a < points.size() && b < points.size()) {
                    std::swap(points[a], points[b]);
                    std::swap(seen[a], seen[b]);
                }
            }
        }
        int labelled = 0, left = 0;
        for (qsizetype i = 0; i < points.size(); ++i) {
            if (seen.at(i) == int(PointVisibility::NotLabeled))
                continue;
            ++labelled;
            if (area.contains(points.at(i)))
                ++left;
            else
                seen[i] = int(PointVisibility::NotLabeled);
            points[i] = QPointF(std::clamp(points.at(i).x(), area.left(), area.right()), std::clamp(points.at(i).y(), area.top(), area.bottom()));
        }
        if (labelled == 0 || !enough(double(left) / labelled))
            return std::nullopt;
        out.setPoints(points);
        out.setVisibilityFlags(seen);
        cutOff(double(left) / labelled);
        return out;
    }
    default:
        return out;
    }
}

// ---- one image ------------------------------------------------------------------------------------

namespace {

// Whether so much is cut off to fill the size that what was said of the image may not be on it.
bool cutsToFill(const QSize &image, const DatasetRecipe &recipe)
{
    if (recipe.fit != DatasetRecipe::Fit::Crop || recipe.size.isEmpty() || image.isEmpty())
        return false;
    const double sx = double(recipe.size.width()) / image.width(), sy = double(recipe.size.height()) / image.height();
    return std::min(sx, sy) < 0.95 * std::max(sx, sy);
}

// Links name two objects, so they follow when these get other names. A link goes when one of
// its objects is not on the image any more.
void follow(QVector<ShapeLink> *links, const QHash<QString, QString> &names)
{
    links->removeIf([&names](const ShapeLink &link) { return !names.contains(link.from) || !names.contains(link.to); });
    for (ShapeLink &link : *links) {
        link.from = names.value(link.from);
        link.to = names.value(link.to);
    }
}

} // namespace

QVector<DatasetTransform::Sample> DatasetTransform::samplesOf(const Project &project, int frame, DatasetPart part, const DatasetRecipe &recipe,
                                                              const QList<int> &trainingFrames)
{
    QVector<Sample> samples;
    const cv::Mat original = qImageToBgrMat(project.frameAt(frame));
    if (original.empty())
        return samples;
    const LabelSchema &schema = project.labelSchema();
    const auto wanted = [&](int of) {
        QVector<AnnoShape> shapes;
        for (const AnnoShape &shape : project.resolvedShapes(of)) {
            const LabelClass *label = schema.findClass(shape.labelId());
            if (label && recipe.leaveOut.contains(label->name))
                continue;
            shapes.append(shape);
        }
        return shapes;
    };
    const auto place = [&](const QVector<AnnoShape> &shapes, const QTransform &t, const QSizeF &size, Sample *sample) {
        for (const AnnoShape &shape : shapes) {
            QList<int> mirrored;
            if (shape.type() == ShapeType::Skeleton && t.determinant() < 0.0)
                mirrored = DetectorDataset::mirrored(schema.templateForClass(shape.labelId()).pointNames);
            // A crowd is one however little of it is left.
            const bool crowd = shape.attributes().value(QLatin1String(ShapeAttribute::kCrowd)).toInt() == 1;
            if (const auto there = moved(shape, t, size, crowd ? 0.0 : recipe.leastVisible, mirrored))
                sample->shapes.append(*there);
            else
                ++sample->dropped;
        }
    };
    const QVector<AnnoShape> shapes = wanted(frame);
    const FrameAnnotations &stored = project.annotationsAt(frame);

    // Parts share their edge with the next one, so an object there is whole on one of them.
    QVector<QRect> areas;
    if (recipe.cuts()) {
        const auto stretches = [&recipe](int whole, int count) {
            QVector<QPair<int, int>> out;
            const double length = whole / (count - (count - 1) * recipe.overlap);
            for (int i = 0; i < count; ++i) {
                const int from = std::clamp(int(std::lround(i * length * (1.0 - recipe.overlap))), 0, whole - 1);
                const int to = i + 1 == count ? whole : std::min(whole, int(std::lround(from + length)));
                out.append({from, to});
            }
            return out;
        };
        for (const auto &[top, bottom] : stretches(original.rows, recipe.rows)) {
            for (const auto &[left, right] : stretches(original.cols, recipe.columns))
                areas.append(QRect(left, top, right - left, bottom - top));
        }
    } else {
        areas.append(QRect(0, 0, original.cols, original.rows));
    }

    for (int number = 0; number < areas.size(); ++number) {
        const QRect area = areas.at(number);
        const cv::Mat piece = original(cv::Rect(area.x(), area.y(), area.width(), area.height()));
        const QTransform cut = QTransform::fromTranslate(-area.x(), -area.y());
        Sample plain;
        QTransform fit;
        cv::Mat image = fitted(piece, recipe, &fit);
        if (image.data == piece.data)
            image = piece.clone();
        look(&image, recipe);
        place(shapes, cut * fit, QSizeF(image.cols, image.rows), &plain);
        if (recipe.cuts()) {
            plain.what = tr("part %1").arg(number + 1);
            plain.sameView = false;
            // Of an image that only has classes, every part has them as well.
            if (plain.shapes.isEmpty() && !recipe.emptyParts && !(shapes.isEmpty() && !stored.imageClasses().isEmpty()))
                continue;
        }
        if (cutsToFill(area.size(), recipe))
            plain.sameView = false;
        plain.links = stored.links();
        plain.image = asRgb(image);
        samples.append(plain);

        const bool grey = recipe.colour > 0.0 || recipe.noise > 0.0 ? isGrey(piece) : false;
        for (int copy = 0; part == DatasetPart::Train && copy < recipe.copies; ++copy) {
            Random random(recipe.seed * 1000003u + quint32(frame) * 7919u + quint32(number) * 131u + quint32(copy));
            Sample one;
            one.isCopy = true;
            QStringList said;
            const bool four = recipe.mosaic > 0.0 && trainingFrames.size() >= 4 && random.share() < recipe.mosaic;
            if (four) {
                // This image and three others, each in a corner.
                const cv::Size whole = recipe.fit == DatasetRecipe::Fit::Keep ? cv::Size(piece.cols, piece.rows) : cv::Size(recipe.size.width(), recipe.size.height());
                cv::Mat canvas(whole, CV_8UC3, cv::Scalar(kGrey, kGrey, kGrey));
                const int midX = int(whole.width * (0.35 + 0.3 * random.share())), midY = int(whole.height * (0.35 + 0.3 * random.share()));
                const cv::Rect corners[] = {{0, 0, midX, midY}, {midX, 0, whole.width - midX, midY}, {0, midY, midX, whole.height - midY},
                                            {midX, midY, whole.width - midX, whole.height - midY}};
                for (int i = 0; i < 4; ++i) {
                    const int other = i == 0 ? frame : trainingFrames.at(random.below(int(trainingFrames.size())));
                    const cv::Mat from = i == 0 ? piece : qImageToBgrMat(project.frameAt(other));
                    if (from.empty())
                        continue;
                    if (i > 0)
                        one.others.append(other);
                    QTransform change;
                    bool same = true;
                    QStringList ignored;
                    cv::Mat changed = varied(from, recipe, random, &change, &ignored, &same);
                    DatasetRecipe filled = recipe;
                    filled.fit = DatasetRecipe::Fit::Crop;
                    filled.size = QSize(corners[i].width, corners[i].height);
                    QTransform into;
                    const cv::Mat corner = fitted(changed, filled, &into);
                    corner.copyTo(canvas(corners[i]));
                    Sample part4;
                    place(i == 0 ? shapes : wanted(other), (i == 0 ? cut : QTransform()) * change * into, QSizeF(corner.cols, corner.rows), &part4);
                    QVector<AnnoShape> placed;
                    for (AnnoShape &shape : part4.shapes) {
                        if (const auto there = moved(shape, QTransform::fromTranslate(corners[i].x, corners[i].y), QSizeF(whole.width, whole.height), 0.0))
                            placed.append(*there);
                    }
                    // Each image counts its objects of several pieces from 1.
                    ShapeEdits::tieAnew(&placed, one.shapes);
                    one.shapes += placed;
                    one.dropped += part4.dropped;
                }
                look(&canvas, recipe);
                light(&canvas, recipe, random, grey, &said);
                one.image = asRgb(canvas);
                one.sameView = false;
                said.prepend(tr("put together from four"));
            } else {
                QTransform change, into;
                const cv::Mat changed = varied(piece, recipe, random, &change, &said, &one.sameView);
                cv::Mat ready = fitted(changed, recipe, &into);
                if (ready.data == changed.data)
                    ready = changed.clone();
                look(&ready, recipe);
                light(&ready, recipe, random, grey, &said);
                place(shapes, cut * change * into, QSizeF(ready.cols, ready.rows), &one);
                one.image = asRgb(ready);
                one.sameView = one.sameView && !recipe.cuts() && !cutsToFill(QSize(changed.cols, changed.rows), recipe);
                one.links = stored.links();
            }
            one.what = tr("copy %1").arg(copy + 1) + (said.isEmpty() ? QString() : QStringLiteral(": ") + said.join(QStringLiteral(", ")));
            QHash<QString, QString> names;
            for (AnnoShape &shape : one.shapes) {
                const QString was = shape.ref();
                shape.setId(QUuid::createUuid().toString(QUuid::WithoutBraces));
                shape.setTrackId(-1);
                shape.removeAttribute(QLatin1String(ShapeAttribute::kTrackOfPieces));
                names.insert(was, shape.ref());
            }
            follow(&one.links, names);
            samples.append(one);
        }
    }
    // "The man on the left" is on the right of a mirrored image, and mirrored writing cannot
    // be read.
    for (Sample &sample : samples) {
        if (sample.sameView)
            continue;
        for (AnnoShape &shape : sample.shapes)
            shape.setText({});
    }
    return samples;
}

// ---- the whole dataset ---------------------------------------------------------------------------------

DatasetTransform::Result DatasetTransform::prepare(const Project &project, const ExportOptions &options, const DatasetRecipe &recipe, const QString &folder, Project *out)
{
    Result result;
    const QList<int> frames = FrameExporter::framesToExport(project, options);
    if (frames.isEmpty()) {
        result.error = tr("There are no images to export with these settings.");
        return result;
    }
    const QDir root(folder);
    if (!root.mkpath(QStringLiteral("."))) {
        result.error = tr("Could not make the folder %1.").arg(QDir::toNativeSeparators(folder));
        return result;
    }
    const SplitPlan plan = planSplit(project, frames, options);
    result.notes = plan.notes;
    result.split = plan.record;
    QList<int> training;
    for (qsizetype i = 0; i < frames.size(); ++i) {
        if (plan.parts.at(i) == DatasetPart::Train)
            training << frames.at(i);
    }

    // The classes as they are called afterwards. Those that keep nothing stay out.
    ImportedDataset dataset;
    dataset.imageDirectory = root.absolutePath();
    dataset.keepReview = true;
    QHash<int, int> become;
    for (const LabelClass &label : project.labelSchema().classes()) {
        if (recipe.leaveOut.contains(label.name))
            continue;
        const QString name = recipe.rename.value(label.name, label.name);
        if (const LabelClass *there = dataset.schema.findClassByName(name)) {
            become.insert(label.id, there->id);
            continue;
        }
        const int id = dataset.schema.addClass(name, label.color);
        become.insert(label.id, id);
        dataset.schema.setClassFields(id, label.fields);
        dataset.schema.setClassWords(id, label.words);
        if (!label.keypointTemplateId.isEmpty()) {
            if (const KeypointTemplate *skeleton = project.labelSchema().findKeypointTemplate(label.keypointTemplateId)) {
                dataset.schema.addKeypointTemplate(*skeleton);
                dataset.schema.setClassKeypointTemplate(id, skeleton->id);
            }
        }
    }
    for (const LabelClass &label : project.labelSchema().classes()) {
        const int parent = become.value(label.parentId, -1);
        if (become.contains(label.id) && parent >= 0 && parent != become.value(label.id))
            dataset.schema.setClassParent(become.value(label.id), parent);
    }
    dataset.imageClasses = project.imageClasses();
    // Tracks stay tracks only where every image is still there once.
    const bool tracks = !recipe.cuts() && recipe.copies == 0;

    FrameExporter::NameAllocator names;
    for (qsizetype i = 0; i < frames.size(); ++i) {
        if (!options.keepGoing(int(i), int(frames.size())))
            return result;
        const int frame = frames.at(i);
        const FrameAnnotations &stored = project.annotationsAt(frame);
        const QVector<Sample> samples = samplesOf(project, frame, plan.parts.at(i), recipe, training);
        if (samples.isEmpty() && !recipe.cuts())
            result.notes << tr("%1 could not be read.").arg(project.frameLabel(frame));
        const QString stem = QFileInfo(FrameExporter::imageFileName(project, frame)).completeBaseName();
        int number = 0;
        for (const Sample &sample : samples) {
            ++number;
            // PNG for grey thermal images and masks costs little; photographs would be huge.
            const bool photograph = QFileInfo(project.framePath(frame)).suffix().startsWith(QLatin1String("jp"), Qt::CaseInsensitive);
            const QString wanted = (samples.size() == 1 ? stem : QStringLiteral("%1_%2").arg(stem).arg(number)) + (photograph ? QStringLiteral(".jpg") : QStringLiteral(".png"));
            const QString name = names.claim(QString(), wanted);
            // Qt would write the resolution of the screen into the file, and the same export
            // would differ from computer to computer.
            QImage image = sample.image;
            image.setDotsPerMeterX(3780);
            image.setDotsPerMeterY(3780);
            if (!image.save(root.filePath(name), nullptr, photograph ? 95 : -1)) {
                result.error = tr("Could not write %1. Is the disk full?").arg(QDir::toNativeSeparators(root.filePath(name)));
                return result;
            }
            FrameAnnotations labels;
            labels.setImageSize(image.size());
            QHash<QString, QString> refs;
            for (AnnoShape shape : sample.shapes) {
                const QString was = shape.ref();
                shape.setLabelId(become.value(shape.labelId(), -1));
                if (!tracks) {
                    shape.setTrackId(-1);
                    shape.removeAttribute(QLatin1String(ShapeAttribute::kTrackOfPieces));
                }
                refs.insert(was, shape.ref());
                labels.addShape(shape);
            }
            QVector<ShapeLink> links = sample.links;
            follow(&links, refs);
            labels.setLinks(links);
            labels.setStatus(stored.status());
            // By day, and a street: that says nothing about the other three.
            if (sample.others.isEmpty()) {
                labels.setImageClasses(stored.imageClasses());
                labels.setFields(stored.fields());
            }
            labels.setTags(stored.tags());
            if (sample.sameView)
                labels.setTexts(stored.texts());
            // An object that was hardly visible is one that has no label now.
            labels.setBoxesComplete(stored.boxesComplete() && std::all_of(sample.others.cbegin(), sample.others.cend(), [&project](int other) { return project.annotationsAt(other).boxesComplete(); }));
            dataset.imageFileNames << name;
            dataset.byFileName.insert(name, labels);
            dataset.parts.insert(name, plan.parts.at(i));
            result.dropped += sample.dropped;
            ++(sample.isCopy ? result.copies : result.images);
        }
    }
    if (dataset.imageFileNames.isEmpty()) {
        result.error = tr("Nothing is left with these settings.");
        return result;
    }
    const IoReport applied = DatasetImporter::apply(*out, dataset, true, tracks, true);
    if (!applied.ok) {
        result.error = applied.error;
        return result;
    }
    out->setQuestionWordings(project.questionWordings());
    // As the plan divided them, so that the export does not divide them anew.
    DatasetSplit split;
    split.seed = plan.record.seed;
    split.val = options.valSplit;
    split.test = options.testSplit;
    for (int frame = 0; frame < out->frameCount(); ++frame)
        split.frames.insert(frame, dataset.parts.value(out->frameLabel(frame), DatasetPart::Train));
    if (options.hasSplits())
        out->setDatasetSplit(split);
    if (result.dropped > 0)
        result.notes << tr("%n label(s) are left out, as hardly anything of them is on the image any more.", result.dropped);
    result.ok = true;
    return result;
}

IoReport DatasetTransform::exportWith(const IDatasetFormat &format, const Project &project, ExportOptions options, const DatasetRecipe &recipe)
{
    IoReport report;
    if (!FileIO::makePath(options.outputDir)) {
        report.fail(tr("Could not make the folder %1.").arg(QDir::toNativeSeparators(options.outputDir)));
        return report;
    }
    // Images that lie on another computer are changed there.
    const bool there = RemoteDisk::isRemote(project.sourcePath()) && !project.isVideoSource();
    const bool thither = RemoteDisk::isRemote(options.outputDir);
    // Formats clear and fill their folders by the images of the project they are given, which
    // are the changed ones here. So it is looked at beforehand whether those of the project
    // itself lie there: among them, the changed ones would replace or be mixed with them.
    const auto isInTheWay = [&format, &project, &options](const Project &given) {
        FrameExporter::OwnImages own(project);
        for (const QString &path : format.filesReplacedByExport(given, options)) {
            if (own.contains(path))
                return true;
        }
        return false;
    };
    options.copyImages = true;
    // One without images, but with the classes that folders may be named after.
    Project bare;
    bare.setLabelSchema(project.labelSchema());
    bare.setImageClasses(project.imageClasses());
    if (isInTheWay(bare)) {
        report.fail(FrameExporter::ownImagesText());
        return report;
    }
    // Many formats also write images without a shape: those with a class, a caption or a
    // question, and for vision-language models those on which nothing is. All of them are made,
    // and the format leaves out what it does not want.
    const auto *talking = dynamic_cast<const VlmFormat *>(&format);
    ExportOptions chosen = options;
    if (format.writesEveryTask() || format.supportsTask(DatasetTask::Classification))
        chosen.includeTextFrames = true;
    if (talking && chosen.emptyFrames == ExportOptions::EmptyFrames::Skip)
        chosen.emptyFrames = ExportOptions::EmptyFrames::ReviewedOnly;
    QTemporaryDir made(there || thither ? QDir::tempPath() + QStringLiteral("/being-made-XXXXXX") : QDir(options.outputDir).filePath(QStringLiteral(".being-made-XXXXXX")));
    if (!made.isValid()) {
        report.fail(made.errorString());
        return report;
    }
    QString folderThere;
    const auto tidyUp = qScopeGuard([&folderThere] {
        // Only the one that was made for this, wherever the name came from.
        if (folderThere.contains(QLatin1String("/for-others/exports/")))
            RemoteDisk::remove(folderThere, false, true, nullptr);
    });
    Project changed;
    const Result prepared = there ? RemoteWork::prepareExport(project, chosen, recipe, &folderThere, &changed)
                                  : prepare(project, chosen, recipe, made.filePath(QStringLiteral("images")), &changed);
    if (!prepared.ok) {
        report.fail(prepared.error.isEmpty() ? QStringLiteral("Export cancelled.") : prepared.error);
        return report;
    }
    if (isInTheWay(changed)) {
        report.fail(FrameExporter::ownImagesText());
        return report;
    }
    changed.setImagesAreTemporary(true);
    changed.setMadeFrom(project);
    options.newSplit = false;
    // What is in there was chosen already.
    options.everyNth = 1;
    options.leaveOutNeedsFix = false;
    options.onlyChecked = false;
    if (recipe.cuts() && recipe.emptyParts)
        options.emptyFrames = ExportOptions::EmptyFrames::All;
    report = format.exportDataset(changed, options);
    report.split = prepared.split;
    if (!options.hasSplits())
        report.split.reset();
    for (const QString &note : prepared.notes)
        report.note(note);
    const int talks = int(project.mediaTexts().conversations.size() + project.mediaTexts().events.size());
    if (talking && talks > 0)
        report.note(tr("%n chat(s) and event(s) about several images or a stretch of video are left out: they do not fit changed images.", talks));
    if (report.ok)
        report.note(prepared.copies > 0 ? tr("%1 images and %2 changed copies of training images were made.").arg(prepared.images).arg(prepared.copies)
                                        : tr("%1 images were made.").arg(prepared.images));
    return report;
}
