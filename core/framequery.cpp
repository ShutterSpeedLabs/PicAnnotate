#include "framequery.h"

#include "project.h"

#include <QCoreApplication>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("FrameQuery", text);
}

enum class Key {
    // of an image
    Name, Tag, ImageClass, Part, State, Objects, Predictions, Finding, Like, LeftOut, Text, ImageWidth, ImageHeight, ImageField,
    // of an object
    Width, Height, Area, Share, Aspect, Score, Source, Type, Track, Hidden, ShapeText, Field
};

bool isOfObject(Key key)
{
    return key >= Key::Width;
}

const QHash<QString, Key> &keys()
{
    static const QHash<QString, Key> known{
        {"name", Key::Name}, {"file", Key::Name}, {"tag", Key::Tag}, {"image", Key::ImageClass}, {"part", Key::Part},
        {"state", Key::State}, {"status", Key::State}, {"objects", Key::Objects}, {"predictions", Key::Predictions},
        {"finding", Key::Finding}, {"like", Key::Like}, {"left_out", Key::LeftOut}, {"text", Key::Text},
        {"image_width", Key::ImageWidth}, {"image_height", Key::ImageHeight},
        {"width", Key::Width}, {"height", Key::Height}, {"area", Key::Area}, {"share", Key::Share}, {"aspect", Key::Aspect},
        {"score", Key::Score}, {"source", Key::Source}, {"type", Key::Type}, {"track", Key::Track}, {"hidden", Key::Hidden},
        {"phrase", Key::ShapeText}};
    return known;
}

bool isNumber(Key key)
{
    switch (key) {
    case Key::Objects: case Key::Predictions: case Key::ImageWidth: case Key::ImageHeight: case Key::Width: case Key::Height:
    case Key::Area: case Key::Share: case Key::Aspect: case Key::Score:
        return true;
    default:
        return false;
    }
}

enum class Compare { Is, IsNot, Less, AtMost, More, AtLeast };

bool compared(double a, Compare how, double b)
{
    switch (how) {
    case Compare::Is: return std::abs(a - b) < 1e-9;
    case Compare::IsNot: return std::abs(a - b) >= 1e-9;
    case Compare::Less: return a < b;
    case Compare::AtMost: return a <= b;
    case Compare::More: return a > b;
    case Compare::AtLeast: return a >= b;
    }
    return false;
}

const QStringList &stateNames()
{
    static const QStringList names{"not started", "in progress", "done", "skipped", "needs fixing", "checked"};
    return names;
}

const QStringList &partNames()
{
    static const QStringList names{"train", "val", "test", "none"};
    return names;
}

const QStringList &typeNames()
{
    static const QStringList names{"box", "polygon", "line", "point", "skeleton", "ellipse"};
    return names;
}

const QStringList &sourceNames()
{
    static const QStringList names{"hand", "tracked", "interpolated", "model"};
    return names;
}

std::optional<bool> yesOrNo(const QString &text)
{
    for (const char *yes : {"yes", "true", "1"}) {
        if (text.compare(QLatin1String(yes), Qt::CaseInsensitive) == 0)
            return true;
    }
    for (const char *no : {"no", "false", "0"}) {
        if (text.compare(QLatin1String(no), Qt::CaseInsensitive) == 0)
            return false;
    }
    return std::nullopt;
}

// Without * and ?, a file name need only contain the text and everything else has to be it.
QRegularExpression pattern(const QString &text, bool contained)
{
    const bool wild = text.contains(QLatin1Char('*')) || text.contains(QLatin1Char('?'));
    QString expression = wild ? QRegularExpression::wildcardToRegularExpression(text, QRegularExpression::NonPathWildcardConversion)
                              : QRegularExpression::escape(text);
    if (!wild && !contained)
        expression = QLatin1Char('^') + expression + QLatin1Char('$');
    return QRegularExpression(expression, QRegularExpression::CaseInsensitiveOption);
}

struct Token
{
    enum Kind { Word, Quoted, Sign, End };
    Kind kind = End;
    QString text;
    bool is(const char *sign) const { return kind == Sign && text == QLatin1String(sign); }
    bool isWord(const char *word) const { return kind == Word && text.compare(QLatin1String(word), Qt::CaseInsensitive) == 0; }
    bool isName() const { return kind == Word || kind == Quoted; }
};

