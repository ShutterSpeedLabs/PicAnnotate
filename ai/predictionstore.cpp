#include "predictionstore.h"

PredictionStore::PredictionStore(QObject *parent)
    : QObject(parent)
{
}

void PredictionStore::setFramePredictions(int frame, const QVector<Prediction> &predictions)
{
    if (predictions.isEmpty()) {
        clearFrame(frame);
        return;
    }

    QVector<Prediction> stored = predictions;
    for (Prediction &prediction : stored) {
        if (prediction.id.isEmpty()) {
            prediction.id = QStringLiteral("p%1_%2").arg(frame).arg(m_nextId++);
        }
    }

    m_byFrame.insert(frame, stored);
    markModified();
    emit framePredictionsChanged(frame);
}

QVector<Prediction> PredictionStore::allPredictions(int frame) const
{
    return m_byFrame.value(frame);
}

QVector<Prediction> PredictionStore::visiblePredictions(int frame) const
{
    QVector<Prediction> result;
    for (const Prediction &prediction : m_byFrame.value(frame)) {
        if (prediction.score >= m_scoreThreshold)
            result.append(prediction);
    }
    return result;
}

const Prediction *PredictionStore::prediction(int frame, const QString &id) const
{
    const auto it = m_byFrame.constFind(frame);
    if (it == m_byFrame.constEnd())
        return nullptr;

    for (const Prediction &prediction : it.value()) {
        if (prediction.id == id)
            return &prediction;
    }
    return nullptr;
}

bool PredictionStore::remove(int frame, const QString &id)
{
    const auto it = m_byFrame.find(frame);
    if (it == m_byFrame.end())
        return false;

    QVector<Prediction> &predictions = it.value();
    for (int i = 0; i < predictions.size(); ++i) {
        if (predictions.at(i).id != id)
            continue;

        predictions.remove(i);
        if (predictions.isEmpty())
            m_byFrame.erase(it);
        markModified();
        emit framePredictionsChanged(frame);
        return true;
    }
    return false;
}

void PredictionStore::clearFrame(int frame)
{
    if (m_byFrame.remove(frame) > 0) {
        markModified();
        emit framePredictionsChanged(frame);
    }
}

void PredictionStore::clearAll()
{
    if (m_byFrame.isEmpty() && m_lookedAt.isEmpty())
        return;

    m_byFrame.clear();
    m_lookedAt.clear();
    markModified();
    emit storeCleared();
}

void PredictionStore::noteLookedAt(int frame, const QString &by)
{
    QSet<int> &frames = m_lookedAt[by];
    if (frames.contains(frame))
        return;
    frames.insert(frame);
    markModified();
}

QSet<int> PredictionStore::lookedAt(const QString &by) const
{
    return m_lookedAt.value(by);
}

void PredictionStore::restore(const ProjectPredictions &saved)
{
    m_byFrame = saved.frames;
    m_lookedAt = saved.lookedAt;
    for (auto it = m_byFrame.begin(); it != m_byFrame.end(); ++it) {
        for (Prediction &one : it.value()) {
            if (one.id.isEmpty())
                one.id = QStringLiteral("p%1_%2").arg(it.key()).arg(m_nextId++);
        }
    }
    m_modified = false;
    emit storeRestored();
}

void PredictionStore::markModified()
{
    if (m_modified)
        return;
    m_modified = true;
    emit modifiedChanged();
}

void PredictionStore::setSaved()
{
    m_modified = false;
}

int PredictionStore::totalCount() const
{
    int count = 0;
    for (const QVector<Prediction> &predictions : m_byFrame)
        count += predictions.size();
    return count;
}

int PredictionStore::visibleCount(int frame) const
{
    int count = 0;
    for (const Prediction &prediction : m_byFrame.value(frame)) {
        if (prediction.score >= m_scoreThreshold)
            ++count;
    }
    return count;
}

int PredictionStore::totalVisibleCount() const
{
    int count = 0;
    for (auto it = m_byFrame.constBegin(); it != m_byFrame.constEnd(); ++it) {
        for (const Prediction &prediction : it.value()) {
            if (prediction.score >= m_scoreThreshold)
                ++count;
        }
    }
    return count;
}

void PredictionStore::setScoreThreshold(double threshold)
{
    const double clamped = qBound(0.0, threshold, 1.0);
    if (qFuzzyCompare(clamped + 1.0, m_scoreThreshold + 1.0))
        return;

    m_scoreThreshold = clamped;
    emit scoreThresholdChanged(clamped);
}
