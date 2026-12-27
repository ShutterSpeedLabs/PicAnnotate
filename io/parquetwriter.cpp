#include "parquetwriter.h"

#include "../remote/remotedisk.h"

#include <QtEndian>

#include <algorithm>

namespace {

// ---- Thrift's compact protocol, which the headers are written in -----------------------------

QByteArray varint(quint64 value)
{
    QByteArray out;
    do {
        const char low = char(value & 0x7f);
        value >>= 7;
        out.append(value ? char(uchar(low) | 0x80) : low);
    } while (value);
    return out;
}

QByteArray zigzag(qint64 value) { return varint((quint64(value) << 1) ^ quint64(value >> 63)); }

class Struct
{
public:
    void whole(int id, qint64 value, bool isLong = false) { head(id, isLong ? 6 : 5, zigzag(value)); }
    void text(int id, const QByteArray &value) { head(id, 8, varint(quint64(value.size())) + value); }
    void inside(int id, const Struct &value) { head(id, 12, value.bytes()); }
    // `kind`: 5 whole numbers, 8 texts, 12 structures.
    void list(int id, int kind, const QList<QByteArray> &items)
    {
        QByteArray body;
        body.append(char((items.size() < 15 ? items.size() : 15) << 4 | kind));
        if (items.size() >= 15)
            body += varint(quint64(items.size()));
        for (const QByteArray &item : items)
            body += item;
        head(id, 9, body);
    }
    QByteArray bytes() const { return m_bytes + '\0'; }

private:
    void head(int id, int kind, const QByteArray &body)
    {
        const int step = id - m_last;
        if (step > 0 && step < 16)
            m_bytes.append(char(step << 4 | kind));
        else
            m_bytes += char(kind) + zigzag(id);
        m_last = id;
        m_bytes += body;
    }
    QByteArray m_bytes;
    int m_last = 0;
};

QByteArray textItem(const QByteArray &text) { return varint(quint64(text.size())) + text; }

enum Physical { Boolean = 0, Int64 = 2, Double = 5, ByteArray = 6 };

int physicalOf(ParquetWriter::Type type)
{
    switch (type) {
    case ParquetWriter::Type::Whole: return Int64;
    case ParquetWriter::Type::Real: return Double;
    case ParquetWriter::Type::Bool: return Boolean;
    default: return ByteArray;
    }
}

struct Leaf
{
    ParquetWriter::Type type;
    QList<QByteArray> path;
    int definition = 0;
    int repetition = 0;
    // of the rows that are waiting
    QVector<uchar> definitions, repetitions;
    QByteArray values;
    QVector<bool> bits;
};

// Runs of one value: enough for levels, which hardly change.
QByteArray levels(const QVector<uchar> &all, int highest)
{
    int width = 0;
    while (highest >> width)
        ++width;
    if (width == 0)
        return {};
    QByteArray out;
    for (qsizetype i = 0; i < all.size();) {
        qsizetype last = i;
        while (last < all.size() && all.at(last) == all.at(i))
            ++last;
        out += varint(quint64(last - i) << 1) + char(all.at(i));
        i = last;
    }
    QByteArray size(4, 0);
    qToLittleEndian(quint32(out.size()), size.data());
    return size + out;
}

} // namespace

struct ParquetWriter::Data
{
    std::unique_ptr<SaveFile> file;
    QString path;
    QList<Column> columns;
    QList<QPair<QString, QString>> notes;
    QList<QByteArray> schema;
    QVector<Leaf> leaves;
    QList<QByteArray> groups;
    qint64 rows = 0;             // written
    qint64 waiting = 0;
    qint64 bytesWaiting = 0;
    qint64 at = 0;

