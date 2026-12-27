#include "gputrials.h"

#include "graphicscards.h"
#include "modelmanager.h"
#include "onnxsession.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>

namespace {

QString groupOf(ExecutionProvider provider)
{
    return QStringLiteral("ai/gpu/") + executionProviderToString(provider);
}

QString stateName(GpuTrial::State state)
{
    switch (state) {
    case GpuTrial::State::Interrupted: return QStringLiteral("running");
    case GpuTrial::State::Works:       return QStringLiteral("works");
    case GpuTrial::State::Slower:      return QStringLiteral("slower");
    case GpuTrial::State::Failed:      return QStringLiteral("failed");
    case GpuTrial::State::NotTried:    break;
    }
    return QString();
}

GpuTrial::State stateOf(const QString &name)
{
    for (GpuTrial::State state : {GpuTrial::State::Interrupted, GpuTrial::State::Works, GpuTrial::State::Slower,
                                  GpuTrial::State::Failed}) {
        if (name == stateName(state))
            return state;
    }
    return GpuTrial::State::NotTried;
}

// Something the size and kind of what the model gets in earnest.
Tensor sampleInput(const QString &name, const QVector<qint64> &declared)
{
    QVector<qint64> shape = declared;
    const bool image = shape.size() == 4 || (shape.size() == 3 && !name.contains(QLatin1String("point")));
    for (int i = 0; i < shape.size(); ++i) {
        if (shape.at(i) > 0)
            continue;
        if (name.contains(QLatin1String("point")))
            shape[i] = i == 0 ? 1 : 2;       // two points, the corners of a box
        else
            shape[i] = image && i >= shape.size() - 2 ? 640 : (image && i == 1 ? 3 : 1);
    }
    qint64 count = 1;
    for (qint64 extent : std::as_const(shape))
        count *= extent;
    std::vector<float> values(static_cast<size_t>(count));
    if (name == QLatin1String("orig_im_size")) {
        const float size[2] = {480.0f, 640.0f};
        for (size_t i = 0; i < values.size(); ++i)
            values[i] = size[i % 2];
    } else if (name == QLatin1String("point_labels")) {
        for (size_t i = 0; i < values.size(); ++i)
            values[i] = float(2 + i % 2);
    } else if (name == QLatin1String("point_coords")) {
        const float corners[4] = {200.0f, 150.0f, 700.0f, 600.0f};
        for (size_t i = 0; i < values.size(); ++i)
            values[i] = corners[i % 4];
    } else if (name != QLatin1String("mask_input") && name != QLatin1String("has_mask_input")) {
        // Waves rather than noise, so that there is something to find; the same every time.
        for (size_t i = 0; i < values.size(); ++i)
            values[i] = float(0.5 + 0.35 * std::sin(double(i) * 0.013) + 0.15 * std::sin(double(i) * 0.00071));
    }
    return Tensor::fromFloats(shape, std::move(values));
}

// A card must be clearly faster to be worth it: each model first builds its programs
// there, which takes seconds.
constexpr double kClearlyFaster = 1.25;
constexpr int kRounds = 5;
// So much slower, and further rounds cannot change the answer: they only take time.
constexpr double kHopelesslySlower = 4.0;

// One run in milliseconds; below zero with `error` set when it failed.
double timed(OnnxSession &session, const QVector<NamedTensor> &inputs, QString *error)
{
    QVector<Tensor> outputs;
    QElapsedTimer timer;
    timer.start();
    return session.run(inputs, {}, &outputs, error) ? double(timer.nsecsElapsed()) / 1e6 : -1.0;
}

} // namespace

GpuTrials &GpuTrials::instance()
{
    static GpuTrials trials;
    return trials;
}

GpuTrial GpuTrials::result(ExecutionProvider provider)
{
    GpuTrial trial;
    if (provider == ExecutionProvider::Cpu)
        return trial;
    QSettings settings;
    settings.beginGroup(groupOf(provider));
    if (settings.value(QStringLiteral("cards")).toString() != GraphicsCards::fingerprint())
        return trial;
    trial.state = stateOf(settings.value(QStringLiteral("state")).toString());
    trial.reason = settings.value(QStringLiteral("reason")).toString();
    trial.processorMs = settings.value(QStringLiteral("processorMs")).toDouble();
    trial.cardMs = settings.value(QStringLiteral("cardMs")).toDouble();
    trial.when = settings.value(QStringLiteral("when")).toDateTime();
    return trial;
}

void GpuTrials::record(ExecutionProvider provider, const GpuTrial &trial)
{
    if (provider == ExecutionProvider::Cpu)
        return;
    QSettings settings;
    settings.beginGroup(groupOf(provider));
    settings.setValue(QStringLiteral("cards"), GraphicsCards::fingerprint());
    settings.setValue(QStringLiteral("state"), stateName(trial.state));
    settings.setValue(QStringLiteral("reason"), trial.reason);
    settings.setValue(QStringLiteral("processorMs"), trial.processorMs);
    settings.setValue(QStringLiteral("cardMs"), trial.cardMs);
    settings.setValue(QStringLiteral("when"), QDateTime::currentDateTime());
}

