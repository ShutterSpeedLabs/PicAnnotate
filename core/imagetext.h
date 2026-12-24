#ifndef IMAGETEXT_H
#define IMAGETEXT_H

#include <QDate>
#include <QJsonObject>
#include <QString>

// Who wrote a text. A person's own text needs no more than that. Text written
// by a model (or by an agent, which is one) also keeps the model's name and the
// date, because the terms of some models limit what may be trained on their
// output, and that cannot be worked out afterwards. It stays unreviewed until a
// person accepts or edits it, and unreviewed text is left out of training sets.
struct TextOrigin
{
    enum class Writer { Person, Model };

    Writer writer = Writer::Person;
    QString model;          // Model only: its name, as well as it is known
    QDate date;             // Model only
    bool reviewed = true;   // a person has checked it

    static TextOrigin fromModel(const QString &model, bool reviewed = false);

    bool isDraft() const { return !reviewed; }
    bool operator==(const TextOrigin &other) const;
    bool operator!=(const TextOrigin &other) const { return !(*this == other); }

    // Adds what is worth recording to a text's JSON: nothing for a person's
    // own text, which is also how text from older projects reads.
    void writeTo(QJsonObject *obj) const;
    static TextOrigin readFrom(const QJsonObject &obj);
};

// Text written about a whole image, for training vision-language models
// (PaliGemma, Gemma 4): a caption, a question with its answer, or the text
// that can be read in the image.
struct ImageText
{
    enum class Kind { Caption, Question, Ocr };

    Kind kind = Kind::Caption;
    QString text;      // the caption, the question, or the text read in the image
    QString answer;    // Question only
    QString language = QStringLiteral("en");   // code used in prompts: "en", "hi", "de" ...
    TextOrigin origin;

    bool isEmpty() const;
    bool operator==(const ImageText &other) const;
    bool operator!=(const ImageText &other) const { return !(*this == other); }

    QJsonObject toJson() const;
    static ImageText fromJson(const QJsonObject &obj);

    static QString kindToString(Kind kind);
    static Kind kindFromString(const QString &text);
};

// Text attached to one shape: a phrase that picks it out ("the red car on the
// left", a referring expression), or the words written inside it (region OCR).
struct ShapeText
{
    enum class Kind { Description, Words };

    Kind kind = Kind::Description;
    QString text;
    QString language = QStringLiteral("en");
    TextOrigin origin;

    bool isEmpty() const { return text.trimmed().isEmpty(); }
    bool operator==(const ShapeText &other) const;
    bool operator!=(const ShapeText &other) const { return !(*this == other); }

    QJsonObject toJson() const;
    static ShapeText fromJson(const QJsonObject &obj);
};

// Display names for the language codes offered in the editor; any other code
// is used as it is.
QString languageDisplayName(const QString &code);

#endif // IMAGETEXT_H
