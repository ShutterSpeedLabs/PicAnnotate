#include "mediatexts.h"

#include <QUuid>

#include <algorithm>

namespace {

QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
}

} // namespace

Conversation Conversation::aboutImages(const QList<int> &frames)
{
    Conversation c;
    c.id = newId();
    c.kind = Kind::Images;
    c.frames = frames;
    return c;
}

Conversation Conversation::aboutClip(int from, int to)
{
    Conversation c;
    c.id = newId();
    c.kind = Kind::Clip;
    c.from = std::min(from, to);
    c.to = std::max(from, to);
    return c;
}

bool Conversation::isEmpty() const
{
    return std::all_of(turns.begin(), turns.end(), [](const Turn &turn) { return turn.isEmpty(); });
}

bool Conversation::operator==(const Conversation &other) const
{
    return id == other.id && kind == other.kind && frames == other.frames && from == other.from && to == other.to
           && turns == other.turns && language == other.language && origin == other.origin;
}

QJsonObject Conversation::toJson() const
{
    QJsonObject obj{{"id", id}, {"lang", language}};
    if (kind == Kind::Clip) {
        obj["from"] = from;
        obj["to"] = to;
    } else {
        QJsonArray list;
        for (int frame : frames)
            list.append(frame);
        obj["frames"] = list;
    }
    QJsonArray said;
    for (const Turn &turn : turns)
        said.append(QJsonObject{{"question", turn.question}, {"answer", turn.answer}});
    obj["turns"] = said;
    origin.writeTo(&obj);
    return obj;
}

Conversation Conversation::fromJson(const QJsonObject &obj)
{
    Conversation c;
    c.id = obj["id"].toString();
    if (c.id.isEmpty())
        c.id = newId();
    c.kind = obj.contains(QLatin1String("frames")) ? Kind::Images : Kind::Clip;
    for (const QJsonValue &frame : obj["frames"].toArray())
        c.frames.append(frame.toInt(-1));
    c.from = obj["from"].toInt(-1);
    c.to = obj["to"].toInt(-1);
    for (const QJsonValue &turn : obj["turns"].toArray())
        c.turns.append({turn["question"].toString(), turn["answer"].toString()});
    c.language = obj["lang"].toString(QStringLiteral("en"));
    c.origin = TextOrigin::readFrom(obj);
    return c;
}

TimedEvent TimedEvent::between(int from, int to, const QString &text)
{
    TimedEvent event;
    event.id = newId();
    event.from = std::min(from, to);
    event.to = std::max(from, to);
    event.text = text;
    return event;
}

bool TimedEvent::operator==(const TimedEvent &other) const
{
    return id == other.id && from == other.from && to == other.to && text == other.text && language == other.language
           && origin == other.origin;
}

QJsonObject TimedEvent::toJson() const
{
    QJsonObject obj{{"id", id}, {"from", from}, {"to", to}, {"text", text}, {"lang", language}};
    origin.writeTo(&obj);
    return obj;
}

TimedEvent TimedEvent::fromJson(const QJsonObject &obj)
{
    TimedEvent event;
    event.id = obj["id"].toString();
    if (event.id.isEmpty())
        event.id = newId();
    event.from = obj["from"].toInt(-1);
    event.to = obj["to"].toInt(-1);
    event.text = obj["text"].toString();
    event.language = obj["lang"].toString(QStringLiteral("en"));
    event.origin = TextOrigin::readFrom(obj);
    return event;
}

bool MediaTexts::operator==(const MediaTexts &other) const
{
    return conversations == other.conversations && events == other.events && eventsComplete == other.eventsComplete
           && imagesPerSecond == other.imagesPerSecond && missing == other.missing;
}

int MediaTexts::indexOfConversation(const QString &id) const
{
    for (int i = 0; i < conversations.size(); ++i) {
        if (conversations.at(i).id == id)
            return i;
    }
    return -1;
}

