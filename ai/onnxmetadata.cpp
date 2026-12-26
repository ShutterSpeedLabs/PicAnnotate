#include "onnxmetadata.h"

#include <QFile>
#include <QMap>
#include <QObject>
#include <QRegularExpression>

namespace {

// Protobuf wire types.
enum WireType { Varint = 0, Fixed64 = 1, LengthDelimited = 2, Fixed32 = 5 };

// ModelProto.graph, what is wanted of it, and the name of a ValueInfoProto.
constexpr quint64 kGraphField = 7;
constexpr quint64 kInputField = 11;
constexpr quint64 kOutputField = 12;
constexpr quint64 kNameField = 1;

// ModelProto.metadata_props and the two fields of StringStringEntryProto.
constexpr quint64 kMetadataPropsField = 14;
constexpr quint64 kKeyField = 1;
constexpr quint64 kValueField = 2;

class Reader
{
public:
    Reader(const uchar *data, qint64 size)
        : m_pos(data)
        , m_end(data + size)
    {
    }

    bool atEnd() const { return m_pos >= m_end; }

    bool varint(quint64 *value)
    {
        quint64 result = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (m_pos >= m_end)
                return false;
            const uchar byte = *m_pos++;
            result |= quint64(byte & 0x7f) << shift;
            if (!(byte & 0x80)) {
                *value = result;
                return true;
            }
        }
        return false;
    }

    // The bytes of a length-delimited field, after its tag.
    bool bytes(const uchar **data, qint64 *size)
    {
        quint64 length = 0;
        if (!varint(&length) || length > quint64(m_end - m_pos))
            return false;
        *data = m_pos;
        *size = qint64(length);
        m_pos += length;
        return true;
    }

    bool skip(int wireType)
    {
        switch (wireType) {
        case Varint: {
            quint64 ignored = 0;
            return varint(&ignored);
        }
        case Fixed64:
            return advance(8);
        case Fixed32:
            return advance(4);
        case LengthDelimited: {
            const uchar *data = nullptr;
            qint64 size = 0;
            return bytes(&data, &size);
        }
        default:
            // Groups are long deprecated and ONNX never used them.
            return false;
        }
    }

private:
    bool advance(qint64 count)
    {
        if (count > m_end - m_pos)
            return false;
        m_pos += count;
        return true;
    }

    const uchar *m_pos;
    const uchar *m_end;
};

bool readEntry(const uchar *data, qint64 size, QString *key, QString *value)
{
    Reader reader(data, size);
    while (!reader.atEnd()) {
        quint64 tag = 0;
        if (!reader.varint(&tag))
            return false;
        const quint64 field = tag >> 3;
        const int wireType = int(tag & 7);
        if ((field == kKeyField || field == kValueField) && wireType == LengthDelimited) {
            const uchar *text = nullptr;
            qint64 length = 0;
            if (!reader.bytes(&text, &length))
                return false;
            const QString decoded =
                QString::fromUtf8(reinterpret_cast<const char *>(text), int(length));
            (field == kKeyField ? *key : *value) = decoded;
        } else if (!reader.skip(wireType)) {
            return false;
        }
    }
    return !key->isEmpty();
}

QHash<QString, QString> parseModel(const uchar *data, qint64 size, bool *ok)
{
    QHash<QString, QString> result;
    Reader reader(data, size);
    *ok = true;
    while (!reader.atEnd()) {
        quint64 tag = 0;
        if (!reader.varint(&tag)) {
            *ok = false;
            break;
        }
        const quint64 field = tag >> 3;
        const int wireType = int(tag & 7);
        if (field == kMetadataPropsField && wireType == LengthDelimited) {
            const uchar *entry = nullptr;
            qint64 length = 0;
            if (!reader.bytes(&entry, &length)) {
                *ok = false;
                break;
            }
            QString key;
            QString value;
            if (readEntry(entry, length, &key, &value))
                result.insert(key, value);
        } else if (!reader.skip(wireType)) {
            *ok = false;
            break;
        }
    }
    return result;
}

// Calls `take` with the number and the bytes of each field that has a length. False when
// this is no message.
template <typename Take>
bool eachField(const uchar *data, qint64 size, const Take &take)
{
    Reader reader(data, size);
    while (!reader.atEnd()) {
        quint64 tag = 0;
        if (!reader.varint(&tag))
            return false;
        if (int(tag & 7) != LengthDelimited) {
            if (!reader.skip(int(tag & 7)))
                return false;
            continue;
        }
        const uchar *bytes = nullptr;
        qint64 length = 0;
        if (!reader.bytes(&bytes, &length))
            return false;
        take(tag >> 3, bytes, length);
    }
    return true;
}

// Gives `parse` the whole file. Mapping avoids reading hundreds of megabytes of weights just
// to skip them.
template <typename Parse>
void withBytes(QFile &file, const Parse &parse)
{
    const qint64 size = file.size();
    if (uchar *mapped = file.map(0, size)) {
        parse(mapped, size);
        file.unmap(mapped);
    } else {
        const QByteArray bytes = file.readAll();
        parse(reinterpret_cast<const uchar *>(bytes.constData()), qint64(bytes.size()));
    }
}

