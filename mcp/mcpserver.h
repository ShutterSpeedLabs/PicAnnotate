#ifndef MCPSERVER_H
#define MCPSERVER_H

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QObject>
#include <QVector>

#include <functional>

// One thing an agent can do. `run` gets the validated arguments and calls
// `done` exactly once, now or later.
struct McpResult
{
    QJsonObject data;
    QVector<QImage> images;
    QString error;   // non-empty: the call failed, and this tells the agent why

    static McpResult fail(const QString &message) { McpResult r; r.error = message; return r; }
    static McpResult ok(const QJsonObject &data) { McpResult r; r.data = data; return r; }
};
using McpDone = std::function<void(const McpResult &)>;

struct McpTool
{
    QString name;
    QString title;
    QString description;
    QJsonObject inputSchema;
    bool readOnly = false;
    bool destructive = false;   // can lose something Undo does not bring back
    std::function<void(const QJsonObject &arguments, const McpDone &done)> run;
};

// The Model Context Protocol itself, whatever carries the messages. Serves both
// eras: revision 2026-07-28, where every request stands alone and carries its
// version in _meta, and 2025-11-25 and earlier, which open with `initialize`.
class McpServer : public QObject
{
    Q_OBJECT
public:
    explicit McpServer(QObject *parent = nullptr);

    void setInstructions(const QString &text) { m_instructions = text; }
    void addTool(const McpTool &tool);
    const QVector<McpTool> &tools() const { return m_tools; }

    // The name of the agent whose call is being started, as it gave it; empty
    // when it gave none. Only meaningful while a tool's handler is entered.
    QString callingClient() const { return m_callClient; }

    // The HTTP headers the protocol mirrors from the body, lower-case names.
    // Null for a transport without headers.
    using Headers = QHash<QByteArray, QByteArray>;

    struct Reply
    {
        QJsonObject message;    // empty for a notification: nothing to send
        int httpStatus = 200;
    };
    using Send = std::function<void(const Reply &)>;

    // `message` is one JSON-RPC message. `send` is called exactly once.
    void handle(const QJsonObject &message, const Headers *headers, const Send &send);

    static Reply errorReply(const QJsonValue &id, int code, const QString &text, int httpStatus,
                            const QJsonValue &data = QJsonValue());

    static const QString kModernVersion;
    static QStringList supportedVersions();

    // Checks `value` against the parts of JSON Schema the tools use (type,
    // properties, required, additionalProperties, enum, items, minimum,
    // maximum, minItems). Empty when it fits; otherwise what is wrong, by path.
    static QString schemaProblem(const QJsonValue &value, const QJsonObject &schema,
                                 const QString &path = QString());

signals:
    // For the status bar: who is doing what.
    void toolCalled(const QString &client, const QString &toolTitle);

private:
    QJsonObject toolsListResult(bool modern) const;
    void callTool(const QJsonValue &id, const QJsonObject &params, bool modern,
                  const QString &client, const Send &send);
    QJsonObject finishResult(QJsonObject result, bool modern) const;
    QJsonObject serverInfo() const;

    QVector<McpTool> m_tools;
    QHash<QString, int> m_byName;
    QString m_instructions;
    QString m_legacyClient;   // named once, in `initialize`; display only
    QString m_callClient;     // who the call being started came from
};

#endif // MCPSERVER_H
