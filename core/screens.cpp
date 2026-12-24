#include "screens.h"

#include "labelclass.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QSet>
#include <QUuid>

#include <algorithm>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("Screens", text);
}

struct KindName
{
    const char *id;
    const char *name;
};
// In the order of ScreenPart::Kind.
const KindName kKinds[] = {
    {"image", QT_TRANSLATE_NOOP("Screens", "Image")}, {"second_image", QT_TRANSLATE_NOOP("Screens", "Second image")}, {"video", QT_TRANSLATE_NOOP("Screens", "Video")},
    {"sound", QT_TRANSLATE_NOOP("Screens", "Sound")}, {"choice", QT_TRANSLATE_NOOP("Screens", "Choice")}, {"rating", QT_TRANSLATE_NOOP("Screens", "Stars")},
    {"number", QT_TRANSLATE_NOOP("Screens", "Number")}, {"date", QT_TRANSLATE_NOOP("Screens", "Date")}, {"text", QT_TRANSLATE_NOOP("Screens", "Text")},
    {"ranking", QT_TRANSLATE_NOOP("Screens", "Order")}, {"answers", QT_TRANSLATE_NOOP("Screens", "Better answer")}, {"heading", QT_TRANSLATE_NOOP("Screens", "Heading")},
    {"note", QT_TRANSLATE_NOOP("Screens", "Explanation")},
};

ScreenPart made(ScreenPart::Kind kind, const char *name, const QString &title, const QRect &cells, const QStringList &options = {})
{
    ScreenPart one;
    one.kind = kind;
    one.name = QLatin1String(name);
    one.title = title;
    one.cells = cells;
    one.options = options;
    return one;
}

} // namespace

QString ScreenPart::kindName(Kind kind)
{
    return tr(kKinds[int(kind)].name);
}

QStringList ScreenPart::kindIds()
{
    QStringList ids;
    for (const KindName &one : kKinds)
        ids << QLatin1String(one.id);
    return ids;
}

bool ScreenPart::operator==(const ScreenPart &other) const
{
    return toJson() == other.toJson();
}

QJsonObject ScreenPart::toJson() const
{
    QJsonObject json{{"kind", kKinds[int(kind)].id}, {"cells", QJsonArray{cells.x(), cells.y(), cells.width(), cells.height()}}};
    if (!name.isEmpty())
        json["name"] = name;
    if (!title.isEmpty())
        json["title"] = title;
    if (!options.isEmpty())
        json["options"] = QJsonArray::fromStringList(options);
    for (const auto &[key, on] : {std::pair("several", several), std::pair("image_class", imageClass), std::pair("required", required), std::pair("tools", tools)}) {
        if (on)
            json[QLatin1String(key)] = true;
    }
    if (kind == Kind::Number || kind == Kind::Rating)
        json["most"] = most;
    if (kind == Kind::Number)
        json["least"] = least;
    if (lines != 1)
        json["lines"] = lines;
    if (!onlyWhen.isEmpty())
        json["only_when"] = onlyWhen;
    return json;
}

ScreenPart ScreenPart::fromJson(const QJsonObject &json)
{
    ScreenPart part;
    const int kind = int(kindIds().indexOf(json["kind"].toString()));
    part.kind = kind < 0 ? Kind::Note : Kind(kind);
    part.name = json["name"].toString();
    part.title = json["title"].toString();
    const QJsonArray n = json["cells"].toArray();
    if (n.size() == 4)
        part.cells = QRect(n[0].toInt(), n[1].toInt(), std::max(1, n[2].toInt()), std::max(1, n[3].toInt()));
    for (const QJsonValue &one : json["options"].toArray())
        part.options << one.toString();
    part.several = json["several"].toBool();
    part.imageClass = json["image_class"].toBool();
    part.required = json["required"].toBool();
    part.tools = json["tools"].toBool();
    part.least = json["least"].toDouble(0.0);
    part.most = json["most"].toDouble(5.0);
    part.lines = std::clamp(json["lines"].toInt(1), 1, 40);
    part.onlyWhen = json["only_when"].toString();
    return part;
}

int Screen::rows() const
{
    int rows = 0;
    for (const ScreenPart &one : parts)
        rows = std::max(rows, one.cells.y() + one.cells.height());
    return rows;
}

const ScreenPart *Screen::part(const QString &wanted) const
{
    for (const ScreenPart &one : parts) {
        if (!one.name.isEmpty() && one.name.compare(wanted, Qt::CaseInsensitive) == 0)
            return &one;
    }
    return nullptr;
}

