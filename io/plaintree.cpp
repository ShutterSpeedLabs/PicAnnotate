#include "plaintree.h"

#include <QBuffer>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QStringDecoder>
#include <QVector>
#include <QXmlStreamReader>
#include <QtCore/private/qzipreader_p.h>

#include <algorithm>

namespace {

constexpr int kDeepest = 60;    // more is no label file, and would fill the stack

void say(QString *error, const QString &text)
{
    if (error && error->isEmpty())
        *error = text;
}

// "12", "-0.5", "1e3": a number, however it is written. Not "007", which is a name.
QJsonValue plainValue(const QString &text)
{
    static const QRegularExpression number(QStringLiteral("^[-+]?(?:0|[1-9]\\d*|0?\\.\\d+|\\d+\\.\\d*)(?:\\.\\d+)?(?:[eE][-+]?\\d+)?$"));
    if (text.size() < 32 && number.match(text).hasMatch()) {
        bool ok = false;
        const double value = text.toDouble(&ok);
        if (ok)
            return value;
    }
    return text;
}

// ---- YAML ----------------------------------------------------------------------------------

class Yaml
{
public:
    explicit Yaml(const QString &text)
    {
        for (QString line : text.split(QLatin1Char('\n'))) {
            if (line.endsWith(QLatin1Char('\r')))
                line.chop(1);
            Line one;
            while (one.indent < line.size() && line.at(one.indent) == QLatin1Char(' '))
                ++one.indent;
            one.raw = line;
            one.text = withoutComment(line.mid(one.indent)).trimmed();
            if (one.indent < line.size() && line.at(one.indent) == QLatin1Char('\t') && !one.text.isEmpty())
                fail(QStringLiteral("a tab at the beginning of a line"));
            m_lines.append(one);
        }
        // Further documents of one file are a list; most have one.
    }

    QJsonValue read(QString *error)
    {
        QJsonArray documents;
        while (m_at < m_lines.size() && m_error.isEmpty()) {
            skipEmpty();
            if (m_at >= m_lines.size())
                break;
            const QString &text = m_lines.at(m_at).text;
            if (text == QLatin1String("---") || text == QLatin1String("...") || text.startsWith(QLatin1Char('%'))) {
                ++m_at;
                continue;
            }
            const int before = m_at;
            documents.append(block(m_lines.at(m_at).indent, 0));
            if (m_at == before)
                fail(QStringLiteral("something that is not understood"));
        }
        if (!m_error.isEmpty()) {
            say(error, QStringLiteral("Line %1: %2.").arg(m_at + 1).arg(m_error));
            return QJsonValue::Undefined;
        }
        return documents.size() == 1 ? documents.first() : documents.isEmpty() ? QJsonValue() : QJsonValue(documents);
    }

private:
    struct Line
    {
        int indent = 0;
        QString text;
        QString raw;
    };

    void fail(const QString &why)
    {
        if (m_error.isEmpty())
            m_error = why;
    }

    static QString withoutComment(const QString &text)
    {
        QChar quote;
        for (int i = 0; i < text.size(); ++i) {
            const QChar c = text.at(i);
            if (!quote.isNull()) {
                if (c == QLatin1Char('\\') && quote == QLatin1Char('"'))
                    ++i;
                else if (c == quote)
                    quote = QChar();
            } else if ((c == QLatin1Char('"') || c == QLatin1Char('\'')) && (i == 0 || !text.at(i - 1).isLetterOrNumber())) {
                quote = c;
            } else if (c == QLatin1Char('#') && (i == 0 || text.at(i - 1).isSpace())) {
                return text.left(i);
            }
        }
        return text;
    }

    void skipEmpty()
    {
        while (m_at < m_lines.size() && m_lines.at(m_at).text.isEmpty())
            ++m_at;
    }

    static bool isEnd(const QString &text) { return text == QLatin1String("---") || text == QLatin1String("..."); }

    // Where the key of "key: value" ends, or -1.
    static int colonIn(const QString &text)
    {
        QChar quote;
        int depth = 0;
        for (int i = 0; i < text.size(); ++i) {
            const QChar c = text.at(i);
            if (!quote.isNull()) {
                if (c == QLatin1Char('\\') && quote == QLatin1Char('"'))
                    ++i;
                else if (c == quote)
                    quote = QChar();
            } else if ((c == QLatin1Char('"') || c == QLatin1Char('\'')) && i == 0) {
                quote = c;
            } else if (c == QLatin1Char('[') || c == QLatin1Char('{')) {
                ++depth;
            } else if (c == QLatin1Char(']') || c == QLatin1Char('}')) {
                --depth;
            } else if (c == QLatin1Char(':') && depth == 0 && (i + 1 == text.size() || text.at(i + 1).isSpace())) {
                return i;
            }
        }
        return -1;
    }

