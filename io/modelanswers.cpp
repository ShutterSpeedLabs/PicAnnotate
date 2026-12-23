#include "modelanswers.h"

#include "vlmmodels.h"
#include "vlmrecords.h"

#include "../core/project.h"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>
#include <optional>

namespace {

double areaOf(const QRectF &r)
{
    return std::max(0.0, r.width()) * std::max(0.0, r.height());
}

double shared(const QRectF &a, const QRectF &b)
{
    return areaOf(a.intersected(b));
}

double overlapOf(const QRectF &a, const QRectF &b)
{
    const double both = shared(a, b);
    const double all = areaOf(a) + areaOf(b) - both;
    return all > 0.0 ? both / all : 0.0;
}

QString plainName(const QString &name)
{
    return name.simplified().toCaseFolded();
}

// What the answers say about one image, before it is compared.
struct Asked
{
    QSet<QString> classes;                         // plain names asked for
    QVector<QPair<ModelAnswers::Found, bool>> found;   // whether it came from a part of the image
};

// The same object may be in several answers: about all classes and about its own,
// about the whole image and about a part of it.
void addFound(Asked *asked, const ModelAnswers::Found &one, bool fromPart)
{
    for (auto &[other, otherFromPart] : asked->found) {
        if (plainName(other.label) != plainName(one.label))
            continue;
        const double smaller = std::min(areaOf(other.box), areaOf(one.box));
        const bool same = overlapOf(other.box, one.box) > 0.5
                          || ((fromPart || otherFromPart) && smaller > 0.0 && shared(other.box, one.box) / smaller > 0.7);
        if (!same)
            continue;
        if (areaOf(one.box) > areaOf(other.box)) {   // the other one was cut by the edge of a part
            other = one;
            otherFromPart = fromPart;
        }
        return;
    }
    asked->found.append({one, fromPart});
}

} // namespace

