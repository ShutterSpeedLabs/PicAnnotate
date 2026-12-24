#include "mcpserver.h"

#include "../ui/branding.h"

#include <QBuffer>
#include <QJsonArray>
#include <QJsonDocument>

#include <cmath>

namespace {

constexpr int kInvalidRequest = -32600;
constexpr int kMethodNotFound = -32601;
constexpr int kInvalidParams = -32602;
constexpr int kHeaderMismatch = -32020;
constexpr int kUnsupportedVersion = -32022;

const QString kMetaVersion = QStringLiteral("io.modelcontextprotocol/protocolVersion");
const QString kMetaCapabilities = QStringLiteral("io.modelcontextprotocol/clientCapabilities");
const QString kMetaClient = QStringLiteral("io.modelcontextprotocol/clientInfo");
const QString kMetaServer = QStringLiteral("io.modelcontextprotocol/serverInfo");

const QStringList kLegacyVersions = {QStringLiteral("2025-11-25"), QStringLiteral("2025-06-18"),
                                     QStringLiteral("2025-03-26"), QStringLiteral("2024-11-05")};

QString clientName(const QJsonObject &info)
{
    // Shown in the window, so keep it to one short line whatever was sent.
    const QString title = info.value(QStringLiteral("title")).toString();
    return (title.isEmpty() ? info.value(QStringLiteral("name")).toString() : title)
        .simplified().left(40);
}

// Header values that are not plain ASCII travel as "=?base64?...?=".
QByteArray decodedHeader(const QByteArray &value)
{
    if (value.startsWith("=?base64?") && value.endsWith("?="))
        return QByteArray::fromBase64(value.mid(9, value.size() - 11));
    return value;
}

QString typeName(const QJsonValue &v)
{
    switch (v.type()) {
    case QJsonValue::Bool: return QStringLiteral("boolean");
    case QJsonValue::Double: return QStringLiteral("number");
    case QJsonValue::String: return QStringLiteral("string");
    case QJsonValue::Array: return QStringLiteral("array");
    case QJsonValue::Object: return QStringLiteral("object");
    default: return QStringLiteral("null");
    }
}

} // namespace

const QString McpServer::kModernVersion = QStringLiteral("2026-07-28");

QStringList McpServer::supportedVersions()
{
    return QStringList{kModernVersion} + kLegacyVersions;
}

McpServer::McpServer(QObject *parent)
    : QObject(parent)
{
}

void McpServer::addTool(const McpTool &tool)
{
    Q_ASSERT(!m_byName.contains(tool.name));
    m_byName.insert(tool.name, int(m_tools.size()));
    m_tools.append(tool);
}

QJsonObject McpServer::serverInfo() const
{
    return {{QStringLiteral("name"), QStringLiteral("picannotate")},
            {QStringLiteral("title"), QStringLiteral("PicAnnotate")},
            {QStringLiteral("version"), Branding::version()}};
}

McpServer::Reply McpServer::errorReply(const QJsonValue &id, int code, const QString &text,
                                       int httpStatus, const QJsonValue &data)
{
    QJsonObject error{{QStringLiteral("code"), code}, {QStringLiteral("message"), text}};
    if (!data.isNull() && !data.isUndefined())
        error.insert(QStringLiteral("data"), data);
    QJsonObject message{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                        {QStringLiteral("error"), error}};
    if (id.isString() || id.isDouble())
        message.insert(QStringLiteral("id"), id);
    return {message, httpStatus};
}

QJsonObject McpServer::finishResult(QJsonObject result, bool modern) const
{
    if (modern) {
        result.insert(QStringLiteral("resultType"), QStringLiteral("complete"));
        result.insert(QStringLiteral("_meta"), QJsonObject{{kMetaServer, serverInfo()}});
    }
    return result;
}