    QJsonValue block(int indent, int depth)
    {
        if (depth > kDeepest) {
            fail(QStringLiteral("too many levels"));
            return {};
        }
        skipEmpty();
        if (m_at >= m_lines.size() || !m_error.isEmpty())
            return {};
        const QString first = m_lines.at(m_at).text;
        if (first == QLatin1String("-") || first.startsWith(QLatin1String("- ")))
            return list(indent, depth);
        if (colonIn(first) >= 0 && !first.startsWith(QLatin1Char('{')) && !first.startsWith(QLatin1Char('[')))
            return map(indent, depth);
        const QString text = m_lines.at(m_at++).text;
        return value(text, indent, depth);
    }

    QJsonValue list(int indent, int depth)
    {
        QJsonArray out;
        for (skipEmpty(); m_at < m_lines.size() && m_error.isEmpty(); skipEmpty()) {
            Line &line = m_lines[m_at];
            if (line.indent != indent || !(line.text == QLatin1String("-") || line.text.startsWith(QLatin1String("- "))) || isEnd(line.text))
                break;
            QString rest = line.text.mid(1);
            int inner = 1;
            while (inner - 1 < rest.size() && rest.at(inner - 1).isSpace())
                ++inner;
            rest = rest.trimmed();
            if (rest.isEmpty()) {
                ++m_at;
                skipEmpty();
                const bool deeper = m_at < m_lines.size() && m_lines.at(m_at).indent > indent;
                out.append(deeper ? block(m_lines.at(m_at).indent, depth + 1) : QJsonValue());
                continue;
            }
            const bool nested = rest == QLatin1String("-") || rest.startsWith(QLatin1String("- "))
                                || (colonIn(rest) >= 0 && !rest.startsWith(QLatin1Char('{')) && !rest.startsWith(QLatin1Char('[')));
            if (nested) {
                // "- key: value" begins a map that goes on below, as deep as the key stands.
                line.indent = indent + inner;
                line.text = rest;
                out.append(block(line.indent, depth + 1));
            } else {
                ++m_at;
                out.append(value(rest, indent, depth));
            }
        }
        return out;
    }

    QJsonValue map(int indent, int depth)
    {
        QJsonObject out;
        for (skipEmpty(); m_at < m_lines.size() && m_error.isEmpty(); skipEmpty()) {
            const Line line = m_lines.at(m_at);
            if (line.indent != indent || isEnd(line.text) || line.text.startsWith(QLatin1String("- ")))
                break;
            const int colon = colonIn(line.text);
            if (colon < 0) {
                fail(QStringLiteral("a name without a colon"));
                break;
            }
            const QString key = scalar(line.text.left(colon).trimmed()).toVariant().toString();
            QString rest = line.text.mid(colon + 1).trimmed();
            ++m_at;
            // "&name" and "!!type" say nothing that matters here.
            static const QRegularExpression mark(QStringLiteral("^(?:[&!][^\\s]*\\s*)+"));
            rest.remove(mark);
            if (!rest.isEmpty()) {
                out.insert(key, value(rest, indent, depth));
                continue;
            }
            skipEmpty();
            const bool below = m_at < m_lines.size()
                               && (m_lines.at(m_at).indent > indent
                                   || (m_lines.at(m_at).indent == indent && (m_lines.at(m_at).text == QLatin1String("-") || m_lines.at(m_at).text.startsWith(QLatin1String("- ")))));
            out.insert(key, below ? block(m_lines.at(m_at).indent, depth + 1) : QJsonValue());
        }
        return out;
    }

