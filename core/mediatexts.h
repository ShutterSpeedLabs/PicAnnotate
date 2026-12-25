#ifndef MEDIATEXTS_H
#define MEDIATEXTS_H

#include "imagetext.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QVector>

#include <functional>

// Texts that are not about one image alone, for training vision-language models.

// A chat of one or more questions with their answers, about several images, about a
// stretch of video, or a longer one about a single image. Every question may refer to
// what was said before.
struct Conversation
{
    enum class Kind { Images, Clip };
    struct Turn
    {
        QString question;
        QString answer;
        bool isEmpty() const { return question.trimmed().isEmpty() || answer.trimmed().isEmpty(); }
        bool operator==(const Turn &other) const { return question == other.question && answer == other.answer; }
    };

    QString id;                  // stays the same, for edits and for the training split
    Kind kind = Kind::Images;
    QList<int> frames;           // Images: which, in the order the model gets them
    int from = -1;               // Clip: the first and the last frame
    int to = -1;
    QVector<Turn> turns;
    QString language = QStringLiteral("en");
    TextOrigin origin;

    static Conversation aboutImages(const QList<int> &frames);
    static Conversation aboutClip(int from, int to);

    // Nothing to train on yet: no turn has both its question and its answer.
    bool isEmpty() const;
    bool operator==(const Conversation &other) const;

    QJsonObject toJson() const;
    static Conversation fromJson(const QJsonObject &obj);
};

// Something that happens in a video, with its beginning and its end.
struct TimedEvent
{
    QString id;
    int from = -1;
    int to = -1;
    QString text;                // "a man crosses the street"
    QString language = QStringLiteral("en");
    TextOrigin origin;

    static TimedEvent between(int from, int to, const QString &text = QString());
    bool isEmpty() const { return text.trimmed().isEmpty(); }
    bool operator==(const TimedEvent &other) const;

    QJsonObject toJson() const;
    static TimedEvent fromJson(const QJsonObject &obj);
};

// All of them in a project.
struct MediaTexts
{
    QVector<Conversation> conversations;
    QVector<TimedEvent> events;
    // Every event of the kinds that are marked at all has its mark. Only then can an
    // answer claim to list what happens.
    bool eventsComplete = false;
    // For a folder with the frames of a video; 0 when the images are just images. A
    // video file has its own rate.
    double imagesPerSecond = 0.0;
    // Entries about images that are not in the folder now, as they were saved.
    QJsonArray missing;

    bool isEmpty() const
    {
        return conversations.isEmpty() && events.isEmpty() && missing.isEmpty() && !eventsComplete && imagesPerSecond <= 0.0;
    }
    bool operator==(const MediaTexts &other) const;
    bool operator!=(const MediaTexts &other) const { return !(*this == other); }

    int indexOfConversation(const QString &id) const;
    int indexOfEvent(const QString &id) const;

    QJsonObject toJson() const;
    // `mapFrame` gives a saved frame's number now, or -1 when it is gone. In a folder,
    // `nameOf` gives the saved frame's file and `frameOf` a file's number now: what is
    // missing waits for its images by their names, as numbers change.
    static MediaTexts fromJson(const QJsonObject &obj, const std::function<int(int)> &mapFrame,
                               const std::function<QString(int)> &nameOf = {}, const std::function<int(const QString &)> &frameOf = {});
};

#endif // MEDIATEXTS_H
