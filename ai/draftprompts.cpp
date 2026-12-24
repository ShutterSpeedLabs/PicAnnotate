#include "draftprompts.h"

#include "../core/project.h"

#include <QFontMetricsF>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QObject>
#include <QPainter>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace {

QJsonObject stringSchema()
{
    return QJsonObject{{"type", "string"}};
}

// What compares two texts: the words, without case and punctuation.
QString plain(const QString &text)
{
    QString out;
    for (const QChar c : text.toCaseFolded()) {
        if (c.isLetterOrNumber() || c.isMark())
            out += c;
        else if (!out.endsWith(QLatin1Char(' ')))
            out += QLatin1Char(' ');
    }
    return out.trimmed();
}

// Without the quotes and marks that models put around a text.
QString tidy(QString text)
{
    text = text.simplified();
    text.remove(QStringLiteral("**"));
    static const QRegularExpression quoted(QStringLiteral("^[\"\u201c'](.*)[\"\u201d']$"));
    const QRegularExpressionMatch match = quoted.match(text);
    if (match.hasMatch() && !match.captured(1).contains(QLatin1Char('"')))
        text = match.captured(1).trimmed();
    return text;
}

QString languageForPrompt(const QString &code)
{
    if (code == QLatin1String("hi"))
        return QStringLiteral("Hindi, in the Devanagari script");
    return languageDisplayName(code);
}

QString joinedProblems(const QStringList &problems)
{
    return problems.join(QStringLiteral("; "));
}

} // namespace

QJsonObject DraftPrompts::objectSchema(const QJsonObject &properties)
{
    QJsonArray required;
    for (auto it = properties.begin(); it != properties.end(); ++it)
        required.append(it.key());
    return QJsonObject{{"type", "object"}, {"properties", properties}, {"required", required},
                       {"additionalProperties", false}};
}