std::optional<QVector<Token>> tokens(const QString &text, QString *error)
{
    QVector<Token> out;
    qsizetype i = 0;
    while (i < text.size()) {
        const QChar c = text.at(i);
        if (c.isSpace() || c == QLatin1Char(',')) {
            ++i;
        } else if (c == QLatin1Char('"') || c == QChar(0x201C) || c == QChar(0x201E)) {
            qsizetype end = i + 1;
            while (end < text.size() && text.at(end) != QLatin1Char('"') && text.at(end) != QChar(0x201D) && text.at(end) != QChar(0x201C))
                ++end;
            if (end >= text.size()) {
                *error = tr("A quotation mark is not closed.");
                return std::nullopt;
            }
            out.append({Token::Quoted, text.mid(i + 1, end - i - 1).simplified()});
            i = end + 1;
        } else if (QStringLiteral("()").contains(c)) {
            out.append({Token::Sign, QString(c)});
            ++i;
        } else if (QStringLiteral("<>=!:").contains(c)) {
            QString sign(c);
            if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('='))
                sign += QLatin1Char('=');
            i += sign.size();
            if (sign == QLatin1String(":") || sign == QLatin1String("==") || sign == QLatin1String(":="))
                sign = QStringLiteral("=");
            if (sign == QLatin1String("!")) {
                *error = tr("Write != for \"is not\".");
                return std::nullopt;
            }
            out.append({Token::Sign, sign});
        } else {
            qsizetype end = i;
            while (end < text.size() && !text.at(end).isSpace() && !QStringLiteral("()<>=!:,\"").contains(text.at(end)))
                ++end;
            out.append({Token::Word, text.mid(i, end - i)});
            i = end;
        }
    }
    out.append(Token());
    return out;
}

std::optional<Compare> comparison(const Token &token)
{
    static const QHash<QString, Compare> known{{"=", Compare::Is}, {"!=", Compare::IsNot}, {"<", Compare::Less},
                                               {"<=", Compare::AtMost}, {">", Compare::More}, {">=", Compare::AtLeast}};
    if (token.kind != Token::Sign || !known.contains(token.text))
        return std::nullopt;
    return known.value(token.text);
}

} // namespace

struct FrameQuery::Node
{
    enum class Kind { And, Or, Not, Class, Rule };
    Kind kind = Kind::And;
    QVector<std::shared_ptr<Node>> parts;   // of And, Or, Not; of Class the rules in its brackets

    int labelId = -1;                       // Class; -1 for any
    bool counts = false;                    // "car >= 3" rather than "car"

    Key key = Key::Name;                    // Rule
    Compare how = Compare::Is;
    double number = 0.0;
    int choice = -1;                        // State, Part, Type, Source, ImageClass: which; yes or no: 1, 0
    QString name;                           // Field: which
    QString value;
    QRegularExpression text;
};

// What a rule is asked about.
struct FrameQuery::Subject
{
    const Project &project;
    const Context &context;
    int frame;
    const FrameAnnotations &stored;
    const QVector<AnnoShape> &shapes;
    const AnnoShape *shape = nullptr;       // rules about objects are about this one
};

struct FrameQuery::Reader
{
    const Project &project;
    QVector<Token> all;
    qsizetype at = 0;
    QString error;
    QStringList like;
    bool findings = false;

    const Token &now() const { return all.at(at); }
    const Token &next() const { return all.at(std::min(at + 1, all.size() - 1)); }
    std::shared_ptr<Node> fail(const QString &why)
    {
        if (error.isEmpty())
            error = why;
        return nullptr;
    }

    std::shared_ptr<Node> either()
    {
        std::shared_ptr<Node> first = every();
        if (!first || !now().isWord("or"))
            return first;
        auto node = std::make_shared<Node>();
        node->kind = Node::Kind::Or;
        node->parts.append(first);
        while (now().isWord("or")) {
            ++at;
            const std::shared_ptr<Node> more = every();
            if (!more)
                return nullptr;
            node->parts.append(more);
        }
        return node;
    }

    std::shared_ptr<Node> every()
    {
        auto node = std::make_shared<Node>();
        for (;;) {
            const std::shared_ptr<Node> part = one();
            if (!part)
                return nullptr;
            node->parts.append(part);
            if (now().isWord("and")) {
                ++at;
                continue;
            }
            if (now().kind == Token::End || now().is(")") || now().isWord("or"))
                break;
        }
        return node->parts.size() == 1 ? node->parts.first() : node;
    }

