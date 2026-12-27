#include "parquetfile.h"

#include <QHash>
#include <QJsonDocument>
#include <QStringDecoder>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cstring>

namespace {

// ---- Thrift's compact protocol, which the headers are written in ------------------------------

struct Thrift
{
    enum class Kind { None, Whole, Real, Bytes, List, Struct };
    Kind kind = Kind::None;
    qint64 whole = 0;
    double real = 0.0;
    QByteArray bytes;
    QVector<Thrift> list;
    QHash<int, Thrift> fields;

    const Thrift &operator[](int id) const
    {
        static const Thrift none;
        const auto it = fields.constFind(id);
        return it == fields.constEnd() ? none : it.value();
    }
    bool has(int id) const { return fields.contains(id); }
    qint64 number(qint64 without = 0) const { return kind == Kind::Whole ? whole : without; }
};

class ThriftReader
{
public:
    ThriftReader(const char *data, qsizetype size) : m_data(reinterpret_cast<const uchar *>(data)), m_size(size) {}
    bool ok() const { return m_ok; }
    qsizetype at() const { return m_at; }

    Thrift structure(int depth = 0)
    {
        Thrift out;
        out.kind = Thrift::Kind::Struct;
        int id = 0;
        while (m_ok) {
            const uchar head = byte();
            if ((head & 0x0f) == 0)
                break;
            const int step = head >> 4;
            id = step ? id + step : int(zigzag());
            out.fields.insert(id, value(head & 0x0f, depth + 1, true));
        }
        return out;
    }

private:
    uchar byte()
    {
        if (m_at >= m_size) {
            m_ok = false;
            return 0;
        }
        return m_data[m_at++];
    }
    quint64 varint()
    {
        quint64 out = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            const uchar one = byte();
            out |= quint64(one & 0x7f) << shift;
            if (!(one & 0x80))
                return out;
        }
        m_ok = false;
        return 0;
    }
    qint64 zigzag()
    {
        const quint64 v = varint();
        return qint64(v >> 1) ^ -qint64(v & 1);
    }

    Thrift value(int type, int depth, bool isField)
    {
        Thrift out;
        if (depth > 32) {
            m_ok = false;
            return out;
        }
        switch (type) {
        case 1:
        case 2:
            out.kind = Thrift::Kind::Whole;
            out.whole = isField ? type == 1 : byte() == 1;
            break;
        case 3:
            out.kind = Thrift::Kind::Whole;
            out.whole = qint8(byte());
            break;
        case 4:
        case 5:
        case 6:
            out.kind = Thrift::Kind::Whole;
            out.whole = zigzag();
            break;
        case 7: {
            out.kind = Thrift::Kind::Real;
            if (m_size - m_at < 8) {
                m_ok = false;
                break;
            }
            out.real = qFromLittleEndian<double>(m_data + m_at);
            m_at += 8;
            break;
        }
        case 8: {
            out.kind = Thrift::Kind::Bytes;
            const quint64 size = varint();
            if (size > quint64(m_size - m_at)) {
                m_ok = false;
                break;
            }
            out.bytes = QByteArray(reinterpret_cast<const char *>(m_data + m_at), qsizetype(size));
            m_at += qsizetype(size);
            break;
        }
        case 9:
        case 10: {
            out.kind = Thrift::Kind::List;
            const uchar head = byte();
            quint64 size = head >> 4;
            if (size == 15)
                size = varint();
            if (size > quint64(m_size - m_at)) {
                m_ok = false;
                break;
            }
            out.list.reserve(qsizetype(size));
            for (quint64 i = 0; i < size && m_ok; ++i)
                out.list.append(value(head & 0x0f, depth + 1, false));
            break;
        }
        case 11: {
            const quint64 size = varint();
            const uchar kinds = size ? byte() : 0;
            for (quint64 i = 0; i < size && m_ok; ++i) {
                value(kinds >> 4, depth + 1, false);
                value(kinds & 0x0f, depth + 1, false);
            }
            break;
        }
        case 12:
            out = structure(depth);
            break;
        default:
            m_ok = false;
        }
        return out;
    }

    const uchar *m_data;
    qsizetype m_size;
    qsizetype m_at = 0;
    bool m_ok = true;
};

