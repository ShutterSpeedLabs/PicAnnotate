#include "vlmmodels.h"

#include "vlmsyntax.h"

#include "../core/imagetext.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

using Vlm::Box;
using Vlm::Object;
using Vlm::Record;
using Vlm::Task;

namespace {

// 0 to 1000 with x before y, as Qwen, InternVL and Florence-2 have it (Gemma and
// PaliGemma put y first).
QString xyxy(const Box &box, int (*step)(double))
{
    return QStringLiteral("[%1, %2, %3, %4]")
        .arg(step(box.xmin)).arg(step(box.ymin)).arg(step(box.xmax)).arg(step(box.ymax));
}

// ---- Qwen3-VL and newer -----------------------------------------------------------
//
// Prompts and answers as in Qwen's own notebooks (cookbooks/2d_grounding.ipynb and
// ocr.ipynb), down to the tabs and spaces of the answers. One notebook speaks of 0
// to 1000 and the other of 0 to 999; staying below 1000 agrees with both.

int qwenStep(double v)
{
    return std::clamp(int(std::lround(v * 1000.0)), 0, 999);
}

QString jsonText(const QString &text)
{
    const QByteArray list = QJsonDocument(QJsonArray{text}).toJson(QJsonDocument::Compact);
    return QString::fromUtf8(list.mid(1, list.size() - 2));
}

QString qwenList(const QStringList &entries)
{
    if (entries.isEmpty())
        return QStringLiteral("```json\n[]\n```");
    return QStringLiteral("```json\n[\n\t") + entries.join(QStringLiteral(",\n\t")) + QStringLiteral("\n]\n```");
}

QString inLanguage(const QString &language, const QString &sentence)
{
    return language == QLatin1String("en") ? QString() : sentence.arg(languageDisplayName(language));
}

std::optional<VlmModels::Sample> qwen(const Record &record)
{
    VlmModels::Sample sample;
    QStringList entries;
    const auto boxes = [&](const char *key) {
        for (const Object &object : record.objects) {
            entries << QStringLiteral("{\"bbox_2d\": %1, \"%2\": %3}")
                           .arg(xyxy(object.box, qwenStep), QLatin1String(key), jsonText(object.label));
        }
        sample.answer = qwenList(entries);
    };
    switch (record.task) {
    case Task::DetectAll:
    case Task::DetectClass:
        sample.prompt = QStringLiteral("Locate every instance that belongs to the following categories: \"%1\". "
                                       "Report bbox coordinates in JSON format.")
                            .arg(record.classes.join(QStringLiteral(", ")));
        boxes("label");
        return sample;
    case Task::Refer:
        sample.prompt = QStringLiteral("Locate %1, output its bbox coordinates using JSON format.").arg(record.phrase);
        boxes("label");
        return sample;
    case Task::RegionText:
        sample.prompt = QStringLiteral("Spotting all the text in the image with line-level, and output in JSON format as "
                                       "[{'bbox_2d': [x1, y1, x2, y2], 'text_content': 'text'}, ...].");
        boxes("text_content");
        return sample;
    case Task::Keypoints:
        // Qwen's own point, once per keypoint; its notebook shows that a prompt may
        // ask for more keys by describing them.
        sample.prompt = QStringLiteral("Locate every instance that belongs to the following categories: \"%1\". For each "
                                       "one, report bbox coordinates and keypoints in JSON format like this: "
                                       "{\"bbox_2d\": [x1, y1, x2, y2], \"label\": \"%1\", \"keypoints\": "
                                       "[{\"point_2d\": [x, y], \"label\": \"keypoint name\"}]}")
                            .arg(record.classes.join(QStringLiteral(", ")));
        for (const Object &object : record.objects) {
            QStringList points;
            for (const Vlm::NamedPoint &point : object.points) {
                points << QStringLiteral("{\"point_2d\": [%1, %2], \"label\": %3%4}")
                              .arg(qwenStep(point.x)).arg(qwenStep(point.y))
                              .arg(jsonText(point.name),
                                   point.occluded ? QStringLiteral(", \"occluded\": true") : QString());
            }
            entries << QStringLiteral("{%1\"label\": %2, \"keypoints\": [%3]}")
                           .arg(object.hasBox ? QStringLiteral("\"bbox_2d\": %1, ").arg(xyxy(object.box, qwenStep))
                                              : QString(),
                                jsonText(object.label), points.join(QStringLiteral(", ")));
        }
        sample.answer = qwenList(entries);
        return sample;
    case Task::Caption:
        sample.prompt = record.language == QLatin1String("en")
                            ? QStringLiteral("Describe this image.")
                            : inLanguage(record.language, QStringLiteral("Describe this image in %1."));
        sample.answer = record.text;
        return sample;
    case Task::Question:
        sample.prompt = record.question;
        sample.answer = record.text;
        return sample;
    case Task::Ocr:
        sample.prompt = QStringLiteral("Read all the text in the image.");
        sample.answer = record.text;
        return sample;
    case Task::RegionCaption:
        sample.prompt = QStringLiteral("What is in this region of the image: {\"bbox_2d\": %1}?")
                            .arg(xyxy(record.region, qwenStep))
                        + inLanguage(record.language, QStringLiteral(" Answer in %1."));
        sample.answer = record.text;
        return sample;
    case Task::Segment:
    case Task::ReferSegment:
        break;
    }
    return std::nullopt;
}

// ---- InternVL -----------------------------------------------------------------------
//
// <ref>name</ref><box>[[x1, y1, x2, y2], ...]</box> from 0 to 1000, one line per
// class with all of its boxes: "Chat Data Format" in InternVL's documentation, which
// also has the first two prompts.

int internStep(double v)
{
    return std::clamp(int(std::lround(v * 1000.0)), 0, 1000);
}

QString internObjects(const QVector<Object> &objects)
{
    QStringList order;
    QMap<QString, QStringList> boxes;
    for (const Object &object : objects) {
        if (!boxes.contains(object.label))
            order << object.label;
        boxes[object.label] << xyxy(object.box, internStep);
    }
    QStringList lines;
    for (const QString &label : std::as_const(order)) {
        lines << QStringLiteral("<ref>%1</ref><box>[%2]</box>")
                     .arg(label, boxes.value(label).join(QStringLiteral(", ")));
    }
    return lines.isEmpty() ? QStringLiteral("None") : lines.join(QLatin1Char('\n'));
}

std::optional<VlmModels::Sample> internVl(const Record &record)
{
    const auto named = [&](QVector<Object> objects) {
        for (Object &object : objects)
            object.label = VlmModels::cleanName(VlmModel::InternVl, object.label);
        return objects;
    };
    VlmModels::Sample sample;
    switch (record.task) {
    case Task::DetectAll:
    case Task::DetectClass: {
        QStringList names;
        for (const QString &one : record.classes)
            names << VlmModels::cleanName(VlmModel::InternVl, one);
        sample.prompt = QStringLiteral("Please detect and label all objects in the following image and mark their "
                                       "positions. Categories: %1.").arg(names.join(QStringLiteral(", ")));
        sample.answer = internObjects(named(record.objects));
        return sample;
    }
    case Task::Refer:
        sample.prompt = QStringLiteral("Please provide the bounding box coordinate of the region this sentence "
                                       "describes: <ref>%1</ref>")
                            .arg(VlmModels::cleanName(VlmModel::InternVl, record.phrase));
        sample.answer = internObjects(named(record.objects));
        return sample;
    case Task::RegionText: {
        // One line per piece of text, in reading order; the same word twice stays twice.
        QStringList lines;
        for (const Object &object : record.objects) {
            if (VlmModels::cleanName(VlmModel::InternVl, object.label) != object.label)
                return std::nullopt;
            lines << QStringLiteral("<ref>%1</ref><box>[%2]</box>").arg(object.label, xyxy(object.box, internStep));
        }
        sample.prompt = QStringLiteral("Please read all the text in the image and mark its positions.");
        sample.answer = lines.isEmpty() ? QStringLiteral("None") : lines.join(QLatin1Char('\n'));
        return sample;
    }
    case Task::Caption:
        sample.prompt = record.language == QLatin1String("en")
                            ? QStringLiteral("Please describe the image.")
                            : inLanguage(record.language, QStringLiteral("Please describe the image in %1."));
        sample.answer = record.text;
        return sample;
    case Task::Question:
        sample.prompt = record.question;
        sample.answer = record.text;
        return sample;
    case Task::Ocr:
        sample.prompt = QStringLiteral("Please extract the text in the image.");
        sample.answer = record.text;
        return sample;
    case Task::RegionCaption:
        sample.prompt = QStringLiteral("Please provide a short description for this region: <box>[%1]</box>")
                            .arg(xyxy(record.region, internStep))
                        + inLanguage(record.language, QStringLiteral(" Answer in %1."));
        sample.answer = record.text;
        return sample;
    case Task::Segment:
    case Task::ReferSegment:
    case Task::Keypoints:
        break;
    }
    return std::nullopt;
}

// ---- Florence-2 -----------------------------------------------------------------------
//
// A task token, which the model's processor turns into a sentence, and answers with
// 1000 location tokens: the bin a coordinate falls into, x before y, as in the
// model's processing_florence2.py. That file reads more than one way of writing an
// answer; the one used here is what Florence-2-base itself writes.

QString florenceStep(double v)
{
    return QStringLiteral("<loc_%1>").arg(std::clamp(int(std::floor(v * 1000.0)), 0, 999));
}

QString florenceBox(const Box &box)
{
    return florenceStep(box.xmin) + florenceStep(box.ymin) + florenceStep(box.xmax) + florenceStep(box.ymax);
}

// The outline with only the points that shape it. Every point costs two of the
// 1024 tokens an answer may have, and an outline traced from a mask has hundreds.
QVector<QPointF> simplified(const QVector<QPointF> &points, double tolerance)
{
    if (points.size() <= 4)
        return points;
    // Douglas-Peucker on the two halves between the points that are farthest apart.
    std::vector<bool> keep(points.size(), false);
    int far = 0;
    double most = -1.0;
    for (int i = 1; i < points.size(); ++i) {
        const QPointF d = points.at(i) - points.at(0);
        if (QPointF::dotProduct(d, d) > most) {
            most = QPointF::dotProduct(d, d);
            far = i;
        }
    }
    keep[0] = keep[far] = true;
    QVector<QPair<int, int>> open{{0, far}, {far, int(points.size())}};
    while (!open.isEmpty()) {
        const auto [from, to] = open.takeLast();
        const QPointF a = points.at(from);
        const QPointF b = points.at(to % points.size());
        const QPointF along = b - a;
        const double length = std::hypot(along.x(), along.y());
        double worst = tolerance;
        int at = -1;
        for (int i = from + 1; i < to; ++i) {
            const QPointF p = points.at(i) - a;
            const double off = length > 0.0 ? std::abs(along.x() * p.y() - along.y() * p.x()) / length
                                            : std::hypot(p.x(), p.y());
            if (off > worst) {
                worst = off;
                at = i;
            }
        }
        if (at >= 0) {
            keep[at] = true;
            open << qMakePair(from, at) << qMakePair(at, to);
        }
    }
    QVector<QPointF> kept;
    for (int i = 0; i < points.size(); ++i) {
        if (keep[i])
            kept << points.at(i);
    }
    return kept.size() >= 3 ? kept : points;
}

// One object: its corners one after the other, the parts of a split object with
// <sep> between them. Several: each in <poly> tags of its own.
QString florenceOutlines(const QVector<Object> &objects)
{
    QStringList outlines;
    for (const Object &object : objects) {
        QStringList parts;
        for (const QVector<QPointF> &ring : object.outlines) {
            QString part;
            QString last;
            for (const QPointF &p : simplified(ring, 0.0015)) {
                const QString point = florenceStep(p.x()) + florenceStep(p.y());
                if (point != last)
                    part += point;   // close points can share a bin
                last = point;
            }
            parts << part;
        }
        outlines << parts.join(QStringLiteral("<sep>"));
    }
    if (outlines.size() <= 1)
        return outlines.value(0);
    return QStringLiteral("<poly>") + outlines.join(QStringLiteral("</poly><poly>")) + QStringLiteral("</poly>");
}

// A name once, then all the boxes that carry it.
QString florenceObjects(const QVector<Object> &objects)
{
    QStringList order;
    QMap<QString, QString> boxes;
    for (const Object &object : objects) {
        const QString label = VlmModels::cleanName(VlmModel::Florence2, object.label);
        if (!boxes.contains(label))
            order << label;
        boxes[label] += florenceBox(object.box);
    }
    QString text;
    for (const QString &label : std::as_const(order))
        text += label + boxes.value(label);
    return text;
}

std::optional<VlmModels::Sample> florence(const Record &record)
{
    const auto clean = [](const QString &name) { return VlmModels::cleanName(VlmModel::Florence2, name); };
    if (!VlmModels::knows(VlmModel::Florence2, record.language))
        return std::nullopt;
    VlmModels::Sample sample;
    switch (record.task) {
    case Task::DetectAll:
    case Task::DetectClass:
    case Task::Refer:
        sample.prompt = record.task == Task::DetectAll ? QStringLiteral("<OD>")
                        : record.task == Task::Refer   ? QStringLiteral("<CAPTION_TO_PHRASE_GROUNDING>") + clean(record.phrase)
                                                       : QStringLiteral("<OPEN_VOCABULARY_DETECTION>")
                                                             + clean(record.classes.value(0));
        sample.answer = florenceObjects(record.objects);
        return sample;
    case Task::Segment:
    case Task::ReferSegment:
        sample.prompt = QStringLiteral("<REFERRING_EXPRESSION_SEGMENTATION>")
                        + clean(record.task == Task::Segment ? record.classes.value(0) : record.phrase);
        sample.answer = florenceOutlines(record.objects);
        return sample;
    case Task::RegionText:
        // Four corners, clockwise from the top left, for text that may be slanted.
        sample.prompt = QStringLiteral("<OCR_WITH_REGION>");
        for (const Object &object : record.objects) {
            if (clean(object.label) != object.label)
                return std::nullopt;
            const Box &b = object.box;
            sample.answer += object.label + florenceStep(b.xmin) + florenceStep(b.ymin) + florenceStep(b.xmax)
                             + florenceStep(b.ymin) + florenceStep(b.xmax) + florenceStep(b.ymax)
                             + florenceStep(b.xmin) + florenceStep(b.ymax);
        }
        return sample;
    case Task::Caption:
        sample.prompt = QStringLiteral("<CAPTION>");
        sample.answer = record.text;
        return sample;
    case Task::Question:
        // Florence-2 has no task for questions; this token is learnt from the data, as
        // in Hugging Face's guide to fine-tuning it.
        sample.prompt = QStringLiteral("<VQA>") + record.question;
        sample.answer = record.text;
        return sample;
    case Task::Ocr:
        sample.prompt = QStringLiteral("<OCR>");
        sample.answer = record.text;
        return sample;
    case Task::RegionCaption:
        sample.prompt = QStringLiteral("<REGION_TO_DESCRIPTION>") + florenceBox(record.region);
        // The model itself repeats the region after its description.
        sample.answer = record.text + florenceBox(record.region);
        return sample;
    case Task::Keypoints:
        break;
    }
    return std::nullopt;
}

// The grid of 448-pixel tiles InternVL cuts an image into: of all grids with up to
// `most` tiles the one closest to its shape, as its image processor chooses it.
QSize internTiles(const QSize &image, int most)
{
    const double shape = double(image.width()) / image.height();
    const double area = double(image.width()) * image.height();
    QVector<QSize> grids;
    for (int w = 1; w <= most; ++w) {
        for (int h = 1; w * h <= most; ++h)
            grids << QSize(w, h);
    }
    std::stable_sort(grids.begin(), grids.end(),
                     [](const QSize &a, const QSize &b) { return a.width() * a.height() < b.width() * b.height(); });
    QSize best(1, 1);
    double least = std::numeric_limits<double>::infinity();
    for (const QSize &grid : std::as_const(grids)) {
        const double off = std::abs(shape - double(grid.width()) / grid.height());
        if (off < least) {
            least = off;
            best = grid;
        } else if (off == least && area > 0.5 * 448.0 * 448.0 * grid.width() * grid.height()) {
            best = grid;
        }
    }
    return best;
}

} // namespace

