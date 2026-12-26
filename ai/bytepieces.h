#ifndef BYTEPIECES_H
#define BYTEPIECES_H

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

// Splits text into the pieces that Qwen's language models know, and puts pieces together to
// text again. Byte pairs as in GPT-2, so no text is unknown to it. Reads the vocab.json and
// merges.txt that come with the model.
class BytePieces
{
public:
    BytePieces();
    bool load(const QString &vocabJson, const QString &mergesTxt, QString *error);
    bool isLoaded() const { return !m_ids.isEmpty(); }

    // Text alone: what looks like a marker of the model, "<|im_end|>", is text like any other.
    QVector<qint64> encode(const QString &text) const;
    // Pieces that are not in the vocabulary, the markers, are left out.
    QString decode(const QVector<qint64> &ids) const;

private:
    QStringList pieces(const QString &word) const;

    QHash<QString, int> m_ids;
    QHash<int, QString> m_pieces;
    QHash<QString, int> m_ranks;
    QVector<QChar> m_letterOf;        // for each byte
    QHash<QChar, char> m_byteOf;
};

#endif // BYTEPIECES_H