// ---- the columns -----------------------------------------------------------------------------

enum PhysicalType { Boolean, Int32, Int64, Int96, Float, Double, ByteArray, FixedBytes };

struct Column     // an element of the schema: a group or a column
{
    QString name;
    int type = -1;              // PhysicalType, or -1 for a group
    int length = 0;             // FixedBytes
    int repetition = 0;         // 0 required, 1 optional, 2 repeated
    bool isText = false;
    bool isList = false;
    bool isMap = false;
    int scale = 0;              // of a decimal number
    int parent = -1;
    QVector<int> children;
    int definition = 0;         // the level from which on it is there
    int repeated = 0;           // how many repeated ones lead to it, itself included
};

// One value of a column, before the rows are put together.
struct Node
{
    enum class Kind { Nothing, Value, Group, List };
    Kind kind = Kind::Nothing;
    QJsonValue value;
    QVector<Node> nodes;        // of a group by its children, of a list by its items
};

// Runs of one value and packed values, as levels and dictionary numbers are written.
class Runs
{
public:
    Runs(const uchar *data, const uchar *end, int width) : m_at(data), m_end(end), m_width(width) {}
    bool ok() const { return m_ok; }
    quint32 next()
    {
        if (m_width == 0)
            return 0;
        if (m_left == 0)
            read();
        if (!m_ok)
            return 0;
        --m_left;
        if (!m_packed)
            return m_value;
        quint32 out = 0;
        for (int i = 0; i < m_width; ++i, ++m_bit) {
            const uchar *byte = m_at + (m_bit >> 3);
            if (byte < m_end && (*byte >> (m_bit & 7) & 1))
                out |= 1u << i;
        }
        if (m_left == 0)
            m_at = std::min(m_end, m_at + m_bytes);
        return out;
    }

private:
    void read()
    {
        quint32 head = 0;
        for (int shift = 0; shift < 35; shift += 7) {
            if (m_at >= m_end) {
                m_ok = false;
                return;
            }
            const uchar one = *m_at++;
            head |= quint32(one & 0x7f) << (shift & 31);
            if (!(one & 0x80))
                break;
        }
        m_packed = head & 1;
        if (m_packed) {
            m_left = qint64(head >> 1) * 8;
            m_bytes = qint64(head >> 1) * m_width;
            m_bit = 0;
        } else {
            m_left = head >> 1;
            m_value = 0;
            for (int i = 0; i < (m_width + 7) / 8; ++i) {
                if (m_at >= m_end) {
                    m_ok = false;
                    return;
                }
                m_value |= quint32(*m_at++) << (8 * i);
            }
        }
        if (m_left == 0)
            m_ok = false;
    }

    const uchar *m_at;
    const uchar *m_end;
    int m_width;
    bool m_packed = false;
    bool m_ok = true;
    qint64 m_left = 0;
    qint64 m_bytes = 0;
    qint64 m_bit = 0;
    quint32 m_value = 0;
};

int widthFor(int highest)
{
    int width = 0;
    while (highest >> width)
        ++width;
    return width;
}

struct Raw    // a value as it lies in the page
{
    const char *data = nullptr;
    qint64 size = 0;
    double number = 0.0;
};

} // namespace

struct ParquetFile::Data
{
    mutable QFile file;
    QVector<Column> columns;       // [0] is the root
    QVector<int> leaves;
    Thrift about;
    QHash<QString, QString> notes;
    QHash<QString, QStringList> classNames;    // of number columns, by "objects/category"

    QString pathOf(int leaf) const
    {
        QStringList names;
        for (int at = leaf; at > 0; at = columns.at(at).parent) {
            const Column &parent = columns.at(columns.at(at).parent);
            const Column &above = columns.at(std::max(0, parent.parent));
            // The two levels that every list has for itself.
            if (parent.isList || (above.isList && parent.repetition == 2))
                continue;
            names.prepend(columns.at(at).name);
        }
        return names.join(QLatin1Char('/'));
    }

    QJsonValue plain(const Node &node, int column) const;
    bool readLeaf(const Thrift &chunk, int leaf, const Bytes &bytes, qint64 rowCount, qint64 firstRow, QVector<Node> *rows, QString *error) const;
};

ParquetFile::ParquetFile() : d(std::make_unique<Data>()) {}
ParquetFile::~ParquetFile() = default;

