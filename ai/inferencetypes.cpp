#include "inferencetypes.h"

#include <QObject>

QString executionProviderToString(ExecutionProvider provider)
{
    switch (provider) {
    case ExecutionProvider::WebGpu:   return QStringLiteral("webgpu");
    case ExecutionProvider::Cuda:     return QStringLiteral("cuda");
    case ExecutionProvider::Cpu:      break;
    }
    return QStringLiteral("cpu");
}

QString executionProviderDisplayName(ExecutionProvider provider)
{
    switch (provider) {
    case ExecutionProvider::WebGpu:   return QObject::tr("Graphics card");
    case ExecutionProvider::Cuda:     return QObject::tr("NVIDIA card (CUDA)");
    case ExecutionProvider::Cpu:      break;
    }
    return QObject::tr("Processor");
}

ExecutionProvider executionProviderFromString(const QString &s)
{
    const QString key = s.trimmed().toLower();
    // DirectML did this until ONNX Runtime 1.24.
    if (key == QLatin1String("webgpu") || key == QLatin1String("directml"))
        return ExecutionProvider::WebGpu;
    if (key == QLatin1String("cuda"))
        return ExecutionProvider::Cuda;
    return ExecutionProvider::Cpu;
}