    QJsonValue value(const QString &text, int indent, int depth)
    {
        if (text.startsWith(QLatin1Char('|')) || text.startsWith(QLatin1Char('>'))) {
            const bool folded = text.startsWith(QLatin1Char('>'));
            QStringList lines;
            int own = -1;
            while (m_at < m_lines.size()) {
                const Line &line = m_lines.at(m_at);
                const bool empty = line.raw.trimmed().isEmpty();
                if (!empty && line.indent <= indent)
                    break;
                if (own < 0 && !empty)
                    own = line.indent;
                lines.append(empty ? QString() : line.raw.mid(own));
                ++m_at;
            }
            while (!lines.isEmpty() && lines.last().isEmpty())
                lines.removeLast();
            return lines.join(folded ? QLatin1Char(' ') : QLatin1Char('\n'));
        }
        QString all = text;
        if (all.startsWith(QLatin1Char('[')) || all.startsWith(QLatin1Char('{'))) {
            // It may go on over several lines.
            while (!isClosed(all) && m_at < m_lines.size())
                all += QLatin1Char(' ') + m_lines.at(m_at++).text;
            int at = 0;
            return flow(all, &at, depth);
        }
        // Words that go on below, deeper than their key.
        if (!all.startsWith(QLatin1Char('"')) && !all.startsWith(QLatin1Char('\''))) {
            while (m_at < m_lines.size() && !m_lines.at(m_at).text.isEmpty() && m_lines.at(m_at).indent > indent && colonIn(m_lines.at(m_at).text) < 0
                   && !m_lines.at(m_at).text.startsWith(QLatin1String("- "))) {
                all += QLatin1Char(' ') + m_lines.at(m_at++).text;
            }
        }
        return scalar(all);
    }

    static bool isClosed(const QString &text)
    {
        int depth = 0;
        QChar quote;
        for (int i = 0; i < text.size(); ++i) {
            const QChar c = text.at(i);
            if (!quote.isNull()) {
                if (c == QLatin1Char('\\') && quote == QLatin1Char('"'))
                    ++i;
                else if (c == quote)
                    quote = QChar();
            } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                quote = c;
            } else if (c == QLatin1Char('[') || c == QLatin1Char('{')) {
                ++depth;
            } else if (c == QLatin1Char(']') || c == QLatin1Char('}')) {
                --depth;
            }
        }
        return depth <= 0;
    }

    static void blanks(const QString &text, int *at)
    {
        while (*at < text.size() && text.at(*at).isSpace())
            ++*at;
    }

    QString word(const QString &text, int *at, bool isKey)
    {
        blanks(text, at);
        const int from = *at;
        if (*at < text.size() && (text.at(*at) == QLatin1Char('"') || text.at(*at) == QLatin1Char('\''))) {
            const QChar quote = text.at((*at)++);
            // 'it''s' has a quote in it, and so has "a \" b".
            while (*at < text.size() && (text.at(*at) != quote || (quote == QLatin1Char('\'') && *at + 1 < text.size() && text.at(*at + 1) == quote)))
                *at += text.at(*at) == quote || (quote == QLatin1Char('"') && text.at(*at) == QLatin1Char('\\')) ? 2 : 1;
            *at = std::min(int(text.size()), *at + 1);
            return text.mid(from, *at - from);
        }
        while (*at < text.size()) {
            const QChar c = text.at(*at);
            if (c == QLatin1Char(',') || c == QLatin1Char(']') || c == QLatin1Char('}') || (isKey && c == QLatin1Char(':')))
                break;
            ++*at;
        }
        return text.mid(from, *at - from).trimmed();
    }

    QJsonValue flow(const QString &text, int *at, int depth)
    {
        blanks(text, at);
        if (depth > kDeepest || *at >= text.size()) {
            fail(QStringLiteral("a bracket that is not closed"));
            return {};
        }
        if (text.at(*at) == QLatin1Char('[')) {
            ++*at;
            QJsonArray out;
            for (;;) {
                blanks(text, at);
                if (*at >= text.size()) {
                    fail(QStringLiteral("a bracket that is not closed"));
                    return out;
                }
                if (text.at(*at) == QLatin1Char(']')) {
                    ++*at;
                    return out;
                }
                if (text.at(*at) == QLatin1Char(',')) {
                    ++*at;
                    continue;
                }
                const int before = *at;
                out.append(flow(text, at, depth + 1));
                if (*at == before || !m_error.isEmpty()) {
                    fail(QStringLiteral("something that is not understood"));
                    return out;
                }
            }
        }
        if (text.at(*at) == QLatin1Char('{')) {
            ++*at;
            QJsonObject out;
            for (;;) {
                blanks(text, at);
                if (*at >= text.size()) {
                    fail(QStringLiteral("a bracket that is not closed"));
                    return out;
                }
                if (text.at(*at) == QLatin1Char('}')) {
                    ++*at;
                    return out;
                }
                if (text.at(*at) == QLatin1Char(',')) {
                    ++*at;
                    continue;
                }
                const int before = *at;
                const QString key = scalar(word(text, at, true)).toVariant().toString();
                blanks(text, at);
                if (*at < text.size() && text.at(*at) == QLatin1Char(':')) {
                    ++*at;
                    out.insert(key, flow(text, at, depth + 1));
                } else {
                    out.insert(key, QJsonValue());
                }
                if (*at == before || !m_error.isEmpty()) {
                    fail(QStringLiteral("something that is not understood"));
                    return out;
                }
            }
        }
        return scalar(word(text, at, false));
    }

