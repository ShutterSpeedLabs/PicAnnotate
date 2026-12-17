#include "videoframesource.h"
#include "fileio.h"

#include <QThread>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

VideoFrameSource::~VideoFrameSource()
{
    stopIndexing();
}

void VideoFrameSource::stopIndexing()
{
    if (!m_indexThread)
        return;
    // The scan checks the flag between frames, so this waits for at most one
    // frame's decode.
    m_stopIndex.store(true, std::memory_order_release);
    m_indexThread->wait();
    delete m_indexThread;
    m_indexThread = nullptr;
}

bool VideoFrameSource::openVideo(const QString &path, QString *error)
{
    stopIndexing();
    m_indexReady.store(false, std::memory_order_release);
    m_stopIndex.store(false, std::memory_order_release);
    m_timestamps.clear();

    const std::string nativePath = FileIO::narrowPath(path);
    if (!m_capture.open(nativePath)) {
        if (error)
            *error = "Could not open video: " + path;
        return false;
    }

    m_frameCount = static_cast<int>(m_capture.get(cv::CAP_PROP_FRAME_COUNT));
    if (m_frameCount <= 0) {
        if (error)
            *error = "Video has no readable frames: " + path;
        m_capture.release();
        return false;
    }

    m_fps = m_capture.get(cv::CAP_PROP_FPS);

    // Every frame of a video shares one size, so read it once at open time and
    // never pay for a decode just to answer frameSize().
    const int width = static_cast<int>(m_capture.get(cv::CAP_PROP_FRAME_WIDTH));
    const int height = static_cast<int>(m_capture.get(cv::CAP_PROP_FRAME_HEIGHT));
    if (width > 0 && height > 0)
        m_frameSize = QSize(width, height);

    // Learn where timestamps start and whether they move, from the first two
    // frames, then go back to the start.
    m_timestampsUsable = false;
    if (m_capture.grab()) {
        m_firstTimestamp = m_capture.get(cv::CAP_PROP_POS_MSEC);
        if (m_capture.grab())
            m_timestampsUsable = m_capture.get(cv::CAP_PROP_POS_MSEC) > m_firstTimestamp;
    }
    m_capture.set(cv::CAP_PROP_POS_FRAMES, 0);
    m_lastDecodedIndex = -1;

    if (!m_timestampsUsable)
        return true;   // nothing an index could be checked against

    // The scan has its own capture: FFmpeg contexts are independent, and the
    // UI thread's capture keeps serving frames meanwhile.
    m_indexThread = QThread::create([this, nativePath] {
        buildIndex(nativePath, &m_timestamps, &m_stopIndex);
        if (!m_stopIndex.load(std::memory_order_acquire) && !m_timestamps.empty())
            m_indexReady.store(true, std::memory_order_release);
    });
    m_indexThread->start(QThread::LowestPriority);
    return true;
}

void VideoFrameSource::buildIndex(const std::string &path, std::vector<double> *timestamps,
                                  const std::atomic<bool> *stop)
{
    cv::VideoCapture scan;
    if (!scan.open(path))
        return;

    // grab() decodes but skips the colour conversion retrieve() would do.
    while (!stop->load(std::memory_order_acquire) && scan.grab())
        timestamps->push_back(scan.get(cv::CAP_PROP_POS_MSEC));

    // Unusable if stopped early or if timestamps ever fail to advance.
    bool increasing = true;
    for (size_t i = 1; i < timestamps->size() && increasing; ++i)
        increasing = (*timestamps)[i] > (*timestamps)[i - 1];
    if (stop->load(std::memory_order_acquire) || !increasing)
        timestamps->clear();
}

int VideoFrameSource::frameCount() const
{
    return m_frameCount;
}