    std::shared_ptr<Node> one()
    {
        if (now().isWord("not")) {
            ++at;
            const std::shared_ptr<Node> part = one();
            if (!part)
                return nullptr;
            auto node = std::make_shared<Node>();
            node->kind = Node::Kind::Not;
            node->parts.append(part);
            return node;
        }
        if (now().is("(")) {
            ++at;
            const std::shared_ptr<Node> inside = either();
            if (!inside)
                return nullptr;
            if (!now().is(")"))
                return fail(tr("A bracket is not closed."));
            ++at;
            return inside;
        }
        if (now().kind == Token::End)
            return fail(at == 0 ? tr("There is nothing to search for.") : tr("The search ends too early."));
        if (!now().isName())
            return fail(tr("\"%1\" stands where a name should be.").arg(now().text));
        return rule();
    }

    std::shared_ptr<Node> rule()
    {
        const Token name = now();
        ++at;
        const std::optional<Compare> how = comparison(now());
        if (how && name.kind == Token::Word) {
            const auto known = keys().constFind(name.text.toLower());
            if (known != keys().constEnd())
                return compareWith(known.value(), QString(), *how);
        }
        const LabelSchema &schema = project.labelSchema();
        const bool any = name.isWord("any") || name.isWord("object");
        const LabelClass *label = any ? nullptr : schema.findClassByName(name.text);
        if (!label && !any)
            label = schema.findClassByAnyName(name.text);
        if (how && !label && !any) {
            // A field of the image, or of some class.
            if (project.imageClasses().field(name.text))
                return compareWith(Key::ImageField, project.imageClasses().field(name.text)->name, *how);
            for (const LabelClass &one : schema.classes()) {
                for (const ClassField &field : one.fields) {
                    if (field.name.compare(name.text, Qt::CaseInsensitive) == 0)
                        return compareWith(Key::Field, field.name, *how);
                }
            }
            return fail(tr("There is no class and no field \"%1\".").arg(name.text));
        }
        if (!label && !any) {
            for (const LabelClass &one : project.imageClasses().schema.classes()) {
                if (one.name.compare(name.text, Qt::CaseInsensitive) == 0) {
                    auto node = std::make_shared<Node>();
                    node->kind = Node::Kind::Rule;
                    node->key = Key::ImageClass;
                    node->choice = one.id;
                    return node;
                }
            }
            return fail(tr("There is no class \"%1\". For names of files write: name = %1").arg(name.text));
        }
        auto node = std::make_shared<Node>();
        node->kind = Node::Kind::Class;
        node->labelId = label ? label->id : -1;
        if (now().is("(")) {
            ++at;
            const std::shared_ptr<Node> inside = either();
            if (!inside)
                return nullptr;
            if (!now().is(")"))
                return fail(tr("A bracket is not closed."));
            ++at;
            node->parts.append(inside);
        }
        if (const std::optional<Compare> count = comparison(now())) {
            ++at;
            bool ok = false;
            node->number = now().text.toDouble(&ok);
            if (!ok)
                return fail(tr("After \"%1\" and a comparison there has to be a number.").arg(name.text));
            ++at;
            node->how = *count;
            node->counts = true;
        }
        return node;
    }

