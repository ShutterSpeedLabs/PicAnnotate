#include "seriesrule.h"

#include <QRegularExpression>

#include <algorithm>

SeriesRule::Place SeriesRule::placeOf(const QString &path) const
{
    const int slash = int(path.lastIndexOf(QLatin1Char('/')));
    const QString folder = slash < 0 ? QString() : path.left(slash);
    const QString name = path.mid(slash + 1);
    switch (kind) {
    case Kind::Folder: {
        int end = slash;
        for (int i = 0; i < above && end > 0; ++i)
            end = int(path.lastIndexOf(QLatin1Char('/'), end - 1));
        end = std::max(0, end);
        return {path.left(end), path.mid(end)};
    }
    case Kind::Name: {
        static const QRegularExpression digits(QStringLiteral("\\d+"));
        // The type of the file, .jp2 say, counts nothing.
        const int dot = int(name.lastIndexOf(QLatin1Char('.')));
        const QString stem = dot > 0 ? name.left(dot) : name;
        int seen = 0;
        for (auto it = digits.globalMatch(stem); it.hasNext(); ++seen) {
            const QRegularExpressionMatch match = it.next();
            if (seen == number) {
                return {folder + QLatin1Char('/') + stem.left(match.capturedStart()) + QLatin1Char('#') + stem.mid(match.capturedEnd()),
                        match.captured()};
            }
        }
        return {path, QString()};
    }
    case Kind::Automatic:
    case Kind::Alone:
        break;
    }
    return {path, QString()};
}

QJsonObject SeriesRule::toJson() const
{
    switch (kind) {
    case Kind::Folder: return {{"by", "folder"}, {"above", above}};
    case Kind::Name: return {{"by", "name"}, {"number", number}};
    case Kind::Alone: return {{"by", "nothing"}};
    case Kind::Automatic: break;
    }
    return {};
}

SeriesRule SeriesRule::fromJson(const QJsonObject &json)
{
    SeriesRule rule;
    const QString by = json["by"].toString();
    rule.kind = by == QLatin1String("folder") ? Kind::Folder : by == QLatin1String("name") ? Kind::Name
              : by == QLatin1String("nothing") ? Kind::Alone : Kind::Automatic;
    if (rule.kind == Kind::Folder)
        rule.above = std::clamp(json["above"].toInt(), 0, 50);
    if (rule.kind == Kind::Name)
        rule.number = std::clamp(json["number"].toInt(), 0, 50);
    return rule;
}
