#ifndef ONNXPATCH_H
#define ONNXPATCH_H

#include <QByteArray>
#include <QString>
#include <QVector>

// Small repairs to an ONNX file in memory, without a protobuf library.
namespace OnnxPatch {

// ONNX's own numbers of element types.
enum ElementType { Float = 1, Int64 = 7, Bool = 9 };

// The value `tensor`, which the graph works out itself, comes from a new input instead:
// `input`, of int64 and with these dimensions (names of sizes), turned into `type`.
struct NewInput
{
    QString tensor;
    ElementType type = Float;
    QString input;
    QStringList dimensions;
};

// The model with those inputs, or empty with `error` set when it has no such values.
// What only served to work them out stays in the file and is left out by ONNX Runtime.
QByteArray withInputs(const QByteArray &model, const QVector<NewInput> &inputs, QString *error);

// The model with these values, which it works out anyway, as further outputs of floats.
QByteArray withOutputs(const QByteArray &model, const QStringList &tensors, QString *error);

} // namespace OnnxPatch

#endif // ONNXPATCH_H
