#ifndef PLAINTREE_H
#define PLAINTREE_H

#include <QByteArray>
#include <QJsonValue>
#include <QString>
#include <QStringList>

#include <optional>

// Label files of any kind as one kind of tree, so that what a custom format says about its
// fields does not depend on how the file is written (see CustomFormat).
//
//   JSON     as it is
//   JSONL    a list with a line in each
//   YAML     maps, lists and values; what label files use of it, not all of YAML
//   XML      an element is an object: its attributes as "@name", its elements by name, a list
//            where there are several, its words as "#text", or just the words without any other
//   tables   a list of rows, each an object by the names of the columns, or "1", "2" ...
//   text     the words as they are
namespace PlainTree {

enum class Kind { Json, JsonLines, Yaml, Xml, Table, Sheet, Parquet, Text };
QString kindName(Kind kind);                       // "json", for files
std::optional<Kind> kindFromName(const QString &name);
// By the ending of a file. A .json that is really JSONL is told by parse().
std::optional<Kind> kindOf(const QString &fileName);

// How a table is written.
struct TableStyle
{
    QChar separator = QLatin1Char(',');    // a space stands for any number of blanks
    bool heads = false;                    // the first row names the columns
    bool operator==(const TableStyle &other) const { return separator == other.separator && heads == other.heads; }
};
// Nothing when the text is no table.
std::optional<TableStyle> tableStyleOf(const QString &text);

// Undefined, and `error` set, when it cannot be read. With a value and an error, a part of it
// could not. Not for Parquet.
QJsonValue parse(Kind kind, const QByteArray &bytes, const TableStyle &style, QString *error);

QJsonValue parseYaml(const QString &text, QString *error);
QJsonValue parseXml(const QByteArray &bytes, QString *error);
QJsonValue parseTable(const QString &text, const TableStyle &style, QString *error);
// The first sheet of an Excel file (.xlsx) with something in it, as rows of cells.
std::optional<QVector<QStringList>> readSheet(const QByteArray &bytes, QString *error);
QStringList cellsOf(const QString &line, QChar separator);

// UTF-8 with or without a mark, UTF-16 with one, else Latin-1.
QString textOf(const QByteArray &bytes);

} // namespace PlainTree

#endif // PLAINTREE_H
