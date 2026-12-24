#ifndef VLMQUESTIONS_H
#define VLMQUESTIONS_H

#include "vlmrecords.h"

#include "../core/questionwordings.h"

#include <QList>
#include <QMap>

// Questions, and phrases such as "the car on the left", worked out from the
// boxes. They cost no labelling and are right wherever the boxes are.
//
// What makes them useful is balance. A model that is only ever asked about things
// that are there learns to say yes, and one that sees mostly single cars learns
// to answer 1. So questions are chosen over the whole set, not image by image:
//
//  - for every class, as many images where the answer is no as where it is yes,
//    and among the "no" images preferably those where one would expect it;
//  - counts spread as evenly over the numbers as the images allow;
//  - left and right, yes and no in every combination equally often.
//
// Only images whose boxes are complete are asked about, and only what the boxes
// settle: "the bus" when there is one bus, left and right with a clear gap. A
// class is passed over on images where one of its objects is a mere speck: a model
// asked to count what it cannot see learns to guess.
namespace Vlm {

struct BoxQuestionReport
{
    int questions = 0;
    int phrases = 0;
    // Classes that are on every image, so that nothing could be asked with "no"
    // for an answer.
    QStringList alwaysPresent;
    // Classes without a name in a language that was asked for.
    QMap<QString, QStringList> unnamed;
};

// The records to add per frame. Training, validation and test images are given in
// calls of their own, as each has to be balanced by itself.
QMap<int, QVector<Record>> recordsFromBoxes(const QMap<int, Frame> &content, const QList<int> &frames,
                                            const LabelSchema &schema, const DatasetClasses &classes,
                                            const Options::FromBoxes &options,
                                            const QuestionWordings &wordings, quint32 seed,
                                            BoxQuestionReport *report = nullptr);

} // namespace Vlm

#endif // VLMQUESTIONS_H
