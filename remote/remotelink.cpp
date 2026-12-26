#include "remotelink.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QPointer>
#include <QProcess>
#include <QThread>
#include <QTimer>

#include <memory>

namespace {

constexpr int kConnectMs = 45000;      // the helper may have to start there first

RemoteAnswer failed(const QString &code, const QString &error)
{
    RemoteAnswer answer;
    answer.code = code;
    answer.error = error;
    return answer;
}

} // namespace

int RemotePatience::s_ms = 90000;

bool RemotePatience::isOfTheLine(const RemoteAnswer &answer)
{
    return !answer.ok && (answer.code == QLatin1String("gone") || answer.code == QLatin1String("late"));
}

bool RemotePatience::lasts(const RemoteAnswer &answer)
{
    if (!isOfTheLine(answer))
        return false;
    if (!m_since.isValid())
        m_since.start();
    return m_since.elapsed() < s_ms;
}

std::function<QStringList(const RemoteComputer &)> RemoteLink::s_instead;

RemoteLink::RemoteLink(const RemoteComputer &computer)
    : m_computer(computer)
{
}

RemoteLink::~RemoteLink()
{
    close(State::Off, QStringLiteral("gone"), QString());
}

RemoteComputer RemoteLink::computer() const
{
    QMutexLocker lock(&m_mutex);
    return m_computer;
}

void RemoteLink::setComputer(const RemoteComputer &computer)
{
    QMutexLocker lock(&m_mutex);
    // At another address it is one that nobody has seen yet.
    if (m_computer.address() != computer.address() || m_computer.port != computer.port)
        m_about = QJsonObject();
    m_computer = computer;
}

RemoteLink::State RemoteLink::state() const
{
    QMutexLocker lock(&m_mutex);
    return m_state;
}

QString RemoteLink::problem() const
{
    QMutexLocker lock(&m_mutex);
    return m_problem;
}

QString RemoteLink::problemCode() const
{
    QMutexLocker lock(&m_mutex);
    return m_problemCode;
}

bool RemoteLink::mayComeBack() const
{
    QMutexLocker lock(&m_mutex);
    return mayComeBackLocked();
}

bool RemoteLink::mayComeBackLocked() const
{
    if (m_problemCode.isEmpty() || m_problemCode == QLatin1String("gone") || m_problemCode == QLatin1String("unreachable"))
        return true;
    // Never seen, it is a wrong name. Seen before, this computer has just woken up and has no
    // network yet, or that one is starting again.
    return !m_about.isEmpty() && (m_problemCode == QLatin1String("address") || m_problemCode == QLatin1String("no-server"));
}

QJsonObject RemoteLink::about() const
{
    QMutexLocker lock(&m_mutex);
    return m_about;
}

void RemoteLink::setState(State state, const QString &code, const QString &problem)
{
    {
        QMutexLocker lock(&m_mutex);
        m_state = state;
        m_problemCode = code;
        m_problem = problem;
        m_settled.wakeAll();
    }
    emit stateChanged();
}

void RemoteLink::connectNow()
{
    QMetaObject::invokeMethod(this, [this] { open(); }, Qt::QueuedConnection);
}

void RemoteLink::disconnectNow()
{
    QMetaObject::invokeMethod(this, [this] { close(State::Off, QStringLiteral("gone"), QString()); }, Qt::QueuedConnection);
}

void RemoteLink::retire()
{
    {
        QMutexLocker lock(&m_mutex);
        m_retired = true;
        m_state = State::Off;
        m_settled.wakeAll();
    }
    disconnectNow();
}

class RemoteLink::Pending
{
public:
    void fill(const RemoteAnswer &with)
    {
        QMutexLocker lock(&mutex);
        answer = with;
        there = true;
        filled.wakeAll();
    }

    QMutex mutex;
    QWaitCondition filled;
    bool there = false;
    int timeoutMs = 0;
    RemoteAnswer answer;
};

RemoteAnswer RemoteLink::call(const QJsonObject &request, const QVector<QByteArray> &parts, int timeoutMs)
{
    return finish(begin(request, parts, timeoutMs));
}

