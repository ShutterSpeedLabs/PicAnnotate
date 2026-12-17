#ifndef OBJECTTRACKER_H
#define OBJECTTRACKER_H

#include <QRect>
#include <QString>

#include <opencv2/core.hpp>
#include <opencv2/video/tracking.hpp>

#include <optional>

struct TrackResult
{
    QRect box;
    float score = 0.0f;
    bool reacquired = false;
};

class ObjectTracker
{
public:
    bool ensureInitialized(const QString &backboneModelPath, const QString &neckheadModelPath, QString *error);

    // Returns false (with a reason) rather than letting OpenCV throw: an empty or
    // fully off-image box makes TrackerNano::init raise, which would otherwise
    // propagate out of a Qt slot and terminate.
    bool start(const cv::Mat &frame, const QRect &box, QString *error = nullptr);
    // The object's box on the next frame, clamped to the image. Nothing when it
    // is lost and could not be found again.
    std::optional<TrackResult> update(const cv::Mat &frame);

private:
    // Template-matches the object near where it was last seen and, on a hit,
    // restarts NanoTrack there: its internal state still points at the place it
    // lost the object, so without a restart the next update drifts off again.
    std::optional<TrackResult> tryReacquire(const cv::Mat &frame);

    cv::Ptr<cv::TrackerNano> m_tracker;

    // Two templates for re-acquiring. The first is what the user boxed and
    // never changes, so drift cannot creep into it; the second follows the
    // object's appearance, refreshed only from confident frames and not every
    // frame, so a slow slide onto the background does not become the template.
    cv::Mat m_initialTemplate;
    cv::Mat m_recentTemplate;
    int m_framesSinceTemplateUpdate = 0;

    cv::Rect m_lastBox;

    static constexpr float kLowConfidenceThreshold = 0.3f;
    static constexpr float kTemplateUpdateScore = 0.6f;
    static constexpr int kTemplateUpdateInterval = 10;
    static constexpr double kReacquireMatchThreshold = 0.6;
    static constexpr int kSearchMargin = 60;
};

#endif // OBJECTTRACKER_H