int MediaTexts::indexOfEvent(const QString &id) const
{
    for (int i = 0; i < events.size(); ++i) {
        if (events.at(i).id == id)
            return i;
    }
    return -1;
}

QJsonObject MediaTexts::toJson() const
{
    QJsonObject obj;
    QJsonArray chats;
    for (const Conversation &c : conversations)
        chats.append(c.toJson());
    if (!chats.isEmpty())
        obj["conversations"] = chats;
    QJsonArray happened;
    for (const TimedEvent &event : events)
        happened.append(event.toJson());
    if (!happened.isEmpty())
        obj["events"] = happened;
    if (eventsComplete)
        obj["eventsComplete"] = true;
    if (imagesPerSecond > 0.0)
        obj["imagesPerSecond"] = imagesPerSecond;
    if (!missing.isEmpty())
        obj["missing"] = missing;
    return obj;
}

MediaTexts MediaTexts::fromJson(const QJsonObject &obj, const std::function<int(int)> &mapFrame,
                                const std::function<QString(int)> &nameOf, const std::function<int(const QString &)> &frameOf)
{
    MediaTexts media;
    media.eventsComplete = obj["eventsComplete"].toBool();
    media.imagesPerSecond = obj["imagesPerSecond"].toDouble();

    // The numbers of the images an entry is about, in their order; and the entry with others.
    const auto framesOf = [](const QJsonObject &entry) {
        QList<int> frames;
        if (!entry.contains(QLatin1String("frames")))
            return QList<int>{entry["from"].toInt(-1), entry["to"].toInt(-1)};
        for (const QJsonValue &frame : entry["frames"].toArray())
            frames.append(frame.toInt(-1));
        return frames;
    };
    // Adds the entry when all of its images are there.
    const auto take = [&media](QJsonObject entry, const QList<int> &frames, bool isChat) {
        if (std::any_of(frames.begin(), frames.end(), [](int frame) { return frame < 0; }))
            return false;
        if (entry.contains(QLatin1String("frames"))) {
            QJsonArray list;
            for (int frame : frames)
                list.append(frame);
            entry["frames"] = list;
        } else {
            if (frames.at(1) < frames.at(0))
                return false;
            entry["from"] = frames.at(0);
            entry["to"] = frames.at(1);
        }
        if (isChat)
            media.conversations.append(Conversation::fromJson(entry));
        else
            media.events.append(TimedEvent::fromJson(entry));
        return true;
    };

    for (const char *kind : {"conversations", "events"}) {
        for (const QJsonValue &value : obj[QLatin1String(kind)].toArray()) {
            QJsonObject entry = value.toObject();
            const QList<int> saved = framesOf(entry);
            QList<int> frames;
            for (int frame : saved)
                frames.append(mapFrame(frame));
            if (take(entry, frames, qstrcmp(kind, "conversations") == 0))
                continue;
            if (nameOf) {
                QJsonArray files;
                for (int frame : saved)
                    files.append(nameOf(frame));
                entry["files"] = files;
            }
            media.missing.append(entry);
        }
    }
    // Those that were missing before. In a video a number stays what it was; one of a folder
    // from before their files were kept cannot be told any more.
    for (const QJsonValue &value : obj["missing"].toArray()) {
        QJsonObject entry = value.toObject();
        QList<int> frames;
        if (entry.contains(QLatin1String("files")) && frameOf) {
            for (const QJsonValue &file : entry["files"].toArray())
                frames.append(frameOf(file.toString()));
            entry.remove(QLatin1String("files"));
        } else if (!nameOf) {
            const QList<int> saved = framesOf(entry);
            for (int frame : saved)
                frames.append(mapFrame(frame));
        }
        if (frames.isEmpty() || frames.size() != framesOf(entry).size() || !take(entry, frames, entry.contains(QLatin1String("turns"))))
            media.missing.append(value);
    }
    return media;
}
