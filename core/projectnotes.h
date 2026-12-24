#ifndef PROJECTNOTES_H
#define PROJECTNOTES_H

#include <QJsonObject>
#include <QPair>
#include <QSet>
#include <QString>
#include <QVector>

// A detector that was trained on this project: what it learnt from and how good it was.
struct TrainingRound
{
    QString trained;        // when, as in its model.json: tells the rounds apart
    QString name;
    QString task;           // "boxes", "outlines", "turned", "keypoints", "classes"
    QString base;           // "small", "medium" ...
    int images = 0;         // trained on
    int objects = 0;
    double score = -1.0;    // AP, or how many images got the right class
    double score50 = -1.0;  // AP with an overlap of a half
    QString measuredOn;     // "validation" or "test"
    QString modelId;        // in the Model Manager, once it was taken in
    QString folder;         // where it was trained
    bool operator==(const TrainingRound &other) const { return trained == other.trained && modelId == other.modelId && score == other.score; }
};

// What a project remembers besides its labels: searches under a name, and which findings
// of the quality check the user has looked at and found right. Not on the undo stack.
struct ProjectNotes
{
    QVector<QPair<QString, QString>> searches;   // name, search (see FrameQuery)
    QSet<QString> settled;                       // QualityCheck::keyOf() of each

    QVector<TrainingRound> rounds;               // the first one first
    bool imagesStayHere = false;                 // no service on the internet gets them

    bool isEmpty() const { return searches.isEmpty() && settled.isEmpty() && rounds.isEmpty() && !imagesStayHere; }
    bool operator==(const ProjectNotes &other) const
    {
        return searches == other.searches && settled == other.settled && rounds == other.rounds && imagesStayHere == other.imagesStayHere;
    }

    // Under the name it has, when there is one already. An empty search takes it away.
    void setSearch(const QString &name, const QString &search);

    QJsonObject toJson() const;
    static ProjectNotes fromJson(const QJsonObject &obj);
};

#endif // PROJECTNOTES_H