// Undoes the backslash escapes Python's repr() produces in a quoted string.
QString unescapePython(const QString &text)
{
    QString out;
    out.reserve(text.size());
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c != QLatin1Char('\\') || i + 1 >= text.size()) {
            out.append(c);
            continue;
        }
        const QChar next = text.at(++i);
        switch (next.unicode()) {
        case 'n':
            out.append(QLatin1Char('\n'));
            break;
        case 't':
            out.append(QLatin1Char('\t'));
            break;
        case 'x':
            if (i + 2 < text.size()) {
                bool ok = false;
                const int code = text.mid(i + 1, 2).toInt(&ok, 16);
                if (ok) {
                    out.append(QChar(code));
                    i += 2;
                    break;
                }
            }
            out.append(next);
            break;
        case 'u':
            if (i + 4 < text.size()) {
                bool ok = false;
                const int code = text.mid(i + 1, 4).toInt(&ok, 16);
                if (ok) {
                    out.append(QChar(code));
                    i += 4;
                    break;
                }
            }
            out.append(next);
            break;
        default:
            // \\, \' and \" stand for themselves.
            out.append(next);
            break;
        }
    }
    return out;
}

} // namespace

namespace OnnxMetadata {

QHash<QString, QString> read(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QObject::tr("Could not open %1: %2").arg(path, file.errorString());
        return {};
    }

    bool ok = true;
    QHash<QString, QString> result;
    withBytes(file, [&](const uchar *data, qint64 size) { result = parseModel(data, size, &ok); });

    if (!ok && error)
        *error = QObject::tr("%1 is not a readable ONNX file.").arg(path);
    return result;
}

Graph graph(const QString &path)
{
    Graph result;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return result;
    bool ok = true;
    withBytes(file, [&](const uchar *model, qint64 modelSize) {
        ok = eachField(model, modelSize, [&](quint64 part, const uchar *graph, qint64 graphSize) {
            if (part != kGraphField)
                return;
            ok = ok && eachField(graph, graphSize, [&](quint64 field, const uchar *info, qint64 infoSize) {
                if (field != kInputField && field != kOutputField)
                    return;
                eachField(info, infoSize, [&](quint64 of, const uchar *name, qint64 length) {
                    if (of == kNameField)
                        (field == kInputField ? result.inputs : result.outputs) << QString::fromUtf8(reinterpret_cast<const char *>(name), qsizetype(length));
                });
            });
        }) && ok;
    });
    return ok ? result : Graph();
}

QStringList classNames(const QHash<QString, QString> &metadata)
{
    const QString names = metadata.value(QStringLiteral("names")).trimmed();
    if (names.isEmpty())
        return {};

    // id: 'text' or id: "text", with escapes inside the quotes.
    static const QRegularExpression entry(
        QStringLiteral(R"re((\d+)\s*:\s*(?:'((?:[^'\\]|\\.)*)'|"((?:[^"\\]|\\.)*)"))re"));

    QMap<int, QString> byId;
    auto it = entry.globalMatch(names);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        const int id = match.captured(1).toInt();
        // Group 2 is the single-quoted form, group 3 the double-quoted one.
        const QString text = match.capturedStart(2) >= 0 ? match.captured(2) : match.captured(3);
        byId.insert(id, unescapePython(text));
    }
    if (byId.isEmpty() || byId.firstKey() < 0 || byId.lastKey() > 100000)
        return {};

    QStringList result;
    for (int id = 0; id <= byId.lastKey(); ++id)
        result.append(byId.value(id, QObject::tr("class %1").arg(id)));
    return result;
}

QSize inputSize(const QHash<QString, QString> &metadata)
{
    static const QRegularExpression pair(QStringLiteral(R"(\[\s*(\d+)\s*,\s*(\d+)\s*\])"));
    const QRegularExpressionMatch match = pair.match(metadata.value(QStringLiteral("imgsz")));
    if (!match.hasMatch())
        return {};
    const int height = match.captured(1).toInt();
    const int width = match.captured(2).toInt();
    if (width <= 0 || height <= 0)
        return {};
    return QSize(width, height);
}

QString task(const QHash<QString, QString> &metadata)
{
    return metadata.value(QStringLiteral("task")).trimmed().toLower();
}

QSize pointShape(const QHash<QString, QString> &metadata)
{
    static const QRegularExpression pair(QStringLiteral(R"([\[\(]\s*(\d+)\s*,\s*(\d+)\s*[\]\)])"));
    const QRegularExpressionMatch match = pair.match(metadata.value(QStringLiteral("kpt_shape")));
    if (!match.hasMatch())
        return QSize(0, 0);
    const int points = match.captured(1).toInt(), numbers = match.captured(2).toInt();
    return points > 0 && points < 1000 && (numbers == 2 || numbers == 3) ? QSize(points, numbers) : QSize(0, 0);
}

} // namespace OnnxMetadata
