#ifndef SMALLTALKER_H
#define SMALLTALKER_H

#include "bytepieces.h"
#include "onnxsession.h"

#include <QList>
#include <QMap>
#include <QPair>
#include <QString>

#include <functional>

// The small language model that comes with PicAnnotate, Qwen3 0.6B. It reads one thing out of
// texts that LayoutAdvice's rules do not understand: which number of a dataset is which class.
// Of 36 made-up texts it read 33 rightly, and of those that it did not, it mostly said that there
// are no classes. At choosing folders (5 of 12) and at turning whole sentences into settings
// (6 of 12) it was of no use, so it is not asked about them.
//
// On the processor, in some seconds, and only when it is asked. Nothing leaves the computer.
// Not for the window's thread.
class SmallTalker
{
public:
    static QString modelId() { return QStringLiteral("qwen3-0.6b"); }
    // Whether its files are here.
    static bool isHere();

    // Reads the model, about 600 MB, unless that was done before.
    bool load(QString *error);
    bool load(const QString &modelPath, const QString &vocabJson, const QString &mergesTxt, QString *error);
    void unload();
    bool isLoaded() const { return m_session.isLoaded(); }

    using GoOn = std::function<bool()>;
    // Goes on with a conversation: `shots` are questions with the answers they should have. The
    // likeliest answer, always the same for the same question. Empty when `goOn` said no.
    QString answer(const QString &system, const QList<QPair<QString, QString>> &shots, const QString &question,
                   int mostPieces, const GoOn &goOn, QString *error);

    // The classes that a text gives numbers to. What is not in the text is left out.
    QMap<int, QString> classNamesIn(const QString &text, const GoOn &goOn, QString *error);

private:
    bool feed(const QVector<qint64> &ids, QVector<Tensor> *memory, qint64 *seen, int *likeliest, QString *error);

    OnnxSession m_session;
    BytePieces m_pieces;
    QStringList m_memoryNames;     // "past_key_values.0.key" ...
    QStringList m_wanted;          // the outputs: the answer and the memory after it
    QVector<Tensor> m_noMemory;
};

#endif // SMALLTALKER_H
