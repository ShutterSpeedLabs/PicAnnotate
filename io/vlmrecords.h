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
    QVector<QPointF> polygon;    // normalised (x, y); segmentation only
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
    RegionText    // every shape whose text is the words inside it
};

struct Record
{
    Task task = Task::DetectAll;
    QStringList classes;       // the classes the prompt asks for
    QString phrase;            // Refer: the phrase
    QString question;          // Question: the question
    QString text;              // Caption / Question (the answer) / Ocr
    QString language = QStringLiteral("en");
    QVector<Object> objects;   // answers made of objects, sorted top to bottom
};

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

    // Per-class records also ask, per image, for this many classes that are
    // not on it, answered with nothing: they teach the model to say "none".
    int absentClassesPerImage = 1;
};

// The records for one frame. `datasetClasses` are the class names the whole
// export uses (the "detect all" prompt asks for these, in this order).
// `reviewedEmpty` is a frame marked done with no shapes: a trustworthy
// "nothing here", used as a negative in detection records.
QVector<Record> recordsForFrame(const QVector<AnnoShape> &shapes,
                                const QVector<ImageText> &texts, const LabelSchema &schema,
                                const QSize &imageSize, bool reviewedEmpty,
                                const QStringList &datasetClasses, const Options &options,
                                std::mt19937 &rng);

// Box of a shape in normalised coordinates; nullopt for shapes with no extent
// (a lone keypoint) or an unknown image size.
std::optional<Box> normalisedBox(const AnnoShape &shape, const QSize &imageSize);

// Class names used in the prompts of a whole export: every class with at
// least one shape among `shapesPerFrame`, in schema order.
QStringList classesInUse(const QVector<QVector<AnnoShape>> &shapesPerFrame,
                         const LabelSchema &schema);

// Turns a binary mask (one object, the size of the image) into PaliGemma's
// 16 segmentation codes. Given the mask already cropped to the object's box
// and resized to 64x64 (Format_Grayscale8, 0 or 255). Empty when it fails.
using MaskTokenizer = std::function<std::optional<QVector<int>>(const QImage &mask64)>;

// Rasterises a normalised polygon over the box and returns the 64x64 crop the
// tokenizer expects: grayscale, antialiased (values between 0 and 255 along
// the outline), cropped the way PaliGemma's training data was.
QImage maskCrop64(const QVector<QPointF> &polygon, const Box &box, const QSize &imageSize);

} // namespace Vlm

#endif // VLMRECORDS_H