bool Screen::shown(const ScreenPart &part, const QVariantMap &answers)
{
    QString field, wanted;
    if (part.onlyWhen.trimmed().isEmpty() || !ClassField::readCondition(part.onlyWhen, &field, &wanted))
        return true;
    for (auto it = answers.constBegin(); it != answers.constEnd(); ++it) {
        if (it.key().compare(field, Qt::CaseInsensitive) != 0)
            continue;
        // Of several ticked ones any.
        const QStringList given = it.value().canConvert<QStringList>() ? it.value().toStringList() : QStringList{it.value().toString()};
        return std::any_of(given.cbegin(), given.cend(), [&wanted](const QString &one) { return one.compare(wanted, Qt::CaseInsensitive) == 0; });
    }
    return false;
}

QString Screen::missing(const QVariantMap &answers) const
{
    for (const ScreenPart &one : parts) {
        if (!one.asks() || !one.required || !shown(one, answers))
            continue;
        const QVariant value = answers.value(one.name);
        if (!value.isValid() || (value.canConvert<QStringList>() ? value.toStringList().join(QString()) : value.toString()).trimmed().isEmpty())
            return one.title.isEmpty() ? one.name : one.title;
    }
    return QString();
}

QStringList Screen::problems() const
{
    QStringList said;
    if (parts.isEmpty())
        said << tr("There is nothing on it yet.");
    QSet<QString> names;
    bool asks = false;
    for (qsizetype i = 0; i < parts.size(); ++i) {
        const ScreenPart &one = parts.at(i);
        const QString what = one.title.isEmpty() ? ScreenPart::kindName(one.kind) : one.title.left(40);
        asks = asks || one.asks();
        if (one.asks()) {
            if (one.name.trimmed().isEmpty())
                said << tr("\"%1\" has no name for its answer.").arg(what);
            else if (names.contains(one.name.toLower()))
                said << tr("Two parts are called \"%1\".").arg(one.name);
            names.insert(one.name.toLower());
        }
        if ((one.kind == ScreenPart::Kind::Choice || one.kind == ScreenPart::Kind::Ranking) && one.options.size() < 2)
            said << tr("\"%1\" needs at least two options.").arg(what);
        if (one.kind == ScreenPart::Kind::Number && one.least >= one.most)
            said << tr("\"%1\" has no numbers between its least and its most.").arg(what);
        if (one.cells.x() < 0 || one.cells.y() < 0 || one.cells.x() + one.cells.width() > kColumns)
            said << tr("\"%1\" is beside the grid.").arg(what);
        for (qsizetype k = i + 1; k < parts.size(); ++k) {
            // Two that are never shown together may share a place.
            if (one.cells.intersects(parts.at(k).cells) && one.onlyWhen.isEmpty() && parts.at(k).onlyWhen.isEmpty())
                said << tr("\"%1\" and \"%2\" lie on each other.").arg(what, parts.at(k).title.isEmpty() ? ScreenPart::kindName(parts.at(k).kind) : parts.at(k).title.left(40));
        }
        if (!one.onlyWhen.trimmed().isEmpty()) {
            QString field, value;
            if (!ClassField::readCondition(one.onlyWhen, &field, &value))
                said << tr("The condition of \"%1\" is written like this: quality = bad").arg(what);
            else if (const ScreenPart *other = part(field); !other || !other->asks() || other == &one)
                said << tr("The condition of \"%1\" asks for \"%2\", and there is no such question.").arg(what, field);
        }
        if (one.kind == ScreenPart::Kind::Answers && unit != Unit::Comparisons)
            said << tr("\"%1\" needs a screen that goes through comparisons.").arg(what);
    }
    if (!parts.isEmpty() && !asks)
        said << tr("Nothing on it asks for an answer.");
    return said;
}

QString Screen::freeName(const QString &wanted) const
{
    QString base;
    for (const QChar c : wanted.toLower().simplified())
        base += c.isLetterOrNumber() ? c : QLatin1Char('_');
    base = base.left(24);
    while (base.endsWith(QLatin1Char('_')))
        base.chop(1);
    if (base.isEmpty())
        base = QStringLiteral("answer");
    QString name = base;
    for (int number = 2; part(name); ++number)
        name = QStringLiteral("%1_%2").arg(base).arg(number);
    return name;
}