    // The schema, from the top, and the columns that hold values.
    void describe(const Column &column, QList<QByteArray> path, int definition, int repetition)
    {
        path.append(column.name.toUtf8());
        ++definition;            // everything may be missing
        Struct element;
        if (column.type == Type::Group || column.type == Type::List) {
            element.whole(3, 1);
            element.text(4, column.name.toUtf8());
            element.whole(5, column.type == Type::List ? 1 : column.inside.size());
            if (column.type == Type::List) {
                element.whole(6, 3);
                Struct kind, logical;
                logical.inside(3, kind);
                element.inside(10, logical);
            }
            schema.append(element.bytes());
            if (column.type == Type::Group) {
                for (const Column &one : column.inside)
                    describe(one, path, definition, repetition);
                return;
            }
            Struct list;
            list.whole(3, 2);
            list.text(4, "list");
            list.whole(5, 1);
            schema.append(list.bytes());
            Column item = column.inside.value(0);
            item.name = QStringLiteral("element");
            path.append("list");
            describe(item, path, definition + 1, repetition + 1);
            return;
        }
        element.whole(1, physicalOf(column.type));
        element.whole(3, 1);
        element.text(4, column.name.toUtf8());
        if (column.type == Type::Text) {
            element.whole(6, 0);
            Struct kind, logical;
            logical.inside(1, kind);
            element.inside(10, logical);
        }
        schema.append(element.bytes());
        leaves.append({column.type, path, definition, repetition, {}, {}, {}, {}});
    }

    static int leavesIn(const Column &column)
    {
        if (column.type != Type::Group && column.type != Type::List)
            return 1;
        int count = 0;
        for (const Column &one : column.inside)
            count += leavesIn(one);
        return count;
    }

    // Nothing from here on down: each column notes how far it went.
    void nothing(const Column &column, int leaf, int repetition, int definition)
    {
        for (int i = 0; i < leavesIn(column); ++i) {
            leaves[leaf + i].repetitions.append(uchar(repetition));
            leaves[leaf + i].definitions.append(uchar(definition));
        }
    }

    // `definition`: how much is there above this; `depth`: how many lists.
    void put(const Column &column, const QVariant &value, int leaf, int repetition, int definition, int depth)
    {
        if (!value.isValid() || value.isNull()) {
            nothing(column, leaf, repetition, definition);
            return;
        }
        ++definition;
        if (column.type == Type::Group) {
            const QVariantMap map = value.toMap();
            for (const Column &one : column.inside) {
                put(one, map.value(one.name), leaf, repetition, definition, depth);
                leaf += leavesIn(one);
            }
            return;
        }
        if (column.type == Type::List) {
            const QVariantList list = value.toList();
            const Column &item = column.inside.first();
            if (list.isEmpty()) {
                nothing(item, leaf, repetition, definition);
                return;
            }
            for (qsizetype i = 0; i < list.size(); ++i)
                put(item, list.at(i), leaf, i == 0 ? repetition : depth + 1, definition + 1, depth + 1);
            return;
        }
        Leaf &to = leaves[leaf];
        to.repetitions.append(uchar(repetition));
        to.definitions.append(uchar(definition));
        const qsizetype before = to.values.size();
        if (column.type == Type::Whole || column.type == Type::Real) {
            to.values.resize(before + 8);
            if (column.type == Type::Whole)
                qToLittleEndian(qint64(value.toLongLong()), to.values.data() + before);
            else
                qToLittleEndian(value.toDouble(), to.values.data() + before);
        } else if (column.type == Type::Bool) {
            to.bits.append(value.toBool());
        } else {
            const QByteArray bytes = column.type == Type::Text ? value.toString().toUtf8() : value.toByteArray();
            to.values.resize(before + 4);
            qToLittleEndian(quint32(bytes.size()), to.values.data() + before);
            to.values += bytes;
        }
        bytesWaiting += to.values.size() - before;
    }
};

ParquetWriter::ParquetWriter(const QString &path, const QList<Column> &columns, const QList<QPair<QString, QString>> &notes) : d(std::make_unique<Data>())
{
    d->path = path;
    d->columns = columns;
    d->notes = notes;
    Struct root;
    root.text(4, "schema");
    root.whole(5, columns.size());
    d->schema.append(root.bytes());
    for (const Column &one : columns)
        d->describe(one, {}, 0, 0);
}

ParquetWriter::~ParquetWriter() = default;

bool ParquetWriter::open(QString *error)
{
    d->file = std::make_unique<SaveFile>(d->path);
    if (d->file->open(QIODevice::WriteOnly) && d->file->write("PAR1") == 4) {
        d->at = 4;
        return true;
    }
    *error = d->file->errorString();
    return false;
}