void GpuTrials::forget(ExecutionProvider provider)
{
    QSettings settings;
    settings.remove(groupOf(provider));
    settings.remove(QStringLiteral("ai/gpu/right"));   // which models were right on it, see OnnxSession
}

QString GpuTrials::describe(ExecutionProvider provider, const GpuTrial &trial)
{
    const QString name = executionProviderDisplayName(provider);
    switch (trial.state) {
    case GpuTrial::State::NotTried:
        return tr("%1: not tried yet.").arg(name);
    case GpuTrial::State::Interrupted:
        return tr("%1: the last trial did not come to its end, as if the program or the computer had stopped. Models run on "
                  "the processor.").arg(name);
    case GpuTrial::State::Works:
        return tr("%1: works, %2 times as fast as the processor.")
            .arg(name, QString::number(trial.processorMs / std::max(0.001, trial.cardMs), 'f', 1));
    case GpuTrial::State::Slower:
        return tr("%1: works, but is not clearly faster than the processor, which automatic choice prefers then.").arg(name);
    case GpuTrial::State::Failed:
        return tr("%1: cannot be used. %2").arg(name, trial.reason);
    }
    return QString();
}

void GpuTrials::setCommand(const QString &program, const QStringList &arguments, int limitMs)
{
    m_program = program;
    m_arguments = arguments;
    m_limitMs = limitMs;
}

void GpuTrials::start(ExecutionProvider provider)
{
    if (provider == ExecutionProvider::Cpu || m_program.isEmpty() || m_waiting.contains(provider)
        || (m_process && m_running == provider))
        return;
    m_waiting.append(provider);
    next();
}

void GpuTrials::startWhereWanted()
{
    if (!GraphicsCards::risk().isEmpty())
        return;
    for (ExecutionProvider provider : OnnxSession::availableProviders()) {
        if (provider != ExecutionProvider::Cpu && result(provider).state == GpuTrial::State::NotTried)
            start(provider);
    }
}

void GpuTrials::next()
{
    if (m_process || m_waiting.isEmpty())
        return;
    m_running = m_waiting.takeFirst();
    m_before = result(m_running);
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, &GpuTrials::giveUp, Qt::UniqueConnection);
    // Written first: if the computer goes down with it, it is not tried again by itself.
    GpuTrial begun;
    begun.state = GpuTrial::State::Interrupted;
    record(m_running, begun);
    QSettings().sync();

    m_process = new QProcess(this);
    m_process->setProgram(m_program);
    m_process->setArguments(m_arguments + QStringList{QStringLiteral("--try-gpu"), executionProviderToString(m_running)});
    m_process->setStandardErrorFile(QProcess::nullDevice());
    connect(m_process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        done(fromOutput(m_process->readAllStandardOutput(), status == QProcess::CrashExit || code != 0));
    });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            GpuTrial trial;
            trial.state = GpuTrial::State::Failed;
            trial.reason = tr("The trial could not be started: %1").arg(m_process->errorString());
            done(trial);
        }
    });
    QTimer::singleShot(m_limitMs, m_process, [this, process = m_process] {
        // A process that has ended is deleted only once the event loop comes back to where it was,
        // and while a large dataset is opened it does not for minutes.
        if (m_process != process)
            return;
        process->disconnect(this);
        process->kill();
        process->waitForFinished(2000);
        GpuTrial trial;
        trial.state = GpuTrial::State::Failed;
        trial.reason = tr("It did not answer within %1 seconds.").arg(m_limitMs / 1000);
        done(trial);
    });
    emit started(m_running);
    m_process->start();
}

void GpuTrials::giveUp()
{
    m_waiting.clear();
    if (!m_process)
        return;
    m_process->disconnect(this);
    m_process->kill();
    m_process->waitForFinished(2000);
    delete std::exchange(m_process, nullptr);
    // After it, not before: only if this goes well was nothing wrong with the card.
    if (m_before.state == GpuTrial::State::NotTried)
        forget(m_running);
    else
        record(m_running, m_before);
    QSettings().sync();
}

void GpuTrials::done(const GpuTrial &trial)
{
    const ExecutionProvider provider = m_running;
    record(provider, trial);
    m_process->disconnect(this);
    m_process->deleteLater();
    m_process = nullptr;
    emit finished(provider);
    next();
}

