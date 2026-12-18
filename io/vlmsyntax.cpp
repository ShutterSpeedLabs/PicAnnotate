#include "vlmsyntax.h"

#include "../core/imagetext.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include <algorithm>
#include <cmath>

// ---- PaliGemma -----------------------------------------------------------------

namespace PaliGemmaSyntax {

QString loc(double normalised)
{
    // As big_vision made PaliGemma's training data: round(v * 1023), rounding
    // halves to even like tf.round, clipped to the 1024 tokens.
    const int value = std::clamp(int(std::nearbyint(normalised * 1023.0)), 0, 1023);
    return QStringLiteral("<loc%1>").arg(value, 4, 10, QLatin1Char('0'));
}

QString boxTokens(const Vlm::Box &box)
{
    return loc(box.ymin) + loc(box.xmin) + loc(box.ymax) + loc(box.xmax);
}

QString prefix(const Vlm::Record &record)
{
    using Vlm::Task;
    switch (record.task) {
    case Task::DetectAll:
    case Task::DetectClass:
        return QStringLiteral("detect ") + record.classes.join(QStringLiteral(" ; "));
    case Task::Segment:
        return QStringLiteral("segment ") + record.classes.join(QStringLiteral(" ; "));
    case Task::Keypoints:
        // Not one of PaliGemma's own tasks: a prefix of its own, learnt from
        // the data like any other fine-tuned task.
        return QStringLiteral("keypoints ") + record.classes.join(QStringLiteral(" ; "));
    case Task::Caption:
        return QStringLiteral("caption ") + record.language;
    case Task::Question:
        return QStringLiteral("answer %1 %2").arg(record.language, record.question);
    case Task::Ocr:
        return QStringLiteral("ocr");
    case Task::Refer:
        return QStringLiteral("detect ") + record.phrase;
    case Task::RegionText:
        return QStringLiteral("read text");
    }
    return QString();
}

std::optional<QString> suffix(const Vlm::Record &record, const QVector<QVector<int>> &segTokens)
{
    using Vlm::Task;
    QStringList parts;
    switch (record.task) {
    case Task::DetectAll:
    case Task::DetectClass:
    case Task::Refer:
    case Task::RegionText:
        for (const Vlm::Object &object : record.objects)
            parts << boxTokens(object.box) + QLatin1Char(' ') + object.label;
        return parts.join(QStringLiteral(" ; "));
    case Task::Segment:
        if (segTokens.size() != record.objects.size())
            return std::nullopt;
        for (int i = 0; i < record.objects.size(); ++i) {
            if (segTokens.at(i).size() != 16)
                return std::nullopt;
            QString seg;
            for (int code : segTokens.at(i))
                seg += QStringLiteral("<seg%1>").arg(std::clamp(code, 0, 127), 3, 10, QLatin1Char('0'));
            parts << boxTokens(record.objects.at(i).box) + seg + QLatin1Char(' ')
                         + record.objects.at(i).label;
        }
        return parts.join(QStringLiteral(" ; "));
    case Task::Keypoints:
        for (const Vlm::Object &object : record.objects) {
            QString part = object.hasBox ? boxTokens(object.box) + QLatin1Char(' ') + object.label
                                         : object.label;
            for (const Vlm::NamedPoint &point : object.points) {
                part += QLatin1Char(' ') + loc(point.y) + loc(point.x) + QLatin1Char(' ') + point.name;
                if (point.occluded)
                    part += QStringLiteral(" occluded");
            }
            parts << part;
        }
        return parts.join(QStringLiteral(" ; "));
    case Task::Caption:
    case Task::Question:
    case Task::Ocr:
        return record.text;
    }
    return std::nullopt;
}

} // namespace PaliGemmaSyntax

// ---- Gemma 4 ---------------------------------------------------------------------

