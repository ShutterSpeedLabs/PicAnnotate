#include "samvideo.h"

#include "imageblob.h"
#include "maskoutline.h"
#include "modelmanager.h"

#include "../remote/codec.h"
#include "../remote/remotemodel.h"
#include "../remote/workplace.h"

#include <QJsonObject>
#include <QJsonArray>
#include <QFile>
#include <QFileInfo>
#include <QObject>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kDepth = 256;          // numbers per place in the image, and in a pointer
constexpr int kMemoryDepth = 64;     // in what is remembered
constexpr int kMemories = 7;         // the first frame and the six before this one
constexpr int kPointers = 16;

// [1, depth, h, w] as h * w rows of depth numbers.
std::vector<float> asRows(const Tensor &map, int depth)
{
    const size_t places = map.f32.size() / size_t(depth);
    std::vector<float> rows(map.f32.size());
    for (int d = 0; d < depth; ++d) {
        const float *from = map.f32.data() + size_t(d) * places;
        for (size_t p = 0; p < places; ++p)
            rows[p * size_t(depth) + size_t(d)] = from[p];
    }
    return rows;
}

std::vector<float> asMap(const std::vector<float> &rows, int depth)
{
    const size_t places = rows.size() / size_t(depth);
    std::vector<float> map(rows.size());
    for (size_t p = 0; p < places; ++p) {
        for (int d = 0; d < depth; ++d)
            map[size_t(d) * places + p] = rows[p * size_t(depth) + size_t(d)];
    }
    return map;
}

} // namespace

QString SamVideo::Config::key() const
{
    return QStringList{ModelManager::fileStamp(path), executionProviderToString(provider)}.join(QLatin1Char('\n'));
}

bool SamVideo::resolveConfig(Config *config, QString *error, const QString &modelId)
{
    const ModelManager &manager = ModelManager::instance();
    const QString id = modelId.isEmpty() ? manager.selectedModelId(ModelTask::SamVideo) : modelId;
    if (id.isEmpty()) {
        if (error)
            *error = QObject::tr("No model for following in a video is registered. Open the Model Manager.");
        return false;
    }
    if (!manager.isUsable(id, error))
        return false;
    config->modelId = id;
    config->path = manager.localPath(id);
    config->provider = manager.preferredProvider();
    return true;
}

bool SamVideo::readTables(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QObject::tr("Could not read %1.").arg(path);
        return false;
    }
    const QByteArray bytes = file.readAll();
    // A piece of the published weights, cut out as it is there: the ages of memories and
    // what stands for no memory come first; how pointers get their age is at the end.
    // EdgeTAM has no such thing.
    const qint64 floats = bytes.size() / qint64(sizeof(float));
    constexpr qint64 kFirst = kMemories * kMemoryDepth + kDepth;
    constexpr qint64 kLast = kMemoryDepth + kMemoryDepth * kDepth;
    if (floats < kFirst || (floats > kFirst && floats < kFirst + kLast)) {
        if (error)
            *error = QObject::tr("%1 is not what it should be. Download the model again.").arg(path);
        return false;
    }
    const float *from = reinterpret_cast<const float *>(bytes.constData());
    m_ageOfMemory.assign(from, from + kMemories * kMemoryDepth);
    m_nothingBefore.assign(from + kMemories * kMemoryDepth, from + kFirst);
    m_ageBias.clear();
    m_ageWeights.clear();
    if (floats > kFirst) {
        const float *last = from + floats - kLast;
        m_ageBias.assign(last, last + kMemoryDepth);
        m_ageWeights.assign(last + kMemoryDepth, last + kLast);
    }
    return true;
}

