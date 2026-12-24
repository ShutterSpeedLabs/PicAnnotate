#ifndef DRAFTPROMPTS_H
#define DRAFTPROMPTS_H

#include "chatserver.h"

#include "../core/imagetext.h"

#include <QJsonObject>
#include <QMap>
#include <QRectF>
#include <QStringList>
#include <QVector>

class Project;

// What a vision-language model is asked for when it drafts texts, and how its
// answers are read. A model's answer is never taken as it is: what is empty, in
// the wrong language, there already or about something else is dropped here.
namespace DraftPrompts {

// What is known about an image from the labels, in words, for the model to rely on.
// Says whether the list of objects is complete. Empty when nothing is labelled.
QString knownFacts(const Project &project, int frame);

struct Wanted
{
    bool caption = false;
    int questions = 0;
    QString language = QStringLiteral("en");
    QString about;                 // what the user says about the images, in their words
    QString facts;
    QVector<ImageText> written;    // what the image has already, not to be repeated
};

ChatServer::Request textsRequest(const QImage &image, const Wanted &wanted);
// The caption and questions in `answer`, as drafts by `model`. `problem` says what was
// dropped, or that the answer could not be read (then the result is empty).
QVector<ImageText> readTexts(const QString &answer, const Wanted &wanted, const QString &model, QString *problem);

// The words that can be read in the image. An empty result with no problem means that
// there are none.
ChatServer::Request wordsRequest(const QImage &image, const QString &about);
QString readWords(const QString &answer, QString *problem);

// Phrases that pick out the objects in `boxes` (image pixels), which are drawn on a
// copy of the image with the numbers 1, 2, 3 ... `names` are their classes.
ChatServer::Request phrasesRequest(const QImage &image, const QVector<QRectF> &boxes, const QStringList &names,
                                   const QString &language, const QString &about);
// By number, from 0. Phrases that fit several of the objects are dropped.
QMap<int, QString> readPhrases(const QString &answer, int count, const QString &language, QString *problem);

// The JSON schema of an object that has all of `properties` and nothing else.
QJsonObject objectSchema(const QJsonObject &properties);
// The JSON in an answer, also when the model wrapped it in words or a code block.
bool readObject(const QString &answer, QJsonObject *object);

QImage withNumberedBoxes(const QImage &image, const QVector<QRectF> &boxes);

// Whether `text` is written in the script of `language`, for those known (Hindi and
// other Devanagari languages, and the ones in Latin letters).
bool inScriptOf(const QString &text, const QString &language);

} // namespace DraftPrompts

#endif // DRAFTPROMPTS_H