    std::shared_ptr<Node> compareWith(Key key, const QString &field, Compare how)
    {
        ++at;
        if (!now().isName())
            return fail(tr("A value is missing at the end."));
        // Values of two words are often written without quotes: state = needs fixing.
        QString value = now().text;
        if (now().kind == Token::Word && key == Key::State && next().kind == Token::Word
            && stateNames().contains((value + QLatin1Char(' ') + next().text).toLower())) {
            value += QLatin1Char(' ') + next().text;
            ++at;
        }
        ++at;
        auto node = std::make_shared<Node>();
        node->kind = Node::Kind::Rule;
        node->key = key;
        node->how = how;
        node->name = field;
        node->value = value;
        bool number = false;
        node->number = value.endsWith(QLatin1Char('%')) ? value.chopped(1).toDouble(&number) : value.toDouble(&number);
        if (isNumber(key)) {
            if (!number)
                return fail(tr("\"%1\" is no number.").arg(value));
            return node;
        }
        const bool ordered = how != Compare::Is && how != Compare::IsNot;
        if (key == Key::Field || key == Key::ImageField) {
            if (ordered && !number)
                return fail(tr("\"%1\" is no number.").arg(value));
            const std::optional<bool> yes = yesOrNo(value);
            node->choice = yes ? int(*yes) : -1;
            node->text = pattern(value, false);
            return node;
        }
        if (ordered)
            return fail(tr("Only = and != fit here: %1").arg(value));
        const auto pick = [&](const QStringList &names, const char *what) -> std::shared_ptr<Node> {
            node->choice = int(names.indexOf(value.toLower().replace(QLatin1Char('_'), QLatin1Char(' '))));
            if (node->choice < 0)
                return fail(tr("%1 is one of: %2").arg(QLatin1String(what), names.join(QStringLiteral(", "))));
            return node;
        };
        switch (key) {
        case Key::State:
            return pick(stateNames(), "state");
        case Key::Part:
            return pick(partNames(), "part");
        case Key::Type:
            return pick(typeNames(), "type");
        case Key::Source:
            return pick(sourceNames(), "source");
        case Key::ImageClass: {
            const LabelClass *one = project.imageClasses().schema.findClassByName(value);
            if (!one)
                return fail(tr("There is no class of images \"%1\".").arg(value));
            node->choice = one->id;
            return node;
        }
        case Key::LeftOut:
        case Key::Hidden:
        case Key::Track: {
            const std::optional<bool> yes = yesOrNo(value);
            if (!yes && !(key == Key::Track && number))
                return fail(tr("Write yes or no after it: %1").arg(value));
            node->choice = yes && !(key == Key::Track && number) ? int(*yes) : -1;
            return node;
        }
        case Key::Like:
            node->value = value.simplified();
            if (!like.contains(node->value))
                like.append(node->value);
            return node;
        case Key::Finding:
            findings = true;
            node->value = value.toLower().replace(QLatin1Char(' '), QLatin1Char('_'));
            node->text = pattern(node->value, true);
            return node;
        default:
            node->text = pattern(value, key == Key::Name || key == Key::Text || key == Key::ShapeText);
            return node;
        }
    }
};

std::optional<FrameQuery> FrameQuery::read(const QString &text, const Project &project, QString *error)
{
    FrameQuery query;
    if (text.trimmed().isEmpty())
        return query;
    QString problem;
    const std::optional<QVector<Token>> all = tokens(text, &problem);
    if (!all) {
        if (error)
            *error = problem;
        return std::nullopt;
    }
    Reader reader{project, *all, 0, QString(), {}, false};
    std::shared_ptr<Node> root = reader.either();
    if (root && reader.now().kind != Token::End)
        root = reader.fail(tr("\"%1\" is too much at the end.").arg(reader.now().text));
    if (!root) {
        if (error)
            *error = reader.error;
        return std::nullopt;
    }
    query.m_root = root;
    query.m_like = reader.like;
    query.m_asksForFindings = reader.findings;
    return query;
}

bool FrameQuery::matches(const Node &node, const Subject &subject)
{
    switch (node.kind) {
    case Node::Kind::And:
        return std::all_of(node.parts.begin(), node.parts.end(), [&](const auto &part) { return matches(*part, subject); });
    case Node::Kind::Or:
        return std::any_of(node.parts.begin(), node.parts.end(), [&](const auto &part) { return matches(*part, subject); });
    case Node::Kind::Not:
        return !matches(*node.parts.first(), subject);
    case Node::Kind::Class: {
        const auto fits = [&](const AnnoShape &shape) {
            // A search for vehicles finds the cars among them.
            if (node.labelId >= 0 && shape.labelId() != node.labelId && !subject.project.labelSchema().isKindOf(shape.labelId(), node.labelId))
                return false;
            if (node.parts.isEmpty())
                return true;
            Subject one{subject.project, subject.context, subject.frame, subject.stored, subject.shapes, &shape};
            return matches(*node.parts.first(), one);
        };
        if (node.counts)
            return compared(double(std::count_if(subject.shapes.begin(), subject.shapes.end(), fits)), node.how, node.number);
        return subject.shape ? fits(*subject.shape) : std::any_of(subject.shapes.begin(), subject.shapes.end(), fits);
    }
    case Node::Kind::Rule:
        break;
    }
    if (!isOfObject(node.key) || subject.shape)
        return matchesOne(node, subject);
    return std::any_of(subject.shapes.begin(), subject.shapes.end(), [&](const AnnoShape &shape) {
        return matchesOne(node, Subject{subject.project, subject.context, subject.frame, subject.stored, subject.shapes, &shape});
    });
}

