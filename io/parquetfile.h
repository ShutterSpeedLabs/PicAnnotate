#ifndef PARQUETFILE_H
#define PARQUETFILE_H

#include <QByteArray>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>

// Reads Parquet, the tables that Hugging Face keeps datasets in: nested columns, dictionaries,
// Snappy and gzip. Written here for what datasets use of it; a file packed with Zstandard,
// Brotli or LZ4, or with columns of unusual kinds, is refused and says why.
class ParquetFile
{
public:
    // Bytes that are no text, such as an image. What it returns stands in the row instead, for
    // example the name of the file that it was written to. `path` is what the field of that name
    // beside them says: Hugging Face keeps an image as its bytes and its path.
    using Bytes = std::function<QString(const QByteArray &bytes, qint64 row, const QString &column, const QString &path)>;

    ParquetFile();
    ~ParquetFile();

    bool open(const QString &path, QString *error);
    qint64 rowCount() const;
    int groupCount() const;
    // The rows of one group as objects, `most` of them at the most, without -1. False with an error.
    bool readGroup(int group, const Bytes &bytes, QJsonArray *rows, QString *error, qint64 most = -1) const;
    // What the writer noted beside the table: "huggingface" has the names of classes.
    QHash<QString, QString> notes() const;

    // For tests.
    static QByteArray unsnap(const QByteArray &packed, qsizetype size, bool *ok);
    static QByteArray inflate(const QByteArray &packed, qsizetype size, bool *ok);

private:
    struct Data;
    std::unique_ptr<Data> d;
};

#endif // PARQUETFILE_H
