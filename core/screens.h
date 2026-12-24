#ifndef SCREENS_H
#define SCREENS_H

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

// Labelling screens of one's own: an image, a pair of images or a stretch of video, with
// the questions that one wants answered beside it, laid out on a grid.

struct ScreenPart
{
    enum class Kind {
        // What is looked at
        Image,          // of the project; with all drawing tools when `tools` is set
        SecondImage,    // that belongs to it, such as infrared beside visible
        Video,          // the stretch around the image, or that the item is about
        Sound,
        // What is asked
        Choice,         // one of several, or several
        Rating,         // stars
        Number,
        Date,
        Text,
        Ranking,        // an order of the options
        Answers,        // which of several answers of models is the better one
        // What only stands there
        Heading,
        Note
    };

    Kind kind = Kind::Choice;
    QString name;               // of its answer: a column in the exports; empty for what asks nothing
    QString title;              // the question, or the text itself
    QRect cells{0, 0, 4, 2};    // on the grid, whose width is Screen::kColumns
    QStringList options;
    bool several = false;       // Choice: more than one can be true
    bool imageClass = false;    // Choice: also becomes a class of the image
    bool required = false;
    bool tools = false;         // Image: can be drawn on
    double least = 0.0;         // Number
    double most = 5.0;          // Number, and how many stars
    int lines = 1;              // Text
    QString onlyWhen;           // "quality = bad", as with fields of classes

    bool asks() const { return kind >= Kind::Choice && kind <= Kind::Answers; }
    bool operator==(const ScreenPart &other) const;

    static QString kindName(Kind kind);          // for people
    static QStringList kindIds();
    QJsonObject toJson() const;
    static ScreenPart fromJson(const QJsonObject &json);
};

struct Screen
{
    static constexpr int kColumns = 12;

    // What it goes through.
    enum class Unit {
        Images,         // every image
        Stretches,      // a video in pieces of `seconds`
        Comparisons     // the questions with several answers
    };

    QString id;
    QString name;
    Unit unit = Unit::Images;
    double seconds = 10.0;
    QVector<ScreenPart> parts;

    bool isValid() const { return !id.isEmpty() && !parts.isEmpty(); }
    int rows() const;
    const ScreenPart *part(const QString &name) const;
    // Whether a part is shown when the others are answered like this.
    static bool shown(const ScreenPart &part, const QVariantMap &answers);
    // The first required question without an answer; empty when all are there.
    QString missing(const QVariantMap &answers) const;
    // What is wrong with the design: names twice, parts over each other, conditions on what
    // is not there. Empty when it can be used.
    QStringList problems() const;
    // A name for a new part that no other has.
    QString freeName(const QString &wanted) const;
    // The first place where so large a part fits.
    QRect freePlace(const QSize &size) const;

    bool operator==(const Screen &other) const { return id == other.id && name == other.name && unit == other.unit && seconds == other.seconds && parts == other.parts; }
    QJsonObject toJson() const;
    static Screen fromJson(const QJsonObject &json);

    // To start from: one image with questions, the better answer, side by side, video.
    static QVector<Screen> ready();
};

// A question with two or more answers, for training by preference.
struct Comparison
{
    struct Candidate
    {
        QString text;
        QString from;           // the model, or the name of its column in a file
        bool operator==(const Candidate &other) const { return text == other.text && from == other.from; }
    };

    QString id;
    QString image;              // as Project::frameLabel() calls it; empty for none
    QString prompt;
    QVector<Candidate> answers;
    int best = -1;
    bool equal = false;         // none is better; exports leave it out
    bool allBad = false;
    QString why;

    bool isDecided() const { return equal || allBad || (best >= 0 && best < answers.size()); }
    bool operator==(const Comparison &other) const;
    QJsonObject toJson() const;
    static Comparison fromJson(const QJsonObject &json);
};

// How the image beside belongs to one of the project.
struct PairRule
{
    enum class From { Name, Table };
    From from = From::Name;
    QString folder;             // of the others; empty: they are in the project itself
    QString replace;            // "_visible" in the name ...
    QString with;               // ... becomes "_infrared"; both empty: the same name
    QString table;              // a CSV with two columns
    // From places on the first image to those on the second, as parts of width and height:
    // six numbers, row by row. Empty: they show exactly the same.
    QVector<double> correction;

    bool operator==(const PairRule &other) const
    {
        return from == other.from && folder == other.folder && replace == other.replace && with == other.with && table == other.table && correction == other.correction;
    }
    QJsonObject toJson() const;
    static PairRule fromJson(const QJsonObject &json);
};

// All of it in a project.
struct ScreenBook
{
    QVector<Screen> screens;
    // By screen, and there by image or stretch: the name of each part and its answer.
    QMap<QString, QMap<QString, QVariantMap>> answers;
    QVector<Comparison> comparisons;
    PairRule pairs;

    bool isEmpty() const { return screens.isEmpty() && answers.isEmpty() && comparisons.isEmpty() && pairs == PairRule(); }
    bool operator==(const ScreenBook &other) const
    {
        return screens == other.screens && answers == other.answers && comparisons == other.comparisons && pairs == other.pairs;
    }

    const Screen *screen(const QString &id) const;
    // In place of the one with its id, or as a new one.
    void setScreen(const Screen &screen);
    void removeScreen(const QString &id);
    int indexOfComparison(const QString &id) const;

    QJsonObject toJson() const;
    static ScreenBook fromJson(const QJsonObject &json);
};

#endif // SCREENS_H