bool SamVideo::load(const Config &config, QString *error)
{
    if (isReady() && m_loadedKey == config.key())
        return true;
    unload();
    if (WorkPlace::isAway()) {
        QString why;
        auto there = std::make_shared<RemoteModel>(QStringLiteral("video"));
        if (!there->load({{QStringLiteral("model"), config.path}}, {}, &why)) {
            if (error)
                *error = why;
            return false;
        }
        there->setRestore([this](QString *problem) {
            if (m_lookedThere)
                *problem = QObject::tr("PicAnnotate was started anew on the other computer, so what it remembered of this video is lost. "
                                       "What was followed until here is kept; go on from the last frame.");
            return !m_lookedThere;
        });
        m_there = there;
        m_loadedKey = config.key();
        return true;
    }
    const QString folder = QFileInfo(config.path).path() + QLatin1Char('/');
    if (!readTables(folder + QStringLiteral("memory_tables.bin"), error))
        return false;
    for (OnnxSession *one : {&m_vision, &m_attention, &m_decoder, &m_memory})
        one->setComparison([](const QVector<Tensor> &card, const QVector<Tensor> &processor) {
            return OnnxSession::closeOverall(card, processor);
        });
    if (!m_vision.load(config.path, config.provider, error)
        || !m_attention.load(folder + QStringLiteral("memory_attention.onnx"), config.provider, error)
        || !m_decoder.load(folder + QStringLiteral("mask_decoder.onnx"), config.provider, error)
        || !m_memory.load(folder + QStringLiteral("memory_encoder.onnx"), config.provider, error)) {
        unload();
        return false;
    }
    const QVector<QVector<qint64>> shapes = m_vision.inputShapes();
    const int side = shapes.isEmpty() || shapes.first().size() != 4 ? 0 : int(shapes.first().at(3));
    const QStringList gives = m_vision.outputNames();
    if (side < 64 || !gives.contains(QLatin1String("feats2")) || !gives.contains(QLatin1String("pos2"))) {
        unload();
        if (error)
            *error = QObject::tr("%1 is not a SAM for videos as this program knows them.").arg(config.modelId);
        return false;
    }
    m_side = side;
    // SAM 3 reads 1008 pixels and wants them from -1 to 1; the others were trained on
    // ImageNet's numbers.
    m_imageNet = side != 1008;
    m_loadedKey = config.key();
    return true;
}

bool SamVideo::askThere(const QString &what, const QJsonObject &args, const cv::Mat &image, Outcome *outcome, QString *error)
{
    QString why;
    const auto answer = m_there->ask(what, args, image, &why);
    if (!answer) {
        if (error)
            *error = why;
        return false;
    }
    if (outcome)
        *outcome = RemoteCodec::toOutcome(answer->data);
    return true;
}

void SamVideo::unload()
{
    m_there.reset();
    m_objectsThere = 0;
    m_lookedThere = false;
    for (OnnxSession *one : {&m_vision, &m_attention, &m_decoder, &m_memory})
        one->unload();
    m_side = 0;
    m_loadedKey.clear();
    m_seen.clear();
    m_flat.clear();
    m_flatPositions.clear();
    m_objects.clear();
}

ExecutionProvider SamVideo::activeProvider() const
{
    // The encoder is what takes the time.
    if (m_there)
        return m_there->provider();
    return m_vision.activeProvider();
}

void SamVideo::begin(int frames)
{
    m_frames = std::max(2, frames);
    m_frame = -1;
    m_objects.clear();
    m_seen.clear();
    if (m_there) {
        m_objectsThere = 0;
        m_lookedThere = false;
        // Where this fails, so does the first look, which can say why.
        askThere(QStringLiteral("begin"), {{"frames", frames}}, {}, nullptr, nullptr);
    }
}