    static QJsonValue scalar(const QString &text)
    {
        if (text.size() >= 2 && text.startsWith(QLatin1Char('\'')) && text.endsWith(QLatin1Char('\'')))
            return text.mid(1, text.size() - 2).replace(QLatin1String("''"), QLatin1String("'"));
        if (text.size() >= 2 && text.startsWith(QLatin1Char('"')) && text.endsWith(QLatin1Char('"'))) {
            const QJsonDocument quoted = QJsonDocument::fromJson("[" + text.toUtf8() + "]");
            return quoted.isArray() ? quoted.array().at(0) : QJsonValue(text.mid(1, text.size() - 2));
        }
        const QString low = text.toLower();
        if (low.isEmpty() || low == QLatin1String("null") || low == QLatin1String("~"))
            return {};
        if (low == QLatin1String("true") || low == QLatin1String("false"))
            return low == QLatin1String("true");
        return plainValue(text);
    }

    QVector<Line> m_lines;
    int m_at = 0;
    QString m_error;
};

// ---- XML -----------------------------------------------------------------------------------

QJsonValue element(QXmlStreamReader *xml, int depth)
{
    QJsonObject out;
    const QXmlStreamAttributes attributes = xml->attributes();
    for (const QXmlStreamAttribute &one : attributes)
        out.insert(QLatin1Char('@') + one.name().toString(), plainValue(one.value().toString().trimmed()));
    QString words;
    QHash<QString, QJsonArray> children;
    while (!xml->atEnd()) {
        xml->readNext();
        if (xml->isEndElement())
            break;
        if (xml->isCharacters() && words.size() < (8 << 20))
            words += xml->text();
        if (xml->isStartElement()) {
            if (depth > kDeepest) {
                xml->raiseError(QStringLiteral("too many levels"));
                break;
            }
            const QString name = xml->name().toString();
            children[name].append(element(xml, depth + 1));
        }
    }
    for (auto it = children.constBegin(); it != children.constEnd(); ++it)
        out.insert(it.key(), it->size() == 1 ? it->first() : QJsonValue(it.value()));
    words = words.trimmed();
    if (out.isEmpty())
        return plainValue(words);
    if (!words.isEmpty())
        out.insert(QStringLiteral("#text"), plainValue(words));
    return out;
}

} // namespace

