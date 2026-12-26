#include "smalltalker.h"

#include "modelmanager.h"

#include "../io/layoutadvice.h"

#include <QCoreApplication>
#include <QFileInfo>

#include <algorithm>

namespace {

// The markers of Qwen3's conversations.
constexpr qint64 kEndOfText = 151643;
constexpr qint64 kStart = 151644;
constexpr qint64 kEnd = 151645;
constexpr qint64 kThink = 151667;
constexpr qint64 kThought = 151668;
// The answer has a number for each of 151,936 pieces, for every piece of the question.
constexpr int kAtOnce = 48;

QString beside(const QString &model, const QString &name)
{
    const QString path = model.left(model.lastIndexOf(QLatin1Char('/')) + 1) + name;
    return path;
}

} // namespace

bool SmallTalker::isHere()
{
    const QString path = ModelManager::instance().pathHere(modelId());
    return !path.isEmpty() && ModelManager::onnxRuntimeAvailable() && QFileInfo::exists(beside(path, QStringLiteral("qwen3-0.6b-vocab.json")));
}

bool SmallTalker::load(QString *error)
{
    if (isLoaded())
        return true;
    const QString path = ModelManager::instance().pathHere(modelId());
    if (path.isEmpty()) {
        if (error)
            *error = QCoreApplication::translate("SmallTalker", "The small language model is not here. AI > Models can fetch it.");
        return false;
    }
    return load(path, beside(path, QStringLiteral("qwen3-0.6b-vocab.json")), beside(path, QStringLiteral("qwen3-0.6b-merges.txt")), error);
}

bool SmallTalker::load(const QString &modelPath, const QString &vocabJson, const QString &mergesTxt, QString *error)
{
    unload();
    if (!m_pieces.load(vocabJson, mergesTxt, error) || !m_session.load(modelPath, ExecutionProvider::Cpu, error))
        return false;
    const QStringList inputs = m_session.inputNames();
    const QVector<QVector<qint64>> shapes = m_session.inputShapes();
    m_wanted = {QStringLiteral("logits")};
    for (int i = 0; i < inputs.size(); ++i) {
        if (!inputs.at(i).startsWith(QLatin1String("past_key_values.")))
            continue;
        const QVector<qint64> &shape = shapes.at(i);
        const QString after = QString(inputs.at(i)).replace(QLatin1String("past_key_values"), QLatin1String("present"));
        if (shape.size() != 4 || shape.at(1) <= 0 || shape.at(3) <= 0 || !m_session.outputNames().contains(after)) {
            unload();
            if (error)
                *error = QCoreApplication::translate("SmallTalker", "This is not the language model that PicAnnotate knows.");
            return false;
        }
        Tensor empty;
        empty.type = Tensor::Type::Float16;
        empty.shape = {1, shape.at(1), 0, shape.at(3)};
        m_noMemory.append(empty);
        m_memoryNames.append(inputs.at(i));
        m_wanted.append(after);
    }
    return true;
}

void SmallTalker::unload()
{
    m_session.unload();
    m_memoryNames.clear();
    m_wanted.clear();
    m_noMemory.clear();
}

