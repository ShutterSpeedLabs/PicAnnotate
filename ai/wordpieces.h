#ifndef WORDPIECES_H
#define WORDPIECES_H

#include <QHash>
#include <QString>
#include <QVector>

// Splits text the way BERT (the uncased one) learned to read it: small letters without
// accents, punctuation apart, and words it does not know in pieces that it does.
class WordPieces
{
public:
    // `path` is BERT's vocab.txt, one piece to a line.
    bool load(const QString &path, QString *error);
    bool isLoaded() const { return !m_ids.isEmpty(); }

    QVector<qint64> encode(const QString &text) const;
    // The number of one piece such as "[CLS]" or ".", or -1.
    qint64 id(const QString &piece) const { return m_ids.value(piece, -1); }

private:
    QHash<QString, qint64> m_ids;
};

#endif // WORDPIECES_H
