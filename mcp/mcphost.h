#ifndef MCPHOST_H
#define MCPHOST_H

#include <QObject>

class McpHttp;
class McpPipe;
class McpServer;
class McpTools;
class PicAnnotate;

// MCP for one PicAnnotate window: the tools, and the doors agents come in by,
// opened and closed as AI > Agents (MCP) says.
class McpHost : public QObject
{
    Q_OBJECT
public:
    McpHost(PicAnnotate *window, bool headless, QObject *parent = nullptr);
    ~McpHost() override;

    McpServer *server() const { return m_server; }

    // Reads the settings and opens or closes the doors to match.
    void apply();

    bool isOn() const;
    QString problem() const { return m_problem; }   // why a door did not open
    QString address() const;                        // for agents on this PC
    QStringList networkAddresses() const;           // for agents elsewhere

signals:
    void changed();
    // An agent has started doing something.
    void activity(const QString &client, const QString &what);

private:
    McpServer *m_server;
    McpTools *m_tools;
    McpHttp *m_http;
    McpPipe *m_pipe;
    QString m_problem;
};

#endif // MCPHOST_H
