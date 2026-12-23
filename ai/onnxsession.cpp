#include "onnxsession.h"

#include "bundledmodels.h"

#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QSettings>

#ifdef HAVE_ONNXRUNTIME

#include <onnxruntime_cxx_api.h>

#ifdef HAVE_ORT_DIRECTML
#if defined(__MINGW32__)
// dml_provider_factory.h includes DirectML.h, whose MSVC-only SAL annotations
// (_Maybenull_ and others) MinGW cannot parse. The one function used here is a
// plain C export of onnxruntime.dll, so declare it directly.
extern "C" OrtStatus *ORT_API_CALL
OrtSessionOptionsAppendExecutionProvider_DML(OrtSessionOptions *options, int device_id);
#else
#include <dml_provider_factory.h>
#endif
#endif

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace {

// One environment per process. ORT requires it to outlive every session it
// created, and creating a second one per model wastes its thread pools.
Ort::Env &ortEnv()
{
    // Its warnings are about how a model file could be tidier.
    static Ort::Env env(ORT_LOGGING_LEVEL_ERROR, "PicAnnotate");
    return env;
}

#ifdef _WIN32
using OrtPathString = std::wstring;
OrtPathString toOrtPath(const QString &path) { return path.toStdWString(); }
#else
using OrtPathString = std::string;
OrtPathString toOrtPath(const QString &path) { return path.toStdString(); }
#endif

QVector<qint64> toShapeVector(const std::vector<int64_t> &shape)
{
    QVector<qint64> result;
    result.reserve(static_cast<int>(shape.size()));
    for (int64_t extent : shape)
        result.append(static_cast<qint64>(extent));
    return result;
}

// Adds the requested provider to `options`, returning what was actually
// registered. A missing provider is not an error: the model still runs, just on
// the CPU, and the caller reports that rather than refusing to work.
// `why` says what kept a requested card from being used.
ExecutionProvider applyProvider(Ort::SessionOptions &options, ExecutionProvider requested, QString *why)
{
    Q_UNUSED(why);
    switch (requested) {
    case ExecutionProvider::DirectMl:
#ifdef HAVE_ORT_DIRECTML
        // DirectML cannot use ORT's memory-pattern planner and needs the
        // sequential executor; both are hard requirements, not tuning.
        options.DisableMemPattern();
        options.SetExecutionMode(ORT_SEQUENTIAL);
        if (OrtStatus *status = OrtSessionOptionsAppendExecutionProvider_DML(options, 0)) {
            // Say why: a silent CPU fallback is indistinguishable from a slow GPU.
            qWarning("DirectML could not be added, using the CPU: %s",
                     Ort::GetApi().GetErrorMessage(status));
            // The status is ours to free; dropping it leaked one per load.
            Ort::GetApi().ReleaseStatus(status);
        } else {
            return ExecutionProvider::DirectMl;
        }
#endif
        break;

    case ExecutionProvider::Cuda:
#ifdef HAVE_ORT_CUDA
        try {
            OrtCUDAProviderOptions cudaOptions;
            // Take memory as it is needed and not in doubling blocks: drafts and
            // training want the same card.
            cudaOptions.arena_extend_strategy = 1;
            // The default tries every way to compute each new image size, which
            // takes seconds: too slow for the text reader, whose sizes vary.
            cudaOptions.cudnn_conv_algo_search = OrtCudnnConvAlgoSearchHeuristic;
            options.AppendExecutionProvider_CUDA(cudaOptions);
            return ExecutionProvider::Cuda;
        } catch (const Ort::Exception &e) {
            // No NVIDIA card, or its driver or libraries do not match: the CPU.
            qWarning("CUDA could not be used, using the CPU: %s", e.what());
            *why = QObject::tr("CUDA could not be started: %1").arg(QString::fromUtf8(e.what()).section(QLatin1Char('\n'), 0, 0));
        }
#endif
        break;

    case ExecutionProvider::Cpu:
        break;
    }

    return ExecutionProvider::Cpu;
}

// A session for `modelPath` on `requested`, or on the CPU when that provider is
// not in this runtime (`active` says which). Throws like Ort::Session does; a
// null result with `error` set means the model bytes could not be read.
std::unique_ptr<Ort::Session> createSession(const QString &modelPath, ExecutionProvider requested,
                                            int intraOpThreads, ExecutionProvider *active,
                                            QString *why, QString *error)
{
    Ort::SessionOptions options;
    options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    if (intraOpThreads > 0)
        options.SetIntraOpNumThreads(intraOpThreads);
    *active = applyProvider(options, requested, why);

    if (BundledModels::isEmbedded(modelPath)) {
        // Built into the executable: ONNX Runtime parses it from memory.
        const QByteArray bytes = BundledModels::bytes(modelPath, error);
        if (bytes.isEmpty())
            return nullptr;
        return std::make_unique<Ort::Session>(ortEnv(), bytes.constData(), size_t(bytes.size()),
                                              options);
    }
    const OrtPathString nativePath = toOrtPath(modelPath);
    return std::make_unique<Ort::Session>(ortEnv(), nativePath.c_str(), options);
}

// True when the graph uses ONNX's integer-quantised operators. DirectML runs
// them badly or not at all on some GPUs (the int8 CLIP image encoder crashes
// the process on an Intel Iris Xe), and they are made for the CPU anyway.
bool usesIntegerQuantisation(const QString &modelPath)
{
    QByteArray bytes;
    QFile file;
    if (BundledModels::isEmbedded(modelPath)) {
        bytes = BundledModels::bytes(modelPath);
    } else {
        file.setFileName(modelPath);
        if (!file.open(QIODevice::ReadOnly) || file.size() <= 0)
            return false;
        const uchar *mapped = file.map(0, file.size());
        if (!mapped)
            return false;
        bytes = QByteArray::fromRawData(reinterpret_cast<const char *>(mapped),
                                        qsizetype(file.size()));
    }
    // Operator types are plain strings in the protobuf.
    for (const char *op : {"ConvInteger", "MatMulInteger", "DynamicQuantizeLinear",
                           "QLinearConv", "QLinearMatMul"}) {
        if (bytes.contains(op))
            return true;
    }
    return false;
}

// Whether two runs of one graph agree: same outputs and shapes, integers equal,
// floats within 2% of each output's own range. GPU kernels reorder sums and use
// faster maths, which moves results by far less than that; wrong results are
// off by about the whole range.
bool sameResults(const QVector<Tensor> &a, const QVector<Tensor> &b)
{
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i) {
        const Tensor &x = a.at(i);
        const Tensor &y = b.at(i);
        if (x.type != y.type || x.shape != y.shape || x.f32.size() != y.f32.size())
            return false;
        if (x.i64 != y.i64 || x.i32 != y.i32)
            return false;
        double range = 0.0;
        double worst = 0.0;
        for (size_t k = 0; k < y.f32.size(); ++k) {
            range = std::max(range, double(std::fabs(y.f32[k])));
            worst = std::max(worst, double(std::fabs(x.f32[k] - y.f32[k])));
        }
        if (std::isnan(worst) || worst > 0.02 * range + 1e-4)
            return false;
    }
    return true;
}