bool DraftPrompts::readObject(const QString &answer, QJsonObject *object)
{
    const qsizetype from = answer.indexOf(QLatin1Char('{'));
    const qsizetype to = answer.lastIndexOf(QLatin1Char('}'));
    if (from < 0 || to <= from)
        return false;
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(answer.mid(from, to - from + 1).toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return false;
    *object = document.object();
    return true;
}

bool DraftPrompts::inScriptOf(const QString &text, const QString &language)
{
    static const QSet<QString> devanagari{QStringLiteral("hi"), QStringLiteral("mr"), QStringLiteral("ne"),
                                          QStringLiteral("sa")};
    static const QSet<QString> latin{QStringLiteral("en"), QStringLiteral("de"), QStringLiteral("es"),
                                     QStringLiteral("fr"), QStringLiteral("it"), QStringLiteral("pt"),
                                     QStringLiteral("nl"), QStringLiteral("tr"), QStringLiteral("id"),
                                     QStringLiteral("vi")};
    int inDevanagari = 0, inLatin = 0, letters = 0;
    for (const QChar c : text) {
        if (!c.isLetter() && !c.isMark())
            continue;
        ++letters;
        if (c.unicode() >= 0x0900 && c.unicode() <= 0x097F)
            ++inDevanagari;
        else if (c.unicode() < 0x0250 || (c.unicode() >= 0x1E00 && c.unicode() < 0x1F00))
            ++inLatin;
    }
    if (letters == 0)
        return true;   // "12" is right in every language
    // Names and signs may stay as they are written.
    if (devanagari.contains(language))
        return inDevanagari * 2 >= letters;
    if (latin.contains(language))
        return inLatin * 10 >= letters * 7;
    return true;
}

QString DraftPrompts::knownFacts(const Project &project, int frame)
{
    const FrameAnnotations &annotations = project.annotationsAt(frame);
    const QVector<AnnoShape> shapes = project.resolvedShapes(frame);
    const LabelSchema &schema = project.labelSchema();
    QStringList facts;

    // How many of each class; where they are, for a few.
    QMap<QString, int> counts;
    QMap<QString, QString> plurals;
    QStringList places;
    const QSize size = annotations.imageSize();
    for (const AnnoShape &shape : shapes) {
        const LabelClass *label = schema.findClass(shape.labelId());
        if (!label)
            continue;
        const QString name = label->trainingName(QStringLiteral("en")).isEmpty()
                                 ? label->trainingName() : label->trainingName(QStringLiteral("en"));
        if (name.isEmpty())
            continue;
        ++counts[name];
        const QString plural = label->trainingPlural(QStringLiteral("en"));
        plurals.insert(name, plural.isEmpty() ? name : plural);
        const QRectF box = shape.rect();
        if (size.isEmpty() || !box.isValid())
            continue;
        const double x = box.center().x() / size.width();
        places << QStringLiteral("%1 %2").arg(name, x < 0.35 ? QStringLiteral("on the left")
                                                    : x > 0.65 ? QStringLiteral("on the right")
                                                               : QStringLiteral("in the middle"));
    }
    QStringList list;
    for (auto it = counts.begin(); it != counts.end(); ++it)
        list << QStringLiteral("%1 %2").arg(it.value()).arg(it.value() == 1 ? it.key() : plurals.value(it.key()));
    if (!list.isEmpty()) {
        facts << QStringLiteral("Objects marked by a person: %1.").arg(list.join(QStringLiteral(", ")));
        if (places.size() <= 8 && !places.isEmpty())
            facts << QStringLiteral("Where they are: %1.").arg(places.join(QStringLiteral(", ")));
        facts << (annotations.boxesComplete()
                      ? QStringLiteral("For these kinds of object the numbers are right.")
                      : QStringLiteral("There may be more objects than these."));
    }

    QStringList classes;
    for (int id : annotations.imageClasses()) {
        if (const LabelClass *label = project.imageClasses().schema.findClass(id))
            classes << label->trainingName();
    }
    classes.removeAll(QString());
    if (!classes.isEmpty())
        facts << QStringLiteral("A person sorted the image under: %1.").arg(classes.join(QStringLiteral(", ")));
    return facts.join(QLatin1Char(' '));
}

ChatServer::Request DraftPrompts::textsRequest(const QImage &image, const Wanted &wanted)
{
    ChatServer::Request request;
    request.images = {image};
    request.system = QStringLiteral(
        "You write training data for a vision-language model. Say only what can be seen in the image. "
        "Leave out anything you are not sure of: no guesses about purpose, place, time, names or feelings.");

    QStringList prompt;
    if (!wanted.about.trimmed().isEmpty())
        prompt << QStringLiteral("About these images: %1").arg(wanted.about.simplified());
    if (!wanted.facts.isEmpty())
        prompt << wanted.facts + QStringLiteral(" Do not contradict this.");

    QJsonObject properties;
    if (wanted.caption) {
        prompt << QStringLiteral("\"caption\": describe the image in one or two plain sentences. Start with what it "
                                 "shows, not with \"The image shows\".");
        properties["caption"] = stringSchema();
    }
    if (wanted.questions > 0) {
        // Servers make the model write the fields in the order of the schema, which Qt
        // sorts by name: "reply" comes after "question", where "answer" would come
        // before it, and the model would have to answer what it has not asked yet.
        prompt << QStringLiteral("\"questions\": %1 different questions about the image, each with a \"question\" and a "
                                 "\"reply\", a short, complete answer that the image proves. Ask about colours, positions, actions, conditions and "
                                 "how things relate. Do not ask how many there are of something or whether something is "
                                 "there.").arg(wanted.questions);
        QJsonObject questions{{"type", "array"},
                              {"items", DraftPrompts::objectSchema({{"question", stringSchema()}, {"reply", stringSchema()}})},
                              {"minItems", 1},
                              {"maxItems", wanted.questions}};
        properties["questions"] = questions;
        QStringList before;
        for (const ImageText &text : wanted.written) {
            if (text.kind == ImageText::Kind::Question && text.language == wanted.language && before.size() < 12)
                before << QStringLiteral("- %1").arg(text.text.simplified());
        }
        if (!before.isEmpty())
            prompt << QStringLiteral("These have been asked already:\n%1").arg(before.join(QLatin1Char('\n')));
    }
    prompt << QStringLiteral("Write in %1. Answer with JSON only.").arg(languageForPrompt(wanted.language));
    request.prompt = prompt.join(QLatin1Char('\n'));
    request.schema = DraftPrompts::objectSchema(properties);
    // Devanagari takes several tokens a word.
    request.mostTokens = (200 + 120 * wanted.questions) * (wanted.language == QLatin1String("en") ? 1 : 3);
    return request;
}

QVector<ImageText> DraftPrompts::readTexts(const QString &answer, const Wanted &wanted, const QString &model,
                                           QString *problem)
{
    QJsonObject object;
    if (!DraftPrompts::readObject(answer, &object)) {
        if (problem)
            *problem = QObject::tr("the model's answer was not in the form asked for");
        return {};
    }
    QStringList dropped;
    QVector<ImageText> texts;
    QSet<QString> have;
    for (const ImageText &text : wanted.written) {
        if (text.language == wanted.language)
            have.insert(plain(text.text));
    }
    const auto take = [&](ImageText::Kind kind, const QString &text, const QString &reply) {
        ImageText draft;
        draft.kind = kind;
        draft.text = tidy(text);
        draft.answer = tidy(reply);
        draft.language = wanted.language;
        draft.origin = TextOrigin::fromModel(model);
        if (draft.isEmpty()) {
            dropped << QObject::tr("an empty text");
        } else if (!inScriptOf(draft.text, wanted.language) || !inScriptOf(draft.answer, wanted.language)) {
            dropped << QObject::tr("a text that is not in %1").arg(languageDisplayName(wanted.language));
        } else if (draft.text.size() > 1200 || draft.answer.size() > 600) {
            dropped << QObject::tr("a text that is far too long");
        } else if (kind == ImageText::Kind::Question && plain(draft.text) == plain(draft.answer)) {
            dropped << QObject::tr("an answer that only repeats the question");
        } else if (have.contains(plain(draft.text))) {
            dropped << QObject::tr("a text that is there already");
        } else {
            have.insert(plain(draft.text));
            texts.append(draft);
        }
    };
    if (wanted.caption)
        take(ImageText::Kind::Caption, object.value(QStringLiteral("caption")).toString(), QString());
    if (wanted.questions > 0) {
        const QJsonArray questions = object.value(QStringLiteral("questions")).toArray();
        for (int i = 0; i < questions.size() && i < wanted.questions; ++i) {
            const QJsonObject one = questions.at(i).toObject();
            const QJsonValue reply = one.value(QStringLiteral("reply"));
            take(ImageText::Kind::Question, one.value(QStringLiteral("question")).toString(),
                 (reply.isString() ? reply : one.value(QStringLiteral("answer"))).toString());
        }
        if (questions.isEmpty())
            dropped << QObject::tr("no questions");
    }
    if (problem)
        *problem = joinedProblems(dropped);
    return texts;
}

ChatServer::Request DraftPrompts::wordsRequest(const QImage &image, const QString &about)
{
    ChatServer::Request request;
    request.images = {image};
    request.system = QStringLiteral("You read the text in images. Copy it letter by letter: no translation, no "
                                    "corrections, no explanations.");
    request.prompt = (about.trimmed().isEmpty() ? QString()
                                                : QStringLiteral("About these images: %1\n").arg(about.simplified()))
                     + QStringLiteral("Copy all text that can be read in the image into \"text\", in reading order, "
                                      "with a line break after each line. Leave \"text\" empty if there is none. "
                                      "Answer with JSON only.");
    request.schema = DraftPrompts::objectSchema({{"text", stringSchema()}});
    request.mostTokens = 3000;
    return request;
}

QString DraftPrompts::readWords(const QString &answer, QString *problem)
{
    QJsonObject object;
    if (!DraftPrompts::readObject(answer, &object) || !object.value(QStringLiteral("text")).isString()) {
        if (problem)
            *problem = QObject::tr("the model's answer was not in the form asked for");
        return QString();
    }
    QStringList lines;
    for (const QString &line : object.value(QStringLiteral("text")).toString().split(QLatin1Char('\n'))) {
        if (!line.trimmed().isEmpty())
            lines << line.simplified();
    }
    // A model that has lost its way writes the same line over and over.
    int same = 0;
    for (int i = 1; i < lines.size(); ++i)
        same += lines.at(i) == lines.at(i - 1) ? 1 : 0;
    if (same > 8 && same * 2 > lines.size()) {
        if (problem)
            *problem = QObject::tr("the model repeated one line over and over");
        return QString();
    }
    const QString text = lines.join(QLatin1Char('\n'));
    static const QSet<QString> nothing{QStringLiteral("none"), QStringLiteral("no text"), QStringLiteral("n a"),
                                       QStringLiteral("empty"), QStringLiteral("no text found"),
                                       QStringLiteral("no visible text")};
    if (nothing.contains(plain(text)))
        return QString();
    return text;
}

QImage DraftPrompts::withNumberedBoxes(const QImage &image, const QVector<QRectF> &boxes)
{
    QImage marked = image.convertToFormat(QImage::Format_RGB32);
    QPainter painter(&marked);
    const double side = std::max(image.width(), image.height());
    QFont font = QGuiApplication::font();
    font.setPixelSize(std::max(14, int(side / 45)));
    font.setBold(true);
    painter.setFont(font);
    const QFontMetricsF metrics(font);
    static const QColor colors[] = {QColor(0xe6, 0x19, 0x4b), QColor(0x00, 0x82, 0xc8), QColor(0x2c, 0x8c, 0x3c),
                                    QColor(0x91, 0x1e, 0xb4), QColor(0xb8, 0x5c, 0x00)};
    for (int i = 0; i < boxes.size(); ++i) {
        const QColor color = colors[i % 5];
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(color, std::max(2.0, side / 500)));
        painter.drawRect(boxes.at(i));
        const QString number = QString::number(i + 1);
        QRectF tag(boxes.at(i).topLeft(), QSizeF(metrics.horizontalAdvance(number) + 8, metrics.height()));
        tag.moveBottom(boxes.at(i).top());
        if (tag.top() < 0)
            tag.moveTop(boxes.at(i).top());
        if (tag.right() > image.width())
            tag.moveRight(image.width());
        painter.fillRect(tag, color);
        painter.setPen(Qt::white);
        painter.drawText(tag, Qt::AlignCenter, number);
    }
    return marked;
}