bool SamVideo::look(const cv::Mat &bgrImage, QString *error)
{
    if (!isReady() || bgrImage.empty()) {
        if (error)
            *error = isReady() ? QObject::tr("The frame could not be decoded.") : QObject::tr("No model is loaded.");
        return false;
    }
    if (m_there) {
        const bool ok = askThere(QStringLiteral("look"), {}, bgrImage, nullptr, error);
        m_lookedThere = m_lookedThere || ok;
        return ok;
    }
    m_image = QSize(bgrImage.cols, bgrImage.rows);
    cv::Mat resized;
    const bool smaller = bgrImage.cols > m_side && bgrImage.rows > m_side;
    cv::resize(bgrImage, resized, cv::Size(m_side, m_side), 0, 0, smaller ? cv::INTER_AREA : cv::INTER_LINEAR);
    const cv::Scalar mean = m_imageNet ? cv::Scalar(0.485, 0.456, 0.406) : cv::Scalar(0.5, 0.5, 0.5);
    const cv::Scalar deviation = m_imageNet ? cv::Scalar(0.229, 0.224, 0.225) : cv::Scalar(0.5, 0.5, 0.5);
    const Tensor pixels = ImageBlob::toNchwFloat(resized, /*swapRedBlue=*/true, 255.0, mean, deviation);
    m_seen.clear();
    if (!m_vision.run({{QStringLiteral("pixel_values"), pixels}},
                      {QStringLiteral("feats0"), QStringLiteral("feats1"), QStringLiteral("feats2"), QStringLiteral("pos2")}, &m_seen, error))
        return false;
    if (m_seen.at(2).rank() != 4 || m_seen.at(2).dim(1) != kDepth || m_seen.at(3).f32.size() != m_seen.at(2).f32.size()) {
        m_seen.clear();
        if (error)
            *error = QObject::tr("The model gave an answer of an unknown shape.");
        return false;
    }
    m_flat = asRows(m_seen.at(2), kDepth);
    m_flatPositions = asRows(m_seen.at(3), kDepth);
    ++m_frame;
    return true;
}

bool SamVideo::decode(const Tensor &features, const std::vector<float> &points, const std::vector<qint32> &labels, Tensor *mask,
                      float *present, float *fits, std::vector<float> *pointer, QString *error)
{
    const qint64 count = qint64(labels.size());
    QVector<Tensor> out;
    if (!m_decoder.run({{QStringLiteral("feats0"), m_seen.at(0)},
                        {QStringLiteral("feats1"), m_seen.at(1)},
                        {QStringLiteral("feats2"), features},
                        {QStringLiteral("input_points"), Tensor::fromFloats({1, 1, count, 2}, points)},
                        {QStringLiteral("input_labels"), Tensor::fromInt32s({1, 1, count}, labels)}},
                       {QStringLiteral("high_res_masks"), QStringLiteral("object_score_logits"), QStringLiteral("iou_scores"),
                        QStringLiteral("object_pointer")}, &out, error))
        return false;
    if (out.at(0).f32.size() != size_t(m_side) * m_side || out.at(1).f32.empty() || out.at(2).f32.empty() || out.at(3).f32.size() != kDepth) {
        if (error)
            *error = QObject::tr("The model gave an answer of an unknown shape.");
        return false;
    }
    // Of the three masks that it thinks of, the graph gives the one that it likes best.
    *mask = std::move(out[0]);
    mask->shape = {1, 1, m_side, m_side};
    *present = out.at(1).f32.front();
    *fits = *std::max_element(out.at(2).f32.cbegin(), out.at(2).f32.cend());
    *pointer = std::move(out[3].f32);
    return true;
}

bool SamVideo::remember(const Tensor &mask, float present, bool given, Memory *memory, QString *error)
{
    QVector<NamedTensor> inputs{{QStringLiteral("vision_features"), m_seen.at(2)},
                                {QStringLiteral("pred_masks_high_res"), mask},
                                {QStringLiteral("is_mask_from_pts"), Tensor::fromInt64s({1}, {given ? 1 : 0})}};
    // SAM 2.1 and 3 mark a memory of an object that was not to be seen.
    if (m_memory.inputNames().contains(QLatin1String("object_score_logits")))
        inputs.append({QStringLiteral("object_score_logits"), Tensor::fromFloats({1, 1}, {present})});
    QVector<Tensor> out;
    if (!m_memory.run(inputs, {QStringLiteral("memory_tokens"), QStringLiteral("memory_pos_enc")}, &out, error))
        return false;
    // One row of 64 per place, whichever way round the first two dimensions are.
    memory->frame = m_frame;
    memory->tokens = std::move(out[0].f32);
    memory->positions = std::move(out[1].f32);
    return true;
}