std::shared_ptr<RemoteLink::Pending> RemoteLink::begin(const QJsonObject &request, const QVector<QByteArray> &parts, int timeoutMs, bool connect)
{
    Q_ASSERT(QThread::currentThread() != thread());
    const auto pending = std::make_shared<Pending>();
    pending->timeoutMs = timeoutMs;
    const auto refused = [&pending](const QString &code, const QString &error) {
        pending->fill(failed(code, error));
        return pending;
    };
    {
        QMutexLocker lock(&m_mutex);
        if (m_state != State::Ready && !connect)
            return refused(QStringLiteral("gone"), tr("There is no connection to %1 at the moment.").arg(m_computer.name));
        if (m_state != State::Ready) {
            if (m_state != State::Connecting && !m_retired) {
                // Else the wait below would end at once, with the failure of last time.
                m_state = State::Connecting;
                QMetaObject::invokeMethod(this, [this] { open(); }, Qt::QueuedConnection);
            }
            QDeadlineTimer until(kConnectMs + 5000);
            while (m_state == State::Connecting && m_settled.wait(&m_mutex, until)) { }
            if (m_retired)
                return refused(QStringLiteral("closing"), tr("PicAnnotate is closing."));
            if (m_state != State::Ready) {
                // Whoever waits for the line to come back should not wait for a key that is refused.
                return refused(mayComeBackLocked() ? QStringLiteral("gone") : QStringLiteral("refused"), m_problem.isEmpty() ? tr("%1 did not answer.").arg(m_computer.name) : m_problem);
            }
        }
    }
    QMetaObject::invokeMethod(this, [this, request, parts, pending, timeoutMs] {
        post(request, parts, [pending](const RemoteAnswer &answer) { pending->fill(answer); }, timeoutMs);
    }, Qt::QueuedConnection);
    return pending;
}

bool RemoteLink::isThere(const std::shared_ptr<Pending> &pending)
{
    QMutexLocker lock(&pending->mutex);
    return pending->there;
}

RemoteAnswer RemoteLink::finish(const std::shared_ptr<Pending> &pending)
{
    QMutexLocker lock(&pending->mutex);
    QDeadlineTimer until(pending->timeoutMs + 10000);
    while (!pending->there && pending->filled.wait(&pending->mutex, until)) { }
    return pending->there ? pending->answer : failed(QStringLiteral("gone"), tr("%1 did not answer in time.").arg(computer().name));
}

void RemoteLink::ask(const QJsonObject &request, const QVector<QByteArray> &parts, QObject *context,
                     const std::function<void(const RemoteAnswer &)> &done, int timeoutMs)
{
    const QPointer<QObject> alive(context);
    const auto answer = [alive, done](const RemoteAnswer &what) {
        if (alive)
            QMetaObject::invokeMethod(alive.data(), [done, what] { done(what); }, Qt::QueuedConnection);
    };
    QMetaObject::invokeMethod(this, [this, request, parts, answer, timeoutMs] {
        const State now = state();
        if (now != State::Ready && now != State::Connecting)
            open();
        post(request, parts, answer, timeoutMs);
    }, Qt::QueuedConnection);
}

void RemoteLink::tell(const QJsonObject &message, const QVector<QByteArray> &parts)
{
    QMetaObject::invokeMethod(this, [this, message, parts] {
        if (state() == State::Ready)
            send(message, parts);
    }, Qt::QueuedConnection);
}

void RemoteLink::open()
{
    if (m_process)
        return;    // it is being opened, or open
    {
        QMutexLocker lock(&m_mutex);
        if (m_retired)
            return;
    }
    const RemoteComputer there = computer();
    QStringList command;
    if (s_instead) {
        command = s_instead(there);
    } else {
        if (const QString wrong = RemoteComputers::problem(there); !wrong.isEmpty()) {
            setState(State::Failed, QStringLiteral("address"), wrong);
            return;
        }
        if (!there.isSetUp()) {
            setState(State::Failed, QStringLiteral("missing"), tr("%1 is not set up yet. Choose AI > Computers and press Set Up.").arg(there.name));
            return;
        }
        command << RemoteComputers::sshProgram();
        if (command.first().isEmpty()) {
            setState(State::Failed, QStringLiteral("ssh"), tr("There is no SSH program on this computer. The guide says how to add it: docs/REMOTE.md"));
            return;
        }
        command += RemoteComputers::sshArguments(there, RemoteComputers::commandLine(there, there.program, {QStringLiteral("--helper-connect")}));
    }
    setState(State::Connecting);
    m_wire.reset();
    m_before.clear();
    m_errors.clear();
    m_greeted = false;
    m_started = QDateTime::currentMSecsSinceEpoch();
    m_process = new QProcess(this);
    connect(m_process, &QProcess::readyReadStandardOutput, this, &RemoteLink::onOutput);
    connect(m_process, &QProcess::readyReadStandardError, this, [this] {
        m_errors += m_process->readAllStandardError();
        m_errors = m_errors.right(20000);
    });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            close(State::Failed, QStringLiteral("ssh"), tr("SSH could not be started: %1").arg(m_process->errorString()));
    });
    connect(m_process, &QProcess::finished, this, [this] {
        m_errors += m_process->readAllStandardError();
        QString code;
        const QString why = explain(QString::fromUtf8(m_errors + '\n' + (m_greeted ? QByteArray() : m_before)), computer(), &code);
        close(State::Failed, code, why);
    });
    if (!m_timer) {
        m_timer = new QTimer(this);
        connect(m_timer, &QTimer::timeout, this, &RemoteLink::look);
    }
    m_timer->start(500);
    m_process->start(command.first(), command.mid(1), QIODevice::ReadWrite);
}

