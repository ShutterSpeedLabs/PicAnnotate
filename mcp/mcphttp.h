#ifndef MCPHTTP_H
#define MCPHTTP_H

#include "mcpserver.h"

#include <QObject>
#include <QSet>

class QTcpServer;
class QTcpSocket;
class QTimer;

// MCP's Streamable HTTP transport: POST /mcp, one JSON-RPC message per request,
// answered with one JSON object. Every request needs the access key, and is
// checked for it before its body is read. Requests a web page could make
// through a browser are refused (Origin and Host), whatever key they carry.
class McpHttp : public QObject
{
    Q_OBJECT
public:
    explicit McpHttp(McpServer *server, QObject *parent = nullptr);
    ~McpHttp() override;

    // On this PC only, or on every interface when `network`.
    bool start(quint16 port, bool network, QString *error);
    void stop();
    bool isRunning() const;
    quint16 port() const;

    static constexpr int kMaxHeaderBytes = 16 * 1024;
    static constexpr int kMaxBodyBytes = 32 * 1024 * 1024;
    static constexpr int kMaxConnections = 32;

private:
    void onNewConnection();

    McpServer *m_server;
    QTcpServer *m_tcp;
    bool m_network = false;
    QSet<QObject *> m_connections;

    friend class McpHttpConnection;
};

#endif // MCPHTTP_H