namespace PlainTree {

static const QVector<QPair<Kind, QString>> &names()
{
    static const QVector<QPair<Kind, QString>> all{{Kind::Json, QStringLiteral("json")}, {Kind::JsonLines, QStringLiteral("jsonl")}, {Kind::Yaml, QStringLiteral("yaml")},
                                                   {Kind::Xml, QStringLiteral("xml")}, {Kind::Table, QStringLiteral("table")}, {Kind::Sheet, QStringLiteral("xlsx")},
                                                   {Kind::Parquet, QStringLiteral("parquet")}, {Kind::Text, QStringLiteral("text")}};
    return all;
}

QString kindName(Kind kind)
{
    for (const auto &[one, name] : names()) {
        if (one == kind)
            return name;
    }
    return {};
}

std::optional<Kind> kindFromName(const QString &name)
{
    for (const auto &[one, known] : names()) {
        if (known == name)
            return one;
    }
    return std::nullopt;
}

std::optional<Kind> kindOf(const QString &fileName)
{
    const QString ending = fileName.section(QLatin1Char('.'), -1).toLower();
    static const QHash<QString, Kind> kinds{{"json", Kind::Json}, {"jsonl", Kind::JsonLines}, {"ndjson", Kind::JsonLines}, {"yaml", Kind::Yaml}, {"yml", Kind::Yaml}, {"xml", Kind::Xml},
                                            {"csv", Kind::Table}, {"tsv", Kind::Table}, {"txt", Kind::Table}, {"xlsx", Kind::Sheet}, {"parquet", Kind::Parquet}};
    const auto it = kinds.constFind(ending);
    return it == kinds.constEnd() ? std::nullopt : std::optional<Kind>(it.value());
}

QString textOf(const QByteArray &bytes)
{
    if (bytes.startsWith("\xff\xfe") || bytes.startsWith("\xfe\xff"))
        return QStringDecoder(QStringDecoder::Utf16).decode(bytes);
    if (!bytes.isValidUtf8())
        return QString::fromLatin1(bytes);
    QString text = QString::fromUtf8(bytes);
    if (text.startsWith(QChar(0xfeff)))
        text.remove(0, 1);
    return text;
}

QStringList cellsOf(const QString &line, QChar separator)
{
    if (separator == QLatin1Char(' '))
        return line.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    QStringList cells;
    QString cell;
    bool quoted = false;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (quoted) {
            if (c == QLatin1Char('"') && i + 1 < line.size() && line.at(i + 1) == QLatin1Char('"')) {
                cell += c;
                ++i;
            } else if (c == QLatin1Char('"')) {
                quoted = false;
            } else {
                cell += c;
            }
        } else if (c == QLatin1Char('"') && cell.trimmed().isEmpty()) {
            quoted = true;
            cell.clear();
        } else if (c == separator) {
            cells << cell.trimmed();
            cell.clear();
        } else {
            cell += c;
        }
    }
    cells << cell.trimmed();
    return cells;
}

// The rows of a table as text; one in quotes can go over several lines.
static QStringList rowsOf(const QString &text)
{
    QStringList rows;
    QString row;
    int quotes = 0;
    for (const QString &piece : text.split(QLatin1Char('\n'))) {
        QString line = piece;
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
        row = row.isEmpty() ? line : row + QLatin1Char('\n') + line;
        quotes += int(line.count(QLatin1Char('"')));
        if (quotes % 2 && row.size() < 100000)
            continue;
        quotes = 0;
        const QString plain = row.trimmed();
        if (!plain.isEmpty() && !plain.startsWith(QLatin1Char('#')) && !plain.startsWith(QLatin1String("//")))
            rows << row;
        row.clear();
    }
    if (!row.trimmed().isEmpty())
        rows << row;
    return rows;
}