void McpServer::handle(const QJsonObject &message, const Headers *headers, const Send &send)
{
    const QJsonValue id = message.value(QStringLiteral("id"));
    const QString method = message.value(QStringLiteral("method")).toString();

    if (message.value(QStringLiteral("jsonrpc")).toString() != QLatin1String("2.0")
        || method.isEmpty()) {
        send(errorReply(id, kInvalidRequest, QStringLiteral("Not a JSON-RPC 2.0 request."), 400));
        return;
    }
    if (!message.contains(QStringLiteral("id"))) {
        send({QJsonObject(), 202});   // a notification: nothing here needs one
        return;
    }
    if (!id.isString() && !id.isDouble()) {
        send(errorReply(QJsonValue(), kInvalidRequest,
                        QStringLiteral("The request id must be a string or a number."), 400));
        return;
    }

    const QJsonObject params = message.value(QStringLiteral("params")).toObject();
    const QJsonObject meta = params.value(QStringLiteral("_meta")).toObject();
    const QByteArray headerVersion = headers ? headers->value("mcp-protocol-version") : QByteArray();

    // A request is of the modern era when it says so in _meta (or, over HTTP,
    // in the version header); everything else is served the old way.
    const bool modern = meta.contains(kMetaVersion)
                        || headerVersion == kModernVersion.toLatin1()
                        || method == QLatin1String("server/discover");
    if (modern) {
        const QJsonValue version = meta.value(kMetaVersion);
        if (!version.isString() || !meta.value(kMetaCapabilities).isObject()) {
            send(errorReply(id, kInvalidParams,
                            QStringLiteral("_meta must carry %1 and %2.")
                                .arg(kMetaVersion, kMetaCapabilities), 400));
            return;
        }
        if (headers) {
            const QByteArray headerMethod = headers->value("mcp-method");
            QString mismatch;
            if (headerVersion != version.toString().toUtf8())
                mismatch = QStringLiteral("MCP-Protocol-Version");
            else if (headerMethod != method.toUtf8())
                mismatch = QStringLiteral("Mcp-Method");
            else if (method == QLatin1String("tools/call")
                     && decodedHeader(headers->value("mcp-name"))
                            != params.value(QStringLiteral("name")).toString().toUtf8())
                mismatch = QStringLiteral("Mcp-Name");
            if (!mismatch.isEmpty()) {
                send(errorReply(id, kHeaderMismatch,
                                QStringLiteral("Header mismatch: %1 is missing or differs from "
                                               "the request body.").arg(mismatch), 400));
                return;
            }
        }
        if (version.toString() != kModernVersion) {
            send(errorReply(id, kUnsupportedVersion, QStringLiteral("Unsupported protocol version"),
                            400,
                            QJsonObject{{QStringLiteral("supported"),
                                         QJsonArray::fromStringList(supportedVersions())},
                                        {QStringLiteral("requested"), version}}));
            return;
        }
    }

    const auto reply = [&id, &send](const QJsonObject &result) {
        send({QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                          {QStringLiteral("id"), id},
                          {QStringLiteral("result"), result}}, 200});
    };

    if (method == QLatin1String("server/discover")) {
        reply(finishResult({{QStringLiteral("supportedVersions"),
                             QJsonArray::fromStringList(supportedVersions())},
                            {QStringLiteral("capabilities"),
                             QJsonObject{{QStringLiteral("tools"), QJsonObject()}}},
                            {QStringLiteral("instructions"), m_instructions},
                            {QStringLiteral("ttlMs"), 3600000},
                            {QStringLiteral("cacheScope"), QStringLiteral("private")}}, true));
        return;
    }
    if (method == QLatin1String("tools/list")) {
        reply(toolsListResult(modern));
        return;
    }
    if (method == QLatin1String("tools/call")) {
        const QString client = modern ? clientName(meta.value(kMetaClient).toObject())
                                      : m_legacyClient;
        callTool(id, params, modern, client, send);
        return;
    }
    if (!modern && method == QLatin1String("initialize")) {
        const QString wanted = params.value(QStringLiteral("protocolVersion")).toString();
        m_legacyClient = clientName(params.value(QStringLiteral("clientInfo")).toObject());
        reply({{QStringLiteral("protocolVersion"),
                kLegacyVersions.contains(wanted) ? wanted : kLegacyVersions.first()},
               {QStringLiteral("capabilities"),
                QJsonObject{{QStringLiteral("tools"), QJsonObject()}}},
               {QStringLiteral("serverInfo"), serverInfo()},
               {QStringLiteral("instructions"), m_instructions}});
        return;
    }
    if (!modern && method == QLatin1String("ping")) {
        reply({});
        return;
    }
    send(errorReply(id, kMethodNotFound, QStringLiteral("Method not found: %1").arg(method.left(80)),
                    modern ? 404 : 200));
}

