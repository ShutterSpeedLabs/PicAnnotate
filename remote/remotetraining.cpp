#include "remotetraining.h"

#include "remotemodel.h"
#include "workplace.h"

#include "../io/parallelfor.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSet>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <atomic>
#include <deque>

namespace {

const QString kRunFile = QStringLiteral("train_run.json");
const QString kLogFile = QStringLiteral("train_log.txt");
const QString kErrorFile = QStringLiteral("train_errors.txt");
constexpr qint64 kSmall = 1 << 20;           // files up to here travel together
constexpr qint64 kTogether = 4 << 20;
constexpr qint64 kPiece = 1 << 20;           // of a result
constexpr qint64 kLargestResult = 12ll << 30;

struct ToSend
{
    QString path;       // here
    QString name;       // below the data folder there
    QString sha256;
    qint64 size = 0;
};

// Checkpoints stay there: they are large, and a training goes on where it was.
bool isResult(const QString &name)
{
    const QString file = name.section(QLatin1Char('/'), -1);
    if (name.startsWith(QLatin1String("checkpoint-")) || name.startsWith(QLatin1String("export/")) || file.startsWith(QLatin1String("events.out")))
        return false;
    if (name == kRunFile || name == kLogFile || name == kErrorFile || name == QLatin1String("STOP"))
        return false;
    if (name == QLatin1String("best.pt") || name == QLatin1String("checkpoint_best_total.pth"))
        return true;    // what the next training may begin with
    return !file.endsWith(QLatin1String(".ckpt")) && !file.endsWith(QLatin1String(".pt")) && !file.endsWith(QLatin1String(".pth"));
}

} // namespace

struct RemoteTraining::Shared
{
    std::atomic_bool cancelled{false};
};

int RemoteTraining::s_askMs = 1500;
bool RemoteTraining::s_loseAnswer = false;

RemoteTraining::RemoteTraining(QObject *parent)
    : QObject(parent)
    , m_timer(new QTimer(this))
    , m_shared(std::make_shared<Shared>())
{
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, &RemoteTraining::ask);
}

RemoteTraining::~RemoteTraining()
{
    // The thread, if there is one, sees it and ends by itself.
    m_shared->cancelled = true;
}

QJsonObject RemoteTraining::recordIn(const QString &output)
{
    QFile file(QDir(output).filePath(kRunFile));
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

void RemoteTraining::remember(const QString &stage)
{
    m_record.insert(QStringLiteral("stage"), stage);
    QSaveFile file(QDir(m_output).filePath(kRunFile));
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(m_record).toJson());
        file.commit();
    }
}

void RemoteTraining::say(const QString &status)
{
    m_status = status;
    emit changed();
}

void RemoteTraining::end(const QString &problem)
{
    m_running = false;
    m_sending = false;
    m_timer->stop();
    m_problem = problem;
    m_status.clear();
    emit changed();
}