namespace VlmModels {

QList<VlmModel> all()
{
    return {VlmModel::PaliGemma, VlmModel::Gemma4, VlmModel::Qwen, VlmModel::InternVl, VlmModel::Florence2};
}

QString id(VlmModel model)
{
    switch (model) {
    case VlmModel::PaliGemma:
        return QStringLiteral("paligemma");
    case VlmModel::Gemma4:
        return QStringLiteral("gemma4");
    case VlmModel::Qwen:
        return QStringLiteral("qwen");
    case VlmModel::InternVl:
        return QStringLiteral("internvl");
    case VlmModel::Florence2:
        return QStringLiteral("florence2");
    }
    return QString();
}

QString name(VlmModel model)
{
    switch (model) {
    case VlmModel::PaliGemma:
        return QStringLiteral("PaliGemma");
    case VlmModel::Gemma4:
        return QStringLiteral("Gemma 4");
    case VlmModel::Qwen:
        return QStringLiteral("Qwen");
    case VlmModel::InternVl:
        return QStringLiteral("InternVL");
    case VlmModel::Florence2:
        return QStringLiteral("Florence-2");
    }
    return QString();
}

std::optional<VlmModel> fromId(const QString &text)
{
    for (VlmModel model : all()) {
        if (id(model) == text)
            return model;
    }
    return std::nullopt;
}

bool isChat(VlmModel model)
{
    return model == VlmModel::Gemma4 || model == VlmModel::Qwen || model == VlmModel::InternVl;
}

bool canDo(VlmModel model, Task task)
{
    switch (task) {
    case Task::Segment:
    case Task::ReferSegment:
        return model != VlmModel::Qwen && model != VlmModel::InternVl;
    case Task::Keypoints:
        return model != VlmModel::InternVl && model != VlmModel::Florence2;
    default:
        return true;
    }
}

bool knows(VlmModel model, const QString &language)
{
    return model != VlmModel::Florence2 || language.isEmpty() || language == QLatin1String("en");
}

QString cleanName(VlmModel model, const QString &name)
{
    QString clean = name;
    switch (model) {
    case VlmModel::PaliGemma:
        return PaliGemmaSyntax::cleanName(name);
    case VlmModel::Gemma4:
        return name;
    case VlmModel::Qwen:
        // The prompt lists the classes in one pair of quotes, with commas between.
        clean.replace(QLatin1Char('"'), QLatin1Char('\''));
        clean.replace(QLatin1Char(','), QLatin1Char(' '));
        break;
    case VlmModel::InternVl:
    case VlmModel::Florence2:
        clean.replace(QLatin1Char('<'), QLatin1Char('('));
        clean.replace(QLatin1Char('>'), QLatin1Char(')'));
        break;
    }
    return clean.simplified();
}

std::optional<Sample> write(VlmModel model, const Record &record, const QVector<QVector<int>> &segTokens)
{
    if (!canDo(model, record.task))
        return std::nullopt;
    switch (model) {
    case VlmModel::PaliGemma: {
        const std::optional<QString> suffix = PaliGemmaSyntax::suffix(record, segTokens);
        if (!suffix)
            return std::nullopt;
        return Sample{QString(), PaliGemmaSyntax::prefix(record), *suffix};
    }
    case VlmModel::Gemma4:
        return Sample{Gemma4Syntax::systemPrompt(record), Gemma4Syntax::prompt(record), Gemma4Syntax::answer(record)};
    case VlmModel::Qwen: {
        // Names appear in the prompt and in the answer, and must be the same there.
        Record named = record;
        for (QString &one : named.classes)
            one = cleanName(model, one);
        if (record.task != Task::RegionText && record.task != Task::Refer) {
            for (Object &object : named.objects)
                object.label = cleanName(model, object.label);
        }
        return qwen(named);
    }
    case VlmModel::InternVl:
        return internVl(record);
    case VlmModel::Florence2:
        return florence(record);
    }
    return std::nullopt;
}

QVector<int> imageSizes(VlmModel model)
{
    switch (model) {
    case VlmModel::PaliGemma:
        return {224, 448, 896};
    case VlmModel::Gemma4:
        return {70, 140, 280, 560, 1120};
    case VlmModel::Qwen:
        return {256, 512, 1024, 2048, 4096};
    case VlmModel::InternVl:
        return {1, 4, 6, 12};
    case VlmModel::Florence2:
        return {768};
    }
    return {};
}

int defaultImageSize(VlmModel model)
{
    switch (model) {
    case VlmModel::PaliGemma:
        return 448;
    case VlmModel::Gemma4:
        return 560;
    case VlmModel::Qwen:
        return 1024;
    case VlmModel::InternVl:
        return 12;
    case VlmModel::Florence2:
        return 768;
    }
    return 0;
}

QString imageSizeText(VlmModel model, int size)
{
    switch (model) {
    case VlmModel::PaliGemma:
    case VlmModel::Florence2:
        return QStringLiteral("%1 px").arg(size);
    case VlmModel::Gemma4:
    case VlmModel::Qwen:
        return QStringLiteral("%1 image tokens").arg(size);
    case VlmModel::InternVl:
        return size == 1 ? QStringLiteral("1 image tile") : QStringLiteral("%1 image tiles").arg(size);
    }
    return QString();
}

int tokenPixels(VlmModel model)
{
    switch (model) {
    case VlmModel::PaliGemma:
        return 14;
    case VlmModel::Gemma4:
        return 48;
    case VlmModel::Qwen:
    case VlmModel::Florence2:
        return 32;
    case VlmModel::InternVl:
        return 28;
    }
    return 1;
}

QSizeF tokensAcross(VlmModel model, const Box &box, const QSize &image, int size)
{
    const double w = box.xmax - box.xmin;
    const double h = box.ymax - box.ymin;
    switch (model) {
    case VlmModel::PaliGemma:
    case VlmModel::Florence2:   // squashed to a square
        return QSizeF(w * size / tokenPixels(model), h * size / tokenPixels(model));
    case VlmModel::Gemma4:
    case VlmModel::Qwen: {      // keeps its shape, that many tokens in all
        const double across = std::sqrt(double(size) * image.width() / image.height());
        return QSizeF(w * across, h * size / across);
    }
    case VlmModel::InternVl: {
        const QSize tiles = internTiles(image, size);
        return QSizeF(w * tiles.width() * 16.0, h * tiles.height() * 16.0);
    }
    }
    return QSizeF();
}

int longestText(VlmModel model, int size, bool *isLimit)
{
    if (isLimit)
        *isLimit = model == VlmModel::Florence2;
    switch (model) {
    case VlmModel::PaliGemma:
        return size <= 224 ? 128 : 512;
    case VlmModel::Florence2:
        return 1024;
    default:
        return 0;
    }
}

// Coordinates and mask codes are one token each; other scripts than Latin take more
// per letter.
int tokensOf(const QString &text)
{
    static const QRegularExpression special(QStringLiteral("<(?:loc_?\\d{1,4}|seg\\d{3}|/?poly|sep)>"));
    static const QRegularExpression space(QStringLiteral("\\s+"));
    int tokens = int(text.count(special));
    const QString rest = QString(text).replace(special, QStringLiteral(" "));
    for (const QString &word : rest.split(space, Qt::SkipEmptyParts)) {
        const bool latin = word.at(0).unicode() < 0x250;
        tokens += std::max(1, int(std::ceil(word.size() / (latin ? 5.0 : 2.5))));
    }
    return tokens;
}

} // namespace VlmModels
