#include "trainrun.h"

#include "pythonfinder.h"

#include "../remote/remotedisk.h"
#include "../core/activity.h"
#include "../remote/remotetraining.h"
#include "../remote/workplace.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <cerrno>
#include <signal.h>
#endif

namespace {

const char kPythonKey[] = "training/python";
const char kDetectorPythonKey[] = "training/detectorPython";
const char kRunFile[] = "train_run.json";
const char kLogFile[] = "train_log.txt";
const char kErrorFile[] = "train_errors.txt";
const char kStopFile[] = "STOP";
constexpr int kLogKept = 60000;

bool isRunning(qint64 pid)
{
    if (pid <= 0)
        return false;
#ifdef Q_OS_WIN
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!process)
        return false;
    DWORD code = 0;
    const bool running = GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
    CloseHandle(process);
    return running;
#else
    return ::kill(pid_t(pid), 0) == 0 || errno == EPERM;
#endif
}

void endProcess(qint64 pid)
{
#ifdef Q_OS_WIN
    if (HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, DWORD(pid))) {
        TerminateProcess(process, 1);
        CloseHandle(process);
    }
#else
    ::kill(pid_t(pid), SIGTERM);
#endif
}

QString tailOf(const QString &path, qint64 most)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    if (file.size() > most)
        file.seek(file.size() - most);
    return QString::fromUtf8(file.readAll());
}

} // namespace

TrainRun::TrainRun(QObject *parent)
    : QObject(parent)
    , m_timer(new QTimer(this))
{
    m_timer->setInterval(1000);
    connect(m_timer, &QTimer::timeout, this, &TrainRun::look);
}

TrainRun::~TrainRun()
{
    if (!m_output.isEmpty())
        Activity::say(QStringLiteral("training ") + m_output, QString());
}

QString TrainRun::computerOf(const QString &python)
{
    const QString there = QStringLiteral("remote:");
    return python.startsWith(there) ? python.mid(there.size()) : QString();
}

QString TrainRun::place() const
{
    return m_there ? RemoteTraining::recordIn(m_output)[QStringLiteral("computer_name")].toString() : QString();
}

bool TrainRun::isActive() const
{
    return m_state == State::Starting || m_state == State::Training || m_state == State::Scoring
           || m_state == State::Stopping;
}

void TrainRun::setState(State state)
{
    m_state = state;
    if (isActive())
        m_timer->start();
    else
        m_timer->stop();
}