void RemoteTraining::start(const QString &computer, const Setup &setup)
{
    const QJsonObject before = recordIn(setup.output);
    const bool same = before[QStringLiteral("computer")].toString() == computer && !before[QStringLiteral("job")].toString().isEmpty();
    m_output = QDir(setup.output).absolutePath();
    m_record = {{"computer", computer},
                {"computer_name", RemoteComputers::byId(computer).name},
                {"job", same ? before[QStringLiteral("job")].toString()
                             : QStringLiteral("t%1-%2").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-hhmmss"))).arg(QRandomGenerator::global()->bounded(0x10000), 4, 16, QLatin1Char('0'))},
                {"started", QDateTime::currentDateTime().toString(Qt::ISODate)},
                {"arguments", QJsonArray::fromStringList(setup.arguments)},
                // By this it is known there again, should the answer to "begin" get lost.
                {"begun", QUuid::createUuid().toString(QUuid::WithoutBraces)},
                {"files", setup.goOn ? before[QStringLiteral("files")] : QJsonValue()}};
    remember(QStringLiteral("sending"));
    m_read = 0;
    m_held.clear();
    m_over = false;
    m_problem.clear();
    m_running = true;
    m_sending = true;
    m_shared = std::make_shared<Shared>();
    say(tr("Looking through the dataset ..."));

    RemoteLink *link = WorkPlace::linkTo(computer);
    if (!link) {
        end(tr("The other computer is not in the list any more."));
        return;
    }
    const QPointer<RemoteTraining> self(this);
    const std::shared_ptr<Shared> shared = m_shared;
    const QString job = m_record.value(QStringLiteral("job")).toString();
    const QString name = m_record.value(QStringLiteral("computer_name")).toString();
    const QString mark = m_record.value(QStringLiteral("begun")).toString();
    // Everything that touches the window's side goes through its thread.
    const auto tell = [self](const QString &text) {
        QMetaObject::invokeMethod(qApp, [self, text] {
            if (self && self->m_running)
                self->say(text);
        }, Qt::QueuedConnection);
    };
    QThread *thread = QThread::create([self, shared, setup, link, job, name, mark, before, tell] {
        const auto failed = [self](const QString &why) {
            QMetaObject::invokeMethod(qApp, [self, why] {
                if (!self || !self->m_running)
                    return;
                if (self->m_record.value(QStringLiteral("stage")).toString() != QLatin1String("sending"))
                    self->remember(QStringLiteral("sending"));
                self->end(why);
            }, Qt::QueuedConnection);
        };
        // Another window has begun it, or this one before it lost sight of it. What is known of
        // that one stays, so that it can be seen and stopped.
        const auto atWork = [self, before, name] {
            QMetaObject::invokeMethod(qApp, [self, before, name] {
                if (!self || !self->m_running)
                    return;
                self->m_record = before;
                self->m_record.remove(QStringLiteral("asked"));
                self->remember(QStringLiteral("running"));
                self->end(tr("This training is at work on %1 already. Choose the folder again to see how it goes, or to stop it.").arg(name));
            }, Qt::QueuedConnection);
        };
        const QDir data(setup.data), output(setup.output);
        QVector<ToSend> all;
        QDirIterator files(setup.data, QDir::Files, QDirIterator::Subdirectories | QDirIterator::FollowSymlinks);
        const QString inside = output.absolutePath() + QLatin1Char('/');
        // Results of other trainings with the same dataset stay here too.
        QStringList results;
        for (const QFileInfo &one : data.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            if (QFileInfo::exists(one.absoluteFilePath() + QLatin1Char('/') + kRunFile))
                results << one.absoluteFilePath() + QLatin1Char('/');
        }
        qint64 bytes = 0;
        while (files.hasNext()) {
            const QFileInfo file(files.next());
            const QString path = file.absoluteFilePath();
            if (path.startsWith(inside) || path.contains(QLatin1String("/__pycache__/"))
                || std::any_of(results.cbegin(), results.cend(), [&path](const QString &one) { return path.startsWith(one); }))
                continue;
            all.append({path, data.relativeFilePath(path), QString(), file.size()});
        }
        // Files that are named in the arguments: a model to begin with.
        QStringList arguments = setup.arguments;
        for (QString &argument : arguments) {
            const QFileInfo file(argument);
            if (!file.isAbsolute() || !file.exists())
                continue;
            if (!file.isFile()) {
                failed(tr("%1 is a folder of this computer, which %2 does not have. Choose a model by its name on Hugging Face.").arg(QDir::toNativeSeparators(argument), name));
                return;
            }
            const QString path = file.absoluteFilePath();
            if (path.startsWith(data.absolutePath() + QLatin1Char('/')) && !path.startsWith(inside)) {
                argument = QStringLiteral("{data}/") + data.relativeFilePath(path);
            } else {
                all.append({path, QStringLiteral("start/") + file.fileName(), QString(), file.size()});
                argument = QStringLiteral("{data}/start/") + file.fileName();
            }
        }
        QJsonArray manifest;
        for (const ToSend &one : std::as_const(all))
            bytes += one.size;
        // Fingerprints take the processor more than the disk: some threads share them.
        std::atomic<qint64> looked{0};
        ToSend *each = all.data();
        parallelFor(int(all.size()), [&](int i) {
            each[i].sha256 = sha256OfFile(each[i].path);
            looked += each[i].size;
        }, [&](int, int) {
            tell(tr("Looking through the dataset: %1 of %2 MB").arg(looked / 1000000).arg(bytes / 1000000));
            return !shared->cancelled;
        });
        if (shared->cancelled)
            return;
        for (const ToSend &one : std::as_const(all)) {
            if (one.sha256.isEmpty()) {
                failed(tr("Could not read %1.").arg(QDir::toNativeSeparators(one.path)));
                return;
            }
            manifest.append(QJsonObject{{"name", one.name}, {"sha256", one.sha256}});
        }

        // What it has already is not sent again; a second round is for what got lost.
        bool complete = false;
        QString error;
        RemotePatience patience;
        qsizetype lacking = -1;
        for (int round = 0; round < 3 && !complete; ++round) {
            const RemoteAnswer answer = link->call({{"op", "train.prepare"}, {"job", job}, {"files", manifest}}, {}, 600000);
            if (!answer.ok) {
                error = answer.error;
                if (patience.lasts(answer) && !shared->cancelled) {
                    QThread::msleep(700);
                    --round;
                    continue;
                }
                if (answer.code == QLatin1String("busy")) {
                    atWork();
                    return;
                }
                break;
            }
            QSet<QString> missing;
            for (const QJsonValue &one : answer.data[QStringLiteral("missing")].toArray())
                missing.insert(one.toString());
            if (missing.isEmpty()) {
                complete = true;
                break;
            }
            // As long as something arrives each time, it goes on.
            patience.arrived();
            if (lacking < 0 || missing.size() < lacking)
                round = 0;
            lacking = missing.size();
            QVector<ToSend> wanted;
            qint64 total = 0, sent = 0;
            for (const ToSend &one : std::as_const(all)) {
                if (missing.remove(one.sha256)) {
                    wanted.append(one);
                    total += one.size;
                }
            }
            int count = 0;
            const auto progress = [&](qint64 now) {
                tell(tr("Sending the dataset to %1: %2 of %3 files, %4 of %5 MB").arg(name).arg(count).arg(wanted.size()).arg((sent + now) / 1000000).arg(total / 1000000));
                return !shared->cancelled;
            };
            QJsonArray heads;
            QVector<QByteArray> parts;
            qint64 together = 0;
            const auto flush = [&] {
                if (heads.isEmpty())
                    return true;
                const RemoteAnswer taken = link->call({{"op", "store.put"}, {"files", heads}}, parts);
                heads = QJsonArray();
                parts.clear();
                sent += std::exchange(together, 0);
                if (!taken.ok && taken.code != QLatin1String("gone") && taken.code != QLatin1String("late")) {
                    error = taken.error;
                    return false;
                }
                return progress(0);
            };
            bool well = progress(0);
            for (const ToSend &one : std::as_const(wanted)) {
                if (!well)
                    break;
                if (one.size > kSmall) {
                    well = flush() && sendRemoteFile(link, one.path, QStringLiteral("store"), QString(), one.sha256, [&](qint64 now, qint64) { return progress(now); }, &error);
                    sent += one.size;
                } else {
                    QFile file(one.path);
                    if (!file.open(QIODevice::ReadOnly)) {
                        error = tr("Could not read %1.").arg(QDir::toNativeSeparators(one.path));
                        well = false;
                        break;
                    }
                    parts.append(file.readAll());
                    heads.append(one.sha256);
                    together += one.size;
                    if (together >= kTogether || heads.size() >= 500)
                        well = flush();
                }
                ++count;
            }
            well = well && flush();
            if (shared->cancelled)
                return;
            if (!well)
                break;
        }
        if (!complete) {
            failed(error.isEmpty() ? tr("The dataset did not arrive on %1.").arg(name) : error);
            return;
        }
        if (shared->cancelled)
            return;
        QMetaObject::invokeMethod(qApp, [self] {
            if (self && self->m_running)
                self->remember(QStringLiteral("starting"));
        }, Qt::QueuedConnection);
        RemoteAnswer begun = link->call({{"op", "train.start"}, {"job", job}, {"script", setup.script}, {"arguments", QJsonArray::fromStringList(arguments)},
                                         {"detectors", setup.detectors}, {"afresh", !setup.goOn}, {"begun", mark}}, {}, 60000);
        if (s_loseAnswer) {
            begun.ok = false;
            begun.code = QStringLiteral("gone");
        }
        // Without its answer nobody knows whether it was begun; that is asked from now on.
        const bool lost = RemotePatience::isOfTheLine(begun);
        if (shared->cancelled) {
            // Stopped in the same moment: it would be at work there and nobody would see it.
            RemotePatience ending;
            while ((begun.ok || lost) && ending.lasts(link->call({{"op", "train.kill"}, {"job", job}, {"begun", mark}}, {}, 20000)))
                QThread::msleep(1000);
            return;
        }
        if (begun.code == QLatin1String("busy")) {
            atWork();
            return;
        }
        if (!begun.ok && !lost) {
            failed(begun.error);
            return;
        }
        QMetaObject::invokeMethod(qApp, [self, link, job, mark, lost, name] {
            if (!self)
                return;
            if (!self->m_running) {
                link->ask({{"op", "train.kill"}, {"job", job}, {"begun", mark}}, {}, self, [](const RemoteAnswer &) {});
                return;
            }
            self->m_sending = false;
            if (!lost)
                self->remember(QStringLiteral("running"));
            self->say(lost ? tr("The connection to %1 broke while the training began. Looking whether it is at work ...").arg(name) : QString());
            self->m_timer->start(300);
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowPriority);
}

void RemoteTraining::attach(const QString &output, const QJsonObject &record)
{
    m_output = QDir(output).absolutePath();
    m_record = record;
    m_problem.clear();
    m_status.clear();
    m_held.clear();
    m_over = false;
    // What is here of it was copied byte by byte, so its length is where to go on.
    m_read = QFileInfo(QDir(m_output).filePath(kLogFile)).size();
    const QString stage = record[QStringLiteral("stage")].toString();
    m_running = stage == QLatin1String("running") || stage == QLatin1String("starting");
    if (stage == QLatin1String("sending"))
        m_problem = tr("PicAnnotate was closed while the dataset was on its way. Start it again: what has arrived is not sent twice.");
    if (m_running)
        m_timer->start(0);
}

void RemoteTraining::askToStop()
{
    if (m_sending) {
        m_shared->cancelled = true;
        remember(QStringLiteral("stopped"));
        end(QString());
        return;
    }
    m_record.insert(QStringLiteral("asked"), true);
    remember(m_record.value(QStringLiteral("stage")).toString());
    if (RemoteLink *link = WorkPlace::linkTo(m_record.value(QStringLiteral("computer")).toString()))
        link->ask({{"op", "train.stop"}, {"job", m_record.value(QStringLiteral("job"))}}, {}, this, [this](const RemoteAnswer &answer) {
            if (!answer.ok)
                say(tr("%1 could not be told to stop: %2").arg(m_record.value(QStringLiteral("computer_name")).toString(), answer.error));
        });
}

void RemoteTraining::kill()
{
    if (m_sending) {
        askToStop();
        return;
    }
    m_record.insert(QStringLiteral("asked"), true);
    remember(m_record.value(QStringLiteral("stage")).toString());
    if (RemoteLink *link = WorkPlace::linkTo(m_record.value(QStringLiteral("computer")).toString()))
        link->ask({{"op", "train.kill"}, {"job", m_record.value(QStringLiteral("job"))}}, {}, this, [](const RemoteAnswer &) {});
}

void RemoteTraining::ask()
{
    if (!m_running || m_asking || m_over)
        return;
    RemoteLink *link = WorkPlace::linkTo(m_record.value(QStringLiteral("computer")).toString());
    if (!link) {
        end(tr("%1 is not in the list of your computers any more, so its training cannot be looked at. It may still be at work there.")
                .arg(m_record.value(QStringLiteral("computer_name")).toString()));
        return;
    }
    m_asking = true;
    link->ask({{"op", "train.look"}, {"job", m_record.value(QStringLiteral("job"))}, {"log", m_read}}, {}, this, [this](const RemoteAnswer &answer) {
        m_asking = false;
        if (!m_running)
            return;
        if (m_record.value(QStringLiteral("stage")).toString() == QLatin1String("starting") && (answer.ok || answer.code == QLatin1String("unknown"))) {
            // A helper of an earlier version does not say as what it was begun.
            const bool ours = answer.ok && (answer.data.contains(QStringLiteral("begun")) ? answer.data[QStringLiteral("begun")] == m_record.value(QStringLiteral("begun")) : answer.data[QStringLiteral("running")].toBool());
            if (!ours) {
                remember(QStringLiteral("sending"));
                end(tr("The connection to %1 broke before the training began there. Start it again: what has arrived is not sent twice.").arg(m_record.value(QStringLiteral("computer_name")).toString()));
                return;
            }
            remember(QStringLiteral("running"));
        }
        if (answer.ok) {
            m_status.clear();
            onLook(answer.data, answer.parts.value(0), answer.parts.value(1));
            return;
        }
        if (answer.code == QLatin1String("unknown")) {
            end(answer.error);
            return;
        }
        // It goes on without us.
        say(tr("%1 cannot be reached at the moment. The training goes on there by itself. (%2)").arg(m_record.value(QStringLiteral("computer_name")).toString(), answer.error));
        m_timer->start(std::max(s_askMs, 8000));
    }, 30000);
}

void RemoteTraining::write(const QByteArray &log)
{
    QFile file(QDir(m_output).filePath(kLogFile));
    if (!log.isEmpty() && file.open(QIODevice::Append))
        file.write(log);
}

void RemoteTraining::onLook(const QJsonObject &data, const QByteArray &log, const QByteArray &errors)
{
    m_read += log.size();
    m_held += log;
    // The last word is kept back: what it promises is still there and not here.
    qsizetype end = m_held.size();
    for (const char *last : {"@@{\"event\": \"done\"", "@@{\"event\": \"stopped\"", "@@{\"event\": \"model\"", "@@{\"event\": \"answers\""}) {
        const qsizetype at = m_held.indexOf(last);
        if (at >= 0)
            end = std::min(end, at);
    }
    // Half a line may be the beginning of one of them.
    if (end == m_held.size())
        end = m_held.lastIndexOf('\n') + 1;
    write(m_held.left(end));
    m_held.remove(0, end);

    QFile file(QDir(m_output).filePath(kErrorFile));
    if (file.open(QIODevice::WriteOnly))
        file.write(errors);
    file.close();

    if (data[QStringLiteral("running")].toBool() || m_read < data[QStringLiteral("log_size")].toInteger()) {
        emit changed();
        m_timer->start(data[QStringLiteral("running")].toBool() ? s_askMs : 0);
        return;
    }
    m_over = true;
    fetch(data);
}

void RemoteTraining::fetch(const QJsonObject &data)
{
    QJsonArray names;
    QVector<QPair<QString, qint64>> wanted;
    for (const QJsonValue &one : data[QStringLiteral("files")].toArray()) {
        const QString name = one[QStringLiteral("name")].toString();
        const qint64 size = one[QStringLiteral("size")].toInteger();
        names.append(name);
        if (isResult(name) && size <= kLargestResult)
            wanted.append({name, size});
    }
    m_record.insert(QStringLiteral("files"), names);     // what can be gone on with
    RemoteLink *link = WorkPlace::linkTo(m_record.value(QStringLiteral("computer")).toString());
    const QPointer<RemoteTraining> self(this);
    const std::shared_ptr<Shared> shared = m_shared;
    const QString job = m_record.value(QStringLiteral("job")).toString(), output = m_output, computer = m_record.value(QStringLiteral("computer_name")).toString();
    say(tr("It is over. The model is fetched from %1 ...").arg(computer));
    QThread *thread = QThread::create([=] {
        QString problem;
        qint64 total = 0, done = 0;
        for (const auto &one : wanted)
            total += one.second;
        for (const auto &[name, size] : wanted) {
            // Names from another computer: none of them leads out of the folder.
            if (name.contains(QLatin1String("..")) || name.startsWith(QLatin1Char('/')) || name.contains(QLatin1Char(':')) || name.contains(QLatin1Char('\\')))
                continue;
            const QString path = QDir(output).filePath(name);
            QDir().mkpath(QFileInfo(path).absolutePath());
            QSaveFile file(path);
            if (!file.open(QIODevice::WriteOnly)) {
                problem = tr("Could not write %1.").arg(QDir::toNativeSeparators(path));
                break;
            }
            qint64 at = 0, next = 0;
            RemotePatience patience;
            std::deque<std::shared_ptr<RemoteLink::Pending>> ahead;
            while (at < size && !shared->cancelled && problem.isEmpty()) {
                while (ahead.size() < 4 && next < size && (ahead.empty() || link->state() == RemoteLink::State::Ready)) {
                    ahead.push_back(link->begin({{"op", "train.get"}, {"job", job}, {"name", name}, {"offset", next}, {"size", kPiece}}));
                    next += kPiece;
                }
                const RemoteAnswer answer = link->finish(ahead.front());
                ahead.pop_front();
                if (patience.lasts(answer)) {
                    ahead.clear();
                    next = at;
                    QThread::msleep(1000);
                    continue;
                }
                const QByteArray piece = answer.parts.value(0);
                if (!answer.ok || piece.isEmpty() || file.write(piece) != piece.size()) {
                    problem = !answer.ok ? answer.error : piece.isEmpty() ? tr("%1 changed while it was fetched.").arg(name) : tr("Could not write %1. Is the disk full?").arg(QDir::toNativeSeparators(path));
                    break;
                }
                patience.arrived();
                at += piece.size();
                done += piece.size();
                QMetaObject::invokeMethod(qApp, [self, computer, done, total] {
                    if (self && self->m_running)
                        self->say(tr("It is over. The model is fetched from %1: %2 of %3 MB").arg(computer).arg(done / 1000000).arg(total / 1000000));
                }, Qt::QueuedConnection);
            }
            if (shared->cancelled)
                return;
            if (!problem.isEmpty())
                break;
            // The disk is full, or the old one is in use, as it is on Windows while a model runs.
            if (!file.commit()) {
                problem = tr("%1 could not be put in its place: %2.").arg(QDir::toNativeSeparators(path), file.errorString());
                break;
            }
        }
        QMetaObject::invokeMethod(qApp, [self, problem] {
            if (!self)
                return;
            if (problem.isEmpty()) {
                self->write(std::exchange(self->m_held, QByteArray()));
                self->remember(QStringLiteral("fetched"));
            }
            // Otherwise it stays "running" in the record, and the next look fetches it again.
            self->end(problem.isEmpty() ? QString() : tr("The training is over, but its model could not be fetched: %1 Choose the folder again to try once more.").arg(problem));
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowPriority);
}
