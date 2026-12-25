#include "videoframesource.h"
#include "fileio.h"
#include "videotimes.h"

#include <QThread>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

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
    m_scanning.store(false, std::memory_order_release);
    m_exactCount.store(0, std::memory_order_release);
    m_stopIndex.store(false, std::memory_order_release);
    m_timestamps.clear();

    const std::string nativePath = FileIO::narrowPath(path);
    if (!m_capture.open(nativePath)) {
        if (error)
            *error = "Could not open video: " + path;
        return false;
    }

    m_statedCount = static_cast<int>(m_capture.get(cv::CAP_PROP_FRAME_COUNT));
    m_frameCount = m_statedCount;
    if (m_statedCount <= 0) {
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

    // Learn where timestamps start and whether they move, from the first
    // frames (two can have the same), then go back to the start.
    m_timestampsUsable = false;
    if (m_capture.grab()) {
        m_firstTimestamp = m_capture.get(cv::CAP_PROP_POS_MSEC);
        for (int i = 0; i < 4 && !m_timestampsUsable && m_capture.grab(); ++i)
            m_timestampsUsable = m_capture.get(cv::CAP_PROP_POS_MSEC) > m_firstTimestamp;
    }
    // Most videos have even times and say so: then nobody has to wait for the scan.
    const std::optional<VideoTimes::Even> even = VideoTimes::evenFrames(path);
    m_evenMs = even && even->frames == m_statedCount && m_timestampsUsable ? even->frameMs : 0.0;
    m_capture.set(cv::CAP_PROP_POS_FRAMES, 0);
    m_lastDecodedIndex = -1;

    if (!m_timestampsUsable)
        return true;   // nothing an index could be checked against

    // The scan has its own capture: FFmpeg contexts are independent, and the
    // UI thread's capture keeps serving frames meanwhile.
    m_scanning.store(true, std::memory_order_release);
    m_indexThread = QThread::create([this, nativePath] { buildIndex(nativePath); });
    m_indexThread->start(QThread::LowestPriority);
    return true;
}

void VideoFrameSource::buildIndex(const std::string &path)
{
    cv::VideoCapture scan;
    if (scan.open(path)) {
        // grab() decodes but skips the colour conversion retrieve() would do.
        while (!m_stopIndex.load(std::memory_order_acquire) && scan.grab()) {
            const double timestamp = scan.get(cv::CAP_PROP_POS_MSEC);
            const std::lock_guard<std::mutex> lock(m_timestampsMutex);
            m_timestamps.push_back(timestamp);
        }
    }
    if (m_stopIndex.load(std::memory_order_acquire))
        return;
    const std::lock_guard<std::mutex> lock(m_timestampsMutex);
    if (m_timestamps.empty()) {
        // It cannot be read a second time beside the first: all that is left is to
        // expect the frames at even distances.
        const double frameMs = m_fps > 0.0 ? 1000.0 / m_fps : 40.0;
        for (int i = 0; i < m_statedCount; ++i)
            m_timestamps.push_back(m_firstTimestamp + i * frameMs);
    }
    m_exactCount.store(static_cast<int>(m_timestamps.size()), std::memory_order_release);
    m_scanning.store(false, std::memory_order_release);
}

int VideoFrameSource::frameCount() const
{
    return m_frameCount;
}

int VideoFrameSource::readCount() const
{
    const std::lock_guard<std::mutex> lock(m_timestampsMutex);
    return m_scanning.load(std::memory_order_acquire) ? static_cast<int>(m_timestamps.size()) : frameCount();
}

bool VideoFrameSource::isReady(int index) const
{
    // The first frame needs no search. For the others the one after it has to be known as
    // well: a timestamp in between belongs to the nearer.
    return index <= 0 || m_evenMs > 0.0 || !m_scanning.load(std::memory_order_acquire) || index + 1 < readCount();
}

bool VideoFrameSource::takeExactCount()
{
    if (m_scanning.load(std::memory_order_acquire))
        return false;
    if (isIndexed())
        m_frameCount = m_exactCount.load(std::memory_order_acquire);
    return true;
}

double VideoFrameSource::timestampOf(int index) const
{
    const std::lock_guard<std::mutex> lock(m_timestampsMutex);
    if (index >= 0 && index < static_cast<int>(m_timestamps.size()))
        return m_timestamps[index];
    if (index >= 0 && m_evenMs > 0.0 && m_scanning.load(std::memory_order_acquire))
        return m_firstTimestamp + index * m_evenMs;
    return std::numeric_limits<double>::quiet_NaN();
}