std::optional<TableStyle> tableStyleOf(const QString &text)
{
    const QStringList rows = rowsOf(text.left(200000)).mid(0, 60);
    if (rows.isEmpty())
        return std::nullopt;
    const auto isNumber = [](const QString &cell) { bool ok = false; cell.toDouble(&ok); return ok; };
    const auto figures = [](int cells, int numbers) { return double(numbers) / std::max(1, cells); };
    TableStyle best;
    double most = 0.0;
    for (const char c : {'\t', ';', ',', '|', ' '}) {
        QHash<int, int> widths;
        int numbers = 0, cells = 0;
        for (const QString &row : rows) {
            const QStringList all = cellsOf(row, QLatin1Char(c));
            ++widths[int(all.size())];
            for (const QString &cell : all) {
                numbers += isNumber(cell);
                ++cells;
            }
        }
        int usual = 0;
        for (auto it = widths.constBegin(); it != widths.constEnd(); ++it) {
            if (it.key() > 1 && it.value() > widths.value(usual))
                usual = it.key();
        }
        if (usual < 2)
            continue;
        // Outlines have rows of any length, but then of numbers alone.
        // Sentences with commas in them are no table.
        int words = 0;
        for (const QString &row : rows)
            words += int(row.count(QLatin1Char(' ')));
        if (c != ' ' && figures(cells, numbers) < 0.4 && words > 2.5 * cells)
            continue;
        const double same = double(widths.value(usual)) / rows.size();
        // The first row is as wide as the others: "a;b;c" above "1;[2, 3];4" has semicolons.
        const double share = figures(cells, numbers);
        const bool fromTop = cellsOf(rows.first(), QLatin1Char(c)).size() == usual;
        const double score = (fromTop || share > 0.9 ? 0.0 : -0.6) + std::max(same, share > 0.9 ? 0.8 : 0.0) + 0.5 * share - (c == ' ' ? 0.2 : 0.0);
        if (score > most && (same > 0.8 || share > 0.8) && (c != ' ' || share > 0.4)) {
            most = score;
            best.separator = QLatin1Char(c);
        }
    }
    if (most <= 0.0)
        return std::nullopt;
    QStringList first = cellsOf(rows.first(), best.separator);
    const bool someEmpty = first.contains(QString());    // a column without a name is no hindrance
    if (someEmpty) {
        for (int i = 0; i < first.size(); ++i) {
            if (first.at(i).isEmpty())
                first[i] = QStringLiteral("(%1)").arg(i);
        }
    }
    const bool words = std::none_of(first.cbegin(), first.cend(), isNumber) && QSet<QString>(first.cbegin(), first.cend()).size() == first.size();
    if (words && rows.size() > 1) {
        // Heads name the columns: below at least one of them stand numbers, or the words of the
        // first row are such as heads have and never come again.
        bool numbersBelow = false;
        bool again = false;
        for (const QString &row : rows.mid(1)) {
            const QStringList cells = cellsOf(row, best.separator);
            numbersBelow = numbersBelow || std::any_of(cells.cbegin(), cells.cend(), isNumber);
            for (int i = 0; i < std::min(cells.size(), first.size()); ++i)
                again = again || cells.at(i).compare(first.at(i), Qt::CaseInsensitive) == 0;
        }
        static const QRegularExpression head(QStringLiteral("file|image|name|label|class|categor|path|id|caption|text|tag|question|answer|box|split|x|y"), QRegularExpression::CaseInsensitiveOption);
        const bool named = !first.filter(head).isEmpty() && std::none_of(first.cbegin(), first.cend(), [](const QString &cell) { return cell.contains(QRegularExpression(QStringLiteral("\\.(jpe?g|png|bmp|tiff?|webp)$"), QRegularExpression::CaseInsensitiveOption)); });
        best.heads = !again && (numbersBelow || named) && std::none_of(first.cbegin(), first.cend(), [](const QString &cell) { return cell.contains(QRegularExpression(QStringLiteral("\\.(jpe?g|png|bmp|tiff?|webp)$"), QRegularExpression::CaseInsensitiveOption)); });
    }
    return best;
}

static QJsonValue fromRows(const QVector<QStringList> &rows, bool heads)
{
    QJsonArray out;
    QStringList columns;
    if (heads && !rows.isEmpty())
        columns = rows.first();
    for (int r = heads ? 1 : 0; r < rows.size(); ++r) {
        QJsonObject row;
        for (int i = 0; i < rows.at(r).size(); ++i) {
            const QString name = columns.value(i).isEmpty() ? QString::number(i + 1) : columns.at(i);
            if (!rows.at(r).at(i).isEmpty())
                row.insert(name, plainValue(rows.at(r).at(i)));
        }
        if (!row.isEmpty())
            out.append(row);
    }
    return out;
}

QJsonValue parseTable(const QString &text, const TableStyle &style, QString *error)
{
    Q_UNUSED(error);
    QVector<QStringList> rows;
    for (const QString &row : rowsOf(text))
        rows.append(cellsOf(row, style.separator));
    return fromRows(rows, style.heads);
}