bool TrainRun::start(const Setup &setup, QString *error)
{
    const auto refuse = [error](const QString &why) {
        *error = why;
        return false;
    };
    if (isActive())
        return refuse(tr("A training is at work already."));
    if (RemoteDisk::isRemote(setup.output))
        return refuse(tr("The folder of a training has to be on this computer. It is sent to the other one from here, and the model comes back into it."));
    if (!QFileInfo::exists(setup.script))
        return refuse(tr("There is no training script at %1.").arg(setup.script));
    // One that was begun goes on where it is: what it has learnt lies there.
    const bool goesOn = setup.arguments.contains(QLatin1String("--resume")) || setup.arguments.contains(QLatin1String("--eval-only"));
    const QJsonObject before = goesOn ? RemoteTraining::recordIn(setup.output) : QJsonObject();
    const QString computer = RemoteTraining::isRecord(before) ? before[QStringLiteral("computer")].toString() : computerOf(setup.python);
    if (goesOn && !computer.isEmpty() && !RemoteTraining::isRecord(before))
        return refuse(tr("This one was trained on this computer. Choose \"This computer\" in the bar at the bottom to go on with it."));
    if (setup.python.isEmpty())
        return refuse(tr("Choose the Python with PyTorch in it first."));
    if (!QDir().mkpath(setup.output))
        return refuse(tr("Could not make the folder %1.").arg(setup.output));
    // Another PicAnnotate, or this one before it was closed, may have one there.
    TrainRun other;
    if (other.attach(setup.output) && other.isActive())
        return refuse(tr("A training is at work in this folder already."));

    const QDir output(setup.output);
    QFile::remove(output.filePath(QLatin1String(kStopFile)));
    QFile::remove(output.filePath(QLatin1String(kLogFile)));
    QFile::remove(output.filePath(QLatin1String(kErrorFile)));

    if (!computer.isEmpty()) {
        RemoteTraining::Setup there;
        there.data = QFileInfo(setup.script).absolutePath();
        there.script = QFileInfo(setup.script).fileName();
        there.output = setup.output;
        there.arguments = setup.arguments;
        there.detectors = setup.detectors;
        there.goOn = goesOn;
        follow(setup.output);
        m_there->start(computer, there);
        setState(State::Starting);
        look();
        return true;
    }

    QStringList arguments{QStringLiteral("-u"), setup.script, QStringLiteral("--data"), QFileInfo(setup.script).absolutePath(),
                          QStringLiteral("--output"), output.absolutePath(), QStringLiteral("--progress")};
    arguments += setup.arguments;
    QProcess process;
    process.setProgram(setup.python);
    process.setArguments(arguments);
    process.setWorkingDirectory(QFileInfo(setup.script).absolutePath());
    process.setStandardOutputFile(output.filePath(QLatin1String(kLogFile)));
    process.setStandardErrorFile(output.filePath(QLatin1String(kErrorFile)));
    QProcessEnvironment environment = PythonFinder::environment(setup.python);
    environment.insert(QStringLiteral("TOKENIZERS_PARALLELISM"), QStringLiteral("false"));
    // Leaves fewer gaps in the card's memory when images differ in size.
    environment.insert(QStringLiteral("PYTORCH_CUDA_ALLOC_CONF"), QStringLiteral("expandable_segments:True"));
    // Hugging Face's libraries report their use too, unless told not to.
    environment.insert(QStringLiteral("HF_HUB_DISABLE_TELEMETRY"), QStringLiteral("1"));
    environment.insert(QStringLiteral("DO_NOT_TRACK"), QStringLiteral("1"));
    // What PyTorch cannot do on an Apple chip's graphics yet, the processor does.
    environment.insert(QStringLiteral("PYTORCH_ENABLE_MPS_FALLBACK"), QStringLiteral("1"));
    process.setProcessEnvironment(environment);
    qint64 pid = 0;
    if (!process.startDetached(&pid))
        return refuse(tr("%1 could not be started: %2").arg(setup.python, process.errorString()));

    QFile record(output.filePath(QLatin1String(kRunFile)));
    if (record.open(QIODevice::WriteOnly)) {
        record.write(QJsonDocument(QJsonObject{{"pid", pid},
                                               {"started", QDateTime::currentDateTime().toString(Qt::ISODate)},
                                               {"python", setup.python},
                                               {"arguments", QJsonArray::fromStringList(arguments)}}).toJson());
        record.close();
    }
    return attach(setup.output);
}