namespace Gemma4Syntax {

int grid(double normalised)
{
    return std::clamp(int(std::lround(normalised * 1000.0)), 0, 1000);
}

namespace {

QString listPhrase(const QStringList &items)
{
    if (items.size() <= 1)
        return items.value(0);
    return QStringList(items.mid(0, items.size() - 1)).join(QStringLiteral(", "))
           + QStringLiteral(" and ") + items.last();
}

QJsonArray boxJson(const Vlm::Box &box)
{
    // y before x on a 0-1000 grid: the order Gemma's own detection output uses.
    return QJsonArray{grid(box.ymin), grid(box.xmin), grid(box.ymax), grid(box.xmax)};
}

QString fenced(const QJsonArray &array)
{
    return QStringLiteral("```json\n%1\n```")
        .arg(QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact)));
}

} // namespace

QString taskName(Vlm::Task task)
{
    using Vlm::Task;
    switch (task) {
    case Task::DetectAll:
        return QStringLiteral("detect_all");
    case Task::DetectClass:
        return QStringLiteral("detect_class");
    case Task::Segment:
        return QStringLiteral("segment");
    case Task::Keypoints:
        return QStringLiteral("keypoints");
    case Task::Caption:
        return QStringLiteral("caption");
    case Task::Question:
        return QStringLiteral("question");
    case Task::Ocr:
        return QStringLiteral("ocr");
    case Task::Refer:
        return QStringLiteral("refer");
    case Task::RegionText:
        return QStringLiteral("region_text");
    }
    return QString();
}

QString prompt(const Vlm::Record &record)
{
    using Vlm::Task;
    switch (record.task) {
    case Task::DetectAll:
    case Task::DetectClass:
        return QStringLiteral("Detect %1. Output only JSON.").arg(listPhrase(record.classes));
    case Task::Segment:
        return QStringLiteral("Segment %1. Output only JSON with box_2d, polygon and label.")
            .arg(listPhrase(record.classes));
    case Task::Keypoints:
        return QStringLiteral("Find the keypoints of every %1. Output only JSON.")
            .arg(listPhrase(record.classes));
    case Task::Caption:
        return QStringLiteral("Describe this image in %1.").arg(languageDisplayName(record.language));
    case Task::Question:
        return record.question;
    case Task::Ocr:
        return QStringLiteral("Read all the text in this image.");
    case Task::Refer:
        return QStringLiteral("Detect %1. Output only JSON.").arg(record.phrase);
    case Task::RegionText:
        return QStringLiteral("Find every piece of text in this image and read it. Output only JSON.");
    }
    return QString();
}

QString answer(const Vlm::Record &record)
{
    using Vlm::Task;
    QJsonArray objects;
    switch (record.task) {
    case Task::DetectAll:
    case Task::DetectClass:
    case Task::Refer:
        for (const Vlm::Object &object : record.objects)
            objects.append(QJsonObject{{"box_2d", boxJson(object.box)}, {"label", object.label}});
        return fenced(objects);
    case Task::RegionText:
        for (const Vlm::Object &object : record.objects)
            objects.append(QJsonObject{{"box_2d", boxJson(object.box)}, {"text", object.label}});
        return fenced(objects);
    case Task::Segment:
        for (const Vlm::Object &object : record.objects) {
            QJsonArray polygon;
            for (const QPointF &p : object.polygon)
                polygon.append(QJsonArray{grid(p.y()), grid(p.x())});
            objects.append(QJsonObject{{"box_2d", boxJson(object.box)},
                                       {"label", object.label},
                                       {"polygon", polygon}});
        }
        return fenced(objects);
    case Task::Keypoints:
        for (const Vlm::Object &object : record.objects) {
            QJsonObject entry{{"label", object.label}};
            if (object.hasBox)
                entry["box_2d"] = boxJson(object.box);
            QJsonArray points;
            for (const Vlm::NamedPoint &point : object.points) {
                QJsonObject p{{"name", point.name},
                              {"point", QJsonArray{grid(point.y), grid(point.x)}}};
                if (point.occluded)
                    p["occluded"] = true;
                points.append(p);
            }
            entry["points"] = points;
            objects.append(entry);
        }
        return fenced(objects);
    case Task::Caption:
    case Task::Question:
    case Task::Ocr:
        return record.text;
    }
    return QString();
}

} // namespace Gemma4Syntax
