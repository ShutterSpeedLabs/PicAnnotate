#include "onnxsession.h"

#include "bundledmodels.h"
#include "cudasetup.h"
#include "graphicscards.h"
#include "modelmanager.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLibrary>

#include <atomic>
#include <QMutex>
#include <QObject>
#include <QSettings>

#ifdef HAVE_ONNXRUNTIME
#include <onnxruntime_cxx_api.h>
#endif

// After ONNX Runtime, which has some of the same names.
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

#ifdef HAVE_ONNXRUNTIME

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace {

// One environment per process. ORT requires it to outlive every session it
// created, and creating a second one per model wastes its thread pools.
Ort::Env &ortEnv()
{
    // Its warnings are about how a model file could be tidier.
    static Ort::Env env = [] {
        OnnxSession::forbidTelemetry();
        Ort::Env made(ORT_LOGGING_LEVEL_ERROR, "PicAnnotate");
        made.DisableTelemetryEvents();   // what Windows itself collects heeds only this
        return made;
    }();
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

// What ONNX Runtime calls the part for `provider`. The name of its own is given when
// the library is registered.
bool isPartFor(ExecutionProvider provider, const char *epName)
{
    const QString name = QString::fromUtf8(epName);
    return name.contains(provider == ExecutionProvider::Cuda ? QLatin1String("cuda") : QLatin1String("webgpu"),
                         Qt::CaseInsensitive);
}

// CUDA's part needs NVIDIA's libraries, which may lie beside it. Loading them first
// spares the user a search path. In any order: whatever still lacks another one is
// tried again.
void loadLibrariesBeside(const QString &part)
{
    const QFileInfo info(part);
    // From an installed CUDA, where the part was fetched for that.
    QStringList waiting = CudaSetup::borrowed(info.path());
    const QFileInfoList files = info.dir().entryInfoList(QDir::Files);
    for (const QFileInfo &file : files) {
        if (file != info && QLibrary::isLibrary(file.fileName()))
            waiting.append(file.absoluteFilePath());
    }
    for (bool more = true; more && !waiting.isEmpty();) {
        more = waiting.removeIf([](const QString &path) {
            QLibrary library(path);
            library.setLoadHints(QLibrary::ExportExternalSymbolsHint);
            return library.load();   // stays loaded for as long as the program runs
        }) > 0;
    }
}

// The devices of `provider`, after loading its part of ONNX Runtime once. Empty with
std::atomic<bool> aDriver{false};

// `why` set when there is none.
std::vector<Ort::ConstEpDevice> devicesOf(ExecutionProvider provider, QString *why)
{
    static QMutex mutex;
    static QHash<int, QString> registered;   // why not; empty where it went well
    const QMutexLocker locker(&mutex);
    if (!registered.contains(int(provider))) {
        const QString part = OnnxSession::partPath(provider);
        if (part.isEmpty()) {
            // Not for ever: CudaSetup may fetch it.
            *why = QObject::tr("this copy of PicAnnotate has no part for it");
            return {};
        }
        QString failure;
        if (provider == ExecutionProvider::Cuda)
            loadLibrariesBeside(part);
        try {
            ortEnv().RegisterExecutionProviderLibrary(executionProviderToString(provider).toUtf8().constData(),
                                                      toOrtPath(QDir::toNativeSeparators(part)));
        } catch (const Ort::Exception &e) {
            failure = QString::fromUtf8(e.what()).section(QLatin1Char('\n'), 0, 0);
        }
        registered.insert(int(provider), failure);
        aDriver = true;
    }
    *why = registered.value(int(provider));
    std::vector<Ort::ConstEpDevice> found;
    if (!why->isEmpty())
        return found;
    for (const Ort::ConstEpDevice &device : ortEnv().GetEpDevices()) {
        if (isPartFor(provider, device.EpName()) && device.Device().Type() == OrtHardwareDeviceType_GPU)
            found.push_back(device);
    }
    if (found.empty())
        *why = QObject::tr("no graphics card for it was found, or its driver is missing");
    return found;
}

// Adds the requested provider to `options`, returning what was actually
// registered. A missing provider is not an error: the model still runs, just on
// the CPU, and the caller reports that rather than refusing to work.
// `why` says what kept a requested card from being used. `plain` leaves out the wishes
// for how it works: a version that does not know one of them refuses to start.
ExecutionProvider applyProvider(Ort::SessionOptions &options, ExecutionProvider requested, bool plain, QString *why)
{
    if (requested == ExecutionProvider::Cpu)
        return ExecutionProvider::Cpu;
    try {
        const std::vector<Ort::ConstEpDevice> devices = devicesOf(requested, why);
        if (devices.empty())
            return ExecutionProvider::Cpu;
        Ort::KeyValuePairs settings;
        if (plain) {
        } else if (requested == ExecutionProvider::Cuda) {
            // Take memory as it is needed and not in doubling blocks: drafts and
            // training want the same card.
            options.AddConfigEntry("ep.cuda.arena.extend_strategy", "1");   // same as requested
            // The default tries every way to compute each new image size, which
            // takes seconds: too slow for the text reader, whose sizes vary.
            options.AddConfigEntry("ep.cuda.cudnn_conv_algo_search", "HEURISTIC");
        } else {
            // In a laptop with two, not the one that saves power.
            settings.Add("powerPreference", "high-performance");
        }
        // One device: WebGPU takes no more, and CUDA's first is the fastest card.
        options.AppendExecutionProvider_V2(ortEnv(), {devices.front()}, settings);
        return requested;
    } catch (const Ort::Exception &e) {
        *why = QString::fromUtf8(e.what()).section(QLatin1Char('\n'), 0, 0);
    }
    return ExecutionProvider::Cpu;
}

// Of a model, with the weights that are in a file of their own beside it.
qint64 bytesOf(const QString &modelPath)
{
    qint64 bytes = QFileInfo(modelPath).size();
    for (const char *end : {"_data", ".data"})
        bytes += QFileInfo(modelPath + QLatin1String(end)).size();
    return bytes;
}

// A session for `modelPath` on `requested`, or on the CPU when that provider is
// not in this runtime (`active` says which). Throws like Ort::Session does; a
// null result with `error` set means the model bytes could not be read.
std::unique_ptr<Ort::Session> createSession(const QString &modelPath, ExecutionProvider requested,
                                            int intraOpThreads, ExecutionProvider *active,
                                            QString *why, QString *error, const OnnxSession::Patch &patch,
                                            bool plain = false)
{
    Ort::SessionOptions options;
    options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    if (intraOpThreads > 0)
        options.SetIntraOpNumThreads(intraOpThreads);
    if (bytesOf(modelPath) > 250LL * 1000 * 1000) {
        // Memory that was used once is kept for the next time, which makes small models
        // faster. A large one gains nothing by it and holds on to gigabytes: SAM 3's light
        // encoder takes 5.7 GB so instead of 10.4, and 0.6 instead of 10.6 between two
        // images (tests/heavy/arena.py).
        options.DisableCpuMemArena();
    }
    *active = applyProvider(options, requested, plain, why);

    if (BundledModels::isEmbedded(modelPath)) {
        // Built into the executable: ONNX Runtime parses it from memory.
        const QByteArray bytes = BundledModels::bytes(modelPath, error);
        if (bytes.isEmpty())
            return nullptr;
        return std::make_unique<Ort::Session>(ortEnv(), bytes.constData(), size_t(bytes.size()),
                                              options);
    }
    if (patch) {
        QFile file(modelPath);
        const uchar *content = file.open(QIODevice::ReadOnly) ? file.map(0, file.size()) : nullptr;
        if (!content) {
            *error = QObject::tr("%1 could not be read.").arg(modelPath);
            return nullptr;
        }
        const QByteArray changed =
            patch(QByteArray::fromRawData(reinterpret_cast<const char *>(content), qsizetype(file.size())), error);
        if (changed.isEmpty())
            return nullptr;
        return std::make_unique<Ort::Session>(ortEnv(), changed.constData(), size_t(changed.size()), options);
    }
    const OrtPathString nativePath = toOrtPath(modelPath);
    return std::make_unique<Ort::Session>(ortEnv(), nativePath.c_str(), options);
}

// True when the graph uses ONNX's integer-quantised operators. They are made for the
// CPU, and some graphics drivers end the process over them.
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

// Where it is kept that this file gave the right results on this card with this driver.
// The comparison takes as long as the processor does, a minute and 8 GB for SAM 3, and has
// the same answer every time.
QString rightOnCardKey(const QString &path, ExecutionProvider provider)
{
    const QStringList what{ModelManager::fileStamp(path), executionProviderToString(provider), GraphicsCards::fingerprint(),
                           QString::fromLatin1(OrtGetApiBase()->GetVersionString()), QCoreApplication::applicationVersion()};
    return QStringLiteral("ai/gpu/right/")
           + QString::fromLatin1(QCryptographicHash::hash(what.join(QLatin1Char('\n')).toUtf8(), QCryptographicHash::Sha1).toHex().left(20));
}

// One Run() of `session`, outputs copied out as Tensors. An empty wanted-list
// means every output in `defaultOutputs`.
bool runSession(Ort::Session &session, const QStringList &defaultOutputs,
                const QVector<NamedTensor> &inputs, const QStringList &wantedOutputs,
                QVector<Tensor> *outputs, QString *error, bool givesBack = false)
{
    outputs->clear();

    try {
        const Ort::MemoryInfo memoryInfo =
            Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

        std::vector<std::string> inputNameStore;
        std::vector<const char *> inputNamePtrs;
        std::vector<Ort::Value> inputValues;
        // Yes and no: whole numbers here, one byte each where a graph wants them so.
        std::vector<std::unique_ptr<bool[]>> flags;
        const auto wantsFlags = [&session](const QString &name) {
            Ort::AllocatorWithDefaultOptions allocator;
            for (size_t i = 0; i < session.GetInputCount(); ++i) {
                if (name == QString::fromUtf8(session.GetInputNameAllocated(i, allocator).get()))
                    return session.GetInputTypeInfo(i).GetTensorTypeAndShapeInfo().GetElementType() == ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL;
            }
            return false;
        };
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
                if (wantsFlags(named.name)) {
                    flags.push_back(std::make_unique<bool[]>(t.i64.size()));
                    std::transform(t.i64.begin(), t.i64.end(), flags.back().get(), [](qint64 v) { return v != 0; });
                    inputValues.push_back(Ort::Value::CreateTensor<bool>(memoryInfo, flags.back().get(), t.i64.size(), shape.data(),
                                                                         shape.size()));
                    break;
                }
                inputValues.push_back(Ort::Value::CreateTensor<int64_t>(
                    memoryInfo, reinterpret_cast<int64_t *>(const_cast<qint64 *>(t.i64.data())),
                    t.i64.size(), shape.data(), shape.size()));
                break;
            case Tensor::Type::Float16:
                inputValues.push_back(Ort::Value::CreateTensor<Ort::Float16_t>(
                    memoryInfo, reinterpret_cast<Ort::Float16_t *>(const_cast<quint16 *>(t.f16.data())),
                    t.f16.size(), shape.data(), shape.size()));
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

        // A run option that this part of ONNX Runtime does not know would only fail the run.
        static std::atomic<bool> canGiveBack{!qEnvironmentVariableIsSet("PICANNOTATE_TEST_KEEP_MEMORY")};
        Ort::RunOptions how;
        if (givesBack && canGiveBack)
            how.AddConfigEntry("memory.enable_memory_arena_shrinkage", "gpu:0");
        const auto run = [&](const Ort::RunOptions &options) {
            return session.Run(options, inputNamePtrs.data(), inputValues.data(),
                               inputValues.size(), outputNamePtrs.data(), outputNamePtrs.size());
        };
        std::vector<Ort::Value> results;
        try {
            results = run(how);
        } catch (const Ort::Exception &e) {
            if (!givesBack || !canGiveBack)
                throw;
            qWarning("The card's memory is not given back: %s", e.what());
            canGiveBack = false;
            results = run(Ort::RunOptions());
        }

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
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: {
                const auto *data = reinterpret_cast<const quint16 *>(value.GetTensorData<Ort::Float16_t>());
                tensor.type = Tensor::Type::Float16;
                tensor.f16.assign(data, data + count);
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
    Patch patch;
    Comparison comparison;
    bool loaded = false;
    QVector<QVector<qint64>> lastSizes;     // of the inputs of the last run
    // The card's first run has been compared with the CPU's (see run()).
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

bool OnnxSession::sameResults(const QVector<Tensor> &a, const QVector<Tensor> &b, QString *difference)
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
        double squares = 0.0, offSquares = 0.0;
        for (size_t k = 0; k < y.f32.size(); ++k) {
            // Some graphs fill what they do not use with minus infinity (Grounding DINO).
            // Counted into the range it would let every result pass.
            if (!std::isfinite(x.f32[k]) || !std::isfinite(y.f32[k])) {
                if (x.f32[k] == y.f32[k] || (std::isnan(x.f32[k]) && std::isnan(y.f32[k])))
                    continue;
                return false;
            }
            range = std::max(range, double(std::fabs(y.f32[k])));
            worst = std::max(worst, double(std::fabs(x.f32[k] - y.f32[k])));
            squares += double(y.f32[k]) * y.f32[k];
            offSquares += std::pow(double(x.f32[k]) - y.f32[k], 2);
        }
        if (std::isnan(worst) || worst > 0.02 * range + 1e-4) {
            if (difference) {
                *difference = QStringLiteral("output %1 by up to %2% of its range, by %3% on the whole")
                                  .arg(i + 1).arg(100.0 * worst / std::max(range, 1e-9), 0, 'g', 3)
                                  .arg(100.0 * std::sqrt(offSquares / std::max(squares, 1e-18)), 0, 'g', 3);
            }
            return false;
        }
    }
    return true;
}

bool OnnxSession::sameObjects(const Tensor &logitsA, const Tensor &boxesA, const Tensor &logitsB, const Tensor &boxesB)
{
    if (logitsA.rank() != 3 || logitsA.shape != logitsB.shape || boxesA.shape != boxesB.shape || boxesA.rank() != 3
        || boxesA.dim(1) != logitsA.dim(1) || boxesA.dim(2) != 4 || !logitsA.isValid() || !logitsB.isValid()
        || !boxesA.isValid() || !boxesB.isValid())
        return false;
    const int count = int(logitsA.dim(1)), classes = int(logitsA.dim(2));
    const auto chance = [](float logit) { return 1.0f / (1.0f + std::exp(-logit)); };   // 0 for minus infinity
    // The surest candidates of one side, the surest first.
    struct Candidate { int index; float score; };
    const auto surest = [&](const Tensor &logits) {
        std::vector<Candidate> all;
        for (int i = 0; i < count; ++i) {
            const float *row = logits.f32.data() + size_t(i) * classes;
            float best = 0.0f;
            for (int c = 0; c < classes; ++c) {
                const float score = chance(row[c]);
                if (std::isnan(score))
                    return std::vector<Candidate>();
                best = std::max(best, score);
            }
            all.push_back({i, best});
        }
        std::sort(all.begin(), all.end(), [](const Candidate &x, const Candidate &y) { return x.score > y.score; });
        return all;
    };
    const std::vector<Candidate> a = surest(logitsA), b = surest(logitsB);
    if (a.empty() || b.empty())
        return false;   // something was not a number
    // Whether the other side has the same thing in the same place, wherever in its list.
    const auto isThere = [&](int one, const Tensor &logits, const Tensor &boxes, const Tensor &otherLogits, const Tensor &otherBoxes) {
        const float *row = logits.f32.data() + size_t(one) * classes, *box = boxes.f32.data() + size_t(one) * 4;
        for (int i = 0; i < count; ++i) {
            const float *otherRow = otherLogits.f32.data() + size_t(i) * classes, *otherBox = otherBoxes.f32.data() + size_t(i) * 4;
            bool same = true;
            for (int k = 0; same && k < 4; ++k)
                same = std::fabs(box[k] - otherBox[k]) <= 0.02f;      // parts of the image
            for (int c = 0; same && c < classes; ++c)
                same = std::fabs(chance(row[c]) - chance(otherRow[c])) <= 0.1f;
            if (same)
                return true;
        }
        return false;
    };
    // All that a user would see, or the five surest where there is nothing to see. One of
    // ten may differ: a candidate at the edge of the list can fall off it.
    const auto agrees = [&](const std::vector<Candidate> &list, const Tensor &logits, const Tensor &boxes, const Tensor &otherLogits,
                            const Tensor &otherBoxes) {
        int looked = 0, missing = 0;
        for (const Candidate &one : list) {
            if (looked >= 100 || (looked >= 5 && one.score < 0.3f))
                break;
            ++looked;
            const bool there = isThere(one.index, logits, boxes, otherLogits, otherBoxes);
            if (!there && looked == 1 && one.score >= 0.3f)
                return false;   // the surest of all has to be there
            missing += there ? 0 : 1;
        }
        return missing <= std::max(1, looked / 10);
    };
    return agrees(a, logitsA, boxesA, logitsB, boxesB) && agrees(b, logitsB, boxesB, logitsA, boxesA);
}

OnnxSession::OnnxSession()
    : d(std::make_unique<Private>())
{
}

OnnxSession::~OnnxSession() = default;

void OnnxSession::forbidTelemetry()
{
    qputenv("ORT_DISABLE_TELEMETRY", "1");
#ifdef Q_OS_WIN
    // Libraries built with another compiler may keep a list of their own; this is the
    // system's.
    SetEnvironmentVariableW(L"ORT_DISABLE_TELEMETRY", L"1");
#endif
}

bool OnnxSession::loadedADriver() { return aDriver; }

QString OnnxSession::partPath(ExecutionProvider provider)
{
    if (provider == ExecutionProvider::Cpu)
        return QString();
    const QString name = provider == ExecutionProvider::Cuda ? QStringLiteral("cuda") : QStringLiteral("webgpu");
#if defined(Q_OS_WIN)
    const QString file = QStringLiteral("onnxruntime_providers_%1.dll").arg(name);
#elif defined(Q_OS_MACOS)
    const QString file = QStringLiteral("libonnxruntime_providers_%1.dylib").arg(name);
#else
    const QString file = QStringLiteral("libonnxruntime_providers_%1.so").arg(name);
#endif
    const QString program = QCoreApplication::applicationDirPath();
    // Where a developer has it; beside the program; in a Mac's bundle; or what CudaSetup
    // fetched.
    for (const QString &folder : {qEnvironmentVariable("PICANNOTATE_GPU_DIR"), program + QStringLiteral("/gpu"),
                                  program + QStringLiteral("/../Frameworks/gpu"),
                                  QFileInfo(CudaSetup::folder()).path()}) {
        const QString path = folder + QLatin1Char('/') + name + QLatin1Char('/') + file;
        if (!folder.isEmpty() && QFileInfo::exists(path) && CudaSetup::isWhole(folder + QLatin1Char('/') + name))
            return QFileInfo(path).absoluteFilePath();
    }
    return QString();
}

QList<ExecutionProvider> OnnxSession::availableProviders()
{
    QList<ExecutionProvider> providers{ExecutionProvider::Cpu};
#ifdef HAVE_ONNXRUNTIME
    // The faster one first.
    for (ExecutionProvider provider : {ExecutionProvider::Cuda, ExecutionProvider::WebGpu}) {
        if (!partPath(provider).isEmpty())
            providers << provider;
    }
#endif
    return providers;
}

bool OnnxSession::isLoaded() const
{
    return d->loaded;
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

void OnnxSession::setPatch(const Patch &patch)
{
    d->patch = patch;
}

void OnnxSession::setComparison(const Comparison &comparison)
{
    d->comparison = comparison;
}

bool OnnxSession::closeOverall(const QVector<Tensor> &a, const QVector<Tensor> &b, double limit)
{
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i) {
        const Tensor &x = a.at(i), &y = b.at(i);
        if (x.shape != y.shape || x.f32.size() != y.f32.size() || x.i64 != y.i64)
            return false;
        double off = 0.0, all = 0.0;
        for (size_t k = 0; k < y.f32.size(); ++k) {
            off += std::pow(double(x.f32[k]) - double(y.f32[k]), 2);
            all += double(y.f32[k]) * double(y.f32[k]);
        }
        if (!(std::sqrt(off) <= limit * std::sqrt(all) + 1e-6))   // not a number is not close
            return false;
    }
    return true;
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
            reason = QObject::tr("integer-quantised models are made for the processor");
        }
        ExecutionProvider active = ExecutionProvider::Cpu;
        QString readError;
        try {
            d->session = createSession(modelPath, effective, d->intraOpThreads, &active, &reason, &readError, d->patch);
        } catch (const Ort::Exception &e) {
            if (effective == ExecutionProvider::Cpu)
                throw;
            // Without the wishes, in case one of them was the reason.
            try {
                d->session = createSession(modelPath, effective, d->intraOpThreads, &active, &reason, &readError, d->patch, true);
                qWarning("%s was started without options: %s", qPrintable(executionProviderDisplayName(effective)), e.what());
            } catch (const Ort::Exception &) {
                d->session.reset();
            }
            // Else, most likely, the card's memory is taken, by a training run or a chat model.
            if (!d->session) {
                reason = QObject::tr("the graphics card could not take the model: %1")
                             .arg(QString::fromUtf8(e.what()).section(QLatin1Char('\n'), 0, 0));
                qWarning("%s", qPrintable(reason));
                d->session = createSession(modelPath, ExecutionProvider::Cpu, d->intraOpThreads, &active, &reason,
                                           &readError, d->patch);
            }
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
    // CUDA keeps the memory of a run for the next one. Where the sizes change from run to run, as
    // in what SAM remembers of a video, each new size gets blocks of its own while the old ones
    // stay: one object filled a card of 8 GB. So they are given back after a run of another size.
    QVector<QVector<qint64>> sizes;
    for (const NamedTensor &input : inputs)
        sizes.append(input.tensor.shape);
    const bool givesBack = d->active == ExecutionProvider::Cuda && sizes != d->lastSizes;
    d->lastSizes = sizes;
    if (d->active == ExecutionProvider::Cpu || d->gpuChecked)
        return runSession(*d->session, d->outputNames, inputs, wantedOutputs, outputs, error, givesBack);

    // Known from an earlier time. If it fails now all the same, it is looked into below.
    const QString known = rightOnCardKey(d->path, d->active);
    if (QSettings().value(known).toBool() && runSession(*d->session, d->outputNames, inputs, wantedOutputs, outputs, error, givesBack)) {
        d->gpuChecked = true;
        return true;
    }

    // The first run on the card is checked against the CPU, once for each model.
    // Some drivers fail these graphs outright, and some return wrong numbers with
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
                            &cpuError, d->patch);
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
    const QStringList names = wantedOutputs.isEmpty() ? d->outputNames : wantedOutputs;
    const int logits = int(names.indexOf(QLatin1String("logits"))), boxes = int(names.indexOf(QLatin1String("pred_boxes")));
    QString difference;
    const bool findsObjects = names.size() == 2 && logits >= 0 && boxes >= 0 && gpu.size() == 2 && reference.size() == 2;
    if (gpuOk && (d->comparison ? d->comparison(gpu, reference)
                  : findsObjects ? sameObjects(gpu.at(logits), gpu.at(boxes), reference.at(logits), reference.at(boxes))
                               : sameResults(gpu, reference, &difference))) {
        *outputs = std::move(gpu);
        QSettings().setValue(known, true);
        return true;
    }
    QSettings().remove(known);

    d->session = std::move(cpu);
    d->active = ExecutionProvider::Cpu;
    d->fallbackReason =
        gpuOk ? QObject::tr("the graphics card gave other results than the processor")
                    + (difference.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(difference))
              : QObject::tr("the graphics card failed: %1").arg(gpuError.left(300));
    qWarning("%s runs on the CPU: %s", qPrintable(QFileInfo(d->path).fileName()),
             qPrintable(d->fallbackReason));
    *outputs = std::move(reference);
    return true;
#endif
}
