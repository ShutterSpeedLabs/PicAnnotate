#include "bytepieces.h"

#include "bundledmodels.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <limits>

BytePieces::BytePieces()
    : m_letterOf(256)
{
    // GPT-2 writes every byte as a letter that can be seen.
    int next = 256;
    for (int byte = 0; byte < 256; ++byte) {
        const bool visible = (byte >= '!' && byte <= '~') || (byte >= 0xa1 && byte <= 0xac) || byte >= 0xae;
        const QChar letter(static_cast<char16_t>(visible ? byte : next++));
        m_letterOf[byte] = letter;
        m_byteOf.insert(letter, char(byte));
    }
}

bool BytePieces::load(const QString &vocabJson, const QString &mergesTxt, QString *error)
{
    m_ids.clear();
    m_pieces.clear();
    m_ranks.clear();
    const QByteArray vocab = BundledModels::bytes(vocabJson, error);
    const QByteArray merges = vocab.isEmpty() ? QByteArray() : BundledModels::bytes(mergesTxt, error);
    if (vocab.isEmpty() || merges.isEmpty())
        return false;
    const QJsonObject words = QJsonDocument::fromJson(vocab).object();
    m_ids.reserve(words.size());
    m_pieces.reserve(words.size());
    for (auto it = words.constBegin(); it != words.constEnd(); ++it) {
        m_ids.insert(it.key(), it.value().toInt());
        m_pieces.insert(it.value().toInt(), it.key());
    }
    int rank = 0;
    for (const QByteArray &one : merges.split('\n')) {
        const QString line = QString::fromUtf8(one).remove(QLatin1Char('\r'));
        if (line.isEmpty() || (rank == 0 && line.startsWith(QLatin1String("#version"))))
            continue;
        m_ranks.insert(line, rank++);
    }
    if (m_ids.size() > 1000 && m_ranks.size() > 1000)
        return true;
    m_ids.clear();
    if (error)
        *error = QCoreApplication::translate("BytePieces", "The word list of the language model cannot be read.");
    return false;
}

QStringList BytePieces::pieces(const QString &word) const
{
    QStringList parts;
    for (const QChar letter : word)
        parts.append(letter);
    while (parts.size() > 1) {
        int best = std::numeric_limits<int>::max();
        for (int i = 0; i + 1 < parts.size(); ++i)
            best = std::min(best, m_ranks.value(parts.at(i) + QLatin1Char(' ') + parts.at(i + 1), std::numeric_limits<int>::max()));
        if (best == std::numeric_limits<int>::max())
            break;
        QStringList joined;
        for (int i = 0; i < parts.size(); ++i) {
            if (i + 1 < parts.size() && m_ranks.value(parts.at(i) + QLatin1Char(' ') + parts.at(i + 1), -1) == best) {
                joined.append(parts.at(i) + parts.at(i + 1));
                ++i;
            } else {
                joined.append(parts.at(i));
            }
        }
        parts = joined;
    }
    return parts;
}

QVector<qint64> BytePieces::encode(const QString &text) const
{
    static const QRegularExpression words(
        QStringLiteral("(?i:'s|'t|'re|'ve|'m|'ll|'d)|[^\\r\\n\\p{L}\\p{N}]?\\p{L}+|\\p{N}| ?[^\\s\\p{L}\\p{N}]+[\\r\\n]*|\\s*[\\r\\n]+|\\s+(?!\\S)|\\s+"),
        QRegularExpression::UseUnicodePropertiesOption);
    QVector<qint64> ids;
    for (auto it = words.globalMatch(text.normalized(QString::NormalizationForm_C)); it.hasNext();) {
        QString letters;
        for (const char byte : it.next().captured().toUtf8())
            letters.append(m_letterOf.at(uchar(byte)));
        for (const QString &piece : pieces(letters)) {
            if (const auto id = m_ids.constFind(piece); id != m_ids.constEnd())
                ids.append(id.value());
        }
    }
    return ids;
}

QString BytePieces::decode(const QVector<qint64> &ids) const
{
    QByteArray bytes;
    for (const qint64 id : ids) {
        for (const QChar letter : m_pieces.value(int(id)))
            bytes.append(m_byteOf.value(letter));
    }
    return QString::fromUtf8(bytes);
}