bool TrainRun::attach(const QString &output)
{
    QFile record(QDir(output).filePath(QLatin1String(kRunFile)));
    if (!record.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject run = QJsonDocument::fromJson(record.readAll()).object();
    if (RemoteTraining::isRecord(run)) {
        follow(output);
        m_asked = run[QStringLiteral("asked")].toBool() || run[QStringLiteral("stage")].toString() == QLatin1String("stopped");
        m_there->attach(output, run);
        setState(State::Starting);
        look();
        return true;
    }
    forget(output);
    m_pid = run[QStringLiteral("pid")].toInteger();
    m_asked = QFileInfo::exists(QDir(output).filePath(QLatin1String(kStopFile)));
    // The number of a program that ended may belong to another one after a restart of
    // the computer; the log then says nothing new, and it was last written long ago.
    const QFileInfo log(QDir(output).filePath(QLatin1String(kLogFile)));
    const QDateTime started = QDateTime::fromString(run[QStringLiteral("started")].toString(), Qt::ISODate);
    if (started.secsTo(QDateTime::currentDateTime()) > 6 * 3600 && log.lastModified().secsTo(QDateTime::currentDateTime()) > 6 * 3600)
        m_pid = 0;
    setState(State::Starting);
    look();
    return true;
}

void TrainRun::forget(const QString &output)
{
    if (m_there) {
        m_there->disconnect(this);
        m_there->deleteLater();
        m_there = nullptr;
    }
    m_output = QDir(output).absolutePath();
    m_pid = 0;
    m_logRead = 0;
    m_unfinished.clear();
    m_progress = Progress();
    m_error.clear();
    m_log.clear();
    m_latest.clear();
    m_asked = false;
    m_firstSeconds = 0.0;
    m_firstStep = 0;
}

void TrainRun::follow(const QString &output)
{
    forget(output);
    m_there = new RemoteTraining(this);
    connect(m_there, &RemoteTraining::changed, this, &TrainRun::look);
}

void TrainRun::look()
{
    // Asked first, so that its last words are read below.
    const bool running = m_there ? m_there->isRunning() : isRunning(m_pid);
    QFile log(QDir(m_output).filePath(QLatin1String(kLogFile)));
    if (log.open(QIODevice::ReadOnly) && log.seek(m_logRead)) {
        const QByteArray more = log.readAll();
        m_logRead += more.size();
        m_unfinished += more;
        const qsizetype end = m_unfinished.lastIndexOf('\n');
        if (end >= 0) {
            for (const QByteArray &line : m_unfinished.left(end).split('\n'))
                read(QString::fromUtf8(line).trimmed());
            m_unfinished.remove(0, end + 1);
        }
    }

    const QString errors = tailOf(QDir(m_output).filePath(QLatin1String(kErrorFile)), 6000);
    const QStringList rows = errors.split(QRegularExpression(QStringLiteral("[\\r\\n]+")), Qt::SkipEmptyParts);
    m_latest = rows.isEmpty() ? QString() : rows.last().trimmed();
    if (m_there && !m_there->status().isEmpty())
        m_latest = m_there->status();

    if (!running && isActive()) {
        if (!m_asked)
            m_error = m_there && !m_there->problem().isEmpty() ? m_there->problem() : explain(errors);
        setState(m_asked ? State::Stopped : State::Failed);
    }
    // Two windows may show the same training; it is one all the same.
    QString doing;
    if (isActive()) {
        doing = m_state == State::Scoring    ? tr("training: measuring the model")
                : m_progress.steps > 0       ? tr("training, step %1 of %2").arg(m_progress.step).arg(m_progress.steps)
                                             : tr("training: getting ready");
        if (m_there && RemoteTraining::recordIn(m_output)[QStringLiteral("computer")].toString() != WorkPlace::computerId())
            doing += tr(" on %1").arg(place());
    }
    Activity::say(QStringLiteral("training ") + m_output, doing);
    emit changed();
}

void TrainRun::read(const QString &line)
{
    if (!line.startsWith(QLatin1String("@@"))) {
        if (!line.isEmpty()) {
            m_log += line + QLatin1Char('\n');
            if (m_log.size() > kLogKept)
                m_log.remove(0, m_log.size() - kLogKept);
        }
        return;
    }
    const QJsonObject said = QJsonDocument::fromJson(QStringView(line).mid(2).toUtf8()).object();
    const QString event = said[QStringLiteral("event")].toString();
    Progress &p = m_progress;
    const auto active = [this](State state) { return m_asked && state != State::Scoring ? State::Stopping : state; };
    if (event == QLatin1String("begin")) {
        p.model = said[QStringLiteral("model")].toString();
        p.trainingSamples = said[QStringLiteral("training")].toInt();
        p.heldOutSamples = said[QStringLiteral("held_out")].toInt();
        p.gpu = said[QStringLiteral("gpu")].toString();
        p.gpuTotalGb = said[QStringLiteral("gpu_gb")].toDouble();
    } else if (event == QLatin1String("training")) {
        p.steps = said[QStringLiteral("steps")].toInt();
        p.step = m_firstStep = said[QStringLiteral("step")].toInt();
        setState(active(State::Training));
    } else if (event == QLatin1String("step")) {
        p.step = said[QStringLiteral("step")].toInt();
        p.steps = said[QStringLiteral("steps")].toInt();
        p.loss.append(QPointF(p.step, said[QStringLiteral("loss")].toDouble()));
        p.gpuUsedGb = std::max(p.gpuUsedGb, said[QStringLiteral("gpu_gb")].toDouble());
        const double seconds = said[QStringLiteral("seconds")].toDouble();
        if (p.loss.size() == 1) {
            m_firstSeconds = seconds;
            m_firstStep = p.step;
        } else if (p.step > m_firstStep) {
            p.secondsPerStep = (seconds - m_firstSeconds) / (p.step - m_firstStep);
        }
        setState(active(State::Training));
    } else if (event == QLatin1String("saved")) {
        p.savedStep = said[QStringLiteral("step")].toInt();
    } else if (event == QLatin1String("scoring")) {
        p.scored = said[QStringLiteral("done")].toInt();
        p.toScore = said[QStringLiteral("total")].toInt();
        setState(State::Scoring);
    } else if (event == QLatin1String("measured")) {
        p.measured.append(QPointF(said[QStringLiteral("step")].toInt(), said[QStringLiteral("value")].toDouble()));
        p.measure = said[QStringLiteral("what")].toString();
    } else if (event == QLatin1String("model")) {
        p.modelPath = QDir(m_output).filePath(QStringLiteral("model.json"));
    } else if (event == QLatin1String("answers")) {
        p.answersPath = said[QStringLiteral("path")].toString();
        // The other computer's path; the file was fetched.
        if (m_there)
            p.answersPath = QDir(m_output).filePath(p.answersPath.section(QRegularExpression(QStringLiteral("[/\\\\]")), -1));
    } else if (event == QLatin1String("stopped")) {
        setState(State::Stopped);
    } else if (event == QLatin1String("done")) {
        const auto number = [](const QJsonObject &row, const char *key) {
            return QString::number(row[QLatin1String(key)].toDouble(), 'f', 2);
        };
        p.scores.clear();
        p.detectorScores = said[QStringLiteral("detector")].toObject();
        for (const QJsonValue &value : said[QStringLiteral("scores")].toArray()) {
            const QJsonObject row = value.toObject();
            Score score;
            score.task = row[QStringLiteral("task")].toString();
            score.samples = row[QStringLiteral("samples")].toInt();
            if (row.contains(QStringLiteral("exact")))
                score.text = tr("the same as yours: %1").arg(number(row, "exact"));
            else if (row.contains(QStringLiteral("near")))
                score.text = tr("points in the right place: %1").arg(number(row, "near"));
            else
                score.text = tr("precision %1, recall %2, overlap %3")
                                 .arg(number(row, "precision"), number(row, "recall"), number(row, "overlap"));
            if (const int unread = row[QStringLiteral("unread")].toInt())
                score.text += tr(" (%n could not be read)", nullptr, unread);
            p.scores.append(score);
        }
        setState(State::Done);
    }
}

void TrainRun::askToStop()
{
    if (!isActive())
        return;
    if (m_there) {
        m_asked = true;
        if (m_state == State::Training)
            setState(State::Stopping);
        m_there->askToStop();
        emit changed();
        return;
    }
    QFile stop(QDir(m_output).filePath(QLatin1String(kStopFile)));
    if (stop.open(QIODevice::WriteOnly))
        stop.close();
    m_asked = true;
    // It looks for the file after each step; before the first and while it scores
    // there is nothing to save.
    if (m_state != State::Training)
        kill();
    else
        setState(State::Stopping);
    emit changed();
}

void TrainRun::kill()
{
    m_asked = true;
    if (m_there) {
        m_there->kill();
        return;
    }
    endProcess(m_pid);
    QTimer::singleShot(300, this, &TrainRun::look);
}

double TrainRun::secondsLeft() const
{
    if (m_state != State::Training || m_progress.secondsPerStep <= 0.0)
        return -1.0;
    return m_progress.secondsPerStep * (m_progress.steps - m_progress.step);
}

QString TrainRun::explain(const QString &errors)
{
    const auto has = [&errors](const char *text) { return errors.contains(QLatin1String(text), Qt::CaseInsensitive); };
    // PyTorch says it for CUDA, XPU, HIP and "MPS backend" alike.
    // On Windows a full card can also end in one of the other three.
    if (has("out of memory") || has("OutOfMemoryError") || has("CUDA driver error: device not ready") || has("Failed to create GPU mapping")
        || (has("INTERNAL ASSERT FAILED") && has("CUDACachingAllocator"))) {
        return tr("The graphics card has not enough memory for this. Choose fewer samples at once, a smaller image size or a "
                  "smaller model, or tick \"4-bit\". Other programs may hold some of it: close them, and unload Ollama's "
                  "model.");
    }
    if (has("gated repo") || has("401 Client Error") || has("403 Client Error") || has("awaiting a review")) {
        return tr("Hugging Face does not give out this model yet. Open its page there, accept the terms, make an access token "
                  "and log in on this computer with: hf auth login");
    }
    if (has("No module named")) {
        static const QRegularExpression module(QStringLiteral("No module named '([^']+)'"));
        return tr("Python has no package \"%1\". Install what requirements.txt beside the script lists, or run the "
                  "workstation's setup script again.").arg(module.match(errors).captured(1));
    }
    if (has("no kernel image is available") || has("is not compatible with the current PyTorch installation")) {
        return tr("This PyTorch is too old for the graphics card. An RTX 50 card needs one built for CUDA 12.8 or later.");
    }
    if (has("ConnectionError") || has("couldn't connect to") || has("Max retries exceeded"))
        return tr("The model could not be downloaded: huggingface.co cannot be reached. Try again when the computer is online.");
    if (has("No space left on device"))
        return tr("The disk is full. A model takes 5 to 60 GB, in ~/.cache/huggingface.");
    QStringList rows = errors.split(QRegularExpression(QStringLiteral("[\\r\\n]+")), Qt::SkipEmptyParts);
    rows = rows.mid(std::max<qsizetype>(0, rows.size() - 6));
    return rows.isEmpty() ? tr("It ended without saying why.") : tr("It failed:\n%1").arg(rows.join(QLatin1Char('\n')));
}

QString TrainRun::homeFolder()
{
    return qEnvironmentVariable("PICANNOTATE_HOME", QDir::homePath() + QStringLiteral("/picannotate"));
}

QString TrainRun::findPython(bool forDetectors)
{
    if (WorkPlace::isAway())
        return QStringLiteral("remote:") + WorkPlace::computerId();
    return localPython(forDetectors);
}

QString TrainRun::chosenPython(bool forDetectors)
{
    const QString chosen = QSettings().value(QLatin1String(forDetectors ? kDetectorPythonKey : kPythonKey)).toString();
    return !chosen.isEmpty() && QFileInfo::exists(chosen) ? chosen : QString();
}

QString TrainRun::localPython(bool forDetectors)
{
    if (const QString chosen = chosenPython(forDetectors); !chosen.isEmpty())
        return chosen;
    const QString fromEnvironment = qEnvironmentVariable(forDetectors ? "PICANNOTATE_DETECTOR_PYTHON" : "PICANNOTATE_PYTHON");
    if (!fromEnvironment.isEmpty() && QFileInfo::exists(fromEnvironment))
        return fromEnvironment;
    const QString app = QCoreApplication::applicationDirPath();
    const QString own = forDetectors ? QStringLiteral("detector-env") : QStringLiteral("training-env");
    for (const QString &folder : {app + QLatin1Char('/') + own, app + QStringLiteral("/../") + own,
                                  homeFolder() + QLatin1Char('/') + own}) {
        // Made by venv or by conda.
        if (const QString python = PythonFinder::pythonIn(folder); !python.isEmpty())
            return python;
    }
    return QString();
}

void TrainRun::rememberPython(const QString &path, bool forDetectors)
{
    if (!computerOf(path).isEmpty())
        return;
    QSettings().setValue(QLatin1String(forDetectors ? kDetectorPythonKey : kPythonKey), path);
}

void TrainRun::examine(const QString &python, QObject *context, const std::function<void(const QJsonObject &)> &done, const QStringList &wanted)
{
    if (const QString computer = computerOf(python); !computer.isEmpty()) {
        RemoteLink *link = WorkPlace::linkTo(computer);
        if (!link) {
            QTimer::singleShot(0, context, [done] { done({{"error", tr("The other computer is not in the list any more.")}}); });
            return;
        }
        // RF-DETR's environment is a different one from that of the language models.
        link->ask({{"op", "train.python"}, {"detectors", wanted.contains(QLatin1String("rfdetr"))}, {"wanted", QJsonArray::fromStringList(wanted)}}, {}, context,
                  [done](const RemoteAnswer &answer) { done(answer.ok ? answer.data : QJsonObject{{"error", answer.error}}); }, 180000);
        return;
    }
    static const char kQuestions[] = R"(
import importlib.util as u, json, sys
out = {"python": sys.version.split()[0]}
out["missing"] = [m for m in (sys.argv[1:] or ("torch", "transformers", "peft", "accelerate", "PIL", "numpy")) if u.find_spec(m) is None]
out["four_bit"] = u.find_spec("bitsandbytes") is not None and sys.platform != "darwin"
out["fast_qwen"] = u.find_spec("fla") is not None
if "torch" not in out["missing"]:
    import torch
    out["torch"] = torch.__version__
    xpu, mps = getattr(torch, "xpu", None), getattr(torch.backends, "mps", None)
    kind = "cuda" if torch.cuda.is_available() else "xpu" if xpu and xpu.is_available() else "mps" if mps and mps.is_available() else ""
    if kind:
        out["gpu_kind"] = "rocm" if getattr(torch.version, "hip", None) else kind
        if kind == "mps":
            out["gpu"], size = "Apple graphics", torch.mps.recommended_max_memory()
        else:
            p = getattr(torch, kind).get_device_properties(0)
            out["gpu"], size = p.name, p.total_memory
        out["gpu_gb"] = round(size / 2 ** 30, 1)
        try:
            (torch.ones(8, device=kind) * 2).sum().item()
        except Exception as e:
            out["gpu_error"] = str(e).split("\n")[0]
print("@@" + json.dumps(out))
)";
    // Not a child of `context`: a window deletes its children while it is half gone itself, and a
    // process that is ended there still tells so, to whoever listens.
    auto *process = new QProcess;
    connect(context, &QObject::destroyed, process, [process] {
        process->disconnect();
        connect(process, &QProcess::finished, process, &QObject::deleteLater);
        process->kill();
    });
    const auto finish = [process, done](const QJsonObject &answer) {
        process->disconnect();
        process->deleteLater();
        done(answer);
    };
    connect(process, &QProcess::errorOccurred, context, [finish, process, python](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish({{"error", tr("%1 could not be started.").arg(python)}});
    });
    connect(process, &QProcess::finished, context, [finish, process] {
        const QString said = QString::fromUtf8(process->readAllStandardOutput());
        const qsizetype at = said.lastIndexOf(QLatin1String("@@"));
        const QJsonObject answer = at < 0 ? QJsonObject() : QJsonDocument::fromJson(said.mid(at + 2).trimmed().toUtf8()).object();
        finish(answer.isEmpty() ? QJsonObject{{"error", explain(QString::fromUtf8(process->readAllStandardError()))}} : answer);
    });
    QTimer::singleShot(90000, process, [process] { process->kill(); });
    process->setProcessEnvironment(PythonFinder::environment(python));
    process->start(python, QStringList{QStringLiteral("-c"), QString::fromLatin1(kQuestions)} + wanted);
}

