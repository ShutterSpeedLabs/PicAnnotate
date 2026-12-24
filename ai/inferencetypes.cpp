#include "inferencetypes.h"

#include <QtMath>

#include <cmath>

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

void Detection::setTurned(const QPointF &middle, const QSizeF &size, double degrees)
{
    turned = QRectF(middle.x() - size.width() / 2.0, middle.y() - size.height() / 2.0, size.width(), size.height());
    rotation = std::remainder(degrees, 180.0);
    const double angle = rotation * M_PI / 180.0;
    const double width = std::abs(size.width() * std::cos(angle)) + std::abs(size.height() * std::sin(angle));
    const double height = std::abs(size.width() * std::sin(angle)) + std::abs(size.height() * std::cos(angle));
    box = QRectF(middle.x() - width / 2.0, middle.y() - height / 2.0, width, height);
}
