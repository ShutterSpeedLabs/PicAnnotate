#ifndef MCPSTDIO_H
#define MCPSTDIO_H

#include "mcpserver.h"

#include <QObject>

#include <memory>

class QLocalServer;
class QLocalSocket;
class QThread;

// Newline-delimited JSON-RPC over a pipe only this Windows user can open. How
// `PicAnnotate --mcp-stdio`, started by an agent, reaches the open window.
class McpPipe : public QObject
{
    Q_OBJECT
public:
    explicit McpPipe(McpServer *server, QObject *parent = nullptr);
    bool start(QString *error);
    void stop();
    static QString name();

private:
    McpServer *m_server;
    QLocalServer *m_pipe;
};

// This process's own standard input and output, read on a thread because
// Windows pipes cannot be waited on by an event loop.
class McpStdio : public QObject
{
    Q_OBJECT
public:
    explicit McpStdio(QObject *parent = nullptr);
    ~McpStdio() override;
    void start();
    void write(const QByteArray &line);   // one message; the newline is added

signals:
    void line(const QByteArray &message);
    void closed();   // the agent closed our input: time to go

private:
    std::unique_ptr<QThread> m_reader;
};

// Serves `server` on standard input and output (`--mcp-headless`).
void serveStdio(McpServer *server, McpStdio *stdio);

// `--mcp-stdio`: passes messages between the agent that started this process
// and the PicAnnotate window, opening the window first if there is none.
class McpBridge : public QObject
{
    Q_OBJECT
public:
    explicit McpBridge(QObject *parent = nullptr);
    void start();

private:
    void onLine(const QByteArray &message);
    void connectToWindow();
    void failPending(const QString &reason);

    McpStdio *m_stdio;
    QLocalSocket *m_socket;
    QList<QByteArray> m_pending;
    bool m_connecting = false;
    int m_attempts = 0;
};

#endif // MCPSTDIO_H
