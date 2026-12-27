#ifndef ONNXSESSION_H
#define ONNXSESSION_H

#include "inferencetypes.h"
#include "tensor.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>

// A loaded ONNX graph, ready to be run.
//
// ONNX Runtime's headers are kept behind a pimpl on purpose: they are large,
// they are only present when the build found the SDK, and letting them into the
// public header would force every translation unit that mentions a segmenter to
// find them too. The API below stays the same whether or not the build has ORT —
// without it, load() simply fails with an explanation.
//
// Not thread-safe. ORT sessions themselves are, but the cached name buffers here
// are not, and the engines each own their session anyway.
class OnnxSession
{
public:
    OnnxSession();
    ~OnnxSession();

    OnnxSession(const OnnxSession &) = delete;
    OnnxSession &operator=(const OnnxSession &) = delete;

    // Loads `modelPath`, asking for `requested` and quietly falling back to CPU
    // if that provider is not in the runtime. Check activeProvider() to find out
    // what was actually used. Reloading a session that is already on this exact
    // path with this exact provider is a no-op.
    bool load(const QString &modelPath, ExecutionProvider requested, QString *error);
    void unload();

    // What this copy of the program can run models on: the processor, and then the
    // graphics parts of ONNX Runtime that lie in its folder gpu/, the faster one
    // first. Whether the computer has the card for it shows only when a model is
    // loaded.
    static QList<ExecutionProvider> availableProviders();
    // ONNX Runtime and its parts report their use to Microsoft unless told not to before
    // they start. PicAnnotate tells nobody anything. main() calls this first of all, and
    // so does whatever starts ONNX Runtime.
    static void forbidTelemetry();

    // The library of that part; empty when there is none.
    // Whether a part that goes through the graphics driver was loaded. Some drivers crash when they
    // are unloaded at the end of a program.
    static bool loadedADriver();
    static QString partPath(ExecutionProvider provider);

    bool isLoaded() const;
    QString modelPath() const;
    ExecutionProvider activeProvider() const;

    // Why activeProvider() is the CPU although a card was asked for: an
    // integer-quantised model, a card that could not be used, or one that failed or
    // disagreed with the CPU on its first run. Empty otherwise.
    //
    // This class does as it is told. Whether a card may be touched at all is
    // decided before, by ModelManager and GpuTrials.
    QString fallbackReason() const;

    QStringList inputNames() const;
    QStringList outputNames() const;

    // Declared input shapes, with -1 for dimensions the graph leaves dynamic.
    // The engines use these to tell a 1024x1024 SAM encoder from a 640x640 one
    // instead of assuming.
    QVector<QVector<qint64>> inputShapes() const;
    QVector<QVector<qint64>> outputShapes() const;

    // Runs the graph. `outputs` comes back in the order `wantedOutputs` asked
    // for; passing an empty list fetches every output in graph order.
    //
    // Returns false rather than throwing: ORT signals everything with C++
    // exceptions, and a throw crossing a Qt slot boundary terminates the app.
    bool run(const QVector<NamedTensor> &inputs, const QStringList &wantedOutputs,
             QVector<Tensor> *outputs, QString *error);

    // A change to make to the model in memory before it is loaded, see OnnxPatch. Set
    // before load(); an empty one is none.
    using Patch = std::function<QByteArray(const QByteArray &model, QString *error)>;
    void setPatch(const Patch &patch);

    // Whether two runs of one graph agree: same outputs and shapes, integers equal,
    // floats within 2% of each output's own range. GPU kernels reorder sums and use
    // faster maths, which moves results by far less than that; wrong results are
    // off by about the whole range.
    // `difference` says how far off they are when they do not agree.
    static bool sameResults(const QVector<Tensor> &a, const QVector<Tensor> &b, QString *difference = nullptr);
    // For encoders, whose outputs are millions of numbers that another network reads: a few
    // that are off do not matter there, and in half precision a few always are. Each output
    // may be off by `limit` as a whole, as a part of its length.
    static bool closeOverall(const QVector<Tensor> &a, const QVector<Tensor> &b, double limit = 0.06);
    // How the first run on a card is compared with the processor's: sameResults() unless
    // something else is set, before load().
    using Comparison = std::function<bool(const QVector<Tensor> &card, const QVector<Tensor> &processor)>;
    void setComparison(const Comparison &comparison);
    // The same for detectors that give a list of candidates, `logits` [1, N, classes] and
    // `boxes` [1, N, 4]: their order hangs on the last digits of scores that are nearly
    // equal, so it is what they found that has to agree and not the order.
    static bool sameObjects(const Tensor &logitsA, const Tensor &boxesA, const Tensor &logitsB, const Tensor &boxesB);

    // Number of threads used for CPU inference. 0 lets ORT decide. Set before
    // load(); changing it afterwards has no effect until the next load.
    void setIntraOpThreads(int threads);
    int intraOpThreads() const;

private:
    struct Private;
    std::unique_ptr<Private> d;
};

#endif // ONNXSESSION_H
