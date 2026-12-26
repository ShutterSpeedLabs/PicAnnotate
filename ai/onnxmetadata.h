#ifndef ONNXMETADATA_H
#define ONNXMETADATA_H

#include <QHash>
#include <QSize>
#include <QString>
#include <QStringList>

// Reads the key/value metadata an exporter stores in an .onnx file, without
// ONNX Runtime or protobuf: only the top levels of the ModelProto are walked and
// every other field, the weights included, is skipped by its length.
//
// Ultralytics writes its class names, task and input size there, which is the
// only reliable way to name the classes of a fine-tuned model: the catalogue
// can only guess from the label set it was registered with.
namespace OnnxMetadata {

// Every metadata_props entry. Empty when the file has none or cannot be read;
// `error` says which.
QHash<QString, QString> read(const QString &path, QString *error = nullptr);

// What the network takes and gives, by name. Empty when the file cannot be read.
struct Graph { QStringList inputs, outputs; };
Graph graph(const QString &path);

// The `names` entry, written by Ultralytics as a Python dict literal such as
// {0: 'person', 1: "rider's bike"}. Gaps in the ids are filled with
// "class N". Empty when there is no such entry or it does not parse.
QStringList classNames(const QHash<QString, QString> &metadata);

// The `imgsz` entry, written as [height, width]. Invalid when absent.
QSize inputSize(const QHash<QString, QString> &metadata);

// "detect", "segment", "pose", "obb" or "classify", as Ultralytics writes it; may be empty.
QString task(const QHash<QString, QString> &metadata);
// The `kpt_shape` entry, [points, numbers for each]: 17 and 3. Zeros when absent.
QSize pointShape(const QHash<QString, QString> &metadata);

} // namespace OnnxMetadata

#endif // ONNXMETADATA_H