int VideoFrameSource::frameWithTimestamp(double timestamp) const
{
    if (m_evenMs > 0.0 && m_scanning.load(std::memory_order_acquire)) {
        const double steps = (timestamp - m_firstTimestamp) / m_evenMs;
        const double whole = std::round(steps);
        return whole >= 0.0 && whole < m_statedCount && std::abs(steps - whole) < 0.25 ? static_cast<int>(whole) : -1;
    }
    const std::lock_guard<std::mutex> lock(m_timestampsMutex);
    int nearest = -1;
    double away = std::numeric_limits<double>::infinity();
    double nextAway = away;
    for (size_t i = 0; i < m_timestamps.size(); ++i) {
        const double distance = std::abs(m_timestamps[i] - timestamp);
        if (distance < away) {
            nextAway = away;
            away = distance;
            nearest = static_cast<int>(i);
        } else {
            nextAway = std::min(nextAway, distance);
        }
    }
    return away * 2.0 < nextAway ? nearest : -1;
}

bool VideoFrameSource::seekTo(int index) const
{
    if (index == 0 || !m_timestampsUsable) {
        // The start is where it is, and without timestamps there is nothing to
        // check against: trust the backend.
        m_capture.set(cv::CAP_PROP_POS_FRAMES, index);
        return m_capture.grab();
    }

    // OpenCV numbers seek positions as timestamp * fps, which differs from
    // the decoded frame index on variable-frame-rate video, so aim by time.
    const double target = timestampOf(index);
    if (std::isnan(target))
        return false;   // the file ends before it
    const int nominal = m_fps > 0.0 ? static_cast<int>(std::floor(target * m_fps / 1000.0)) : index;

    // Seek a little before the frame and decode forward to it, backing off
    // further each time the seek lands past it.
    int backoff = 0;
    for (int attempt = 0; attempt < 5; ++attempt) {
        const int start = std::max(0, nominal - backoff);
        m_capture.set(cv::CAP_PROP_POS_FRAMES, start);

        // OpenCV's seek already decodes forward to about the right frame, so it
        // normally lands within a frame or two. It goes no further than the number
        // of frames at the nominal rate, though, and in a video that is slower than
        // that the last part lies behind: once it is known which frame this is, the
        // rest of the way is decoded, however long.
        const int maxSteps = backoff + 600;
        int at = start == 0 ? -1 : kPositionUnknown;   // the frame before the next one
        for (int step = 0; at < index && (at != kPositionUnknown || step < maxSteps); ++step) {
            if (!m_capture.grab())
                break;
            const double timestamp = m_capture.get(cv::CAP_PROP_POS_MSEC);
            if (at != kPositionUnknown && std::abs(timestampOf(at + 1) - timestamp) < 0.01) {
                ++at;
                continue;
            }
            // Where a timestamp says nothing, the frames are counted.
            const int found = frameWithTimestamp(timestamp);
            if (found >= 0)
                at = found;
            else if (at != kPositionUnknown)
                ++at;
        }
        if (at == index)
            return true;
        if (at < index || start == 0)
            break;
        backoff = backoff == 0 ? 8 : backoff * 4;
    }

    // Last resort. Near the start, decoding from the first frame is cheap and
    // certain; further in it would stall the UI, and what the backend's own seek
    // finds may be another frame.
    if (index >= 1500)
        return false;
    m_capture.set(cv::CAP_PROP_POS_FRAMES, 0);
    for (int i = 0; i <= index; ++i) {
        if (!m_capture.grab())
            return false;
    }
    return true;
}

QImage VideoFrameSource::frameAt(int index) const
{
    if (!m_capture.isOpened() || index < 0 || index >= m_frameCount)
        return QImage();

    bool positioned = false;
    if (index == m_lastDecodedIndex + 1) {
        // The next frame in order: no seek, so nothing to verify.
        positioned = m_capture.grab();
    } else if (isReady(index)) {
        positioned = seekTo(index);
    } else {
        return QImage();
    }

    cv::Mat frame;
    if (!positioned || !m_capture.retrieve(frame) || frame.empty()) {
        m_lastDecodedIndex = kPositionUnknown;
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
