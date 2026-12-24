#include "projectnotes.h"

#include <QJsonArray>

#include <algorithm>

void ProjectNotes::setSearch(const QString &name, const QString &search)
{
    const auto known = std::find_if(searches.begin(), searches.end(), [&](const QPair<QString, QString> &one) {
        return one.first.compare(name, Qt::CaseInsensitive) == 0;
    });
    if (search.trimmed().isEmpty()) {
        if (known != searches.end())
            searches.erase(known);
    } else if (known != searches.end()) {
        *known = {name, search};
    } else {
        searches.append({name, search});
    }
}

QJsonObject ProjectNotes::toJson() const
{
    QJsonObject obj;
    if (!searches.isEmpty()) {
        QJsonArray list;
        for (const auto &one : searches)
            list.append(QJsonObject{{"name", one.first}, {"search", one.second}});
        obj["searches"] = list;
    }
    if (!settled.isEmpty()) {
        QStringList keys(settled.begin(), settled.end());
        keys.sort();
        obj["settled"] = QJsonArray::fromStringList(keys);
    }
    if (!rounds.isEmpty()) {
        QJsonArray list;
        for (const TrainingRound &one : rounds) {
            QJsonObject round{{"trained", one.trained}, {"name", one.name}, {"task", one.task}, {"base", one.base}, {"images", one.images}, {"objects", one.objects}};
            if (one.score >= 0.0)
                round["score"] = one.score;
            if (one.score50 >= 0.0)
                round["score50"] = one.score50;
            for (const auto &[key, text] : {std::pair("on", one.measuredOn), std::pair("model", one.modelId), std::pair("folder", one.folder)}) {
                if (!text.isEmpty())
                    round[QLatin1String(key)] = text;
            }
            list.append(round);
        }
        obj["rounds"] = list;
    }
    if (imagesStayHere)
        obj["images_stay_here"] = true;
    return obj;
}

ProjectNotes ProjectNotes::fromJson(const QJsonObject &obj)
{
    ProjectNotes notes;
    for (const QJsonValue &v : obj["searches"].toArray())
        notes.setSearch(v["name"].toString(), v["search"].toString());
    for (const QJsonValue &v : obj["settled"].toArray())
        notes.settled.insert(v.toString());
    for (const QJsonValue &v : obj["rounds"].toArray()) {
        TrainingRound one;
        one.trained = v["trained"].toString();
        one.name = v["name"].toString();
        one.task = v["task"].toString();
        one.base = v["base"].toString();
        one.images = v["images"].toInt();
        one.objects = v["objects"].toInt();
        one.score = v["score"].toDouble(-1.0);
        one.score50 = v["score50"].toDouble(-1.0);
        one.measuredOn = v["on"].toString();
        one.modelId = v["model"].toString();
        one.folder = v["folder"].toString();
        notes.rounds.append(one);
    }
    notes.imagesStayHere = obj["images_stay_here"].toBool();
    return notes;
}