QRect Screen::freePlace(const QSize &size) const
{
    const QSize wanted(std::min(size.width(), kColumns), size.height());
    for (int y = 0; y <= rows(); ++y) {
        for (int x = 0; x + wanted.width() <= kColumns; ++x) {
            const QRect place(QPoint(x, y), wanted);
            if (std::none_of(parts.cbegin(), parts.cend(), [&place](const ScreenPart &one) { return one.cells.intersects(place); }))
                return place;
        }
    }
    return QRect(QPoint(0, rows()), wanted);
}

QJsonObject Screen::toJson() const
{
    QJsonArray list;
    for (const ScreenPart &one : parts)
        list.append(one.toJson());
    QJsonObject json{{"id", id}, {"name", name}, {"goes_through", unit == Unit::Images ? "images" : unit == Unit::Stretches ? "stretches" : "comparisons"}, {"parts", list}};
    if (unit == Unit::Stretches)
        json["seconds"] = seconds;
    return json;
}

Screen Screen::fromJson(const QJsonObject &json)
{
    Screen screen;
    screen.id = json["id"].toString();
    screen.name = json["name"].toString();
    const QString through = json["goes_through"].toString();
    screen.unit = through == QLatin1String("stretches") ? Unit::Stretches : through == QLatin1String("comparisons") ? Unit::Comparisons : Unit::Images;
    screen.seconds = std::max(0.1, json["seconds"].toDouble(10.0));
    for (const QJsonValue &one : json["parts"].toArray())
        screen.parts.append(ScreenPart::fromJson(one.toObject()));
    return screen;
}

QVector<Screen> Screen::ready()
{
    using Kind = ScreenPart::Kind;
    QVector<Screen> screens(4);
    Screen &one = screens[0];
    one.name = tr("One image with questions");
    one.parts = {made(Kind::Image, "", {}, {0, 0, 8, 12}), made(Kind::Choice, "usable", tr("Can this image be used?"), {8, 0, 4, 2}, {tr("yes"), tr("no")}),
                 made(Kind::Choice, "problem", tr("What is wrong with it?"), {8, 2, 4, 3}, {tr("blurred"), tr("too dark"), tr("something in the way")}), made(Kind::Rating, "quality", tr("How good is it?"), {8, 5, 4, 1}),
                 made(Kind::Text, "remarks", tr("Remarks"), {8, 6, 4, 3})};
    one.parts[0].tools = true;
    one.parts[1].required = true;
    one.parts[2].several = true;
    one.parts[2].onlyWhen = QStringLiteral("usable = %1").arg(tr("no"));
    one.parts[4].lines = 4;
    Screen &two = screens[1];
    two.name = tr("The better answer");
    two.unit = Unit::Comparisons;
    two.parts = {made(Kind::Image, "", {}, {0, 0, 5, 12}), made(Kind::Answers, "better", tr("Which answer is the better one?"), {5, 0, 7, 9}), made(Kind::Text, "why", tr("Why?"), {5, 9, 7, 2})};
    two.parts[1].required = true;
    two.parts[2].lines = 2;
    Screen &three = screens[2];
    three.name = tr("Two images side by side");
    three.parts = {made(Kind::Image, "", {}, {0, 0, 6, 10}), made(Kind::SecondImage, "", {}, {6, 0, 6, 10}), made(Kind::Choice, "same", tr("Do both show the same?"), {0, 10, 6, 2}, {tr("yes"), tr("moved"), tr("no")}),
                   made(Kind::Text, "remarks", tr("Remarks"), {6, 10, 6, 2})};
    three.parts[0].tools = true;
    Screen &four = screens[3];
    four.name = tr("Video in pieces");
    four.unit = Unit::Stretches;
    four.parts = {made(Kind::Video, "", {}, {0, 0, 8, 12}), made(Kind::Choice, "what", tr("What happens?"), {8, 0, 4, 4}, {tr("nothing"), tr("somebody comes"), tr("somebody leaves"), tr("something else")}),
                  made(Kind::Text, "description", tr("Describe it"), {8, 4, 4, 4})};
    four.parts[1].several = true;
    four.parts[2].lines = 5;
    for (Screen &screen : screens)
        screen.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    return screens;
}

bool Comparison::operator==(const Comparison &other) const
{
    return id == other.id && image == other.image && prompt == other.prompt && answers == other.answers && best == other.best && equal == other.equal && allBad == other.allBad && why == other.why;
}