bool TrainRun::canContinue(const QString &output)
{
    const QDir folder(output);
    if (const QJsonObject record = RemoteTraining::recordIn(output); RemoteTraining::isRecord(record)) {
        for (const QJsonValue &one : record[QStringLiteral("files")].toArray()) {
            const QString name = one.toString();
            if (name.startsWith(QLatin1String("checkpoint-")) || name == QLatin1String("last.ckpt") || name == QLatin1String("stopped.ckpt") || name == QLatin1String("last.pt"))
                return true;
        }
        return false;
    }
    return !folder.entryList({QStringLiteral("checkpoint-*")}, QDir::Dirs).isEmpty()
           || !folder.entryList({QStringLiteral("last.ckpt"), QStringLiteral("stopped.ckpt"), QStringLiteral("last.pt")}, QDir::Files).isEmpty();
}

std::optional<VlmModel> TrainRun::modelIn(const QString &folder, QString *script)
{
    for (VlmModel model : VlmModels::all()) {
        const QString path = QDir(folder).filePath(QStringLiteral("train_%1.py").arg(VlmModels::id(model)));
        if (QFileInfo::exists(path) && QFileInfo::exists(QDir(folder).filePath(QStringLiteral("train.jsonl")))) {
            if (script)
                *script = path;
            return model;
        }
    }
    return std::nullopt;
}
