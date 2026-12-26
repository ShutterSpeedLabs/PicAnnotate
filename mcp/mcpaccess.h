#ifndef MCPACCESS_H
#define MCPACCESS_H

#include <QByteArray>
#include <QString>
#include <QStringList>

// What agents connecting over MCP may do: whether they may connect at all, the
// key they must present over HTTP, and the only folders they may read or write.
// Kept in QSettings, edited in AI > Agents (MCP).
namespace McpAccess {

bool enabled();
void setEnabled(bool on);

quint16 port();
void setPort(quint16 port);
inline constexpr quint16 kDefaultPort = 47800;

// Listen on every network interface rather than on this PC only.
bool networkAccess();
void setNetworkAccess(bool on);

// 256 random bits as hex, made on first use.
QString key();
QString newKey();
// Compares in constant time, so timing says nothing about the key.
bool keyMatches(const QByteArray &presented);

QStringList allowedFolders();
void setAllowedFolders(const QStringList &folders);

// A folder of a server in the network ("//server/share/x") on which no allowed folder is. Told from
// the name alone: only to look whether such a path exists would already connect to that server, and
// Windows may offer it the user's name and password.
bool isStrangeShare(const QString &path);

// `path` with links, "..", and short names resolved, so that is what gets
// checked and opened. Works for a file that does not exist yet (its nearest
// existing folder is resolved). Empty for a relative or malformed path, and for a strange share.
QString resolved(const QString &path);

// True when `path` resolves to an allowed folder or something inside one.
// `error` says what to do otherwise.
bool isAllowed(const QString &path, QString *error = nullptr);

} // namespace McpAccess

#endif // MCPACCESS_H