ChatServer::Request DraftPrompts::phrasesRequest(const QImage &image, const QVector<QRectF> &boxes,
                                                 const QStringList &names, const QString &language,
                                                 const QString &about)
{
    ChatServer::Request request;
    request.images = {withNumberedBoxes(image, boxes)};
    request.system = QStringLiteral("You write training data for a vision-language model. Say only what can be seen "
                                    "in the image.");
    QStringList prompt;
    if (!about.trimmed().isEmpty())
        prompt << QStringLiteral("About these images: %1").arg(about.simplified());
    QStringList list;
    for (int i = 0; i < boxes.size(); ++i)
        list << QStringLiteral("%1: %2").arg(i + 1).arg(names.value(i));
    prompt << QStringLiteral("Numbered boxes were drawn on the image around these objects: %1.").arg(list.join(QStringLiteral(", ")));
    prompt << QStringLiteral("For each one write a short phrase (3 to 10 words) that fits this object and no other in the "
                             "image, by its colour, size, position or what it is doing, such as \"the red car on the "
                             "left\". The boxes and numbers are not part of the image: do not mention them.");
    prompt << QStringLiteral("Write in %1. Answer with JSON only.").arg(languageForPrompt(language));
    request.prompt = prompt.join(QLatin1Char('\n'));
    request.schema = DraftPrompts::objectSchema(
        {{"phrases", QJsonObject{{"type", "array"},
                                 {"items", DraftPrompts::objectSchema({{"number", QJsonObject{{"type", "integer"}}},
                                                         {"phrase", stringSchema()}})},
                                 {"maxItems", int(boxes.size())}}}});
    request.mostTokens = 60 + int(boxes.size()) * (language == QLatin1String("en") ? 45 : 110);
    return request;
}

