#include "wordpieces.h"

#include <QFile>
#include <QObject>
#include <QStringList>

namespace {

// Writing without spaces between words: every sign is a word of its own.
bool isIdeograph(char32_t c)
{
    return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) || (c >= 0xF900 && c <= 0xFAFF)
           || (c >= 0x20000 && c <= 0x2CEAF) || (c >= 0x2F800 && c <= 0x2FA1F);
}

bool isPunctuation(char32_t c)
{
    // Everything in ASCII that is neither letter nor digit, such as $ and +, too.
    if ((c >= 33 && c <= 47) || (c >= 58 && c <= 64) || (c >= 91 && c <= 96) || (c >= 123 && c <= 126))
        return true;
    return QChar::isPunct(c);
}

} // namespace

bool WordPieces::load(const QString &path, QString *error)
{
    m_ids.clear();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QObject::tr("The word list %1 is missing. Download the model again.").arg(path);
        return false;
    }
    qint64 number = 0;
    while (!file.atEnd()) {
        QByteArray line = file.readLine();
        while (line.endsWith('\n') || line.endsWith('\r'))
            line.chop(1);
        m_ids.insert(QString::fromUtf8(line), number++);
    }
    if (id(QStringLiteral("[CLS]")) < 0 || id(QStringLiteral("[SEP]")) < 0 || id(QStringLiteral("[UNK]")) < 0) {
        m_ids.clear();
        if (error)
            *error = QObject::tr("%1 is not a BERT word list.").arg(path);
        return false;
    }
    return true;
}

QVector<qint64> WordPieces::encode(const QString &text) const
{
    QStringList words;
    QString word;
    const auto endWord = [&] {
        if (!word.isEmpty())
            words.append(word);
        word.clear();
    };
    const QList<uint> signs = text.toLower().normalized(QString::NormalizationForm_D).toUcs4();
    for (const uint sign : signs) {
        const char32_t c = sign;
        if (QChar::category(c) == QChar::Mark_NonSpacing)
            continue;   // an accent, apart from its letter by now
        if (QChar::isSpace(c)) {
            endWord();
        } else if (isPunctuation(c) || isIdeograph(c)) {
            endWord();
            words.append(QString::fromUcs4(&c, 1));
        } else if (c != 0 && c != 0xFFFD && QChar::category(c) != QChar::Other_Control && QChar::category(c) != QChar::Other_Format) {
            word += QString::fromUcs4(&c, 1);
        }
    }
    endWord();

    const qint64 unknown = id(QStringLiteral("[UNK]"));
    QVector<qint64> ids;
    for (const QString &whole : std::as_const(words)) {
        // The longest known beginning, again and again.
        QVector<qint64> pieces;
        for (int from = 0; from < whole.size();) {
            int to = int(whole.size());
            qint64 piece = -1;
            for (; to > from; --to) {
                const QString part = (from > 0 ? QStringLiteral("##") : QString()) + whole.mid(from, to - from);
                piece = id(part);
                if (piece >= 0)
                    break;
            }
            if (piece < 0) {
                pieces = {unknown};
                break;
            }
            pieces.append(piece);
            from = to;
        }
        ids += pieces;
    }
    return ids;
}
