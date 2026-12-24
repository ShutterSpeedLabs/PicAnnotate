#include "wire.h"

#include <QJsonDocument>
#include <QtEndian>

namespace {

constexpr quint32 kMark = 0x50413031;    // "PA01"

void append(QByteArray *out, quint32 number)
{
    char bytes[4];
    qToBigEndian(number, bytes);
    out->append(bytes, 4);
}

quint32 numberAt(const QByteArray &bytes, qsizetype at)
{
    return qFromBigEndian<quint32>(bytes.constData() + at);
}

} // namespace

QByteArray RemoteWire::greeting()
{
    return "\nPICANNOTATE-HELPER\n";
}

QByteArray RemoteWire::packed(const RemoteMessage &message)
{
    const QByteArray head = QJsonDocument(message.head).toJson(QJsonDocument::Compact);
    qsizetype size = 12 + head.size();
    for (const QByteArray &part : message.parts)
        size += 4 + part.size();
    QByteArray out;
    out.reserve(size);
    append(&out, kMark);
    append(&out, quint32(head.size()));
    append(&out, quint32(message.parts.size()));
    for (const QByteArray &part : message.parts)
        append(&out, quint32(part.size()));
    out += head;
    for (const QByteArray &part : message.parts)
        out += part;
    return out;
}

void RemoteWire::reset()
{
    m_bytes.clear();
    m_read = 0;
    m_broken = false;
}

void RemoteWire::feed(const QByteArray &bytes)
{
    if (m_broken)
        return;
    // Moved to the front only now and then: with a large image it would be moved for each piece.
    if (m_read > 0 && m_read >= m_bytes.size() / 2) {
        m_bytes.remove(0, m_read);
        m_read = 0;
    }
    m_bytes += bytes;
}

std::optional<RemoteMessage> RemoteWire::next()
{
    const qsizetype there = m_bytes.size() - m_read;
    if (m_broken || there < 12)
        return std::nullopt;
    const quint32 headSize = numberAt(m_bytes, m_read + 4);
    const quint32 count = numberAt(m_bytes, m_read + 8);
    if (numberAt(m_bytes, m_read) != kMark || headSize > kMostHead || count > kMostParts) {
        m_broken = true;
        return std::nullopt;
    }
    const qsizetype sizes = m_read + 12;
    if (there < 12 + qsizetype(count) * 4)
        return std::nullopt;
    qsizetype whole = 12 + qsizetype(count) * 4 + headSize;
    for (quint32 i = 0; i < count; ++i) {
        const quint32 size = numberAt(m_bytes, sizes + qsizetype(i) * 4);
        if (size > kMostPart) {
            m_broken = true;
            return std::nullopt;
        }
        whole += size;
    }
    if (there < whole)
        return std::nullopt;

    RemoteMessage message;
    qsizetype at = sizes + qsizetype(count) * 4;
    QJsonParseError error;
    const QJsonDocument head = QJsonDocument::fromJson(QByteArrayView(m_bytes).sliced(at, headSize).toByteArray(), &error);
    if (!head.isObject()) {
        m_broken = true;
        return std::nullopt;
    }
    message.head = head.object();
    at += headSize;
    message.parts.reserve(count);
    for (quint32 i = 0; i < count; ++i) {
        const qsizetype size = numberAt(m_bytes, sizes + qsizetype(i) * 4);
        message.parts.append(m_bytes.mid(at, size));
        at += size;
    }
    m_read += whole;
    if (m_read == m_bytes.size()) {
        m_bytes.clear();
        m_read = 0;
    }
    return message;
}
