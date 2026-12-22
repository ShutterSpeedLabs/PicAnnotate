#include "mcphost.h"

#include "mcpaccess.h"
#include "mcphttp.h"
#include "mcpserver.h"
#include "mcpstdio.h"
#include "mcptools.h"

#include "../picannotate.h"

#include <QNetworkInterface>

McpHost::McpHost(PicAnnotate *window, bool headless, QObject *parent)
    : QObject(parent)
    , m_server(new McpServer(this))
    , m_tools(new McpTools(window, m_server, headless, this))
    , m_http(new McpHttp(m_server, this))
    , m_pipe(new McpPipe(m_server, this))
{
    m_server->setInstructions(McpTools::instructions());
    connect(m_server, &McpServer::toolCalled, this, &McpHost::activity);
}

McpHost::~McpHost()
{
    // The doors close before the tools go, so no request finds them half gone.
    m_http->stop();
    m_pipe->stop();
}

void McpHost::apply()
{
    m_problem.clear();
    m_http->stop();
    if (McpAccess::enabled()) {
        QString error;
        if (!m_http->start(McpAccess::port(), McpAccess::networkAccess(), &error))
            m_problem = error;
        if (!m_pipe->start(&error))
            m_problem += (m_problem.isEmpty() ? QString() : QStringLiteral(" ")) + error;
    } else {
        m_pipe->stop();
    }
    emit changed();
}

bool McpHost::isOn() const
{
    return m_http->isRunning();
}

QString McpHost::address() const
{
    return QStringLiteral("http://127.0.0.1:%1/mcp").arg(McpAccess::port());
}

QStringList McpHost::networkAddresses() const
{
    QStringList out;
    const auto addresses = QNetworkInterface::allAddresses();
    for (const QHostAddress &a : addresses) {
        if (a.protocol() == QAbstractSocket::IPv4Protocol && !a.isLoopback() && !a.isLinkLocal())
            out << QStringLiteral("http://%1:%2/mcp").arg(a.toString()).arg(McpAccess::port());
    }
    return out;
}