GpuTrial GpuTrials::fromOutput(const QByteArray &output, bool crashed)
{
    GpuTrial trial;
    trial.state = GpuTrial::State::Failed;
    // Libraries print lines of their own; ours is the last one that is JSON.
    QJsonObject told;
    const QList<QByteArray> lines = output.split('\n');
    for (const QByteArray &line : lines) {
        const QJsonObject object = QJsonDocument::fromJson(line.trimmed()).object();
        if (object.contains(QLatin1String("works")))
            told = object;
    }
    if (told.isEmpty()) {
        trial.reason = crashed ? tr("The graphics driver ended the program that tried it. A newer driver may help.")
                               : tr("The trial ended without a result.");
        return trial;
    }
    trial.reason = told.value(QLatin1String("reason")).toString();
    trial.processorMs = told.value(QLatin1String("processor_ms")).toDouble();
    trial.cardMs = told.value(QLatin1String("card_ms")).toDouble();
    if (told.value(QLatin1String("works")).toBool())
        trial.state = trial.cardMs * kClearlyFaster > trial.processorMs ? GpuTrial::State::Slower : GpuTrial::State::Works;
    return trial;
}

int GpuTrials::run(ExecutionProvider provider)
{
    QJsonObject told{{QStringLiteral("works"), false}};
    const auto tell = [&told](const QString &reason) {
        if (!reason.isEmpty())
            told.insert(QStringLiteral("reason"), reason);
        std::printf("%s\n", QJsonDocument(told).toJson(QJsonDocument::Compact).constData());
        std::fflush(stdout);
        return 0;
    };

    // What it is doing, for whoever runs this by hand: a trial that is cut off then shows
    // where. The answer alone goes to the standard output.
    QElapsedTimer sinceStart;
    sinceStart.start();
    const auto progress = [&sinceStart](const QString &id, const QString &what) {
        std::fprintf(stderr, "%7.1f s  %s: %s\n", double(sinceStart.elapsed()) / 1000.0, qPrintable(id), qPrintable(what));
        std::fflush(stderr);
    };

    // Whatever was right before is found out anew.
    QSettings().remove(QStringLiteral("ai/gpu/right"));
    double processor = 0.0, card = 0.0;
    int tried = 0;
    // From small to large, so that a bad driver is found out early.
    const ModelManager &manager = ModelManager::instance();
    const QString detector = !manager.pathHere(QStringLiteral("yolov8n")).isEmpty() ? QStringLiteral("yolov8n") : QStringLiteral("dfine-s");
    for (const QString &id : {QStringLiteral("ppocrv5-text-finder"), QStringLiteral("mobile-sam-decoder"), detector,
                              QStringLiteral("mobile-sam-encoder")}) {
        const QString path = manager.pathHere(id);
        if (path.isEmpty())
            continue;
        QString error;
        OnnxSession onCard, onProcessor;
        if (!onProcessor.load(path, ExecutionProvider::Cpu, &error))
            continue;   // the model's fault, not the card's
        progress(id, QStringLiteral("loading it onto the card"));
        if (!onCard.load(path, provider, &error))
            return tell(error);
        if (onCard.activeProvider() != provider)
            return tell(onCard.fallbackReason());
        QVector<NamedTensor> inputs;
        const QStringList names = onProcessor.inputNames();
        const QVector<QVector<qint64>> shapes = onProcessor.inputShapes();
        for (int i = 0; i < names.size(); ++i)
            inputs.append({names.at(i), sampleInput(names.at(i), shapes.at(i))});
        if (timed(onProcessor, inputs, &error) < 0.0)
            continue;
        progress(id, QStringLiteral("first run on the card"));
        // The first run on the card is compared with the processor's.
        if (timed(onCard, inputs, &error) < 0.0)
            return tell(error);
        if (onCard.activeProvider() != provider)
            return tell(onCard.fallbackReason());
        // By turns, and the best of each: a laptop's processor is half as fast at one
        // moment as at the next, and what is found out here is kept.
        double bestOnProcessor = 0.0, bestOnCard = 0.0;
        for (int round = 0; round < kRounds; ++round) {
            const double a = timed(onProcessor, inputs, &error);
            const double b = timed(onCard, inputs, &error);
            if (a < 0.0 || b < 0.0)
                return tell(error);
            bestOnProcessor = round == 0 ? a : std::min(bestOnProcessor, a);
            bestOnCard = round == 0 ? b : std::min(bestOnCard, b);
            if (round > 0 && bestOnCard > kHopelesslySlower * bestOnProcessor)
                break;
        }
        progress(id, QStringLiteral("%1 ms on the card, %2 ms on the processor")
                         .arg(bestOnCard, 0, 'f', 1).arg(bestOnProcessor, 0, 'f', 1));
        processor += bestOnProcessor;
        card += bestOnCard;
        ++tried;
    }
    if (tried == 0)
        return tell(tr("There is no model to try it with."));
    told.insert(QStringLiteral("works"), true);
    told.insert(QStringLiteral("processor_ms"), processor);
    told.insert(QStringLiteral("card_ms"), card);
    told.insert(QStringLiteral("models"), tried);
    return tell(QString());
}