QJsonObject Comparison::toJson() const
{
    QJsonArray list;
    for (const Candidate &one : answers) {
        QJsonObject candidate{{"text", one.text}};
        if (!one.from.isEmpty())
            candidate["from"] = one.from;
        list.append(candidate);
    }
    QJsonObject json{{"id", id}, {"prompt", prompt}, {"answers", list}};
    if (!image.isEmpty())
        json["image"] = image;
    if (best >= 0)
        json["best"] = best;
    if (equal)
        json["equal"] = true;
    if (allBad)
        json["all_bad"] = true;
    if (!why.isEmpty())
        json["why"] = why;
    return json;
}

Comparison Comparison::fromJson(const QJsonObject &json)
{
    Comparison one;
    one.id = json["id"].toString();
    one.image = json["image"].toString();
    one.prompt = json["prompt"].toString();
    for (const QJsonValue &v : json["answers"].toArray())
        one.answers.append({v["text"].toString(), v["from"].toString()});
    one.best = json["best"].toInt(-1);
    one.equal = json["equal"].toBool();
    one.allBad = json["all_bad"].toBool();
    one.why = json["why"].toString();
    return one;
}

QJsonObject PairRule::toJson() const
{
    QJsonArray numbers;
    for (double one : correction)
        numbers.append(one);
    return {{"from", from == From::Table ? "table" : "name"}, {"folder", folder}, {"replace", replace}, {"with", with}, {"table", table}, {"correction", numbers}};
}

PairRule PairRule::fromJson(const QJsonObject &json)
{
    PairRule rule;
    rule.from = json["from"].toString() == QLatin1String("table") ? From::Table : From::Name;
    rule.folder = json["folder"].toString();
    rule.replace = json["replace"].toString();
    rule.with = json["with"].toString();
    rule.table = json["table"].toString();
    for (const QJsonValue &one : json["correction"].toArray())
        rule.correction.append(one.toDouble());
    if (rule.correction.size() != 6)
        rule.correction.clear();
    return rule;
}

const Screen *ScreenBook::screen(const QString &id) const
{
    for (const Screen &one : screens) {
        if (one.id == id)
            return &one;
    }
    return nullptr;
}

void ScreenBook::setScreen(const Screen &screen)
{
    for (Screen &one : screens) {
        if (one.id == screen.id) {
            one = screen;
            return;
        }
    }
    screens.append(screen);
}

void ScreenBook::removeScreen(const QString &id)
{
    screens.removeIf([&id](const Screen &one) { return one.id == id; });
    answers.remove(id);
}

int ScreenBook::indexOfComparison(const QString &id) const
{
    for (int i = 0; i < comparisons.size(); ++i) {
        if (comparisons.at(i).id == id)
            return i;
    }
    return -1;
}

QJsonObject ScreenBook::toJson() const
{
    QJsonObject json;
    QJsonArray list;
    for (const Screen &one : screens)
        list.append(one.toJson());
    if (!list.isEmpty())
        json["screens"] = list;
    QJsonObject given;
    for (auto screen = answers.constBegin(); screen != answers.constEnd(); ++screen) {
        QJsonObject items;
        for (auto item = screen->constBegin(); item != screen->constEnd(); ++item) {
            if (!item->isEmpty())
                items.insert(item.key(), QJsonObject::fromVariantMap(item.value()));
        }
        if (!items.isEmpty())
            given.insert(screen.key(), items);
    }
    if (!given.isEmpty())
        json["answers"] = given;
    QJsonArray compared;
    for (const Comparison &one : comparisons)
        compared.append(one.toJson());
    if (!compared.isEmpty())
        json["comparisons"] = compared;
    if (!(pairs == PairRule()))
        json["pairs"] = pairs.toJson();
    return json;
}

ScreenBook ScreenBook::fromJson(const QJsonObject &json)
{
    ScreenBook book;
    for (const QJsonValue &one : json["screens"].toArray())
        book.screens.append(Screen::fromJson(one.toObject()));
    const QJsonObject given = json["answers"].toObject();
    for (auto screen = given.constBegin(); screen != given.constEnd(); ++screen) {
        const QJsonObject items = screen->toObject();
        for (auto item = items.constBegin(); item != items.constEnd(); ++item)
            book.answers[screen.key()].insert(item.key(), item->toObject().toVariantMap());
    }
    for (const QJsonValue &one : json["comparisons"].toArray())
        book.comparisons.append(Comparison::fromJson(one.toObject()));
    if (json.contains("pairs"))
        book.pairs = PairRule::fromJson(json["pairs"].toObject());
    return book;
}
