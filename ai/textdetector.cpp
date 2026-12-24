#include "textdetector.h"

#include "onnxpatch.h"

#include <QFileInfo>
#include <QObject>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace {

// The model answers for 256 pieces and no more.
constexpr int kMostPieces = 256;

double overlap(const QRectF &a, const QRectF &b)
{
    const QRectF both = a.intersected(b);
    const double shared = both.isValid() ? both.width() * both.height() : 0.0;
    return shared / std::max(1.0, a.width() * a.height() + b.width() * b.height() - shared);
}

} // namespace

QStringList TextDetector::phrasesFrom(const QString &text)
{
    QStringList phrases;
    static const QRegularExpression separators(QStringLiteral("[,;.\\n|\\x{0964}\\x{3001}\\x{FF0C}]"));
    for (const QString &part : text.split(separators, Qt::SkipEmptyParts)) {
        const QString phrase = part.simplified();
        if (!phrase.isEmpty() && !phrases.contains(phrase, Qt::CaseInsensitive))
            phrases.append(phrase);
    }
    return phrases;
}

bool TextDetector::load(const ModelSpec &spec, const QString &modelPath, const QStringList &, QString *error)
{
    if (!m_words.load(QFileInfo(modelPath).path() + QStringLiteral("/vocab.txt"), error))
        return false;
    if (spec.inputSize.isValid())
        m_inputSize = cv::Size(spec.inputSize.width(), spec.inputSize.height());

    m_session.unload();   // the file may have been replaced in place
    const QString pieces = QStringLiteral("sequence_length");
    const QVector<OnnxPatch::NewInput> tables{
        {QStringLiteral("/model/ScatterND_4_output_0"), OnnxPatch::Bool, QStringLiteral("phrase_mask"),
         {QStringLiteral("1"), pieces, pieces}},
        {QStringLiteral("/model/ScatterND_5_output_0"), OnnxPatch::Float, QStringLiteral("phrase_positions"),
         {QStringLiteral("1"), pieces}},
    };
    m_session.setPatch([tables](const QByteArray &model, QString *why) { return OnnxPatch::withInputs(model, tables, why); });
    QString why;
    m_several = m_session.load(modelPath, m_provider, &why);
    if (!m_several) {
        qWarning("Find by text: one phrase at a time, since the model could not be adapted: %s", qPrintable(why));
        m_session.setPatch({});
        if (!m_session.load(modelPath, m_provider, error))
            return false;
    }
    for (const char *name : {"pixel_values", "input_ids", "token_type_ids", "attention_mask", "pixel_mask"}) {
        if (!m_session.inputNames().contains(QLatin1String(name))) {
            if (error)
                *error = QObject::tr("%1 is not an export of Grounding DINO: it has no input %2.")
                             .arg(spec.displayName, QLatin1String(name));
            m_session.unload();
            return false;
        }
    }
    return true;
}

TextDetector::Question TextDetector::question(const WordPieces &words, const QStringList &phrases, int *from, bool onlyOne)
{
    Question q;
    const qint64 stop = words.id(QStringLiteral("."));
    q.ids.push_back(words.id(QStringLiteral("[CLS]")));
    q.positions.push_back(0);
    for (; *from < phrases.size() && !(onlyOne && !q.phrases.isEmpty()); ++*from) {
        // A full stop inside a phrase would end it.
        QVector<qint64> pieces = words.encode(phrases.at(*from));
        pieces.removeAll(stop);
        pieces.removeAll(words.id(QStringLiteral("?")));
        if (pieces.isEmpty())
            continue;
        if (pieces.size() > kMostPieces - 3)
            pieces.resize(kMostPieces - 3);
        if (int(q.ids.size() + pieces.size()) + 2 > kMostPieces)
            break;
        const int first = int(q.ids.size());
        pieces.append(stop);
        for (int i = 0; i < pieces.size(); ++i) {
            q.ids.push_back(pieces.at(i));
            q.positions.push_back(i);
        }
        q.pieces.append({first, int(q.ids.size()) - 1});
        q.phrases.append(*from);
    }
    q.ids.push_back(words.id(QStringLiteral("[SEP]")));
    q.positions.push_back(0);

    const int n = int(q.ids.size());
    q.mask.assign(size_t(n) * n, 0);
    for (int i = 0; i < n; ++i)
        q.mask[size_t(i) * n + i] = 1;
    for (const auto &[first, end] : std::as_const(q.pieces)) {
        for (int row = first; row <= end; ++row)       // with its full stop
            std::fill_n(q.mask.begin() + size_t(row) * n + first, end - first + 1, 1);
    }
    return q;
}