bool SmallTalker::feed(const QVector<qint64> &ids, QVector<Tensor> *memory, qint64 *seen, int *likeliest, QString *error)
{
    const qint64 n = ids.size();
    std::vector<qint64> places(size_t(n), 0);
    for (qint64 i = 0; i < n; ++i)
        places[size_t(i)] = *seen + i;
    QVector<NamedTensor> inputs{{QStringLiteral("input_ids"), Tensor::fromInt64s({1, n}, std::vector<qint64>(ids.begin(), ids.end()))},
                                {QStringLiteral("attention_mask"), Tensor::fromInt64s({1, *seen + n}, std::vector<qint64>(size_t(*seen + n), 1))},
                                {QStringLiteral("position_ids"), Tensor::fromInt64s({1, n}, std::move(places))}};
    for (int i = 0; i < m_memoryNames.size(); ++i)
        inputs.append({m_memoryNames.at(i), std::move((*memory)[i])});
    QVector<Tensor> out;
    if (!m_session.run(inputs, m_wanted, &out, error))
        return false;
    const Tensor &logits = out.first();
    if (logits.type != Tensor::Type::Float32 || logits.rank() != 3 || logits.dim(1) < 1 || logits.f32.empty()) {
        if (error)
            *error = QCoreApplication::translate("SmallTalker", "This is not the language model that PicAnnotate knows.");
        return false;
    }
    const auto last = logits.f32.end() - logits.dim(2);
    *likeliest = int(std::max_element(last, logits.f32.end()) - last);
    for (int i = 0; i < m_memoryNames.size(); ++i)
        (*memory)[i] = std::move(out[i + 1]);
    *seen += n;
    return true;
}

QString SmallTalker::answer(const QString &system, const QList<QPair<QString, QString>> &shots, const QString &question,
                            int mostPieces, const GoOn &goOn, QString *error)
{
    if (!isLoaded()) {
        if (error)
            *error = QCoreApplication::translate("SmallTalker", "No language model is loaded.");
        return QString();
    }
    const QVector<qint64> line = m_pieces.encode(QStringLiteral("\n"));
    const QVector<qint64> lines = m_pieces.encode(QStringLiteral("\n\n"));
    QVector<qint64> talk;
    const auto say = [&](const QString &who, const QString &what) { talk << kStart << m_pieces.encode(who + QLatin1Char('\n') + what) << kEnd << line; };
    // It may think aloud before it answers, which takes long; an empty thought makes it answer at once.
    const auto begin = [&] { talk << kStart << m_pieces.encode(QStringLiteral("assistant\n")) << kThink << lines << kThought << lines; };
    say(QStringLiteral("system"), system);
    for (const auto &[asked, answered] : shots) {
        say(QStringLiteral("user"), asked);
        begin();
        talk << m_pieces.encode(answered) << kEnd << line;
    }
    say(QStringLiteral("user"), question);
    begin();

    QVector<Tensor> memory = m_noMemory;
    qint64 seen = 0;
    int next = 0;
    for (int at = 0; at < talk.size(); at += kAtOnce) {
        if ((goOn && !goOn()) || !feed(talk.mid(at, kAtOnce), &memory, &seen, &next, error))
            return QString();
    }
    QVector<qint64> written;
    while (next != kEnd && next != kEndOfText && written.size() < mostPieces) {
        written.append(next);
        if ((goOn && !goOn()) || !feed({next}, &memory, &seen, &next, error))
            return QString();
    }
    return m_pieces.decode(written);
}

QMap<int, QString> SmallTalker::classNamesIn(const QString &text, const GoOn &goOn, QString *error)
{
    static const QString kTask = QStringLiteral("The user sends a text that belongs to an image dataset. Find its list of classes. Write one line for each class: "
                                                "number = name. Write \"none\" only when the text has no classes.");
    static const QList<QPair<QString, QString>> kShots{
        {QStringLiteral("Recorded in 2020 by car, 12 bit. Class 0 is tree, class 1 is traffic light, class 2 is lamp post."), QStringLiteral("0 = tree\n1 = traffic light\n2 = lamp post")},
        {QStringLiteral("A set of 300 photos of the sea. Free for research. Taken with a camera of 24 megapixels."), QStringLiteral("none")},
        {QStringLiteral("names: [boat, buoy, harbour wall]"), QStringLiteral("0 = boat\n1 = buoy\n2 = harbour wall")},
        {QStringLiteral("We marked cows (0) and sheep (1)."), QStringLiteral("0 = cow\n1 = sheep")}};
    const QString read = text.left(3000);
    return LayoutAdvice::checkedAnswer(answer(kTask, kShots, read, 160, goOn, error), read);
}