Tensor SamVideo::maskOf(const QVector<QPointF> &outline) const
{
    cv::Mat mask(m_side, m_side, CV_32F, cv::Scalar(-10.0f));
    std::vector<cv::Point> points;
    constexpr int kShift = 4;
    for (const QPointF &p : outline)
        points.emplace_back(qRound((p.x() / m_image.width() * m_side - 0.5) * (1 << kShift)),
                            qRound((p.y() / m_image.height() * m_side - 0.5) * (1 << kShift)));
    cv::fillPoly(mask, std::vector<std::vector<cv::Point>>{points}, cv::Scalar(10.0f), cv::LINE_8, kShift);
    return Tensor::fromFloats({1, 1, m_side, m_side}, std::vector<float>(mask.ptr<float>(), mask.ptr<float>() + mask.total()));
}

SamVideo::Outcome SamVideo::outcomeOf(const Tensor &mask, float present, float fits) const
{
    Outcome outcome;
    outcome.sure = std::clamp(fits, 0.0f, 1.0f);
    if (present <= 0.0f)
        return outcome;
    const cv::Mat logits(m_side, m_side, CV_32F, const_cast<float *>(mask.f32.data()));
    if (const auto found = MaskOutline::of(logits, m_image)) {
        outcome.outline = found->outline;
        outcome.box = found->box;
        outcome.visible = found->box.width() >= 1.0 && found->box.height() >= 1.0;
    }
    return outcome;
}

bool SamVideo::add(const QRectF &box, const QVector<QPointF> &outline, Outcome *outcome, QString *error)
{
    if (m_there) {
        const bool ok = askThere(QStringLiteral("add"), {{"box", RemoteCodec::fromRect(box)}, {"outline", RemoteCodec::fromPoints(outline)}}, {}, outcome, error);
        m_objectsThere += ok ? 1 : 0;
        return ok;
    }
    if (m_seen.isEmpty() || !box.isValid()) {
        if (error)
            *error = QObject::tr("There is nothing to follow.");
        return false;
    }
    // Nothing is remembered yet, which the network is told with numbers for that.
    std::vector<float> rows = m_flat;
    for (size_t i = 0; i < rows.size(); ++i)
        rows[i] += m_nothingBefore[i % kDepth];
    const Tensor features = Tensor::fromFloats(m_seen.at(2).shape, asMap(rows, kDepth));
    const float sx = float(m_side) / m_image.width(), sy = float(m_side) / m_image.height();
    Tensor mask;
    float present = 0.0f, fits = 0.0f;
    Object object;
    if (!decode(features, {float(box.left()) * sx, float(box.top()) * sy, float(box.right()) * sx, float(box.bottom()) * sy}, {2, 3},
                &mask, &present, &fits, &object.firstPointer, error))
        return false;
    // Whoever drew the outline knows better than SAM what the object is.
    if (outline.size() >= 3) {
        mask = maskOf(outline);
        present = std::max(present, 10.0f);
    }
    if (!remember(mask, present, true, &object.first, error))
        return false;
    *outcome = outcomeOf(mask, present, fits);
    m_objects.push_back(std::move(object));
    return true;
}

std::vector<float> SamVideo::pointerPositions(const std::vector<int> &ago) const
{
    std::vector<float> positions(ago.size() * 4 * kMemoryDepth, 0.0f);
    if (m_ageWeights.empty())
        return positions;
    const double most = std::min(m_frames, kPointers) - 1;
    for (size_t p = 0; p < ago.size(); ++p) {
        const double age = double(ago[p]) / most;
        float waves[kDepth];
        for (int i = 0; i < kDepth / 2; ++i) {
            const double x = age / std::pow(10000.0, 2.0 * (i / 2) / (kDepth / 2));
            waves[i] = float(std::sin(x));
            waves[kDepth / 2 + i] = float(std::cos(x));
        }
        for (int d = 0; d < kMemoryDepth; ++d) {
            float sum = m_ageBias[size_t(d)];
            const float *weights = m_ageWeights.data() + size_t(d) * kDepth;
            for (int i = 0; i < kDepth; ++i)
                sum += weights[i] * waves[i];
            for (int part = 0; part < 4; ++part)   // a pointer is four rows of 64
                positions[(p * 4 + size_t(part)) * kMemoryDepth + size_t(d)] = sum;
        }
    }
    return positions;
}

