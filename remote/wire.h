#ifndef REMOTEWIRE_H
#define REMOTEWIRE_H

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <optional>

// What two PicAnnotates tell each other: a small JSON object, and pieces of bytes beside it,
// such as an image. The same whether it goes through SSH or a pipe of the system.
struct RemoteMessage
{
    QJsonObject head;
    QVector<QByteArray> parts;
};

// Turns messages into bytes and back. Reads and writes nothing itself.
class RemoteWire
{
public:
    // Both sides have to speak the same. Goes up when they would misunderstand each other.
    static constexpr int kProtocol = 2;
    // The first thing the other side says. What comes before it is chatter of the shell
    // there, such as a greeting in somebody's .bashrc.
    static QByteArray greeting();

    static QByteArray packed(const RemoteMessage &message);

    void feed(const QByteArray &bytes);
    // The next whole message, or nothing yet. Nothing for ever once isBroken().
    std::optional<RemoteMessage> next();
    bool isBroken() const { return m_broken; }
    void reset();

    // Sizes beyond these are no message but a mistake or bad will.
    static constexpr quint32 kMostHead = 64u << 20;
    static constexpr quint32 kMostPart = 512u << 20;
    static constexpr quint32 kMostParts = 4096;

private:
    QByteArray m_bytes;
    qsizetype m_read = 0;    // how much of m_bytes has been taken already
    bool m_broken = false;
};

#endif // REMOTEWIRE_H