bool VideoFrameSource::expectedTimestamp(int index, double *timestamp, double *tolerance) const
{
    if (isIndexed()) {
        const int count = static_cast<int>(m_timestamps.size());
        if (index >= count)
            return false;
        *timestamp = m_timestamps[index];
        double gap = 1e9;
        if (index > 0)
            gap = std::min(gap, m_timestamps[index] - m_timestamps[index - 1]);
        if (index + 1 < count)
            gap = std::min(gap, m_timestamps[index + 1] - m_timestamps[index]);
        if (gap <= 0.0 || gap >= 1e9)
            gap = m_fps > 0.0 ? 1000.0 / m_fps : 40.0;
        *tolerance = gap / 2.0;
        return true;
    }

    if (!m_timestampsUsable || m_fps <= 0.0)
        return false;
    const double frameMs = 1000.0 / m_fps;
    *timestamp = m_firstTimestamp + index * frameMs;
    *tolerance = frameMs / 2.0;
    return true;
}

bool VideoFrameSource::seekTo(int index) const
{
    double target = 0.0;
    double tolerance = 0.0;
    if (!expectedTimestamp(index, &target, &tolerance)) {
        // Nothing to check against: trust the backend.
        m_capture.set(cv::CAP_PROP_POS_FRAMES, index);
        return m_capture.grab();
    }

    // OpenCV numbers seek positions as timestamp * fps, which differs from
    // the decoded frame index on variable-frame-rate video, so aim by time.
    const int nominal = m_fps > 0.0 ? static_cast<int>(std::floor(target * m_fps / 1000.0)) : index;

    // Seek a little before the frame and decode forward to it, backing off
    // further each time the seek lands past it.
    int backoff = 0;
    for (int attempt = 0; attempt < 5; ++attempt) {
        const int start = std::max(0, nominal - backoff);
        m_capture.set(cv::CAP_PROP_POS_FRAMES, start);

        // OpenCV's seek already decodes forward to about the right frame, so it
        // normally lands within a frame or two; the bound covers a long GOP.
        const int maxSteps = backoff + 600;
        bool overshot = false;
        for (int step = 0; step < maxSteps; ++step) {
            if (!m_capture.grab())
                break;
            const double timestamp = m_capture.get(cv::CAP_PROP_POS_MSEC);
            if (timestamp > target + tolerance) {
                overshot = true;
                break;
            }
            if (timestamp >= target - tolerance)
                return true;
        }

        if (!overshot || start == 0)
            break;
        backoff = backoff == 0 ? 8 : backoff * 4;
    }

    // Last resort. Near the start, decoding from the first frame is cheap and
    // certain; further in it would stall the UI, so take the backend's seek.
    if (index < 1500) {
        m_capture.set(cv::CAP_PROP_POS_FRAMES, 0);
        for (int i = 0; i <= index; ++i) {
            if (!m_capture.grab())
                return false;
        }
        return true;
    }
    m_capture.set(cv::CAP_PROP_POS_FRAMES, index);
    return m_capture.grab();
}

QImage VideoFrameSource::frameAt(int index) const
{
    if (!m_capture.isOpened() || index < 0 || index >= m_frameCount)
        return QImage();

    bool positioned = false;
    if (index == m_lastDecodedIndex + 1) {
        // The next frame in order: no seek, so nothing to verify.
        positioned = m_capture.grab();
    } else {
        positioned = seekTo(index);
    }

    cv::Mat frame;
    if (!positioned || !m_capture.retrieve(frame) || frame.empty()) {
        m_lastDecodedIndex = -1;
        return QImage();
    }

    m_lastDecodedIndex = index;

    cv::Mat rgb;
    cv::cvtColor(frame, rgb, cv::COLOR_BGR2RGB);
    return QImage(rgb.data, rgb.cols, rgb.rows, static_cast<int>(rgb.step), QImage::Format_RGB888).copy();
}

QString VideoFrameSource::frameLabel(int index) const
{
    if (index < 0 || index >= m_frameCount)
        return QString();
    return QString("frame_%1").arg(index, 6, 10, QChar('0'));
}

QSize VideoFrameSource::frameSize(int index) const
{
    if (index < 0 || index >= m_frameCount)
        return QSize();
    if (m_frameSize.isValid())
        return m_frameSize;
    return frameAt(index).size();
}

double VideoFrameSource::frameRate() const
{
    return m_fps;
}