bool FrameQuery::matchesOne(const Node &node, const Subject &subject)
{
    const FrameAnnotations &stored = subject.stored;
    const bool wanted = node.how != Compare::IsNot;
    const auto said = [&](const QString &text) { return node.text.match(text).hasMatch() == wanted; };
    const auto chosen = [&](int which) { return (which == node.choice) == wanted; };
    const auto number = [&](double value) { return compared(value, node.how, node.number); };
    const auto field = [&](const QVariant &value) {
        if (!value.isValid())
            return !wanted;
        if (value.typeId() == QMetaType::Bool)
            return (int(value.toBool()) == node.choice) == wanted;
        bool isNumber = false;
        const double n = value.toDouble(&isNumber);
        bool asked = false;
        node.value.toDouble(&asked);
        return isNumber && asked ? number(n) : said(value.toString());
    };
    switch (node.key) {
    case Key::Name:
        return said(subject.project.frameLabel(subject.frame));
    case Key::Tag:
        return std::any_of(stored.tags().begin(), stored.tags().end(), [&](const QString &tag) { return node.text.match(tag).hasMatch(); }) == wanted;
    case Key::ImageClass:
        return stored.imageClasses().contains(node.choice) == wanted;
    case Key::Part: {
        const auto &parts = subject.project.datasetSplit().frames;
        const auto part = parts.constFind(subject.frame);
        return chosen(part == parts.constEnd() ? 3 : int(part.value()));
    }
    case Key::State: {
        const int state = int(stored.status());
        // Somebody has worked on it, whatever the mark says.
        const bool begun = state == int(ReviewStatus::Unlabeled) && (stored.hasContent() || !subject.shapes.isEmpty());
        return chosen(begun ? int(ReviewStatus::InProgress) : state);
    }
    case Key::Objects:
        return number(double(subject.shapes.size()));
    case Key::Predictions:
        return number(subject.context.predictions ? subject.context.predictions(subject.frame) : 0);
    case Key::Finding: {
        const QSet<QString> found = subject.context.findings ? subject.context.findings(subject.frame) : QSet<QString>();
        const bool any = node.value == QLatin1String("any") ? !found.isEmpty()
                                                            : std::any_of(found.begin(), found.end(), [&](const QString &id) { return node.text.match(id).hasMatch(); });
        return any == wanted;
    }
    case Key::Like:
        return subject.context.like.value(node.value).contains(subject.frame) == wanted;
    case Key::LeftOut:
        return chosen(stored.isLeftOut() ? 1 : 0);
    case Key::Text:
        return std::any_of(stored.texts().begin(), stored.texts().end(), [&](const ImageText &text) {
            return node.text.match(text.text).hasMatch() || node.text.match(text.answer).hasMatch();
        }) == wanted;
    case Key::ImageWidth:
        return number(subject.project.frameSize(subject.frame).width());
    case Key::ImageHeight:
        return number(subject.project.frameSize(subject.frame).height());
    case Key::ImageField:
        return field(stored.fields().value(node.name));
    default:
        break;
    }
    const AnnoShape &shape = *subject.shape;
    const QRectF box = shape.boundingRect();
    switch (node.key) {
    case Key::Width:
        return number(box.width());
    case Key::Height:
        return number(box.height());
    case Key::Area:
        return number(box.width() * box.height());
    case Key::Share: {
        const QSize size = subject.project.frameSize(subject.frame);
        return !size.isEmpty() && number(100.0 * box.width() * box.height() / (double(size.width()) * size.height()));
    }
    case Key::Aspect:
        return box.height() > 0 && number(box.width() / box.height());
    case Key::Score: {
        const QVariant score = shape.attributes().value(QLatin1String(kConfidenceAttribute));
        return score.isValid() && number(score.toDouble());
    }
    case Key::Source:
        return chosen(int(shape.source()));
    case Key::Type:
        return chosen(int(shape.type()));
    case Key::Track:
        return node.choice < 0 ? (shape.trackId() == int(node.number)) == wanted : chosen(shape.trackId() >= 0 ? 1 : 0);
    case Key::Hidden:
        return chosen(shape.attributes().value(QLatin1String(kOccludedAttribute)).toBool() ? 1 : 0);
    case Key::ShapeText:
        return said(shape.text().text);
    case Key::Field:
        return field(shape.attributes().value(node.name));
    default:
        break;
    }
    return false;
}