QJsonObject McpServer::toolsListResult(bool modern) const
{
    QJsonArray list;
    for (const McpTool &tool : m_tools) {
        list.append(QJsonObject{
            {QStringLiteral("name"), tool.name},
            {QStringLiteral("title"), tool.title},
            {QStringLiteral("description"), tool.description},
            {QStringLiteral("inputSchema"), tool.inputSchema},
            {QStringLiteral("annotations"),
             QJsonObject{{QStringLiteral("title"), tool.title},
                         {QStringLiteral("readOnlyHint"), tool.readOnly},
                         {QStringLiteral("destructiveHint"), tool.destructive},
                         {QStringLiteral("openWorldHint"), false}}}});
    }
    QJsonObject result{{QStringLiteral("tools"), list}};
    if (modern) {
        result.insert(QStringLiteral("ttlMs"), 3600000);
        result.insert(QStringLiteral("cacheScope"), QStringLiteral("private"));
    }
    return finishResult(result, modern);
}

void McpServer::callTool(const QJsonValue &id, const QJsonObject &params, bool modern,
                         const QString &client, const Send &send)
{
    const QString name = params.value(QStringLiteral("name")).toString();
    const auto found = m_byName.constFind(name);
    if (found == m_byName.constEnd()) {
        send(errorReply(id, kInvalidParams, QStringLiteral("Unknown tool: %1").arg(name.left(80)),
                        modern ? 400 : 200));
        return;
    }
    const McpTool &tool = m_tools.at(found.value());

    const auto finish = [this, id, modern, send](const McpResult &outcome) {
        QJsonArray content;
        QJsonObject result;
        if (outcome.error.isEmpty()) {
            for (const QImage &image : outcome.images) {
                QByteArray bytes;
                QBuffer buffer(&bytes);
                buffer.open(QIODevice::WriteOnly);
                image.save(&buffer, "JPEG", 85);
                content.append(QJsonObject{
                    {QStringLiteral("type"), QStringLiteral("image")},
                    {QStringLiteral("data"), QString::fromLatin1(bytes.toBase64())},
                    {QStringLiteral("mimeType"), QStringLiteral("image/jpeg")}});
            }
            content.append(QJsonObject{
                {QStringLiteral("type"), QStringLiteral("text")},
                {QStringLiteral("text"),
                 QString::fromUtf8(QJsonDocument(outcome.data).toJson(QJsonDocument::Compact))}});
            result.insert(QStringLiteral("structuredContent"), outcome.data);
        } else {
            content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                       {QStringLiteral("text"), outcome.error}});
        }
        result.insert(QStringLiteral("content"), content);
        result.insert(QStringLiteral("isError"), !outcome.error.isEmpty());
        send({QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                          {QStringLiteral("id"), id},
                          {QStringLiteral("result"), finishResult(result, modern)}}, 200});
    };

    // Reported as a failed call rather than a protocol error, so the agent
    // reads it and can correct itself.
    const QJsonValue given = params.value(QStringLiteral("arguments"));
    const QJsonValue arguments = given.isUndefined() || given.isNull() ? QJsonValue(QJsonObject())
                                                                       : given;
    const QString problem = schemaProblem(arguments, tool.inputSchema);
    if (!problem.isEmpty()) {
        finish(McpResult::fail(QStringLiteral("Wrong arguments for %1: %2").arg(name, problem)));
        return;
    }
    emit toolCalled(client.isEmpty() ? QStringLiteral("An agent") : client, tool.title);
    m_callClient = client;
    tool.run(arguments.toObject(), finish);
}