bool ParquetWriter::add(const QVariantMap &row, QString *error)
{
    int leaf = 0;
    for (const Column &one : std::as_const(d->columns)) {
        d->put(one, row.value(one.name), leaf, 0, 0, 0);
        leaf += Data::leavesIn(one);
    }
    ++d->waiting;
    // Programs read a group of rows at once.
    return d->waiting < 1000 && d->bytesWaiting < (100ll << 20) ? true : writeGroup(error);
}

bool ParquetWriter::writeGroup(QString *error)
{
    if (d->waiting == 0)
        return true;
    QList<QByteArray> chunks;
    qint64 all = 0;
    for (Leaf &leaf : d->leaves) {
        QByteArray values = leaf.values;
        if (leaf.type == Type::Bool) {
            values = QByteArray((leaf.bits.size() + 7) / 8, 0);
            for (qsizetype i = 0; i < leaf.bits.size(); ++i) {
                if (leaf.bits.at(i))
                    values[i / 8] = char(uchar(values.at(i / 8)) | 1u << (i % 8));
            }
        }
        const QByteArray before = levels(leaf.repetitions, leaf.repetition) + levels(leaf.definitions, leaf.definition);
        const qint64 size = before.size() + values.size();
        if (size > 0x7fffffff) {
            *error = QStringLiteral("One group of rows is larger than 2 GB.");
            return false;
        }
        Struct page;
        page.whole(1, leaf.definitions.size());
        page.whole(2, 0);    // plain
        page.whole(3, 3);
        page.whole(4, 3);
        Struct head;
        head.whole(1, 0);
        head.whole(2, size);
        head.whole(3, size);
        head.inside(5, page);
        const QByteArray headBytes = head.bytes();
        if (d->file->write(headBytes) != headBytes.size() || d->file->write(before) != before.size() || d->file->write(values) != values.size()) {
            *error = d->file->errorString();
            return false;
        }
        const qint64 written = headBytes.size() + size;
        Struct about;
        about.whole(1, physicalOf(leaf.type));
        about.list(2, 5, {zigzag(0), zigzag(3)});
        QList<QByteArray> path;
        for (const QByteArray &step : std::as_const(leaf.path))
            path.append(textItem(step));
        about.list(3, 8, path);
        about.whole(4, 0);
        about.whole(5, leaf.definitions.size(), true);
        about.whole(6, written, true);
        about.whole(7, written, true);
        about.whole(9, d->at, true);
        Struct chunk;
        chunk.whole(2, d->at, true);
        chunk.inside(3, about);
        chunks.append(chunk.bytes());
        d->at += written;
        all += written;
        leaf.definitions.clear();
        leaf.repetitions.clear();
        leaf.values.clear();
        leaf.bits.clear();
    }
    Struct group;
    group.list(1, 12, chunks);
    group.whole(2, all, true);
    group.whole(3, d->waiting, true);
    d->groups.append(group.bytes());
    d->rows += d->waiting;
    d->waiting = d->bytesWaiting = 0;
    return true;
}

bool ParquetWriter::finish(QString *error)
{
    if (!writeGroup(error))
        return false;
    Struct foot;
    foot.whole(1, 2);
    foot.list(2, 12, d->schema);
    foot.whole(3, d->rows, true);
    foot.list(4, 12, d->groups);
    if (!d->notes.isEmpty()) {
        QList<QByteArray> notes;
        for (const auto &[key, value] : std::as_const(d->notes)) {
            Struct note;
            note.text(1, key.toUtf8());
            note.text(2, value.toUtf8());
            notes.append(note.bytes());
        }
        foot.list(5, 12, notes);
    }
    foot.text(6, "PicAnnotate");
    const QByteArray bytes = foot.bytes();
    QByteArray size(4, 0);
    qToLittleEndian(quint32(bytes.size()), size.data());
    const QByteArray end = bytes + size + "PAR1";
    if (d->file->write(end) == end.size() && d->file->commit())
        return true;
    *error = d->file->errorString();
    return false;
}
