#ifndef QUALITYCHECK_H
#define QUALITYCHECK_H

#include "imagelikeness.h"

#include <QHash>
#include <QImage>
#include <QList>
#include <QMap>
#include <QPair>
#include <QPointF>
#include <QSet>
#include <QSize>
#include <QString>
#include <QVector>

#include <functional>

class Project;

// Looks at the images and labels of a project for what spoils a dataset: blurred, dark,
// broken or doubled images, labels that cannot be right. Measures only; which of it is
// really wrong is for a person to say. Nothing is changed.
//
// What counts as blurred or dark is judged against the other images of the same project:
// thermal images are softer and flatter than photographs, and all of them would be
// reported otherwise.
namespace QualityCheck {

// What was measured on one image. Kept in the program's cache, as reading takes time.
struct Measures
{
    bool readable = false;
    bool cutOff = false;      // the file ends too early
    bool unanswered = false;  // the computer it lies on did not answer; not kept
    QSize size;
    float blur = 0.0f;        // 0 sharp to 1 blurred (Crete and others, 2007)
    float dark = 0.0f;        // brightness that 5 % of the image stay below, 0 to 255
    float middle = 0.0f;      // the median
    float bright = 0.0f;      // that 5 % are above
    float range = 0.0f;       // from the darkest to the brightest spot of a few pixels
    float burnt = 0.0f;       // share of the image that is as bright as can be
    bool colour = false;
    quint64 content = 0;      // the same for files with the same bytes
    ImageLikeness like;

    float contrast() const { return bright - dark; }
};

// Of an image on another computer it is measured there.
Measures measureFile(const QString &path);
// As bytes, for the cache and for another computer.
QByteArray packed(const Measures &measures);
Measures unpacked(const QByteArray &bytes);
Measures measureImage(const QImage &image);

enum class Level { Problem, Advice, Note };

struct Item
{
    int frame = -1;
    QString shape;            // AnnoShape::ref(); empty when it is about the image
    int other = -1;           // the image it is like
    QString otherShape;       // the shape it is like, on the same image
    QString note;             // "12 of 100", "3 pixels wide"
    int label = -1;           // the class a model thinks it is, to be taken over
    double sure = 1.0;        // for the order, where a model judged
};

struct Finding
{
    QString id;               // "blurred" ...: does not change, for searches and agents
    Level level = Level::Advice;
    QString title;            // one line, with the numbers
    QString detail;           // why it matters, and what to do
    QVector<Item> items;      // the clearest first
    bool aboutImages = false; // leaving these images out makes sense

    QList<int> frames() const;
};

struct Options
{
    bool images = true;       // reads every image, or one a second of a video
    bool labels = true;
    double strictness = 1.0;  // 0.5 reports only the clearest cases, 2 twice as many
    int leastSide = 4;        // pixels; a label smaller than this is reported
    int leastExamples = 20;   // objects a class should have
    std::function<bool(int done, int total)> progress;
};

struct Result
{
    bool finished = false;
    int images = 0;           // looked at
    int labels = 0;
    QVector<Finding> findings;             // problems first
    QHash<int, Measures> measures;         // by frame

    const Finding *find(const QString &id) const;
    // The ids of the findings about a frame.
    QHash<int, QSet<QString>> byFrame() const;
};

// `known` is what an earlier check measured; see Cache.
Result run(const Project &project, const Options &options, QHash<int, Measures> known = {});

// The frames that are read: every image, and one a second of a video besides those that
// are labelled.
QList<int> framesToRead(const Project &project);

// The same place with the same objection, in this project: for ProjectNotes::settled.
QString keyOf(const Project &project, const QString &findingId, const Item &item);

// What was measured, by file and its date, in the program's cache folder.
class Cache
{
public:
    static QHash<int, Measures> load(const Project &project);
    static bool save(const Project &project, const QHash<int, Measures> &measures);
private:
    static QString path(const Project &project);
    static QString stampOf(const Project &project, int frame);
};

// ---- the parts, for tests ---------------------------------------------------------------
// The blur of a grey image, rows without gaps.
float blurOf(const QVector<float> &grey, int width, int height);
bool crossesItself(const QVector<QPointF> &outline);

} // namespace QualityCheck

#endif // QUALITYCHECK_H