QString McpServer::schemaProblem(const QJsonValue &value, const QJsonObject &schema,
                                 const QString &path)
{
    const QString where = path.isEmpty() ? QStringLiteral("arguments") : path;
    const QString type = schema.value(QStringLiteral("type")).toString();
    const QString actual = typeName(value);
    if (type == QLatin1String("integer")) {
        const double number = value.toDouble();
        if (!value.isDouble() || !std::isfinite(number) || number != std::floor(number)
            || std::fabs(number) > 1e9)
            return QStringLiteral("%1 must be a whole number").arg(where);
    } else if (!type.isEmpty() && type != actual) {
        return QStringLiteral("%1 must be of type %2, not %3").arg(where, type, actual);
    }
    const QJsonArray allowed = schema.value(QStringLiteral("enum")).toArray();
    if (!allowed.isEmpty() && !allowed.contains(value)) {
        QStringList names;
        for (const QJsonValue &v : allowed)
            names << v.toVariant().toString();
        return QStringLiteral("%1 must be one of: %2").arg(where, names.join(QStringLiteral(", ")));
    }
    if (value.isDouble()) {
        const double number = value.toDouble();
        if (!std::isfinite(number))
            return QStringLiteral("%1 must be a finite number").arg(where);
        if (schema.contains(QStringLiteral("minimum"))
            && number < schema.value(QStringLiteral("minimum")).toDouble())
            return QStringLiteral("%1 must be at least %2")
                .arg(where).arg(schema.value(QStringLiteral("minimum")).toDouble());
        if (schema.contains(QStringLiteral("maximum"))
            && number > schema.value(QStringLiteral("maximum")).toDouble())
            return QStringLiteral("%1 must be at most %2")
                .arg(where).arg(schema.value(QStringLiteral("maximum")).toDouble());
    }
    if (value.isArray()) {
        const QJsonArray array = value.toArray();
        if (array.size() < schema.value(QStringLiteral("minItems")).toInt(0))
            return QStringLiteral("%1 needs at least %2 item(s)")
                .arg(where).arg(schema.value(QStringLiteral("minItems")).toInt());
        if (schema.contains(QStringLiteral("maxItems"))
            && array.size() > schema.value(QStringLiteral("maxItems")).toInt())
            return QStringLiteral("%1 takes at most %2 item(s)")
                .arg(where).arg(schema.value(QStringLiteral("maxItems")).toInt());
        const QJsonObject items = schema.value(QStringLiteral("items")).toObject();
        if (!items.isEmpty()) {
            for (int i = 0; i < array.size(); ++i) {
                const QString problem =
                    schemaProblem(array.at(i), items, QStringLiteral("%1[%2]").arg(where).arg(i));
                if (!problem.isEmpty())
                    return problem;
            }
        }
    }
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        const QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
        for (const QJsonValue &required : schema.value(QStringLiteral("required")).toArray()) {
            if (!object.contains(required.toString()))
                return QStringLiteral("%1 is missing \"%2\"").arg(where, required.toString());
        }
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (!properties.contains(it.key())) {
                if (schema.value(QStringLiteral("additionalProperties")).toBool(true))
                    continue;
                return QStringLiteral("%1 has no \"%2\"; it takes: %3")
                    .arg(where, it.key(), properties.keys().join(QStringLiteral(", ")));
            }
            const QString problem = schemaProblem(
                it.value(), properties.value(it.key()).toObject(),
                path.isEmpty() ? it.key() : path + QLatin1Char('.') + it.key());
            if (!problem.isEmpty())
                return problem;
        }
    }
    return {};
}