qint64 ParquetFile::rowCount() const { return d->about[3].number(); }
int ParquetFile::groupCount() const { return int(d->about[4].list.size()); }
QHash<QString, QString> ParquetFile::notes() const { return d->notes; }

QByteArray ParquetFile::unsnap(const QByteArray &packed, qsizetype size, bool *ok)
{
    *ok = false;
    const uchar *at = reinterpret_cast<const uchar *>(packed.constData());
    const uchar *end = at + packed.size();
    quint64 length = 0;
    for (int shift = 0; shift < 35; shift += 7) {
        if (at >= end)
            return {};
        const uchar one = *at++;
        length |= quint64(one & 0x7f) << shift;
        if (!(one & 0x80))
            break;
    }
    if (qsizetype(length) != size)
        return {};
    QByteArray out(size, Qt::Uninitialized);
    char *to = out.data();
    qsizetype done = 0;
    while (at < end) {
        const uchar tag = *at++;
        qint64 count = 0;
        if ((tag & 3) == 0) {
            count = (tag >> 2) + 1;
            if (count > 60) {
                const int more = int(count) - 60;
                if (end - at < more)
                    return {};
                count = 0;
                for (int i = 0; i < more; ++i)
                    count |= qint64(*at++) << (8 * i);
                ++count;
            }
            if (end - at < count || size - done < count)
                return {};
            std::memcpy(to + done, at, size_t(count));
            at += count;
            done += count;
            continue;
        }
        qint64 back = 0;
        if ((tag & 3) == 1) {
            if (at >= end)
                return {};
            count = ((tag >> 2) & 7) + 4;
            back = qint64(tag >> 5) << 8 | *at++;
        } else {
            const int bytes = (tag & 3) == 2 ? 2 : 4;
            if (end - at < bytes)
                return {};
            count = (tag >> 2) + 1;
            for (int i = 0; i < bytes; ++i)
                back |= qint64(*at++) << (8 * i);
        }
        if (back <= 0 || back > done || size - done < count)
            return {};
        for (qint64 i = 0; i < count; ++i, ++done)    // it may run into what it writes itself
            to[done] = to[done - back];
    }
    *ok = done == size;
    return out;
}