std::optional<QVector<QStringList>> readSheet(const QByteArray &bytes, QString *error)
{
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QZipReader zip(&buffer);
    if (!zip.isReadable() || zip.status() != QZipReader::NoError || zip.fileInfoList().isEmpty()) {
        say(error, QStringLiteral("This is no Excel file."));
        return std::nullopt;
    }
    QStringList shared;
    {
        QXmlStreamReader xml(zip.fileData(QStringLiteral("xl/sharedStrings.xml")));
        QString words;
        while (!xml.atEnd()) {
            xml.readNext();
            if (xml.isStartElement() && xml.name() == QLatin1String("si"))
                words.clear();
            else if (xml.isStartElement() && xml.name() == QLatin1String("t"))
                words += xml.readElementText();
            else if (xml.isEndElement() && xml.name() == QLatin1String("si"))
                shared << words;
        }
    }
    QStringList sheets;
    for (const QZipReader::FileInfo &file : zip.fileInfoList()) {
        if (file.filePath.startsWith(QLatin1String("xl/worksheets/sheet")) && file.size < (400 << 20))
            sheets << file.filePath;
    }
    std::sort(sheets.begin(), sheets.end(), [](const QString &a, const QString &b) { return a.size() != b.size() ? a.size() < b.size() : a < b; });
    for (const QString &sheet : std::as_const(sheets)) {
        QXmlStreamReader xml(zip.fileData(sheet));
        QVector<QStringList> rows;
        while (!xml.atEnd()) {
            xml.readNext();
            if (!xml.isStartElement())
                continue;
            if (xml.name() == QLatin1String("row")) {
                rows.append(QStringList());
            } else if (xml.name() == QLatin1String("c") && !rows.isEmpty()) {
                // "AB12": empty cells are left out of the file.
                int column = 0;
                const QString place = xml.attributes().value(QLatin1String("r")).toString();
                for (const QChar c : place) {
                    if (c.isLetter())
                        column = std::min(20000, column * 26 + (c.toUpper().unicode() - 'A' + 1));
                }
                const QString type = xml.attributes().value(QLatin1String("t")).toString();
                QString value;
                while (!xml.atEnd() && !(xml.isEndElement() && xml.name() == QLatin1String("c"))) {
                    xml.readNext();
                    if (xml.isStartElement() && (xml.name() == QLatin1String("v") || xml.name() == QLatin1String("t")))
                        value += xml.readElementText();
                }
                if (type == QLatin1String("s"))
                    value = shared.value(value.toInt());
                QStringList &row = rows.last();
                while (column > 0 && row.size() < column - 1)
                    row << QString();
                row << value.trimmed();
            }
        }
        rows.removeIf([](const QStringList &row) { return row.join(QString()).isEmpty(); });
        if (!rows.isEmpty())
            return rows;
    }
    say(error, QStringLiteral("There is nothing in this Excel file."));
    return std::nullopt;
}

QJsonValue parseYaml(const QString &text, QString *error) { return Yaml(text).read(error); }

QJsonValue parseXml(const QByteArray &bytes, QString *error)
{
    QXmlStreamReader xml(bytes);
    QJsonValue out = QJsonValue::Undefined;
    if (xml.readNextStartElement())
        out = element(&xml, 0);
    if (xml.hasError()) {
        say(error, QStringLiteral("Line %1: %2.").arg(xml.lineNumber()).arg(xml.errorString()));
        return QJsonValue::Undefined;
    }
    return out;
}

QJsonValue parse(Kind kind, const QByteArray &bytes, const TableStyle &style, QString *error)
{
    switch (kind) {
    case Kind::Json: {
        QJsonParseError why;
        const QJsonDocument document = QJsonDocument::fromJson(bytes, &why);
        if (document.isArray())
            return document.array();
        if (document.isObject())
            return document.object();
        // Several documents in one file, a line each, are often called .json too.
        if (why.error == QJsonParseError::GarbageAtEnd) {
            QString broken;
            const QJsonValue lines = parse(Kind::JsonLines, bytes, style, &broken);
            if (!lines.isUndefined() && broken.isEmpty())
                return lines;
        }
        say(error, QStringLiteral("%1 at byte %2.").arg(why.errorString()).arg(why.offset));
        return QJsonValue::Undefined;
    }
    case Kind::JsonLines: {
        QJsonArray out;
        int number = 0;
        for (const QByteArray &line : bytes.split('\n')) {
            ++number;
            if (line.trimmed().isEmpty())
                continue;
            QJsonParseError why;
            const QJsonDocument document = QJsonDocument::fromJson(line, &why);
            if (document.isNull()) {
                // The others are of use without it.
                say(error, QStringLiteral("Line %1: %2.").arg(number).arg(why.errorString()));
                continue;
            }
            out.append(document.isArray() ? QJsonValue(document.array()) : QJsonValue(document.object()));
        }
        return out.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(out);
    }
    case Kind::Yaml: return parseYaml(textOf(bytes), error);
    case Kind::Xml: return parseXml(bytes, error);
    case Kind::Table: return parseTable(textOf(bytes), style, error);
    case Kind::Sheet: {
        const std::optional<QVector<QStringList>> rows = readSheet(bytes, error);
        return rows ? fromRows(*rows, style.heads) : QJsonValue(QJsonValue::Undefined);
    }
    case Kind::Text: return textOf(bytes).trimmed();
    case Kind::Parquet: break;
    }
    say(error, QStringLiteral("This kind of file is read in another way."));
    return QJsonValue::Undefined;
}

} // namespace PlainTree