ModelAnswers::Result ModelAnswers::compare(const Project &project, const QString &path, double overlap)
{
    Result result;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        result.error = QStringLiteral("Could not read %1").arg(path);
        return result;
    }

    // Images by name, for a project whose images are in another order than at the export.
    QHash<QString, int> byName;
    for (int f = 0; f < project.frameCount(); ++f)
        byName.insert(project.frameLabel(f), f);
    const LabelSchema &schema = project.labelSchema();

    QMap<int, Asked> asked;
    std::optional<VlmModel> model;
    QHash<QString, int> labelIds;   // by the name as the model writes it
    while (!file.atEnd()) {
        const QByteArray line = file.readLine().trimmed();
        if (line.isEmpty())
            continue;
        const QJsonObject row = QJsonDocument::fromJson(line).object();
        const QJsonObject about = row[QStringLiteral("about")].toObject();
        if (about.isEmpty())
            continue;
        ++result.answers;
        if (!model) {
            result.format = about[QStringLiteral("format")].toString();
            model = VlmModels::fromId(result.format).value_or(VlmModel::PaliGemma);
            for (const LabelClass &label : schema.classes()) {
                const QString name = plainName(VlmModels::cleanName(*model, label.trainingName()));
                if (!labelIds.contains(name))
                    labelIds.insert(name, label.id);
            }
        }
        const QString name = about[QStringLiteral("name")].toString();
        int frame = about[QStringLiteral("frame")].toInt() - 1;
        if (frame < 0 || frame >= project.frameCount() || project.frameLabel(frame) != name)
            frame = byName.value(name, -1);
        if (frame < 0) {
            ++result.otherImages;
            continue;
        }

        const QString task = row[QStringLiteral("task")].toString();
        const QString got = row[QStringLiteral("got")].toString();
        if (!task.startsWith(QLatin1String("detect"))) {
            Text text;
            text.frame = frame;
            text.task = task;
            text.prompt = row[QStringLiteral("prompt")].toString();
            text.want = row[QStringLiteral("want")].toString();
            text.got = got;
            text.right = row[QStringLiteral("right")].toBool();
            result.textsRight += text.right ? 1 : 0;
            result.texts.append(text);
            continue;
        }

        Asked &here = asked[frame];
        for (const QJsonValue &one : about[QStringLiteral("classes")].toArray())
            here.classes.insert(plainName(VlmModels::cleanName(*model, one.toString())));
        const QJsonArray area = about[QStringLiteral("area")].toArray();
        const QRectF place(area.at(0).toDouble(), area.at(1).toDouble(), area.at(2).toDouble(), area.at(3).toDouble());
        const QSize whole = project.frameSize(frame);
        const bool fromPart = place.width() < whole.width() || place.height() < whole.height();
        const QJsonArray boxes = row[QStringLiteral("boxes")].toArray();
        if (boxes.isEmpty() && !row[QStringLiteral("right")].toBool() && !row[QStringLiteral("boxes")].isArray())
            ++result.unreadable;
        for (const QJsonValue &one : boxes) {
            const QJsonArray b = one[QStringLiteral("box")].toArray();
            Found found;
            found.label = one[QStringLiteral("label")].toString();
            found.labelId = labelIds.value(plainName(found.label), -1);
            found.box = QRectF(QPointF(place.x() + b.at(1).toDouble() * place.width(), place.y() + b.at(0).toDouble() * place.height()),
                               QPointF(place.x() + b.at(3).toDouble() * place.width(), place.y() + b.at(2).toDouble() * place.height()))
                            .normalized();
            if (b.size() == 4 && areaOf(found.box) > 0.0)
                addFound(&here, found, fromPart);
        }
    }
    if (result.answers == 0) {
        result.error = QStringLiteral("%1 has no answers that say which image they are about. Export the dataset again and "
                                      "score the model with the training script written beside it.").arg(path);
        return result;
    }

    QHash<QString, ClassResult> classes;
    for (auto it = asked.constBegin(); it != asked.constEnd(); ++it) {
        Image image;
        image.frame = it.key();
        for (const auto &[found, fromPart] : it->found)
            image.found.append(found);

        const QVector<AnnoShape> shapes = project.resolvedShapes(it.key());
        const QSize size = project.frameSize(it.key());
        QVector<QPair<int, QRectF>> truth;
        QVector<QRectF> crowds;
        const auto nameOf = [&](int labelId) {
            const LabelClass *label = schema.findClass(labelId);
            return label ? plainName(VlmModels::cleanName(*model, label->trainingName())) : QString();
        };
        for (int i = 0; i < shapes.size(); ++i) {
            const std::optional<Vlm::Box> box = Vlm::normalisedBox(shapes.at(i), size);
            if (!box || !it->classes.contains(nameOf(shapes.at(i).labelId())))
                continue;
            const QRectF pixels(QPointF(box->xmin * size.width(), box->ymin * size.height()),
                                QPointF(box->xmax * size.width(), box->ymax * size.height()));
            if (shapes.at(i).attributes().value(QLatin1String(ShapeAttribute::kCrowd)).toInt() == 1)
                crowds.append(pixels);
            else
                truth.append({i, pixels});
        }

        // The best match first; first the same class, then the same place under another name.
        QSet<int> usedShapes, usedFound;
        for (const bool sameClass : {true, false}) {
            struct Match { double overlap; int truth; int found; };
            QVector<Match> matches;
            for (int t = 0; t < truth.size(); ++t) {
                for (int f = 0; f < image.found.size(); ++f) {
                    if (usedShapes.contains(t) || usedFound.contains(f))
                        continue;
                    const bool same = nameOf(shapes.at(truth.at(t).first).labelId()) == plainName(image.found.at(f).label);
                    const double o = same == sameClass ? overlapOf(truth.at(t).second, image.found.at(f).box) : 0.0;
                    if (o >= overlap)
                        matches.append({o, t, f});
                }
            }
            std::stable_sort(matches.begin(), matches.end(), [](const Match &a, const Match &b) { return a.overlap > b.overlap; });
            for (const Match &match : std::as_const(matches)) {
                if (usedShapes.contains(match.truth) || usedFound.contains(match.found))
                    continue;
                usedShapes.insert(match.truth);
                usedFound.insert(match.found);
                (sameClass ? image.right : image.otherClass).append({truth.at(match.truth).first, match.found});
            }
        }
        for (int t = 0; t < truth.size(); ++t) {
            const QString name = nameOf(shapes.at(truth.at(t).first).labelId());
            ++classes[name].labelled;
            if (!usedShapes.contains(t))
                image.missed.append(truth.at(t).first);
        }
        for (const auto &pair : std::as_const(image.right))
            ++classes[nameOf(shapes.at(pair.first).labelId())].right;
        for (int f = 0; f < image.found.size(); ++f) {
            // One of a crowd that is labelled as a whole is neither right nor wrong.
            const QRectF &box = image.found.at(f).box;
            const bool inCrowd = std::any_of(crowds.begin(), crowds.end(),
                                             [&box](const QRectF &crowd) { return shared(crowd, box) > 0.5 * areaOf(box); });
            if (!usedFound.contains(f) && inCrowd)
                continue;
            ++classes[plainName(image.found.at(f).label)].found;
            if (!usedFound.contains(f))
                image.extra.append(f);
        }
        result.images.append(image);
    }

    for (const LabelClass &label : schema.classes()) {
        const QString name = plainName(VlmModels::cleanName(*model, label.trainingName()));
        if (!classes.contains(name))
            continue;
        ClassResult one = classes.take(name);
        one.name = label.trainingName();
        result.classes.append(one);
    }
    // Names the model made up.
    QStringList others = classes.keys();
    others.sort();
    for (const QString &name : std::as_const(others)) {
        ClassResult one = classes.value(name);
        one.name = name;
        result.classes.append(one);
    }
    std::stable_sort(result.images.begin(), result.images.end(), [](const Image &a, const Image &b) {
        return a.differences() > b.differences();
    });
    std::stable_sort(result.texts.begin(), result.texts.end(), [](const Text &a, const Text &b) { return !a.right && b.right; });
    result.ok = true;
    return result;
}