QVector<Detection> TextDetector::detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error)
{
    QVector<Detection> found;
    if (bgrImage.empty()) {
        if (error)
            *error = QObject::tr("The frame could not be decoded.");
        return found;
    }
    if (options.phrases.isEmpty()) {
        if (error)
            *error = QObject::tr("Write what to look for first, such as \"forklift, yellow helmet\".");
        return found;
    }

    const Tensor pixels = stretched(bgrImage, m_inputSize, true);
    const Tensor seen = Tensor::fromInt64s({1, m_inputSize.height, m_inputSize.width},
                                           std::vector<qint64>(size_t(m_inputSize.area()), 1));
    for (int next = 0; next < options.phrases.size();) {
        const Question q = question(m_words, options.phrases, &next, !m_several);
        if (q.phrases.isEmpty())
            break;
        const qint64 n = qint64(q.ids.size());
        QVector<NamedTensor> inputs{
            {QStringLiteral("pixel_values"), pixels},
            {QStringLiteral("input_ids"), Tensor::fromInt64s({1, n}, q.ids)},
            {QStringLiteral("token_type_ids"), Tensor::fromInt64s({1, n}, std::vector<qint64>(size_t(n), 0))},
            {QStringLiteral("attention_mask"), Tensor::fromInt64s({1, n}, std::vector<qint64>(size_t(n), 1))},
            {QStringLiteral("pixel_mask"), seen},
        };
        if (m_several) {
            inputs.append({QStringLiteral("phrase_mask"), Tensor::fromInt64s({1, n, n}, q.mask)});
            inputs.append({QStringLiteral("phrase_positions"), Tensor::fromInt64s({1, n}, q.positions)});
        }
        QVector<Tensor> outputs;
        if (!m_session.run(inputs, {QStringLiteral("logits"), QStringLiteral("pred_boxes")}, &outputs, error))
            return {};
        const Tensor &logits = outputs.at(0);
        const Tensor &boxes = outputs.at(1);
        if (logits.rank() != 3 || boxes.rank() != 3 || boxes.dim(2) != 4 || logits.dim(1) != boxes.dim(1) || logits.dim(2) < n) {
            if (error)
                *error = QObject::tr("The detector gave an answer of an unknown shape.");
            return {};
        }
        const int width = int(logits.dim(2));
        for (int i = 0; i < int(logits.dim(1)); ++i) {
            const float *row = logits.f32.data() + size_t(i) * width;
            Detection one;
            float best = -1e9f;
            for (int k = 0; k < q.phrases.size(); ++k) {
                const float fits = *std::max_element(row + q.pieces.at(k).first, row + q.pieces.at(k).second);
                if (fits > best) {
                    best = fits;
                    one.classIndex = q.phrases.at(k);
                }
            }
            one.score = 1.0f / (1.0f + std::exp(-best));
            if (!(one.score >= options.confidenceThreshold))
                continue;
            one.box = boxFrom(boxes.f32.data() + size_t(i) * 4, bgrImage.size());
            if (one.box.width() < 1.0 || one.box.height() < 1.0)
                continue;
            one.className = options.phrases.at(one.classIndex);
            found.append(one);
        }
    }

    // Two boxes of the model may mean one object, also under two phrases that fit it both
    // ("person" and "cyclist"): the better one stays.
    std::sort(found.begin(), found.end(), [](const Detection &a, const Detection &b) { return a.score > b.score; });
    QVector<Detection> kept;
    for (const Detection &one : std::as_const(found)) {
        const bool twice = std::any_of(kept.cbegin(), kept.cend(), [&](const Detection &other) {
            return overlap(one.box, other.box) > (other.classIndex == one.classIndex ? 0.6 : 0.85);
        });
        if (!twice && kept.size() < options.maxDetections)
            kept.append(one);
    }
    return kept;
}
