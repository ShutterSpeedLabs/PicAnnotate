#include "frameannotations.h"

#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>

namespace {

QString statusToString(ReviewStatus status)
{
    switch (status) {
    case ReviewStatus::InProgress:
        return "in_progress";
    case ReviewStatus::Completed:
        return "completed";
    case ReviewStatus::Skipped:
        return "skipped";
    case ReviewStatus::NeedsFix:
        return "needs_fix";
    case ReviewStatus::Checked:
        return "checked";
    case ReviewStatus::Unlabeled:
    default:
        return "unlabeled";
    }
}

ReviewStatus statusFromString(const QString &s)
{
    if (s == "in_progress")
        return ReviewStatus::InProgress;
    if (s == "completed")
        return ReviewStatus::Completed;
    if (s == "skipped")
        return ReviewStatus::Skipped;
    if (s == "needs_fix")
        return ReviewStatus::NeedsFix;
    if (s == "checked")
        return ReviewStatus::Checked;
    return ReviewStatus::Unlabeled;
}

} // namespace

void FrameAnnotations::addShape(const AnnoShape &shape)
{
    m_shapes.append(shape);
}

void FrameAnnotations::insertShape(int index, const AnnoShape &shape)
{
    m_shapes.insert(qBound(0, index, m_shapes.size()), shape);
}

bool FrameAnnotations::removeShapeAt(int index)
{
    if (index < 0 || index >= m_shapes.size())
        return false;
    // A link with one end means nothing.
    const QString gone = m_shapes.at(index).ref();
    m_links.removeIf([&gone](const ShapeLink &link) { return link.from == gone || link.to == gone; });
    m_shapes.removeAt(index);
    return true;
}

bool FrameAnnotations::replaceShapeAt(int index, const AnnoShape &shape)
{
    if (index < 0 || index >= m_shapes.size())
        return false;
    m_shapes[index] = shape;
    return true;
}

const AnnoShape *FrameAnnotations::shapeAt(int index) const
{
    if (index < 0 || index >= m_shapes.size())
        return nullptr;
    return &m_shapes.at(index);
}

int FrameAnnotations::indexOfShapeId(const QString &id) const
{
    if (id.isEmpty())
        return -1;
    for (int i = 0; i < m_shapes.size(); ++i) {
        if (m_shapes.at(i).id() == id)
            return i;
    }
    return -1;
}

bool FrameAnnotations::relink(const QHash<QString, QString> &names)
{
    const auto isMeant = [&names](const ShapeLink &link) { return names.contains(link.from) || names.contains(link.to); };
    if (std::none_of(m_links.cbegin(), m_links.cend(), isMeant))
        return false;
    QVector<ShapeLink> links;
    for (ShapeLink link : std::as_const(m_links)) {
        if (isMeant(link)) {
            link.from = names.value(link.from, link.from);
            link.to = names.value(link.to, link.to);
            // Two that became one are not linked to themselves.
            if (link.from.isEmpty() || link.to.isEmpty() || link.from == link.to || links.contains(link))
                continue;
        }
        links.append(link);
    }
    m_links = links;
    return true;
}

void FrameAnnotations::setImageClasses(QVector<int> classIds)
{
    std::sort(classIds.begin(), classIds.end());
    classIds.erase(std::unique(classIds.begin(), classIds.end()), classIds.end());
    m_imageClasses = classIds;
}

void FrameAnnotations::setTags(const QStringList &tags)
{
    m_tags.clear();
    for (const QString &one : tags) {
        const QString tag = one.simplified();
        if (!tag.isEmpty() && !hasTag(tag))
            m_tags.append(tag);
    }
    m_tags.sort(Qt::CaseInsensitive);
}

void FrameAnnotations::keepSortingOf(const FrameAnnotations &other)
{
    m_tags = other.m_tags;
    m_leftOut = other.m_leftOut;
    m_leftOutWhy = other.m_leftOutWhy;
    if (!hasImageSize())
        m_imageSize = other.m_imageSize;
}

