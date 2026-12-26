#ifndef CLIPCLASSIFIER_H
#define CLIPCLASSIFIER_H

#include "cliptokenizer.h"
#include "onnxsession.h"

#include <QJsonObject>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

#include <opencv2/core.hpp>

#include <memory>
#include <optional>

class RemoteModel;

// Zero-shot region classification with CLIP.
//
// This is the piece that works on *your* classes. A detector can only name the
// eighty things COCO knows about; CLIP embeds an image crop and a piece of text
// into the same space, so "cracked insulator" can be scored against a region
// without anyone having trained a model on cracked insulators.
//
// Text embeddings are computed once per label schema and cached, because they
// depend only on the class names. Only the image tower runs per region.
class ClipClassifier
{
public:
    struct Score
    {
        int labelId = -1;        // project LabelSchema id
        QString className;
        float similarity = 0.0f; // cosine similarity, roughly 0.15-0.35 in practice
        float probability = 0.0f;// softmax over the candidates, easier to read

        // The probability with chance taken out: 0 for a guess no better than
        // picking one of the candidates at random, 1 for certainty. The softmax
        // winner among K classes always has at least 1/K, so with two classes
        // a 0.5 bar on the probability passes everything; this does not.
        float confidence = 0.0f;
    };

    // One class to score against: the project's class id and the name to embed.
    struct Candidate
    {
        int labelId = -1;
        QString name;
    };

    // Everything load() needs, resolved on the UI thread so the worker never
    // reads ModelManager while the UI is changing it.
    struct Config
    {
        QString imagePath;
        QString textPath;
        ExecutionProvider provider = ExecutionProvider::Cpu;
        // Where vocab.json and merges.txt may be, in order.
        QStringList tokenizerDirectories;
        // Changes whenever any input above does, files replaced in place included.
        QString key() const;
    };
    static bool resolveConfig(Config *config, QString *error);

    // Loads both towers and the tokenizer, replacing what was loaded.
    bool load(const Config &config, QString *error);
    void unload();

    // The key of the loaded config; empty when nothing is loaded.
    QString loadedKey() const { return m_loadedKey; }
    ExecutionProvider activeProvider() const;
    bool isReady() const;

    // Embeds the class names. Costs one text-tower pass per name per prompt
    // template, so it is done on a schema change rather than per region.
    bool setCandidates(const QVector<Candidate> &candidates, QString *error);
    const QVector<Candidate> &candidates() const { return m_candidates; }
    bool hasCandidates() const { return !m_candidates.isEmpty(); }

    // Scores a region of `bgrImage`, highest similarity first. The box is
    // squared and given a little context before cropping — CLIP was trained on
    // whole photographs, and a tightly cropped sliver scores poorly against
    // every class equally.
    QVector<Score> classifyRegion(const cv::Mat &bgrImage, const QRectF &box, QString *error);

    // Scores a crop that has already been cut out.
    QVector<Score> classifyCrop(const cv::Mat &bgrCrop, QString *error);

    // Prompt templates the class names are substituted into, then averaged.
    // Ensembling several phrasings is markedly more accurate than one, and it
    // costs nothing at classify time because the average is precomputed.
    static QStringList promptTemplates();

    // Where a whole image, or some words, point in the space they share: vectors of
    // length 1. The words are averaged over promptTemplates().
    std::optional<QVector<float>> embedImage(const cv::Mat &bgrCrop, QString *error);
    // In the size that it takes, made as for CLIP's training.
    static cv::Mat fitted(const cv::Mat &bgrCrop);
    // Of a file on the computer where CLIP runs, made small as SimilarImages does it.
    std::optional<QVector<float>> embedFile(const QString &path, QString *error);
    std::optional<QVector<float>> embedClassName(const QString &name, QString *error);

    // How much context to include around a box, as a fraction of its size.
    double contextMargin() const { return m_contextMargin; }
    void setContextMargin(double margin);

private:
    // The output holding the projected embedding, or an empty list for "the
    // first output" when no name says so.
    static QStringList embeddingOutput(const OnnxSession &session);

    // Locates vocab.json and merges.txt in the config's directories.
    bool loadTokenizer(const Config &config, QString *error);

    bool sendCandidates(QString *error);
    QVector<Score> scoresThere(const QString &what, const QJsonObject &args, const cv::Mat &image, QString *error);
    std::optional<QVector<float>> vectorThere(const QString &what, const QJsonObject &args, const cv::Mat &image, QString *error);

    QString m_loadedKey;

    // Set while CLIP runs on another computer (see WorkPlace).
    std::shared_ptr<RemoteModel> m_there;

    OnnxSession m_imageEncoder;
    OnnxSession m_textEncoder;
    ClipTokenizer m_tokenizer;

    QVector<Candidate> m_candidates;

    // One row per candidate, each L2-normalised, so scoring is a dot product.
    QVector<QVector<float>> m_textEmbeddings;

    double m_contextMargin = 0.15;

    static constexpr int kImageSize = 224;

    // CLIP's normalisation statistics, in 0-1 RGB.
    static constexpr double kMeanR = 0.48145466;
    static constexpr double kMeanG = 0.4578275;
    static constexpr double kMeanB = 0.40821073;
    static constexpr double kStdR = 0.26862954;
    static constexpr double kStdG = 0.26130258;
    static constexpr double kStdB = 0.27577711;
};

#endif // CLIPCLASSIFIER_H
