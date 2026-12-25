#include "workplace.h"

#include "remoteweb.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QSettings>
#include <QThread>

namespace {

const QString kKey = QStringLiteral("remote/place");
bool s_here = false;

} // namespace

WorkPlace::WorkPlace()
    : m_id(QSettings().value(kKey).toString())
{
    if (s_here || (!m_id.isEmpty() && !RemoteComputers::byId(m_id).isSetUp()))
        m_id.clear();
    if (qApp) {
        // Whoever asks first may be a thread that ends soon; answers would never arrive in it.
        moveToThread(qApp->thread());
        connect(qApp, &QCoreApplication::aboutToQuit, this, &WorkPlace::shutDown);
    }
}

WorkPlace::~WorkPlace()
{
    shutDown();
}

WorkPlace &WorkPlace::instance()
{
    static WorkPlace place;
    return place;
}

QString WorkPlace::computerId()
{
    WorkPlace &self = instance();
    QMutexLocker lock(&self.m_mutex);
    return self.m_id;
}

void WorkPlace::stayHere()
{
    s_here = true;
}

QJsonObject WorkPlace::about()
{
    const RemoteLink *there = link();
    return there ? there->about() : QJsonObject();
}

ExecutionProvider WorkPlace::provider()
{
    const QString name = about()[QStringLiteral("provider")].toString();
    return name.isEmpty() ? ExecutionProvider::Cpu : executionProviderFromString(name);
}

RemoteLink *WorkPlace::link()
{
    const QString id = computerId();
    return id.isEmpty() ? nullptr : linkTo(id);
}

RemoteLink *WorkPlace::linkTo(const QString &id)
{
    WorkPlace &self = instance();
    QMutexLocker lock(&self.m_mutex);
    if (self.m_down || id.isEmpty())
        return nullptr;
    if (RemoteLink *there = self.m_links.value(id))
        return there;
    return self.make(id);
}

RemoteLink *WorkPlace::make(const QString &id)
{
    if (!m_thread) {
        m_thread = new QThread;
        m_thread->setObjectName(QStringLiteral("other computers"));
        m_thread->start();
    }
    const RemoteComputer computer = RemoteComputers::byId(id);
    if (!computer.isValid() && !RemoteLink::s_instead)
        return nullptr;
    auto *link = new RemoteLink(computer);
    RemoteWeb::allow(link, false);
    link->moveToThread(m_thread);
    m_links.insert(id, link);
    connect(link, &RemoteLink::stateChanged, this, [this, id, link] {
        if (id != computerId())
            return;
        if (link->state() == RemoteLink::State::Ready)
            lookForModels();
        emit stateChanged();
    });
    return link;
}

QSet<QString> WorkPlace::modelsThere()
{
    WorkPlace &self = instance();
    QMutexLocker lock(&self.m_mutex);
    return self.m_id.isEmpty() ? QSet<QString>() : self.m_models;
}

void WorkPlace::setComputer(const QString &id)
{
    RemoteLink *before = nullptr;
    {
        QMutexLocker lock(&m_mutex);
        if (m_id == id)
            return;
        before = m_links.value(m_id);
        m_id = id;
        m_models.clear();
    }
    // Whoever still waits for that one to answer need not any longer.
    if (before && before->state() != RemoteLink::State::Ready)
        before->disconnectNow();
    QSettings().setValue(kKey, id);
    if (RemoteLink *there = link()) {
        if (there->state() == RemoteLink::State::Ready)
            lookForModels();
        else
            there->connectNow();
    }
    emit changed();
    emit stateChanged();
}

QString WorkPlace::name() const
{
    const QString id = computerId();
    return id.isEmpty() ? tr("This computer") : RemoteComputers::byId(id).name;
}

void WorkPlace::lookForModels()
{
    const QString id = computerId();
    RemoteLink *there = link();
    if (!there)
        return;
    there->ask({{"op", "models"}}, {}, this, [this, id](const RemoteAnswer &answer) {
        if (!answer.ok || id != computerId())
            return;
        {
            QMutexLocker lock(&m_mutex);
            m_models.clear();
            for (const QJsonValue &one : answer.data[QStringLiteral("models")].toArray())
                m_models.insert(one.toString());
        }
        emit modelsChanged();
    });
}

void WorkPlace::computersChanged()
{
    QList<RemoteLink *> gone;
    {
        QMutexLocker lock(&m_mutex);
        for (auto it = m_links.begin(); it != m_links.end();) {
            const RemoteComputer now = RemoteComputers::byId(it.key());
            const RemoteComputer was = it.value()->computer();
            it.value()->setComputer(now);
            // Connected to what it was before.
            if (!now.isValid() || now.host != was.host || now.user != was.user || now.port != was.port || now.keyFile != was.keyFile || now.program != was.program)
                gone << it.value();
            ++it;
        }
    }
    for (RemoteLink *link : gone)
        link->disconnectNow();
    if (isAway() && !RemoteComputers::byId(computerId()).isValid() && !RemoteLink::s_instead)
        setComputer(QString());
    emit stateChanged();
}

void WorkPlace::say(const QString &text)
{
    QMetaObject::invokeMethod(this, [this, text] { emit progress(text); }, Qt::QueuedConnection);
}

void WorkPlace::shutDown()
{
    QThread *thread = nullptr;
    QHash<QString, RemoteLink *> links;
    {
        QMutexLocker lock(&m_mutex);
        m_down = true;
        thread = std::exchange(m_thread, nullptr);
        links = std::exchange(m_links, {});
    }
    if (!thread)
        return;
    // They are not deleted: a thread that runs a model may still be in the middle of asking.
    // All it gets is that the program closes, and this is the end of it anyway.
    for (RemoteLink *link : links) {
        link->disconnect(this);
        link->retire();
    }
    // Its turn comes after the disconnects.
    auto *last = new QObject;
    last->moveToThread(thread);
    connect(thread, &QThread::finished, last, &QObject::deleteLater);
    QMetaObject::invokeMethod(last, [thread] { thread->quit(); }, Qt::QueuedConnection);
    if (thread->wait(8000))
        delete thread;
}