void FrameAnnotations::markDone(bool done, bool shapesFromTracks)
{
    const bool hasShapes = !m_shapes.isEmpty() || shapesFromTracks;
    if (done) {
        m_status = ReviewStatus::Completed;
        if (hasShapes || !hasContent())
            m_boxesComplete = true;
    } else {
        m_status = hasContent() ? ReviewStatus::InProgress : ReviewStatus::Unlabeled;
        m_boxesComplete = false;
    }
}

QJsonObject FrameAnnotations::toJson() const
{
    QJsonArray shapesArray;
    for (const AnnoShape &shape : m_shapes)
        shapesArray.append(shape.toJson());

    QJsonObject obj;
    obj["status"] = statusToString(m_status);
    // Written for a done frame either way, so that its absence marks a file
    // from before this was recorded.
    if (m_boxesComplete || isDone())
        obj["boxesComplete"] = m_boxesComplete;
    if (!m_reviewNote.isEmpty())
        obj["reviewNote"] = m_reviewNote;
    obj["shapes"] = shapesArray;
    if (hasImageSize()) {
        obj["imageWidth"] = m_imageSize.width();
        obj["imageHeight"] = m_imageSize.height();
    }
    if (!m_texts.isEmpty()) {
        QJsonArray texts;
        for (const ImageText &text : m_texts)
            texts.append(text.toJson());
        obj["texts"] = texts;
    }
    if (!m_imageClasses.isEmpty()) {
        QJsonArray classes;
        for (int id : m_imageClasses)
            classes.append(id);
        obj["imageClasses"] = classes;
    }
    if (!m_links.isEmpty()) {
        QJsonArray links;
        for (const ShapeLink &link : m_links)
            links.append(QJsonObject{{"from", link.from}, {"to", link.to}, {"name", link.name}});
        obj["links"] = links;
    }
    if (!m_tags.isEmpty())
        obj["tags"] = QJsonArray::fromStringList(m_tags);
    if (!m_fields.isEmpty())
        obj["fields"] = QJsonObject::fromVariantMap(m_fields);
    if (m_leftOut)
        obj["leftOut"] = m_leftOutWhy;
    return obj;
}

FrameAnnotations FrameAnnotations::fromJson(const QJsonObject &obj)
{
    FrameAnnotations frame;
    frame.m_status = statusFromString(obj["status"].toString());
    frame.m_reviewNote = obj["reviewNote"].toString();

    const int width = obj["imageWidth"].toInt(0);
    const int height = obj["imageHeight"].toInt(0);
    if (width > 0 && height > 0)
        frame.m_imageSize = QSize(width, height);

    const QJsonArray shapesArray = obj["shapes"].toArray();
    for (const QJsonValue &v : shapesArray)
        frame.m_shapes.append(AnnoShape::fromJson(v.toObject()));
    for (const QJsonValue &v : obj["texts"].toArray())
        frame.m_texts.append(ImageText::fromJson(v.toObject()));
    QVector<int> classes;
    for (const QJsonValue &v : obj["imageClasses"].toArray())
        classes.append(v.toInt(-1));
    classes.removeAll(-1);
    frame.setImageClasses(classes);
    for (const QJsonValue &v : obj["links"].toArray())
        frame.m_links.append({v["from"].toString(), v["to"].toString(), v["name"].toString()});
    QStringList tags;
    for (const QJsonValue &v : obj["tags"].toArray())
        tags.append(v.toString());
    frame.setTags(tags);
    frame.m_fields = obj["fields"].toObject().toVariantMap();
    frame.setLeftOut(obj.contains("leftOut"), obj["leftOut"].toString());

    // Older files: done meant complete, except that a frame with only text says
    // nothing about boxes. Project does the same for frames with tracks.
    if (obj.contains("boxesComplete"))
        frame.m_boxesComplete = obj["boxesComplete"].toBool();
    else if (frame.isDone())
        frame.m_boxesComplete = !frame.m_shapes.isEmpty() || frame.m_texts.isEmpty();
    return frame;
}
