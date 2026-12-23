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

MediaTexts MediaTexts::fromJson(const QJsonObject &obj, const std::function<int(int)> &mapFrame)
{
    MediaTexts media;
    media.eventsComplete = obj["eventsComplete"].toBool();
    media.imagesPerSecond = obj["imagesPerSecond"].toDouble();
    media.missing = obj["missing"].toArray();
    for (const QJsonValue &value : obj["conversations"].toArray()) {
        Conversation c = Conversation::fromJson(value.toObject());
        bool all = true;
        if (c.kind == Conversation::Kind::Clip) {
            c.from = mapFrame(c.from);
            c.to = mapFrame(c.to);
            all = c.from >= 0 && c.to >= c.from;
        } else {
            for (int &frame : c.frames) {
                frame = mapFrame(frame);
                all = all && frame >= 0;
            }
        }
        if (all)
            media.conversations.append(c);
        else
            media.missing.append(value);
    }
    for (const QJsonValue &value : obj["events"].toArray()) {
        TimedEvent event = TimedEvent::fromJson(value.toObject());
        event.from = mapFrame(event.from);
        event.to = mapFrame(event.to);
        if (event.from >= 0 && event.to >= event.from)
            media.events.append(event);
        else
            media.missing.append(value);
    }
    return media;
}