void SamVideo::forget(int index)
{
    if (m_there)
        askThere(QStringLiteral("forget"), {{"which", index}}, {}, nullptr, nullptr);
    else if (index >= 0 && index < int(m_objects.size()))
        m_objects[size_t(index)] = Object();
}

bool SamVideo::follow(int index, Outcome *outcome, QString *error)
{
    if (m_there)
        return askThere(QStringLiteral("follow"), {{"which", index}}, {}, outcome, error);
    if (m_seen.isEmpty() || index < 0 || index >= objects()) {
        if (error)
            *error = QObject::tr("There is nothing to follow.");
        return false;
    }
    Object &object = m_objects[size_t(index)];

    // The first frame, then the six before this one from the oldest on, each with its age.
    std::vector<float> tokens, positions;
    const auto put = [&](const Memory &memory, int age) {
        tokens.insert(tokens.end(), memory.tokens.begin(), memory.tokens.end());
        const size_t from = positions.size();
        positions.insert(positions.end(), memory.positions.begin(), memory.positions.end());
        const float *row = m_ageOfMemory.data() + size_t(age == 0 ? kMemories - 1 : age - 1) * kMemoryDepth;
        for (size_t i = from; i < positions.size(); ++i)
            positions[i] += row[(i - from) % kMemoryDepth];
    };
    put(object.first, 0);
    for (const Memory &memory : object.recent) {
        const int age = m_frame - memory.frame;
        if (age >= 1 && age < kMemories)
            put(memory, age);
    }
    // The first pointer, then the others from the newest on.
    std::vector<float> pointers = object.firstPointer;
    std::vector<int> ago{m_frame - object.first.frame};
    const int most = std::min(m_frames, kPointers);
    for (auto it = object.pointers.rbegin(); it != object.pointers.rend(); ++it) {
        const int age = m_frame - it->first;
        if (age < 1 || age >= most)
            continue;
        pointers.insert(pointers.end(), it->second.begin(), it->second.end());
        ago.push_back(age);
    }

    const qint64 places = qint64(m_flat.size()) / kDepth;
    const qint64 remembered = qint64(tokens.size()) / kMemoryDepth;
    const qint64 parts = qint64(pointers.size()) / kMemoryDepth;
    QVector<Tensor> out;
    if (!m_attention.run({{QStringLiteral("current_vision_features"), Tensor::fromFloats({places, 1, kDepth}, m_flat)},
                          {QStringLiteral("current_vision_position_embeddings"), Tensor::fromFloats({places, 1, kDepth}, m_flatPositions)},
                          {QStringLiteral("spatial_memory"), Tensor::fromFloats({remembered, 1, kMemoryDepth}, std::move(tokens))},
                          {QStringLiteral("spatial_memory_position_embeddings"), Tensor::fromFloats({remembered, 1, kMemoryDepth}, std::move(positions))},
                          {QStringLiteral("pointer_memory"), Tensor::fromFloats({parts, 1, kMemoryDepth}, std::move(pointers))},
                          {QStringLiteral("pointer_memory_position_embeddings"), Tensor::fromFloats({parts, 1, kMemoryDepth}, pointerPositions(ago))}},
                         {QStringLiteral("conditioned_features")}, &out, error))
        return false;
    if (out.first().f32.size() != m_flat.size()) {
        if (error)
            *error = QObject::tr("The model gave an answer of an unknown shape.");
        return false;
    }
    Tensor mask;
    float present = 0.0f, fits = 0.0f;
    std::vector<float> pointer;
    // No click and no box: one point that is none.
    if (!decode(Tensor::fromFloats(m_seen.at(2).shape, asMap(out.first().f32, kDepth)), {0.0f, 0.0f}, {-1}, &mask, &present, &fits, &pointer, error))
        return false;
    Memory memory;
    if (!remember(mask, present, false, &memory, error))
        return false;
    object.recent.push_back(std::move(memory));
    while (object.recent.size() > size_t(kMemories - 1))
        object.recent.pop_front();
    object.pointers.emplace_back(m_frame, std::move(pointer));
    while (object.pointers.size() > size_t(kPointers - 1))
        object.pointers.pop_front();
    *outcome = outcomeOf(mask, present, fits);
    return true;
}
