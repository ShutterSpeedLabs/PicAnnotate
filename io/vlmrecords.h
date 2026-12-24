#ifndef VLMRECORDS_H
#define VLMRECORDS_H

#include <QImage>
#include <QPointF>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <optional>
#include <random>

#include "../core/annoshape.h"
#include "../core/imagetext.h"

class LabelSchema;

// Training records for vision-language models (PaliGemma, Gemma 4), built from
// one frame's shapes and text. They say what to ask and what the answer holds,
// in coordinates normalised to the image; each export format then writes them
// in its model's own syntax.
namespace Vlm {

// Normalised to [0, 1] of the image's height and width.
struct Box
{
    double ymin = 0.0;
    double xmin = 0.0;
    double ymax = 0.0;
    double xmax = 0.0;
};

struct NamedPoint
{
    QString name;
    double y = 0.0;
    double x = 0.0;
    bool occluded = false;
};

struct Object
{
    QString label;               // class name, phrase, or the words read
    Box box;
    bool hasBox = true;          // false for a lone keypoint
    // Normalised (x, y); segmentation only. More than one when something in
    // front splits the object into parts.
    QVector<QVector<QPointF>> outlines;
    QVector<NamedPoint> points;  // keypoints only
};

enum class Task {
    DetectAll,    // every class of the dataset in one prompt
    DetectClass,  // one class per prompt
    Segment,      // one class per prompt, objects with outlines
    Keypoints,    // one class per prompt, objects with named points
    Caption,
    Question,
    Ocr,          // text read in the whole image
    Refer,        // a phrase picks out one object
    RegionText,   // every shape whose text is the words inside it
    ReferSegment, // the outline of the object a phrase picks out
    RegionCaption // the phrase for what is in a given box
};

struct Record
{
    Task task = Task::DetectAll;
    QStringList classes;       // the classes the prompt asks for
    QString phrase;            // Refer, ReferSegment: the phrase
    QString question;          // Question: the question
    QString text;              // Caption, RegionCaption / Question (the answer) / Ocr
    Box region;                // RegionCaption: the box asked about
    QString language = QStringLiteral("en");
    QVector<Object> objects;   // sorted top to bottom; words in reading order

    // Made from the boxes, not written by anyone: what it asks about ("present",
    // "count" ... as in QuestionWordings::key(), or "phrase"). Empty otherwise.
    QString madeAbout;
};

// A short name for the kind of sample ("detect_all", "caption",
// "question_count" ...), stored beside it for the scores of the training
// scripts and for filtering.
QString taskName(const Record &record);

struct Options
{
    bool detectAll = true;
    bool detectPerClass = true;
    bool segment = true;
    bool keypoints = true;
    bool captions = true;
    bool questions = true;
    bool ocr = true;
    bool regionText = true;
    bool regionCaptions = true;   // the phrases of shapes, asked by box

    // Per-class records also ask, per image, for this many classes that are
    // not on it, answered with nothing: they teach the model to say "none".
    int absentClassesPerImage = 1;

    // Questions and phrases worked out from the boxes; see vlmquestions.h.
    struct FromBoxes
    {
        bool present = true;
        bool count = true;
        bool list = true;
        bool side = true;
        bool place = true;
        bool refer = true;     // "the car on the left"
        QStringList languages{QStringLiteral("en")};
        int perImage = 5;      // at most
        bool any() const { return perImage > 0 && (present || count || list || side || place || refer); }
    };
    FromBoxes fromBoxes;

    // Text a model wrote and nobody has accepted yet.
    bool unreviewedText = false;
};

// One frame as the project holds it.
struct Frame
{
    QVector<AnnoShape> shapes;
    QVector<ImageText> texts;
    QSize imageSize;
    // Every object has its shape. Only then can an answer claim to list all
    // there is, or that there is nothing.
    bool boxesComplete = false;
};

// One object of a frame, put together from its shapes, with everything any of
// the tasks may need.
struct Item
{
    int labelId = -1;
    Object object;       // label is the class's name in training
    bool crowd = false;  // a region of many objects
    ShapeText text;
};
QVector<Item> itemsOf(const Frame &frame, const LabelSchema &schema);

// Why samples were left out, counted over the frames of an export.
struct LeftOut
{
    int incompleteFrames = 0;    // shapes, but boxes not marked complete
    int unreviewedTexts = 0;
    int mixedOutlines = 0;       // a class on a frame, only partly outlined
    int mixedPoints = 0;         // the same for keypoints
    int crowds = 0;              // a class on a frame, partly covered by a crowd region
    int noOutlines = 0;          // samples the model has no way to answer
    int noKeypoints = 0;
    int otherLanguages = 0;      // or in a language it does not know
    QStringList phrasesLikeClasses;
};

// The classes a whole export asks for, by their names in training.
struct DatasetClasses
{
    QStringList boxed;      // the "detect all" prompt lists these, in this order
    QStringList outlined;   // those with an outline somewhere: "segment" can ask for them
};

// The records for one frame.
//
// Answers that list everything of a kind (detection, segmentation, keypoints,
// all the text) come only from frames whose boxes are complete, and only for
// classes whose shapes all fit the task: "segment car" is not asked where one
// car has a box but no outline, as the answer would teach the model to pass
// over that car.
QVector<Record> recordsForFrame(const Frame &frame, const LabelSchema &schema,
                                const DatasetClasses &datasetClasses, const Options &options,
                                std::mt19937 &rng, LeftOut *leftOut = nullptr);

// Box of a shape in normalised coordinates; nullopt for shapes with no extent
// (a lone keypoint) or an unknown image size.
std::optional<Box> normalisedBox(const AnnoShape &shape, const QSize &imageSize);

// The classes with at least one shape that has an extent (so not a lone point),
// and those with an outline, among `shapesPerFrame`, in schema order.
DatasetClasses classesInUse(const QVector<QVector<AnnoShape>> &shapesPerFrame,
                         const LabelSchema &schema);

// Turns a binary mask (one object, the size of the image) into PaliGemma's
// 16 segmentation codes. Given the mask already cropped to the object's box
// and resized to 64x64 (Format_Grayscale8, 0 or 255). Empty when it fails.
using MaskTokenizer = std::function<std::optional<QVector<int>>(const QImage &mask64)>;

// Rasterises an object's normalised outlines over its box and returns the 64x64
// crop the tokenizer expects: grayscale, antialiased (values between 0 and 255
// along the outline), cropped the way PaliGemma's training data was.
QImage maskCrop64(const QVector<QVector<QPointF>> &outlines, const Box &box,
                  const QSize &imageSize);

// Puts words in the order a person reads them: line by line from the top, and
// left to right within a line. Words belong to one line when they overlap
// enough in height, so a few pixels between their tops do not matter.
void sortInReadingOrder(QVector<Object> *words);

} // namespace Vlm

#endif // VLMRECORDS_H
