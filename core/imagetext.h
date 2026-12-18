#ifndef IMAGETEXT_H
#define IMAGETEXT_H

#include <QJsonObject>
#include <QString>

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
