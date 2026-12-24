#ifndef REMOTEHELPER_H
#define REMOTEHELPER_H

#include "wire.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>

class HelperImages;
class HelperModels;
class QLocalServer;
class QLocalSocket;
class QTimer;

// One request, on its way through the helper. Answered once, from any thread.
class HelperCall
{
public:
    HelperCall(QObject *session, const RemoteMessage &message, const std::function<void(const RemoteMessage &)> &send);

    const QJsonObject &head() const { return m_message.head; }
    const QVector<QByteArray> &parts() const { return m_message.parts; }
    QByteArray part(int index) const { return m_message.parts.value(index); }
    QString text(const char *key) const { return m_message.head[QLatin1String(key)].toString(); }
    // Who asked; gone when the connection is.
    QObject *session() const { return m_session; }

    void answer(const QJsonObject &data = {}, const QVector<QByteArray> &parts = {}) const;
    // `code` is for the program there, `error` for the person.
    void refuse(const QString &code, const QString &error, const QJsonObject &data = {}) const;

private:
    QPointer<QObject> m_session;
    RemoteMessage m_message;
    std::function<void(const RemoteMessage &)> m_send;
};
using HelperCallPtr = std::shared_ptr<HelperCall>;

// PicAnnotate without a window, doing the heavy work for a window on another computer.
//
// It runs in the session of the person who is logged in on this computer, where the graphics
// card is, and goes on when a connection breaks. SSH only starts the relay (see relay.h),
// which passes on bytes between the connection and the pipe that this one listens at. The
// pipe is open for the same user only.
class RemoteHelper : public QObject
{
    Q_OBJECT
public:
    explicit RemoteHelper(QObject *parent = nullptr);
    ~RemoteHelper() override;

    // False when another one is at work already, or the pipe cannot be made.
    bool start(QString *error);
    static QString pipeName();
    // Where it keeps what it was sent: models, images, trainings.
    static QString folder();

    // What can be asked: the name of a request, and who answers it on this thread.
    using Handler = std::function<void(const HelperCallPtr &)>;
    void handle(const QString &op, const Handler &handler) { m_handlers.insert(op, handler); }
    // Says something to one connection that it did not ask for.
    void tell(QObject *session, const QJsonObject &head, const QVector<QByteArray> &parts = {});
    // Keeps the helper alive without a connection: a training is at work.
    void setBusy(const QString &what, bool busy);

    HelperImages &images() { return *m_images; }

    // Quits the program when nobody has asked for this long and nothing is at work.
    static int s_idleMs;

signals:
    void sessionClosed(QObject *session);

private:
    void onConnection();
    void onMessage(QLocalSocket *socket, const RemoteMessage &message);
    void send(QLocalSocket *socket, const RemoteMessage &message);
    void sayHello(const HelperCallPtr &call);
    void look();

    QLocalServer *m_server;
    QTimer *m_idle;
    qint64 m_lastWork = 0;
    QHash<QString, Handler> m_handlers;
    QHash<QLocalSocket *, std::shared_ptr<RemoteWire>> m_sessions;
    QSet<QString> m_busy;
    std::unique_ptr<HelperImages> m_images;
    std::unique_ptr<HelperModels> m_models;
};

// `PicAnnotate --helper`: runs one until it is not needed any more.
int runHelper();

#endif // REMOTEHELPER_H
