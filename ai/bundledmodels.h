#ifndef BUNDLEDMODELS_H
#define BUNDLEDMODELS_H

#include <QByteArray>
#include <QString>

// Models compiled into the executable as Qt resources under :/models (see
// tools/bundle_models.py). They are stored uncompressed, so their bytes can be
// handed to OpenCV and ONNX Runtime straight from the executable's mapped
// image, with no copy and no temporary file.
namespace BundledModels {

// ":/models", the resource folder ModelManager searches last.
QString directory();

// True for a path inside the executable (":/..." or "qrc:/...").
bool isEmbedded(const QString &path);

// Number of models compiled in (0 in a build made without them).
int count();

// The whole file. For an uncompressed resource this is a view of the
// executable's own data (no copy); otherwise the file is read. Empty, with
// `error` set, when it cannot be read.
QByteArray bytes(const QString &path, QString *error = nullptr);

// A real file for APIs that only take paths (OpenCV's NanoTrack). A file on
// disk is returned as it is; an embedded one is written once to the cache
// folder and that copy is returned. Empty, with `error` set, on failure.
QString onDisk(const QString &path, QString *error = nullptr);

} // namespace BundledModels

#endif // BUNDLEDMODELS_H
