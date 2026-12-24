#include "onnxpatch.h"

#include <QObject>
#include <QStringList>

namespace {

// Protobuf: a message is a row of fields, each a number with a kind, then its content.
enum Kind { Varint = 0, Fixed64 = 1, Bytes = 2, Fixed32 = 5 };

struct Field
{
    int number = 0;
    int kind = 0;
    qsizetype start = 0;     // of the whole field
    qsizetype content = 0;   // of what is in it, for Bytes
    qsizetype end = 0;
};

bool readVarint(const QByteArray &data, qsizetype *at, qsizetype end, quint64 *value)
{
    *value = 0;
    for (int shift = 0; shift < 64 && *at < end; shift += 7) {
        const quint8 byte = quint8(data.at((*at)++));
        *value |= quint64(byte & 0x7f) << shift;
        if (!(byte & 0x80))
            return true;
    }
    return false;
}

// The field at `at`, which must lie before `end`.
bool readField(const QByteArray &data, qsizetype at, qsizetype end, Field *field)
{
    quint64 tag = 0, value = 0;
    field->start = at;
    if (!readVarint(data, &at, end, &tag))
        return false;
    field->number = int(tag >> 3);
    field->kind = int(tag & 7);
    field->content = at;
    switch (field->kind) {
    case Varint:
        if (!readVarint(data, &at, end, &value))
            return false;
        field->end = at;
        return true;
    case Fixed64: field->end = at + 8; return field->end <= end;
    case Fixed32: field->end = at + 4; return field->end <= end;
    case Bytes:
        if (!readVarint(data, &at, end, &value) || value > quint64(end - at))
            return false;
        field->content = at;
        field->end = at + qsizetype(value);
        return true;
    default: return false;
    }
}

QByteArray varint(quint64 value)
{
    QByteArray out;
    do {
        const char low = char(value & 0x7f);
        value >>= 7;
        out.append(value ? char(low | char(0x80)) : low);
    } while (value);
    return out;
}

QByteArray number(int field, quint64 value)
{
    return varint(quint64(field) << 3 | Varint) + varint(value);
}

QByteArray bytes(int field, const QByteArray &content)
{
    return varint(quint64(field) << 3 | Bytes) + varint(quint64(content.size())) + content;
}

// The fields of ONNX's messages that matter here.
constexpr int kModelGraph = 7, kGraphNode = 1, kGraphInput = 11, kGraphOutput = 12;
constexpr int kNodeInput = 1, kNodeOutput = 2, kNodeName = 3, kNodeType = 4, kNodeAttribute = 5;

QByteArray castNode(const OnnxPatch::NewInput &input)
{
    const QByteArray to = bytes(1, "to") + number(3, quint64(input.type)) + number(20, 2);   // 2: a whole number
    return bytes(kGraphNode, bytes(kNodeInput, input.input.toUtf8()) + bytes(kNodeOutput, input.tensor.toUtf8())
                                 + bytes(kNodeName, "picannotate_" + input.input.toUtf8()) + bytes(kNodeType, "Cast")
                                 + bytes(kNodeAttribute, to));
}

QByteArray inputInfo(const OnnxPatch::NewInput &input)
{
    QByteArray shape;
    for (const QString &dimension : input.dimensions) {
        bool isNumber = false;
        const qlonglong size = dimension.toLongLong(&isNumber);
        shape += bytes(1, isNumber ? number(1, quint64(size)) : bytes(2, dimension.toUtf8()));
    }
    const QByteArray tensor = number(1, OnnxPatch::Int64) + bytes(2, shape);
    return bytes(kGraphInput, bytes(1, input.input.toUtf8()) + bytes(2, bytes(1, tensor)));
}

} // namespace