// One Run() of `session`, outputs copied out as Tensors. An empty wanted-list
// means every output in `defaultOutputs`.
bool runSession(Ort::Session &session, const QStringList &defaultOutputs,
                const QVector<NamedTensor> &inputs, const QStringList &wantedOutputs,
                QVector<Tensor> *outputs, QString *error)
{
    outputs->clear();

    try {
        const Ort::MemoryInfo memoryInfo =
            Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

        std::vector<std::string> inputNameStore;
        std::vector<const char *> inputNamePtrs;
        std::vector<Ort::Value> inputValues;
        inputNameStore.reserve(inputs.size());
        inputNamePtrs.reserve(inputs.size());
        inputValues.reserve(inputs.size());

        for (const NamedTensor &named : inputs) {
            const Tensor &t = named.tensor;
            if (!t.isValid()) {
                if (error) {
                    *error = QObject::tr("Input \"%1\" has shape %2, which does not match "
                                         "the %3 values supplied.")
                                 .arg(named.name, t.shapeString())
                                 .arg(t.type == Tensor::Type::Float32 ? t.f32.size()
                                      : t.type == Tensor::Type::Int64 ? t.i64.size()
                                                                      : t.i32.size());
                }
                return false;
            }

            inputNameStore.emplace_back(named.name.toStdString());
            inputNamePtrs.push_back(inputNameStore.back().c_str());

            std::vector<int64_t> shape;
            shape.reserve(t.shape.size());
            for (qint64 extent : t.shape)
                shape.push_back(static_cast<int64_t>(extent));

            // ORT wants a mutable pointer but never writes through it for an
            // input. Casting away const here avoids copying every image blob.
            switch (t.type) {
            case Tensor::Type::Float32:
                inputValues.push_back(Ort::Value::CreateTensor<float>(
                    memoryInfo, const_cast<float *>(t.f32.data()), t.f32.size(),
                    shape.data(), shape.size()));
                break;
            case Tensor::Type::Int64:
                inputValues.push_back(Ort::Value::CreateTensor<int64_t>(
                    memoryInfo, reinterpret_cast<int64_t *>(const_cast<qint64 *>(t.i64.data())),
                    t.i64.size(), shape.data(), shape.size()));
                break;
            case Tensor::Type::Int32:
                inputValues.push_back(Ort::Value::CreateTensor<int32_t>(
                    memoryInfo, reinterpret_cast<int32_t *>(const_cast<qint32 *>(t.i32.data())),
                    t.i32.size(), shape.data(), shape.size()));
                break;
            }
        }

        // An empty wanted-list means "everything the graph produces".
        QStringList requestedNames = wantedOutputs;
        if (requestedNames.isEmpty())
            requestedNames = defaultOutputs;

        std::vector<std::string> outputNameStore;
        std::vector<const char *> outputNamePtrs;
        outputNameStore.reserve(requestedNames.size());
        outputNamePtrs.reserve(requestedNames.size());
        for (const QString &name : requestedNames) {
            outputNameStore.emplace_back(name.toStdString());
            outputNamePtrs.push_back(outputNameStore.back().c_str());
        }

        std::vector<Ort::Value> results = session.Run(
            Ort::RunOptions{nullptr}, inputNamePtrs.data(), inputValues.data(),
            inputValues.size(), outputNamePtrs.data(), outputNamePtrs.size());

        outputs->reserve(static_cast<int>(results.size()));
        for (Ort::Value &value : results) {
            Tensor tensor;
            if (!value.IsTensor()) {
                // Sequence and map outputs exist in ONNX but none of the models
                // here produce them; an empty tensor keeps positions aligned.
                outputs->append(tensor);
                continue;
            }

            const Ort::TensorTypeAndShapeInfo info = value.GetTensorTypeAndShapeInfo();
            tensor.shape = toShapeVector(info.GetShape());
            const size_t count = info.GetElementCount();

            switch (info.GetElementType()) {
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: {
                const float *data = value.GetTensorData<float>();
                tensor.type = Tensor::Type::Float32;
                tensor.f32.assign(data, data + count);
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64: {
                const int64_t *data = value.GetTensorData<int64_t>();
                tensor.type = Tensor::Type::Int64;
                tensor.i64.assign(data, data + count);
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32: {
                const int32_t *data = value.GetTensorData<int32_t>();
                tensor.type = Tensor::Type::Int32;
                tensor.i32.assign(data, data + count);
                break;
            }
            default:
                if (error) {
                    *error = QObject::tr("Output tensor has an element type this build does "
                                         "not read (only float32, int32 and int64 are handled).");
                }
                return false;
            }

            outputs->append(std::move(tensor));
        }

        return true;
    } catch (const Ort::Exception &e) {
        if (error)
            *error = QObject::tr("Inference failed: %1").arg(QString::fromUtf8(e.what()));
        outputs->clear();
        return false;
    } catch (const std::exception &e) {
        if (error)
            *error = QObject::tr("Inference failed: %1").arg(QString::fromUtf8(e.what()));
        outputs->clear();
        return false;
    }
}

} // namespace

#endif // HAVE_ONNXRUNTIME

struct OnnxSession::Private
{
    QString path;
    ExecutionProvider requested = ExecutionProvider::Cpu;
    ExecutionProvider active = ExecutionProvider::Cpu;
    int intraOpThreads = 0;
    bool loaded = false;
    // DirectML's first run has been compared with the CPU's (see run()).
    bool gpuChecked = false;
    // Why `active` differs from `requested`, when it does for a reason other
    // than the provider being missing from this runtime.
    QString fallbackReason;

    QStringList inputNames;
    QStringList outputNames;
    QVector<QVector<qint64>> inputShapes;
    QVector<QVector<qint64>> outputShapes;

#ifdef HAVE_ONNXRUNTIME
    std::unique_ptr<Ort::Session> session;

    // ORT hands out allocator-owned name strings; these are the copies the
    // const char* arrays passed to Run() actually point at.
    std::vector<std::string> inputNameStore;
    std::vector<std::string> outputNameStore;
#endif
};

OnnxSession::OnnxSession()
    : d(std::make_unique<Private>())
{
}

OnnxSession::~OnnxSession() = default;

QList<ExecutionProvider> OnnxSession::builtInProviders()
{
    QList<ExecutionProvider> providers{ExecutionProvider::Cpu};
#ifdef HAVE_ORT_DIRECTML
    providers << ExecutionProvider::DirectMl;
#endif
#ifdef HAVE_ORT_CUDA
    providers << ExecutionProvider::Cuda;
#endif
    return providers;
}

bool OnnxSession::isLoaded() const
{
    return d->loaded;
}

QString OnnxSession::recordedDirectMlFailure()
{
    return QSettings().value(QStringLiteral("ai/directMlFailure")).toString();
}

void OnnxSession::recordDirectMlFailure(const QString &reason)
{
    QSettings settings;
    if (reason.isEmpty())
        settings.remove(QStringLiteral("ai/directMlFailure"));
    else
        settings.setValue(QStringLiteral("ai/directMlFailure"), reason);
}

QString OnnxSession::fallbackReason() const
{
    return d->fallbackReason;
}

QString OnnxSession::modelPath() const
{
    return d->path;
}

ExecutionProvider OnnxSession::activeProvider() const
{
    return d->active;
}

QStringList OnnxSession::inputNames() const
{
    return d->inputNames;
}

QStringList OnnxSession::outputNames() const
{
    return d->outputNames;
}

QVector<QVector<qint64>> OnnxSession::inputShapes() const
{
    return d->inputShapes;
}

QVector<QVector<qint64>> OnnxSession::outputShapes() const
{
    return d->outputShapes;
}

void OnnxSession::setIntraOpThreads(int threads)
{
    d->intraOpThreads = threads > 0 ? threads : 0;
}

int OnnxSession::intraOpThreads() const
{
    return d->intraOpThreads;
}

void OnnxSession::unload()
{
#ifdef HAVE_ONNXRUNTIME
    d->session.reset();
    d->inputNameStore.clear();
    d->outputNameStore.clear();
#endif
    d->loaded = false;
    d->gpuChecked = false;
    d->fallbackReason.clear();
    d->path.clear();
    d->inputNames.clear();
    d->outputNames.clear();
    d->inputShapes.clear();
    d->outputShapes.clear();
}

bool OnnxSession::load(const QString &modelPath, ExecutionProvider requested, QString *error)
{
#ifndef HAVE_ONNXRUNTIME
    Q_UNUSED(modelPath);
    Q_UNUSED(requested);
    if (error) {
        *error = QObject::tr("This build has no ONNX Runtime, so ONNX models cannot be run. "
                             "See docs/AI_SETUP.md for how to rebuild with it.");
    }
    return false;
#else
    if (d->loaded && d->path == modelPath && d->requested == requested)
        return true;

    if (!QFileInfo::exists(modelPath)) {
        if (error)
            *error = QObject::tr("Model file not found: %1").arg(modelPath);
        return false;
    }

    unload();

    try {
        ExecutionProvider effective = requested;
        QString reason;
        if (requested != ExecutionProvider::Cpu && usesIntegerQuantisation(modelPath)) {
            effective = ExecutionProvider::Cpu;
            reason = requested == ExecutionProvider::DirectMl
                         ? QObject::tr("integer-quantised models run on the CPU: DirectML does not "
                                       "run them reliably")
                         : QObject::tr("integer-quantised models are made for the CPU: CUDA would "
                                       "copy every step back and forth");
        }
        const QString earlierFailure = recordedDirectMlFailure();
        if (effective == ExecutionProvider::DirectMl && !earlierFailure.isEmpty()) {
            effective = ExecutionProvider::Cpu;
            reason = QObject::tr("DirectML failed on this PC before (%1). To try it again, for "
                                 "example after updating the graphics driver, switch to the CPU "
                                 "and back to DirectML").arg(earlierFailure);
        }
        ExecutionProvider active = ExecutionProvider::Cpu;
        QString readError;
        try {
            d->session = createSession(modelPath, effective, d->intraOpThreads, &active, &reason, &readError);
        } catch (const Ort::Exception &e) {
            if (effective != ExecutionProvider::Cuda)
                throw;
            // Most likely the card's memory is taken, by a training run or a chat model.
            reason = QObject::tr("the NVIDIA card could not take the model: %1")
                         .arg(QString::fromUtf8(e.what()).section(QLatin1Char('\n'), 0, 0));
            qWarning("%s", qPrintable(reason));
            d->session = createSession(modelPath, ExecutionProvider::Cpu, d->intraOpThreads, &active, &reason,
                                       &readError);
        }
        if (!d->session) {
            if (error)
                *error = readError;
            return false;
        }

        Ort::AllocatorWithDefaultOptions allocator;

        const size_t inputCount = d->session->GetInputCount();
        d->inputNameStore.reserve(inputCount);
        for (size_t i = 0; i < inputCount; ++i) {
            Ort::AllocatedStringPtr name = d->session->GetInputNameAllocated(i, allocator);
            d->inputNameStore.emplace_back(name.get());
            d->inputNames.append(QString::fromUtf8(name.get()));
            d->inputShapes.append(toShapeVector(
                d->session->GetInputTypeInfo(i).GetTensorTypeAndShapeInfo().GetShape()));
        }

        const size_t outputCount = d->session->GetOutputCount();
        d->outputNameStore.reserve(outputCount);
        for (size_t i = 0; i < outputCount; ++i) {
            Ort::AllocatedStringPtr name = d->session->GetOutputNameAllocated(i, allocator);
            d->outputNameStore.emplace_back(name.get());
            d->outputNames.append(QString::fromUtf8(name.get()));
            d->outputShapes.append(toShapeVector(
                d->session->GetOutputTypeInfo(i).GetTensorTypeAndShapeInfo().GetShape()));
        }

        d->path = modelPath;
        d->requested = requested;
        d->active = active;
        d->fallbackReason = reason;
        d->gpuChecked = false;
        d->loaded = true;
        return true;
    } catch (const Ort::Exception &e) {
        unload();
        if (error) {
            *error = QObject::tr("Could not load %1:\n%2")
                         .arg(QFileInfo(modelPath).fileName(), QString::fromUtf8(e.what()));
        }
        return false;
    } catch (const std::exception &e) {
        unload();
        if (error) {
            *error = QObject::tr("Could not load %1:\n%2")
                         .arg(QFileInfo(modelPath).fileName(), QString::fromUtf8(e.what()));
        }
        return false;
    }
#endif
}

bool OnnxSession::run(const QVector<NamedTensor> &inputs, const QStringList &wantedOutputs,
                      QVector<Tensor> *outputs, QString *error)
{
#ifndef HAVE_ONNXRUNTIME
    Q_UNUSED(inputs);
    Q_UNUSED(wantedOutputs);
    Q_UNUSED(outputs);
    if (error)
        *error = QObject::tr("This build has no ONNX Runtime.");
    return false;
#else
    if (!d->loaded || !d->session) {
        if (error)
            *error = QObject::tr("No model is loaded.");
        return false;
    }
    if (!outputs) {
        if (error)
            *error = QObject::tr("No output buffer was supplied.");
        return false;
    }
    if (d->active != ExecutionProvider::DirectMl || d->gpuChecked)
        return runSession(*d->session, d->outputNames, inputs, wantedOutputs, outputs, error);

    // The first run on the GPU is checked against the CPU, once. Some GPU
    // drivers fail these graphs outright, and some return wrong numbers with
    // no error at all (MobileSAM's decoder on an Intel Iris Xe with a 2022
    // driver). Either way the session moves to the CPU for good.
    d->gpuChecked = true;
    QVector<Tensor> gpu;
    QString gpuError;
    const bool gpuOk = runSession(*d->session, d->outputNames, inputs, wantedOutputs, &gpu,
                                  &gpuError);

    std::unique_ptr<Ort::Session> cpu;
    QVector<Tensor> reference;
    QString cpuError;
    try {
        ExecutionProvider cpuActive = ExecutionProvider::Cpu;
        QString why;
        cpu = createSession(d->path, ExecutionProvider::Cpu, d->intraOpThreads, &cpuActive, &why,
                            &cpuError);
    } catch (const std::exception &e) {
        cpuError = QString::fromUtf8(e.what());
    }
    if (!cpu || !runSession(*cpu, d->outputNames, inputs, wantedOutputs, &reference, &cpuError)) {
        // Nothing to compare with (the inputs are wrong for the graph, say):
        // report what the GPU did.
        if (gpuOk) {
            *outputs = std::move(gpu);
            return true;
        }
        if (error)
            *error = gpuError;
        return false;
    }
    if (gpuOk && sameResults(gpu, reference)) {
        *outputs = std::move(gpu);
        return true;
    }

    d->session = std::move(cpu);
    d->active = ExecutionProvider::Cpu;
    d->fallbackReason =
        gpuOk ? QObject::tr("DirectML gave different results from the CPU on this GPU")
              : QObject::tr("DirectML failed on this GPU: %1").arg(gpuError.left(300));
    recordDirectMlFailure(d->fallbackReason);
    qWarning("%s runs on the CPU: %s", qPrintable(QFileInfo(d->path).fileName()),
             qPrintable(d->fallbackReason));
    *outputs = std::move(reference);
    return true;
#endif
}
