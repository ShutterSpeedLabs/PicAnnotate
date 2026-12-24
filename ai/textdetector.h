#ifndef TEXTDETECTOR_H
#define TEXTDETECTOR_H

#include "detector.h"
#include "onnxsession.h"
#include "wordpieces.h"

// Finds whatever is asked for in words, "forklift, yellow helmet", with Grounding DINO.
//
//   in   pixel_values [1, 3, 800, 800], pixel_mask, and the phrases as word pieces, each
//        phrase ended by a full stop: [CLS] forklift . yellow helmet . [SEP]
//   out  logits      [1, 900, 256]   how well each box fits each word piece
//        pred_boxes  [1, 900, 4]     middle and size, as parts of the image
//
// The words of one phrase see each other and not those of the next, and each phrase is
// counted from 0. The model works both tables out from its text, but in the exports the
// loop over the phrases was written out for exactly one: with more, all but the first
// come out wrong, with no error. So load() turns the two tables into inputs, and detect()
// fills them in. Where a file is built differently, one phrase is asked at a time.
class TextDetector : public Detector
{
public:
    void setProvider(ExecutionProvider provider) override { m_provider = provider; }
    ExecutionProvider activeProvider() const override { return m_session.activeProvider(); }
    bool load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error) override;
    // The class of a detection is the phrase, and its number that in options.phrases.
    QVector<Detection> detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error) override;

    bool takesSeveralPhrases() const { return m_several; }

    // "Forklift, yellow helmet; person" as a list: trimmed, none twice.
    static QStringList phrasesFrom(const QString &text);

    // The text side of one question, for tests.
    struct Question
    {
        std::vector<qint64> ids, positions, mask;     // mask: n x n
        QVector<QPair<int, int>> pieces;              // of each phrase: first, and one past the last
        QVector<int> phrases;                         // their numbers in the list that was given
    };
    // As many phrases from `from` on as fit; `from` moves behind them.
    static Question question(const WordPieces &words, const QStringList &phrases, int *from, bool onlyOne);

private:
    OnnxSession m_session;
    ExecutionProvider m_provider = ExecutionProvider::Cpu;
    WordPieces m_words;
    cv::Size m_inputSize{800, 800};
    bool m_several = false;
};

#endif // TEXTDETECTOR_H