// RFC 1951, with the head of a gzip file before it.
QByteArray ParquetFile::inflate(const QByteArray &packed, qsizetype size, bool *ok)
{
    *ok = false;
    const uchar *in = reinterpret_cast<const uchar *>(packed.constData());
    qsizetype at = 0;
    const qsizetype all = packed.size();
    if (all > 18 && in[0] == 0x1f && in[1] == 0x8b) {
        const uchar flags = in[3];
        at = 10;
        if (flags & 4)
            at += 2 + in[10] + 256 * in[11];
        for (int part : {8, 16}) {
            if (flags & part) {
                while (at < all && in[at])
                    ++at;
                ++at;
            }
        }
        if (flags & 2)
            at += 2;
    } else if (all > 2 && (in[0] & 0x0f) == 8 && (in[0] * 256 + in[1]) % 31 == 0) {
        at = 2;
    }
    QByteArray out;
    out.reserve(size);
    quint32 hold = 0;
    int held = 0;
    bool bad = false;
    const auto bits = [&](int count) {
        while (held < count) {
            if (at >= all) {
                bad = true;
                return 0u;
            }
            hold |= quint32(in[at++]) << held;
            held += 8;
        }
        const quint32 value = hold & ((1u << count) - 1);
        hold >>= count;
        held -= count;
        return value;
    };
    struct Code
    {
        std::array<short, 16> counts{};
        std::array<short, 320> symbols{};
    };
    const auto build = [](Code *code, const short *lengths, int n) {
        code->counts.fill(0);
        for (int i = 0; i < n; ++i)
            ++code->counts[size_t(lengths[i])];
        std::array<short, 16> next{};
        for (size_t i = 1; i < 15; ++i)
            next[i + 1] = short(next[i] + code->counts[i]);
        for (int i = 0; i < n; ++i) {
            if (lengths[i])
                code->symbols[size_t(next[size_t(lengths[i])]++)] = short(i);
        }
        code->counts[0] = 0;
    };
    const auto symbol = [&](const Code &code) {
        int value = 0, first = 0, index = 0;
        for (size_t length = 1; length < 16 && !bad; ++length) {
            value |= int(bits(1));
            const int count = code.counts[length];
            if (value - count < first)
                return int(code.symbols[size_t(index + value - first)]);
            index += count;
            first = (first + count) << 1;
            value <<= 1;
        }
        bad = true;
        return 0;
    };
    static const short kBase[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const short kMore[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const short kFar[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const short kFarMore[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    bool last = false;
    while (!last && !bad) {
        last = bits(1);
        const quint32 kind = bits(2);
        if (kind == 0) {
            hold = 0;
            held = 0;
            if (all - at < 4)
                return {};
            const int length = in[at] | in[at + 1] << 8;
            at += 4;
            if (all - at < length || out.size() + length > size)
                return {};
            out.append(packed.constData() + at, length);
            at += length;
            continue;
        }
        if (kind == 3)
            return {};
        Code words, distances;
        std::array<short, 320> lengths{};
        if (kind == 1) {
            for (size_t i = 0; i < 288; ++i)
                lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            build(&words, lengths.data(), 288);
            lengths.fill(5);
            build(&distances, lengths.data(), 30);
        } else {
            const int nWords = int(bits(5)) + 257, nFar = int(bits(5)) + 1, nCodes = int(bits(4)) + 4;
            if (nWords > 286 || nFar > 30)
                return {};
            static const uchar order[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            for (int i = 0; i < nCodes; ++i)
                lengths[order[i]] = short(bits(3));
            build(&words, lengths.data(), 19);
            lengths.fill(0);
            for (int i = 0; i < nWords + nFar && !bad;) {
                const int one = symbol(words);
                if (one < 16) {
                    lengths[size_t(i++)] = short(one);
                    continue;
                }
                const short repeated = one == 16 && i > 0 ? lengths[size_t(i - 1)] : short(0);
                int times = one == 16 ? 3 + int(bits(2)) : one == 17 ? 3 + int(bits(3)) : 11 + int(bits(7));
                if (i + times > nWords + nFar)
                    return {};
                while (times--)
                    lengths[size_t(i++)] = repeated;
            }
            const std::array<short, 320> both = lengths;
            build(&words, both.data(), nWords);
            build(&distances, both.data() + nWords, nFar);
        }
        while (!bad) {
            const int one = symbol(words);
            if (one == 256)
                break;
            if (one < 256) {
                if (out.size() >= size)
                    return {};
                out.append(char(one));
                continue;
            }
            if (one > 285)
                return {};
            const int length = kBase[one - 257] + int(bits(kMore[one - 257]));
            const int far = symbol(distances);
            if (far > 29)
                return {};
            const int back = kFar[far] + int(bits(kFarMore[far]));
            if (back > out.size() || out.size() + length > size)
                return {};
            const qsizetype from = out.size() - back;
            for (int i = 0; i < length; ++i)
                out.append(out.at(from + i));
        }
    }
    *ok = !bad && out.size() == size;
    return out;
}

bool ParquetFile::open(const QString &path, QString *error)
{
    d->file.setFileName(path);
    if (!d->file.open(QIODevice::ReadOnly)) {
        *error = d->file.errorString();
        return false;
    }
    const qint64 size = d->file.size();
    d->file.seek(std::max<qint64>(0, size - 8));
    const QByteArray end = d->file.read(8);
    const quint32 length = end.size() == 8 ? qFromLittleEndian<quint32>(end.constData()) : 0;
    if (size < 12 || !end.endsWith("PAR1") || length + 12 > quint64(size)) {
        *error = QStringLiteral("This is no whole Parquet file.");
        return false;
    }
    d->file.seek(size - 8 - length);
    const QByteArray foot = d->file.read(length);
    ThriftReader reader(foot.constData(), foot.size());
    d->about = reader.structure();
    const QVector<Thrift> &schema = d->about[2].list;
    if (!reader.ok() || schema.isEmpty()) {
        *error = QStringLiteral("The end of this Parquet file is damaged.");
        return false;
    }

    // The schema is a tree written from the top: each one says how many come below it.
    QVector<QPair<int, qint64>> open;
    for (int i = 0; i < schema.size(); ++i) {
        const Thrift &one = schema.at(i);
        Column column;
        column.name = QString::fromUtf8(one[4].bytes);
        column.type = one.has(5) && one[5].number() > 0 ? -1 : one.has(1) ? int(one[1].number()) : -1;
        column.length = int(one[2].number());
        column.repetition = int(one[3].number());
        const qint64 converted = one.has(6) ? one[6].number() : -1;
        const Thrift &logical = one[10];
        column.isText = converted == 0 || converted == 4 || converted == 19 || logical.has(1) || logical.has(4) || logical.has(12);
        column.isList = converted == 3 || logical.has(3);
        column.isMap = converted == 1 || converted == 2 || logical.has(2);
        column.scale = converted == 5 || logical.has(5) ? int(one[7].number()) : 0;
        if (i > 0) {
            while (!open.isEmpty() && open.last().second == 0)
                open.removeLast();
            if (open.isEmpty()) {
                *error = QStringLiteral("The columns of this Parquet file are not understood.");
                return false;
            }
            column.parent = open.last().first;
            --open.last().second;
            const Column &parent = d->columns.at(column.parent);
            column.definition = parent.definition + (column.repetition ? 1 : 0);
            column.repeated = parent.repeated + (column.repetition == 2 ? 1 : 0);
            d->columns[column.parent].children.append(i);
        }
        d->columns.append(column);
        if (column.type < 0)
            open.append({i, one[5].number()});
        else
            d->leaves.append(i);
    }
    for (const Thrift &note : d->about[5].list)
        d->notes.insert(QString::fromUtf8(note[1].bytes), QString::fromUtf8(note[2].bytes));

    // Hugging Face numbers classes and notes their names: {"_type": "ClassLabel", "names": [...]}
    const QJsonObject features = QJsonDocument::fromJson(d->notes.value(QStringLiteral("huggingface")).toUtf8()).object()["info"].toObject()["features"].toObject();
    const std::function<void(const QJsonValue &, const QString &, int)> look = [&](const QJsonValue &value, const QString &path, int depth) {
        if (depth > 20)
            return;
        if (value.isArray() && !value.toArray().isEmpty())
            return look(value.toArray().first(), path, depth + 1);
        const QJsonObject object = value.toObject();
        if (object["_type"].toString() == QLatin1String("ClassLabel")) {
            QStringList names;
            for (const QJsonValue &name : object["names"].toArray())
                names << name.toString();
            d->classNames.insert(path, names);
            return;
        }
        const bool wraps = object.contains(QLatin1String("feature")) && object.contains(QLatin1String("_type"));
        if (wraps)
            return look(object["feature"], path, depth + 1);
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if (it.value().isObject() || it.value().isArray())
                look(it.value(), path.isEmpty() ? it.key() : path + QLatin1Char('/') + it.key(), depth + 1);
        }
    };
    look(features, QString(), 0);
    return true;
}

bool ParquetFile::Data::readLeaf(const Thrift &chunk, int leaf, const Bytes &bytes, qint64 rowCount, qint64 firstRow, QVector<Node> *rows, QString *error) const
{
    const Column &column = columns.at(leaf);
    const Thrift &about = chunk[3];
    const int codec = int(about[4].number());
    static const char *const kCodecs[] = {"none", "Snappy", "gzip", "LZO", "Brotli", "LZ4", "Zstandard", "LZ4"};
    if (codec > 2) {
        *error = QStringLiteral("It is packed with %1, which PicAnnotate cannot unpack. Snappy, gzip and unpacked files can be read.").arg(QLatin1String(codec < 8 ? kCodecs[codec] : "something new"));
        return false;
    }
    if (column.type == Int96 || column.type < 0 || column.type > FixedBytes) {
        // Points in time of an old kind; no label.
        return true;
    }
    qint64 start = about[9].number();
    if (about.has(11) && about[11].number() > 0)
        start = std::min(start, about[11].number());
    const qint64 length = about[7].number();
    if (start < 0 || length < 0 || start + length > file.size()) {
        *error = QStringLiteral("A column lies outside of the file.");
        return false;
    }
    file.seek(start);
    const QByteArray data = file.read(length);
    const QString path = pathOf(leaf);
    const QStringList names = classNames.value(path);

    // The way from the root down to this column.
    QVector<int> way;
    for (int at = leaf; at > 0; at = columns.at(at).parent)
        way.prepend(at);
    QVector<qsizetype> index(column.repeated + 1, 0);

    QVector<QByteArray> kept;    // the pages that values point into
    QVector<Raw> dictionary;
    const auto readPlain = [&](const uchar **at, const uchar *end, Raw *out) {
        const auto take = [&](qint64 size) {
            if (end - *at < size)
                return false;
            out->data = reinterpret_cast<const char *>(*at);
            out->size = size;
            *at += size;
            return true;
        };
        switch (column.type) {
        case Int32:
            if (!take(4))
                return false;
            out->number = qFromLittleEndian<qint32>(out->data);
            return true;
        case Int64:
            if (!take(8))
                return false;
            out->number = double(qFromLittleEndian<qint64>(out->data));
            return true;
        case Float:
            if (!take(4))
                return false;
            // 0.1f is 0.1 for people, and not 0.10000000149.
            out->number = QByteArray::number(qFromLittleEndian<float>(out->data), 'g', 8).toDouble();
            return true;
        case Double:
            if (!take(8))
                return false;
            out->number = qFromLittleEndian<double>(out->data);
            return true;
        case FixedBytes: return take(column.length);
        case ByteArray: {
            if (end - *at < 4)
                return false;
            const quint32 size = qFromLittleEndian<quint32>(*at);
            *at += 4;
            return take(size);
        }
        default: return false;
        }
    };

    const qint64 values = about[5].number();
    qint64 seen = 0;
    qint64 row = -1;
    qsizetype at = 0;
    while (seen < values && at < data.size()) {
        ThriftReader reader(data.constData() + at, data.size() - at);
        const Thrift head = reader.structure();
        const int packedSize = int(head[3].number());
        const int size = int(head[2].number());
        at += reader.at();
        if (!reader.ok() || packedSize < 0 || size < 0 || packedSize > data.size() - at) {
            *error = QStringLiteral("A page of the column \"%1\" is damaged.").arg(path);
            return false;
        }
        const QByteArray packed = QByteArray::fromRawData(data.constData() + at, packedSize);
        at += packedSize;
        const int type = int(head[1].number());
        const bool second = type == 3;
        const Thrift &say = second ? head[8] : head[5];
        // In the second kind of page the levels stand before what is packed.
        const int levels = second ? int(say[5].number() + say[6].number()) : 0;
        if (levels < 0 || levels > packedSize || levels > size) {
            *error = QStringLiteral("A page of the column \"%1\" is damaged.").arg(path);
            return false;
        }
        QByteArray page;
        const bool isPacked = codec != 0 && !(second && say.has(7) && say[7].number() == 0);
        if (isPacked && size > levels) {
            bool ok = false;
            const QByteArray inside = packed.mid(levels);
            page = packed.left(levels) + (codec == 1 ? unsnap(inside, size - levels, &ok) : inflate(inside, size - levels, &ok));
            if (!ok) {
                *error = QStringLiteral("A page of the column \"%1\" could not be unpacked.").arg(path);
                return false;
            }
        } else {
            page = QByteArray(packed.constData(), packed.size());
        }
        kept.append(page);
        const uchar *from = reinterpret_cast<const uchar *>(kept.last().constData());
        const uchar *end = from + kept.last().size();

        if (type == 2) {
            const qint64 count = head[7][1].number();
            dictionary.clear();
            for (qint64 i = 0; i < count; ++i) {
                Raw one;
                if (!readPlain(&from, end, &one))
                    break;
                dictionary.append(one);
            }
            continue;
        }
        if (type != 0 && type != 3)
            continue;

        const qint64 count = say[1].number();
        const int encoding = int(second ? say[4].number() : say[2].number());
        const int maxRepetition = column.repeated, maxDefinition = column.definition;
        const uchar *repetitionEnd = from, *definitionFrom = from, *definitionEnd = from;
        const uchar *repetitionFrom = from;
        if (second) {
            repetitionEnd = from + say[6].number();
            definitionFrom = repetitionEnd;
            definitionEnd = definitionFrom + say[5].number();
            from = definitionEnd;
        } else {
            const auto part = [&](int highest, const uchar **begin, const uchar **stop) {
                *begin = *stop = from;
                if (highest == 0)
                    return true;
                if (end - from < 4)
                    return false;
                const quint32 bytesOf = qFromLittleEndian<quint32>(from);
                from += 4;
                if (quint64(end - from) < bytesOf)
                    return false;
                *begin = from;
                from += bytesOf;
                *stop = from;
                return true;
            };
            if (!part(maxRepetition, &repetitionFrom, &repetitionEnd) || !part(maxDefinition, &definitionFrom, &definitionEnd)) {
                *error = QStringLiteral("A page of the column \"%1\" is damaged.").arg(path);
                return false;
            }
        }
        Runs repetitions(repetitionFrom, repetitionEnd, widthFor(maxRepetition));
        Runs definitions(definitionFrom, definitionEnd, widthFor(maxDefinition));
        const bool byNumber = encoding == 2 || encoding == 8;
        const bool runsOfBits = encoding == 3 && column.type == Boolean;
        if (!byNumber && !runsOfBits && encoding != 0) {
            *error = QStringLiteral("The column \"%1\" is written in a way that PicAnnotate cannot read (encoding %2).").arg(path).arg(encoding);
            return false;
        }
        int numberWidth = 0;
        if (byNumber)
            numberWidth = from < end ? *from++ : 0;
        if (runsOfBits)
            from = std::min(end, from + 4);
        const auto pathIn = [&](const Node *group, int its) {
            const QVector<int> &fields = columns.at(its).children;
            for (qsizetype k = 0; group && k < fields.size() && k < group->nodes.size(); ++k) {
                if (columns.at(fields.at(k)).name == QLatin1String("path"))
                    return group->nodes.at(k).value.toString();
            }
            return QString();
        };
        Runs numbers(from, end, runsOfBits ? 1 : std::min(32, numberWidth));
        qint64 bit = 0;

        for (qint64 i = 0; i < count; ++i, ++seen) {
            const int r = maxRepetition ? int(repetitions.next()) : 0;
            const int defined = maxDefinition ? int(definitions.next()) : 0;
            if (!repetitions.ok() || !definitions.ok()) {
                *error = QStringLiteral("A page of the column \"%1\" is damaged.").arg(path);
                return false;
            }
            Raw raw;
            const bool isThere = defined == maxDefinition;
            if (isThere) {
                bool ok = true;
                if (byNumber) {
                    const quint32 number = numbers.next();
                    ok = numbers.ok() && number < quint32(dictionary.size());
                    if (ok)
                        raw = dictionary.at(number);
                } else if (runsOfBits) {
                    raw.number = numbers.next();
                } else if (column.type == Boolean) {
                    ok = from + (bit >> 3) < end;
                    raw.number = ok ? from[bit >> 3] >> (bit & 7) & 1 : 0;
                    ++bit;
                } else {
                    ok = readPlain(&from, end, &raw);
                }
                if (!ok) {
                    *error = QStringLiteral("A page of the column \"%1\" ends too early.").arg(path);
                    return false;
                }
            }
            if (r == 0) {
                if (++row >= rowCount)
                    return true;    // no more were asked for
                std::fill(index.begin(), index.end(), 0);
            } else if (r <= maxRepetition) {
                ++index[r];
                std::fill(index.begin() + r + 1, index.end(), 0);
            }
            if (row < 0)
                continue;
            // Down the way: each level says whether there is something.
            Node *node = &(*rows)[row], *holder = nullptr;
            int parent = 0, above = 0;
            for (int step : std::as_const(way)) {
                const Column &one = columns.at(step);
                if (node->kind != Node::Kind::Group) {
                    node->kind = Node::Kind::Group;
                    node->nodes.resize(columns.at(parent).children.size());
                }
                holder = node;
                above = parent;
                node = &node->nodes[columns.at(parent).children.indexOf(step)];
                parent = step;
                if (one.repetition == 2) {
                    node->kind = Node::Kind::List;
                    if (defined < one.definition) {
                        node = nullptr;
                        break;
                    }
                    const qsizetype place = index.at(one.repeated);
                    if (node->nodes.size() <= place)
                        node->nodes.resize(place + 1);
                    node = &node->nodes[place];
                } else if (defined < one.definition) {
                    node = nullptr;
                    break;
                }
            }
            if (!node || !isThere)
                continue;
            node->kind = Node::Kind::Value;
            if (column.type == Boolean) {
                node->value = raw.number != 0.0;
            } else if (column.type == ByteArray || column.type == FixedBytes) {
                const QByteArray content = QByteArray::fromRawData(raw.data, raw.size);
                QStringDecoder utf8(QStringDecoder::Utf8);
                bool text = column.isText;
                // Old writers do not mark text.
                if (!text && raw.size < 4096 && column.type == ByteArray) {
                    const QString tried = utf8.decode(content);
                    text = !utf8.hasError() && std::none_of(tried.cbegin(), tried.cend(), [](QChar c) { return c.unicode() < 32 && !c.isSpace(); });
                }
                if (text)
                    node->value = QString::fromUtf8(content);
                else
                    node->value = bytes ? bytes(content, firstRow + row, path, pathIn(holder, above)) : QString();
            } else {
                double number = raw.number;
                for (int k = 0; k < column.scale; ++k)
                    number /= 10.0;
                const int name = int(number);
                node->value = name >= 0 && name < names.size() ? QJsonValue(names.at(name)) : QJsonValue(number);
            }
        }
    }
    return true;
}

QJsonValue ParquetFile::Data::plain(const Node &node, int column) const
{
    const Column &one = columns.at(column);
    switch (node.kind) {
    case Node::Kind::Nothing: return {};
    case Node::Kind::Value: return node.value;
    case Node::Kind::List: {
        QJsonArray out;
        for (const Node &item : node.nodes)
            out.append(plain(item, column));
        return out;
    }
    case Node::Kind::Group: break;
    }
    // A list is written as a group with one repeated group with one element in it.
    if (one.isList && one.children.size() == 1) {
        const int repeated = one.children.first();
        const Column &inner = columns.at(repeated);
        const Node &list = node.nodes.first();
        QJsonArray out;
        for (const Node &item : list.nodes) {
            const bool wrapped = inner.children.size() == 1 && (inner.name == QLatin1String("list") || inner.name == QLatin1String("bag") || inner.name.endsWith(QLatin1String("_tuple")));
            if (wrapped)
                out.append(item.kind == Node::Kind::Group ? plain(item.nodes.first(), inner.children.first()) : QJsonValue());
            else
                out.append(plain(item, repeated));
        }
        return out;
    }
    QJsonObject out;
    for (qsizetype i = 0; i < node.nodes.size(); ++i) {
        const QJsonValue value = plain(node.nodes.at(i), one.children.at(i));
        if (!value.isNull())
            out.insert(columns.at(one.children.at(i)).name, value);
    }
    return out;
}

bool ParquetFile::readGroup(int group, const Bytes &bytes, QJsonArray *rows, QString *error, qint64 most) const
{
    const QVector<Thrift> &groups = d->about[4].list;
    if (group < 0 || group >= groups.size()) {
        *error = QStringLiteral("There is no such part of the file.");
        return false;
    }
    qint64 first = 0;
    for (int i = 0; i < group; ++i)
        first += groups.at(i)[3].number();
    const Thrift &one = groups.at(group);
    qint64 count = one[3].number();
    if (most >= 0)
        count = std::min(count, most);
    if (count < 0 || count > (1ll << 28)) {
        *error = QStringLiteral("This part of the file says that it has too many rows.");
        return false;
    }
    QVector<Node> nodes(count);
    const QVector<Thrift> &chunks = one[1].list;
    if (chunks.size() != d->leaves.size()) {
        *error = QStringLiteral("The columns of this Parquet file are not understood.");
        return false;
    }
    // Images last: by then it is known what they are called.
    QVector<int> order;
    for (const bool images : {false, true}) {
        for (int i = 0; i < chunks.size(); ++i) {
            const auto &column = d->columns.at(d->leaves.at(i));
            if (images == (column.type == ByteArray && !column.isText))
                order.append(i);
        }
    }
    for (int i : std::as_const(order)) {
        if (!d->readLeaf(chunks.at(i), d->leaves.at(i), bytes, count, first, &nodes, error))
            return false;
    }
    for (const Node &node : std::as_const(nodes))
        rows->append(d->plain(node, 0));
    return true;
}
