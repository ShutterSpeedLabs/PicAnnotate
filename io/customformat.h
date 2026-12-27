#ifndef CUSTOMFORMAT_H
#define CUSTOMFORMAT_H

#include "datasetformat.h"
#include "folderscan.h"
#include "plaintree.h"

#include <QJsonObject>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>
#include <optional>

// A format that somebody made up: which field of the label files means what. It is suggested
// from the files (CustomFormats::suggest), corrected by the user, and kept as a part of a
// configuration (see DatasetLayout).
//
// A field is named by the way to it through the file (see PlainTree), key by key. Three words
// in it stand for "each of":
//   []   each item of a list                    images / [] / file
//   {}   each value of an object whose keys are data; "@key" is the key itself
//                                                {"a.jpg": [...]}   {} / @key
//   <>   lists that belong together item by item: {"boxes": [...], "labels": [...]}
//                                                <> / boxes, <> / labels
struct CustomFormat
{
    enum class Meaning {
        None,
        // of an image
        Image, ImageWidth, ImageHeight, Part, ImageClass, Caption, Question, Answer, ImageText,
        // where images are listed apart from the objects: the number of an image, and the same
        // number at the object
        ImageId, ImageRef,
        // of an object
        Class, Box, Left, Top, Right, Bottom, Width, Height, MiddleX, MiddleY, Angle, Outline, Mask, Points, Track, Score, Words, Phrase, Property,
        // where classes are listed apart
        ClassId, ClassName
    };
    static QVector<Meaning> allMeanings();
    static QString meaningName(Meaning meaning);    // for files
    static std::optional<Meaning> meaningFromName(const QString &name);
    static bool isOfObject(Meaning meaning);
    static bool isOfBox(Meaning meaning);

    struct Field
    {
        QStringList path;
        Meaning meaning = Meaning::None;
        bool operator==(const Field &other) const { return path == other.path && meaning == other.meaning; }
    };

    // What the four numbers of a box in one field are.
    enum class BoxForm { Corners, CornerSize, MiddleSize, CornersYX, Sides };   // Sides: left, right, top, bottom
    enum class Units { Pixels, Fraction, Percent, Thousand };

    PlainTree::Kind kind = PlainTree::Kind::Json;
    PlainTree::TableStyle table;
    QVector<Field> fields;
    BoxForm boxForm = BoxForm::CornerSize;
    Units units = Units::Pixels;
    bool radians = false;       // of a turned box
    int pointParts = 0;         // numbers for each point of a skeleton, 2 or 3; 0: as they look

    bool operator==(const CustomFormat &other) const;
    QJsonObject toJson() const;
    static std::optional<CustomFormat> fromJson(const QJsonObject &json);

    const Field *field(Meaning meaning) const;
    // None takes the meaning away. Meanings that can only be there once leave where they were.
    void set(const QStringList &path, Meaning meaning);
    // Nothing when it can be read; else what is missing, for the user.
    QString missing() const;

    static QString shown(const QStringList &path);    // "images[] > objects[] > bbox"
};

// What a label file says about one image, before the image has been looked for.
struct CustomImage
{
    struct Object
    {
        AnnoShape shape;        // in the units of the format; its class is not set
        QString className;
        QString maskFile;       // the outline lies in this picture
        QString track;
    };
    QString name;               // empty: called like the label file
    QSize size;                 // as the file says it
    QString part;
    QVector<Object> objects;
    QVector<ImageText> texts;
    QStringList classes;
    int unusable = 0;           // objects without a usable place
};

namespace CustomFormats {

QString formatId();    // "custom"
std::shared_ptr<IDatasetFormat> format();

// What is in one file.
QVector<CustomImage> read(const CustomFormat &format, const QJsonValue &root, int most = -1);

// ---- finding out how files are to be read ----------------------------------------------------

// A field that the files have, for the user to say what it is.
struct FieldSeen
{
    QStringList path;
    QStringList examples;       // a few of its values
    int count = 0;
};

struct Suggestion
{
    CustomFormat format;
    DatasetSource source;
    QVector<FieldSeen> fields;
    // How many of the sampled images were found, and how many of the boxes lie on them; of 1.
    double imagesFound = 0.0;
    double boxesFit = 1.0;
    int objects = 0;            // in the sample
    bool isPart = false;        // the labels are for many more images than are here
    // What the files leave open, such as "the numbers of the boxes could also be ...".
    QStringList doubts;
    bool isUsable() const { return format.missing().isEmpty() && imagesFound > 0.0; }
};

// The likeliest way to read the label files of a folder that no known format fits. Nothing when
// there are no files that could be labels.
std::optional<Suggestion> suggest(const FolderScan &scan, const FolderScan::Progress &progress = {});

// Files in a folder that this saved format reads, or nothing. Exact: every field is there.
std::optional<DatasetSource> sourceFor(const FolderScan &scan, const CustomFormat &format, const QString &name);

// A few images with what the format makes of them, for showing. Coordinates are in pixels of
// the image.
struct Shown
{
    QString path;               // absolute
    QSize size;
    QVector<QPair<AnnoShape, QString>> objects;    // with the name of the class
    QStringList classes;
    QStringList texts;
};

// Sets of label files in a folder that could be labels, the likeliest first.
QVector<DatasetSource> labelFiles(const FolderScan &scan);

// Some of the label files, read once, to try formats on.
class Bench
{
public:
    // With `format` it is taken as it is, how a table is written included; without, it is
    // suggested. Null when none of the files can be read.
    static std::shared_ptr<Bench> open(std::shared_ptr<const FolderScan> scan, const DatasetSource &source, const std::optional<CustomFormat> &format, QString *error);
    ~Bench();

    const Suggestion &suggestion() const { return m_suggestion; }
    // After the user has changed something: how well it fits now.
    void change(const CustomFormat &format);
    QVector<Shown> shown(int most = 12) const;

private:
    Bench();
    struct Data;
    std::unique_ptr<Data> d;
    Suggestion m_suggestion;
};

} // namespace CustomFormats

#endif // CUSTOMFORMAT_H