QMap<int, QString> DraftPrompts::readPhrases(const QString &answer, int count, const QString &language,
                                             QString *problem)
{
    QJsonObject object;
    if (!DraftPrompts::readObject(answer, &object)) {
        if (problem)
            *problem = QObject::tr("the model's answer was not in the form asked for");
        return {};
    }
    QStringList dropped;
    QMap<int, QString> phrases;
    static const QRegularExpression aboutTheMarks(
        QStringLiteral("\\b(numbered|bounding)\\b|\\b(box|number|label)\\s*#?\\d|\\b(in|inside|marked by) (the|a) (\\w+ )?box\\b"
                       "|(\u092c\u0949\u0915\u094d\u0938|\u0928\u0902\u092c\u0930|\u0938\u0902\u0916\u094d\u092f\u093e)\\s*\\d"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    for (const QJsonValue &value : object.value(QStringLiteral("phrases")).toArray()) {
        const int index = value[QStringLiteral("number")].toInt() - 1;
        QString phrase = tidy(value[QStringLiteral("phrase")].toString());
        while (phrase.endsWith(QLatin1Char('.')) || phrase.endsWith(QChar(0x0964)))
            phrase.chop(1);
        if (index < 0 || index >= count || phrases.contains(index))
            dropped << QObject::tr("a phrase for an object that was not asked for");
        else if (phrase.isEmpty() || phrase.size() > 200)
            dropped << QObject::tr("a phrase that is empty or far too long");
        else if (phrase.contains(aboutTheMarks))
            dropped << QObject::tr("a phrase about the numbered boxes");
        else if (!inScriptOf(phrase, language))
            dropped << QObject::tr("a phrase that is not in %1").arg(languageDisplayName(language));
        else
            phrases.insert(index, phrase);
    }
    // One that fits two objects picks out neither.
    QMap<QString, QList<int>> owners;
    for (auto it = phrases.begin(); it != phrases.end(); ++it)
        owners[plain(it.value())] << it.key();
    for (const QList<int> &same : std::as_const(owners)) {
        if (same.size() < 2)
            continue;
        for (int index : same)
            phrases.remove(index);
        dropped << QObject::tr("%n phrase(s) that fit several objects", nullptr, int(same.size()));
    }
    if (problem)
        *problem = joinedProblems(dropped);
    return phrases;
}