QByteArray OnnxPatch::withInputs(const QByteArray &model, const QVector<NewInput> &inputs, QString *error)
{
    const auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return QByteArray();
    };
    const QString broken = QObject::tr("The model file is damaged.");

    Field graph;
    for (qsizetype at = 0; at < model.size(); at = graph.end) {
        if (!readField(model, at, model.size(), &graph))
            return fail(broken);
        if (graph.number == kModelGraph && graph.kind == Bytes)
            break;
    }
    if (graph.number != kModelGraph)
        return fail(broken);

    // The nodes that make the values: each is left out, and a Cast takes its place at the
    // front, since nodes stand in the order in which they are worked out.
    QVector<Field> leftOut;
    QStringList missing;
    for (const NewInput &input : inputs)
        missing.append(input.tensor);
    Field field;
    for (qsizetype at = graph.content; at < graph.end; at = field.end) {
        if (!readField(model, at, graph.end, &field))
            return fail(broken);
        if (field.number != kGraphNode || field.kind != Bytes)
            continue;
        int outputs = 0;
        bool makesOne = false;
        Field part;
        for (qsizetype inside = field.content; inside < field.end; inside = part.end) {
            if (!readField(model, inside, field.end, &part))
                return fail(broken);
            if (part.number != kNodeOutput || part.kind != Bytes)
                continue;
            ++outputs;
            makesOne = missing.removeOne(QString::fromUtf8(model.constData() + part.content, part.end - part.content)) || makesOne;
        }
        if (makesOne && outputs == 1)
            leftOut.append(field);
        else if (makesOne)
            return fail(QObject::tr("The model is built in another way than expected."));
    }
    if (!missing.isEmpty())
        return fail(QObject::tr("The model has no value %1.").arg(missing.join(QStringLiteral(", "))));

    QByteArray added;
    for (const NewInput &input : inputs)
        added += castNode(input);
    for (const NewInput &input : inputs)
        added += inputInfo(input);
    qsizetype size = graph.end - graph.content + added.size();
    for (const Field &node : std::as_const(leftOut))
        size -= node.end - node.start;

    QByteArray out;
    out.reserve(model.size() + added.size() + 16);
    out.append(model.constData(), graph.start);
    out.append(varint(quint64(kModelGraph) << 3 | Bytes) + varint(quint64(size)) + added);
    qsizetype from = graph.content;
    for (const Field &node : std::as_const(leftOut)) {
        out.append(model.constData() + from, node.start - from);
        from = node.end;
    }
    out.append(model.constData() + from, model.size() - from);
    return out;
}

QByteArray OnnxPatch::withOutputs(const QByteArray &model, const QStringList &tensors, QString *error)
{
    const auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return QByteArray();
    };
    const QString broken = QObject::tr("The model file is damaged.");
    Field graph;
    for (qsizetype at = 0; at < model.size(); at = graph.end) {
        if (!readField(model, at, model.size(), &graph))
            return fail(broken);
        if (graph.number == kModelGraph && graph.kind == Bytes)
            break;
    }
    if (graph.number != kModelGraph)
        return fail(broken);
    QStringList missing = tensors;
    Field field, part;
    for (qsizetype at = graph.content; at < graph.end && !missing.isEmpty(); at = field.end) {
        if (!readField(model, at, graph.end, &field))
            return fail(broken);
        if (field.number != kGraphNode || field.kind != Bytes)
            continue;
        for (qsizetype inside = field.content; inside < field.end; inside = part.end) {
            if (!readField(model, inside, field.end, &part))
                return fail(broken);
            if (part.number == kNodeOutput && part.kind == Bytes)
                missing.removeOne(QString::fromUtf8(model.constData() + part.content, part.end - part.content));
        }
    }
    if (!missing.isEmpty())
        return fail(QObject::tr("The model has no value %1.").arg(missing.join(QStringLiteral(", "))));
    QByteArray added;
    for (const QString &tensor : tensors)
        added += bytes(kGraphOutput, bytes(1, tensor.toUtf8()) + bytes(2, bytes(1, number(1, Float))));
    const qsizetype size = graph.end - graph.content + added.size();
    QByteArray out;
    out.reserve(model.size() + added.size() + 16);
    out.append(model.constData(), graph.start);
    out.append(varint(quint64(kModelGraph) << 3 | Bytes) + varint(quint64(size)) + added);
    out.append(model.constData() + graph.content, model.size() - graph.content);
    return out;
}