void RemoteLink::close(State state, const QString &code, const QString &problem)
{
    if (m_timer)
        m_timer->stop();
    if (QProcess *process = std::exchange(m_process, nullptr)) {
        process->disconnect(this);
        process->closeWriteChannel();
        process->terminate();
        if (!process->waitForFinished(200))
            process->kill();
        process->waitForFinished(1000);
        process->deleteLater();
    }
    m_greeted = false;
    if (this->state() != state || !problem.isEmpty())
        setState(state, code, problem);
    // Told after the state, so that one of them can begin anew at once.
    const QHash<quint64, Waiting> waiting = std::exchange(m_waiting, {});
    for (const Waiting &one : waiting)
        one.done(failed(QStringLiteral("gone"), problem.isEmpty() ? tr("The connection to %1 has ended.").arg(computer().name) : problem));
}

void RemoteLink::onOutput()
{
    QByteArray bytes = m_process->readAllStandardOutput();
    if (!m_greeted) {
        m_before += bytes;
        const QByteArray greeting = RemoteWire::greeting();
        const qsizetype at = m_before.indexOf(greeting);
        if (at < 0) {
            m_before = m_before.right(20000);
            return;
        }
        bytes = m_before.mid(at + greeting.size());
        m_greeted = true;
        const quint64 id = m_next++;
        m_waiting.insert(id, {[this](const RemoteAnswer &answer) {
            if (!answer.ok) {
                if (m_process)
                    close(State::Failed, QStringLiteral("helper"), answer.error);
                return;
            }
            const int theirs = answer.data[QStringLiteral("protocol")].toInt();
            if (theirs != RemoteWire::kProtocol) {
                close(State::Failed, QStringLiteral("version"),
                      tr("%1 has another version of PicAnnotate. Choose AI > Computers and press Update.").arg(computer().name));
                return;
            }
            {
                QMutexLocker lock(&m_mutex);
                m_about = answer.data;
            }
            setState(State::Ready);
        }, QDateTime::currentMSecsSinceEpoch() + 20000});
        send({{"op", "hello"}, {"id", qint64(id)}, {"protocol", RemoteWire::kProtocol}, {"version", QStringLiteral(APP_VERSION)}}, {});
    }
    m_wire.feed(bytes);
    while (m_process) {
        const std::optional<RemoteMessage> message = m_wire.next();
        if (!message)
            break;
        onMessage(*message);
    }
    if (m_wire.isBroken() && m_process)
        close(State::Failed, QStringLiteral("helper"), tr("What %1 sent could not be understood.").arg(computer().name));
}

void RemoteLink::onMessage(const RemoteMessage &message)
{
    if (message.head[QStringLiteral("event")].toString() == QLatin1String("about")) {
        {
            QMutexLocker lock(&m_mutex);
            const QJsonObject news = message.head[QStringLiteral("about")].toObject();
            for (auto it = news.begin(); it != news.end(); ++it)
                m_about.insert(it.key(), it.value());
        }
        emit stateChanged();
        return;
    }
    if (!message.head.contains(QStringLiteral("answer"))) {
        emit said(message.head, message.parts);
        return;
    }
    const auto it = m_waiting.constFind(quint64(message.head[QStringLiteral("answer")].toInteger()));
    if (it == m_waiting.constEnd())
        return;    // it took too long, and nobody waits any more
    const Waiting waiting = *it;
    m_waiting.erase(it);
    RemoteAnswer answer;
    answer.ok = !message.head.contains(QStringLiteral("error"));
    answer.error = message.head[QStringLiteral("error")].toString();
    answer.code = message.head[QStringLiteral("code")].toString();
    answer.data = message.head[QStringLiteral("data")].toObject();
    answer.parts = message.parts;
    waiting.done(answer);
}

void RemoteLink::post(const QJsonObject &request, const QVector<QByteArray> &parts,
                      const std::function<void(const RemoteAnswer &)> &done, int timeoutMs)
{
    const State now = state();
    if (now == State::Connecting) {
        // Asked before the other side has said hello.
        const auto waiting = std::make_shared<QMetaObject::Connection>();
        *waiting = connect(this, &RemoteLink::stateChanged, this, [this, waiting, request, parts, done, timeoutMs] {
            if (state() == State::Connecting)
                return;
            QObject::disconnect(*waiting);
            post(request, parts, done, timeoutMs);
        });
        return;
    }
    if (now != State::Ready) {
        done(failed(QStringLiteral("gone"), problem().isEmpty() ? tr("There is no connection to %1.").arg(computer().name) : problem()));
        return;
    }
    const quint64 id = m_next++;
    m_waiting.insert(id, {done, QDateTime::currentMSecsSinceEpoch() + timeoutMs});
    QJsonObject head = request;
    head.insert(QStringLiteral("id"), qint64(id));
    send(head, parts);
}

