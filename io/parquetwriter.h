#ifndef PARQUETWRITER_H
#define PARQUETWRITER_H

#include <QByteArray>
#include <QList>
#include <QString>
#include <QVariant>
#include <QVector>

#include <memory>

// Writes Parquet, the tables that Hugging Face keeps datasets in: nested columns, neither packed
// nor with dictionaries. Images are packed already, and every program reads such a file.
class ParquetWriter
{
public:
    enum class Type { Bytes, Text, Whole, Real, Bool, List, Group };
    struct Column
    {
        QString name;
        Type type = Type::Text;
        QList<Column> inside;     // List: one, its elements; Group: its fields
    };

    // `notes` stand beside the table: "huggingface" holds the kinds of the columns.
    ParquetWriter(const QString &path, const QList<Column> &columns, const QList<QPair<QString, QString>> &notes = {});
    ~ParquetWriter();

    bool open(QString *error);
    // A row by the names of the columns: QByteArray, QString, qlonglong, double, bool, QVariantList
    // and QVariantMap. What is not there is null.
    bool add(const QVariantMap &row, QString *error);
    bool finish(QString *error);

private:
    bool writeGroup(QString *error);
    struct Data;
    std::unique_ptr<Data> d;
};

#endif // PARQUETWRITER_H
