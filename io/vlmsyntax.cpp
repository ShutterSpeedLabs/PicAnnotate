#include "vlmsyntax.h"

#include "../core/imagetext.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include <algorithm>
#include <cmath>

QString Vlm::taskName(const Record &record)
{
    switch (record.task) {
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
        return record.madeAbout.isEmpty() ? QStringLiteral("question")
                                          : QStringLiteral("question_") + record.madeAbout;
    case Task::Ocr:
        return QStringLiteral("ocr");
    case Task::Refer:
        return QStringLiteral("refer");
    case Task::RegionText:
        return QStringLiteral("region_text");
    case Task::ReferSegment:
        return QStringLiteral("refer_segment");
    case Task::RegionCaption:
        return QStringLiteral("region_caption");
    }
    return QString();
}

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

QString cleanName(const QString &name)
{
    QString clean = name;
    clean.replace(QLatin1Char(';'), QLatin1Char(','));
    clean.replace(QLatin1Char('<'), QLatin1Char('('));
    clean.replace(QLatin1Char('>'), QLatin1Char(')'));
    return clean.simplified();   // a line break would end the prompt
}

namespace {

QString nameList(const QStringList &names)
{
    QStringList clean;
    for (const QString &name : names)
        clean << cleanName(name);
    return clean.join(QStringLiteral(" ; "));
}

} // namespace

QString prefix(const Vlm::Record &record)
{
    using Vlm::Task;
    switch (record.task) {
    case Task::DetectAll:
    case Task::DetectClass:
        return QStringLiteral("detect ") + nameList(record.classes);
    case Task::Segment:
        return QStringLiteral("segment ") + nameList(record.classes);
    case Task::Keypoints:
        // Not one of PaliGemma's own tasks: a prefix of its own, learnt from
        // the data like any other fine-tuned task.
        return QStringLiteral("keypoints ") + nameList(record.classes);
    case Task::Caption:
        return QStringLiteral("caption ") + record.language;
    case Task::Question:
        return QStringLiteral("answer %1 %2").arg(record.language, record.question.simplified());
    case Task::Ocr:
        return QStringLiteral("ocr");
    case Task::Refer:
        return QStringLiteral("detect ") + cleanName(record.phrase);
    case Task::RegionText:
        return QStringLiteral("read text");
    case Task::ReferSegment:
        return QStringLiteral("segment ") + cleanName(record.phrase);
    case Task::RegionCaption:
        // PaliGemma's own form has no language, as it was trained on English.
        return QStringLiteral("caption ")
               + (record.language == QLatin1String("en") ? QString() : record.language + QLatin1Char(' '))
               + boxTokens(record.region);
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
        for (const Vlm::Object &object : record.objects)
            parts << boxTokens(object.box) + QLatin1Char(' ') + cleanName(object.label);
        return parts.join(QStringLiteral(" ; "));
    case Task::RegionText:
        for (const Vlm::Object &object : record.objects) {
            if (cleanName(object.label) != object.label)
                return std::nullopt;
            parts << boxTokens(object.box) + QLatin1Char(' ') + object.label;
        }
        return parts.join(QStringLiteral(" ; "));
    case Task::Segment:
    case Task::ReferSegment:
        if (segTokens.size() != record.objects.size())
            return std::nullopt;
        for (int i = 0; i < record.objects.size(); ++i) {
            if (segTokens.at(i).size() != 16)
                return std::nullopt;
            QString seg;
            for (int code : segTokens.at(i))
                seg += QStringLiteral("<seg%1>").arg(std::clamp(code, 0, 127), 3, 10, QLatin1Char('0'));
            parts << boxTokens(record.objects.at(i).box) + seg + QLatin1Char(' ')
                         + cleanName(record.task == Task::Segment ? record.objects.at(i).label : record.phrase);
        }
        return parts.join(QStringLiteral(" ; "));
    case Task::Keypoints:
        for (const Vlm::Object &object : record.objects) {
            QString part = object.hasBox ? boxTokens(object.box) + QLatin1Char(' ') : QString();
            part += cleanName(object.label);
            for (const Vlm::NamedPoint &point : object.points) {
                part += QLatin1Char(' ') + loc(point.y) + loc(point.x) + QLatin1Char(' ')
                        + cleanName(point.name);
                if (point.occluded)
                    part += QStringLiteral(" occluded");
            }
            parts << part;
        }
        return parts.join(QStringLiteral(" ; "));
    case Task::Caption:
    case Task::Question:
    case Task::Ocr:
    case Task::RegionCaption:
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

QString systemPrompt(const Vlm::Record &record)
{
    // Word for word from Google's segmentation notebook for Gemma 4.
    if (record.task == Vlm::Task::Segment || record.task == Vlm::Task::ReferSegment) {
        return QStringLiteral("when asked to segment objects in an image, return a JSON with the "
                              "following format: [{\"label\": \"...\", \"outline\": [[y, x], ...]}]");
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
        return QStringLiteral("segment ") + listPhrase(record.classes);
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
    case Task::ReferSegment:
        return QStringLiteral("segment ") + record.phrase;
    case Task::RegionCaption: {
        const QString box = QString::fromUtf8(QJsonDocument(boxJson(record.region)).toJson(QJsonDocument::Compact));
        return QStringLiteral("What is in the box %1? Its numbers are [ymin, xmin, ymax, xmax] from 0 to 1000.").arg(box)
               + (record.language == QLatin1String("en")
                      ? QString() : QStringLiteral(" Answer in %1.").arg(languageDisplayName(record.language)));
    }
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
    case Task::ReferSegment:
        for (const Vlm::Object &object : record.objects) {
            // An outline holds one ring, so the parts of a split object are
            // separate entries.
            for (const QVector<QPointF> &ring : object.outlines) {
                QJsonArray outline;
                for (const QPointF &p : ring) {
                    const QJsonArray point{grid(p.y()), grid(p.x())};
                    if (outline.isEmpty() || outline.last() != QJsonValue(point))
                        outline.append(point);   // close points can share a grid step
                }
                objects.append(QJsonObject{{"label", object.label}, {"outline", outline}});
            }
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
    case Task::RegionCaption:
        return record.text;
    }
    return QString();
}

} // namespace Gemma4Syntax