void RemoteLink::send(const QJsonObject &head, const QVector<QByteArray> &parts)
{
    if (m_process)
        m_process->write(RemoteWire::packed({head, parts}));
}

void RemoteLink::look()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (state() == State::Connecting && now - m_started > kConnectMs) {
        close(State::Failed, QStringLiteral("unreachable"), tr("%1 did not answer within %2 seconds.").arg(computer().name).arg(kConnectMs / 1000));
        return;
    }
    QList<quint64> late;
    for (auto it = m_waiting.constBegin(); it != m_waiting.constEnd(); ++it) {
        if (it->until < now)
            late << it.key();
    }
    for (quint64 id : late) {
        const Waiting waiting = m_waiting.take(id);
        waiting.done(failed(QStringLiteral("late"), tr("%1 did not answer in time.").arg(computer().name)));
    }
}

QString RemoteLink::explain(const QString &said, const RemoteComputer &computer, QString *code)
{
    const auto has = [&said](const char *text) { return said.contains(QLatin1String(text), Qt::CaseInsensitive); };
    const auto is = [code](const char *what) { *code = QLatin1String(what); };
    const QString name = computer.name.isEmpty() ? computer.host : computer.name;
    if (has("REMOTE HOST IDENTIFICATION HAS CHANGED")) {
        is("changed");
        return tr("%1 shows another fingerprint than before. That happens after a new installation there, but also when somebody else "
                  "answers in its place. PicAnnotate does not connect. If you know the reason, take the old one out in a terminal: ssh-keygen -R %2")
            .arg(name, computer.host);
    }
    if (has("Host key verification failed")) {
        is("stranger");
        return tr("This computer has never been connected to %1. Press Connect by Hand, compare the fingerprint and answer yes.").arg(name);
    }
    if (has("UNPROTECTED PRIVATE KEY") || has("bad permissions")) {
        is("key-open");
        return tr("SSH does not use the key %1, because other people of this computer could read it. Only you may have access to that file.").arg(QDir::toNativeSeparators(computer.keyFile));
    }
    if (has("Load key") && (has("invalid format") || has("error in libcrypto"))) {
        is("key-file");
        return tr("%1 is no private key that SSH can read. The private one has no \".pub\" at its end.").arg(QDir::toNativeSeparators(computer.keyFile));
    }
    if (has("Permission denied") || has("Too many authentication failures") || has("no such identity")) {
        is("key");
        return tr("%1 does not accept your SSH key yet. Press Allow My Key; you need the password of your account there once. "
                  "If you did that already, your key may have a passphrase: load it with ssh-add first.").arg(name);
    }
    if (has("Could not resolve hostname") || has("Name or service not known") || has("nodename nor servname")) {
        is("address");
        return tr("There is no computer called \"%1\" in your network. Try its address, such as 192.168.1.20.").arg(computer.host);
    }
    if (has("Connection refused")) {
        is("no-server");
        return tr("%1 is there, but does not let SSH in. Switch SSH on there; the guide says how: docs/REMOTE.md").arg(name);
    }
    if (has("Connection timed out") || has("Operation timed out") || has("No route to host") || has("Network is unreachable") || has("Host is down")) {
        is("unreachable");
        return tr("%1 cannot be reached. Is it switched on, and in the same network?").arg(name);
    }
    if (has("PICANNOTATE-PROBLEM")) {
        is("helper");
        return said.section(QStringLiteral("PICANNOTATE-PROBLEM"), 1).section(QLatin1Char('\n'), 0, 0).trimmed();
    }
    if (has("not recognized as") || has("No such file or directory") || has("command not found") || has("cannot find the path") || has("not found")) {
        is("missing");
        return tr("PicAnnotate is not on %1 any more. Choose AI > Computers and press Set Up.").arg(name);
    }
    is("gone");
    QStringList rows;
    for (const QString &row : said.split(QLatin1Char('\n'))) {
        if (!row.trimmed().isEmpty())
            rows << row.trimmed();
    }
    rows = rows.mid(std::max<qsizetype>(0, rows.size() - 3));
    return rows.isEmpty() ? tr("The connection to %1 has ended.").arg(name) : tr("The connection to %1 has ended: %2").arg(name, rows.join(QStringLiteral(" / ")));
}
