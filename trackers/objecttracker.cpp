#include "objecttracker.h"

#include "../core/fileio.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>

bool ObjectTracker::ensureInitialized(const QString &backboneModelPath, const QString &neckheadModelPath, QString *error)
{
    if (m_tracker)
        return true;

    cv::TrackerNano::Params params;
    params.backbone = FileIO::narrowPath(backboneModelPath);
    params.neckhead = FileIO::narrowPath(neckheadModelPath);

    try {
        m_tracker = cv::TrackerNano::create(params);
    } catch (const cv::Exception &e) {
        if (error)
            *error = QString("Failed to load NanoTrack models: %1").arg(e.what());
        return false;
    }

    return true;
}

bool ObjectTracker::start(const cv::Mat &frame, const QRect &box, QString *error)
{
    if (!m_tracker) {
        if (error)
            *error = QStringLiteral("Tracker models have not been loaded.");
        return false;
    }
    if (frame.empty()) {
        if (error)
            *error = QStringLiteral("The current frame could not be decoded.");
        return false;
    }

    m_lastBox = cv::Rect(box.x(), box.y(), box.width(), box.height());
    m_lastBox &= cv::Rect(0, 0, frame.cols, frame.rows);
    if (m_lastBox.width <= 0 || m_lastBox.height <= 0) {
        if (error)
            *error = QStringLiteral("The selected box does not overlap the image.");
        return false;
    }

    m_initialTemplate = frame(m_lastBox).clone();
    m_recentTemplate = m_initialTemplate;
    m_framesSinceTemplateUpdate = 0;

    try {
        m_tracker->init(frame, m_lastBox);
    } catch (const cv::Exception &e) {
        if (error)
            *error = QString("Could not start the tracker: %1").arg(e.what());
        return false;
    }
    return true;
}

std::optional<TrackResult> ObjectTracker::update(const cv::Mat &frame)
{
    if (!m_tracker || frame.empty())
        return std::nullopt;

    cv::Rect box;
    bool tracked = false;
    float score = 0.0f;
    try {
        tracked = m_tracker->update(frame, box);
        score = m_tracker->getTrackingScore();
    } catch (const cv::Exception &) {
        // Treated as a lost track; the caller stops and reports it.
        return std::nullopt;
    }

    const cv::Rect clamped = box & cv::Rect(0, 0, frame.cols, frame.rows);
    if (tracked && score >= kLowConfidenceThreshold && clamped.width > 0 && clamped.height > 0) {
        const double similarity = appearanceSimilarity(frame, clamped);
        if (similarity >= kAppearanceThreshold) {
            m_lastBox = clamped;
            ++m_framesSinceTemplateUpdate;
            if (score >= kTemplateUpdateScore && similarity >= kTemplateUpdateSimilarity
                && m_framesSinceTemplateUpdate >= kTemplateUpdateInterval) {
                m_recentTemplate = frame(clamped).clone();
                m_framesSinceTemplateUpdate = 0;
            }
            return TrackResult{QRect(clamped.x, clamped.y, clamped.width, clamped.height), score,
                               false};
        }
    }

    // Lost, or confidently following something that is not the object. Look
    // for it near where it was last seen; m_lastBox is left where the object
    // really was, not where NanoTrack wandered.
    return tryReacquire(frame);
}

double ObjectTracker::appearanceSimilarity(const cv::Mat &frame, const cv::Rect &box) const
{
    const cv::Mat crop = frame(box);
    double best = -1.0;
    bool judged = false;
    for (const cv::Mat *templ : {&m_initialTemplate, &m_recentTemplate}) {
        if (templ->empty() || templ->type() != crop.type())
            continue;
        // A flat template (one colour) has no pattern to correlate with.
        cv::Scalar mean;
        cv::Scalar stdDev;
        cv::meanStdDev(*templ, mean, stdDev);
        if (std::max({stdDev[0], stdDev[1], stdDev[2]}) < kFlatTemplateStdDev)
            continue;

        cv::Mat resized;
        cv::resize(crop, resized, templ->size(), 0, 0, cv::INTER_LINEAR);
        cv::Mat result;
        cv::matchTemplate(resized, *templ, result, cv::TM_CCOEFF_NORMED);
        best = std::max(best, static_cast<double>(result.at<float>(0, 0)));
        judged = true;
    }
    return judged ? best : 1.0;
}

std::optional<TrackResult> ObjectTracker::tryReacquire(const cv::Mat &frame)
{
    if (m_initialTemplate.empty())
        return std::nullopt;

    cv::Rect searchRegion(
        m_lastBox.x - kSearchMargin,
        m_lastBox.y - kSearchMargin,
        m_lastBox.width + 2 * kSearchMargin,
        m_lastBox.height + 2 * kSearchMargin);
    searchRegion &= cv::Rect(0, 0, frame.cols, frame.rows);

    // Best match of either template.
    double bestScore = 0.0;
    cv::Rect bestBox;
    for (const cv::Mat *templ : {&m_initialTemplate, &m_recentTemplate}) {
        if (templ->empty() || searchRegion.width < templ->cols || searchRegion.height < templ->rows)
            continue;

        cv::Mat result;
        cv::matchTemplate(frame(searchRegion), *templ, result, cv::TM_CCOEFF_NORMED);

        double maxVal = 0.0;
        cv::Point maxLoc;
        cv::minMaxLoc(result, nullptr, &maxVal, nullptr, &maxLoc);
        if (maxVal > bestScore) {
            bestScore = maxVal;
            bestBox = cv::Rect(searchRegion.x + maxLoc.x, searchRegion.y + maxLoc.y, templ->cols,
                               templ->rows);
        }
    }

    if (bestScore < kReacquireMatchThreshold || bestBox.width <= 0 || bestBox.height <= 0)
        return std::nullopt;

    try {
        m_tracker->init(frame, bestBox);
    } catch (const cv::Exception &) {
        return std::nullopt;
    }
    m_lastBox = bestBox;
    m_framesSinceTemplateUpdate = 0;
    return TrackResult{QRect(bestBox.x, bestBox.y, bestBox.width, bestBox.height),
                       static_cast<float>(bestScore), true};
}