bool FrameQuery::matchesFrame(const Project &project, const Context &context, int frame) const
{
    if (!m_root)
        return true;
    const QVector<AnnoShape> shapes = project.resolvedShapes(frame);
    return matches(*m_root, Subject{project, context, frame, project.annotationsAt(frame), shapes});
}

QList<int> FrameQuery::frames(const Project &project, const Context &context) const
{
    QList<int> found;
    for (int frame = 0; frame < project.frameCount(); ++frame) {
        if (matchesFrame(project, context, frame))
            found.append(frame);
    }
    return found;
}

QVector<QPair<int, int>> FrameQuery::objects(const Project &project, const Context &context, int most) const
{
    QVector<QPair<int, int>> found;
    for (int frame : project.annotatedFrameIndices()) {
        const QVector<AnnoShape> shapes = project.resolvedShapes(frame);
        const FrameAnnotations &stored = project.annotationsAt(frame);
        for (int i = 0; i < shapes.size(); ++i) {
            if (most >= 0 && found.size() >= most)
                return found;
            if (!m_root || matches(*m_root, Subject{project, context, frame, stored, shapes, &shapes.at(i)}))
                found.append({frame, i});
        }
    }
    return found;
}

QString FrameQuery::quoted(const QString &text)
{
    static const QRegularExpression plain(QStringLiteral("^[^\\s()<>=!:,\"]+$"));
    static const QStringList taken{"and", "or", "not", "any", "object"};
    if (plain.match(text).hasMatch() && !taken.contains(text.toLower()))
        return text;
    return QLatin1Char('"') + QString(text).remove(QLatin1Char('"')) + QLatin1Char('"');
}

QVector<QPair<QString, QString>> FrameQuery::help()
{
    return {{QStringLiteral("car"), tr("images with an object of this class")},
            {QStringLiteral("car >= 3"), tr("with at least three of them")},
            {QStringLiteral("car(width < 20)"), tr("with a car less than 20 pixels wide")},
            {QStringLiteral("not person"), tr("without any person")},
            {QStringLiteral("car or \"traffic light\""), tr("one or the other; names of several words in quotes")},
            {QStringLiteral("objects = 0"), tr("without any object")},
            {QStringLiteral("width, height, area, share, aspect"), tr("of an object: pixels, percent of the image, width by height")},
            {QStringLiteral("type = box"), typeNames().join(QStringLiteral(", "))},
            {QStringLiteral("source = model"), sourceNames().join(QStringLiteral(", "))},
            {QStringLiteral("score < 0.5"), tr("how sure the model was that found the object")},
            {QStringLiteral("track = yes"), tr("objects on a track")},
            {QStringLiteral("hidden = yes"), tr("objects marked as partly hidden")},
            {QStringLiteral("colour = red"), tr("a field of a class or of the image")},
            {QStringLiteral("tag = night"), tr("a tag; * stands for anything: tag = trip*")},
            {QStringLiteral("image = rain"), tr("a class of the whole image")},
            {QStringLiteral("part = val"), partNames().join(QStringLiteral(", "))},
            {QStringLiteral("state = done"), stateNames().join(QStringLiteral(", "))},
            {QStringLiteral("left_out = yes"), tr("images left out of exports")},
            {QStringLiteral("name = clip_01*"), tr("the name of the file")},
            {QStringLiteral("text = \"red car\""), tr("in the captions, questions and answers")},
            {QStringLiteral("finding = blurred"), tr("found by the quality check; finding = any for all of them")},
            {QStringLiteral("like = \"a street at night\""), tr("what the image shows, as a model sees it; in English")},
            {QStringLiteral("predictions > 0"), tr("with predictions that wait")},
            {QStringLiteral("image_width < 640"), tr("the size of the image; also image_height")}};
}
