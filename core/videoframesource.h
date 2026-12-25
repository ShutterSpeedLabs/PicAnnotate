#ifndef VIDEOFRAMESOURCE_H
#define VIDEOFRAMESOURCE_H

#include "framesource.h"

#include <opencv2/videoio.hpp>

#include <atomic>
#include <mutex>
#include <vector>

class QThread;

// Frames of a video file, numbered in presentation order from 0.
//
// Frame N must be the same picture however it is reached: stepping forward
// from N-1 (tracking, export), or jumping to it (scrubbing, the frame list).
// OpenCV's CAP_PROP_POS_FRAMES seek computes frame numbers from timestamps
// and the nominal frame rate, which lands a frame or more off on files with
// B-frames, open GOPs or a variable frame rate. So every jump is checked
// against the frame's timestamp and corrected by decoding forward from an
// earlier point.
//
// The timestamps come from a scan of the whole file on a low-priority thread
// started at open. Labels are kept by frame number, so a jump to where the scan
// has not been yet gives no picture: N / fps would be another one in a video
// with a variable frame rate. Stepping on from the start is exact without it, and
// so is a jump where the file says itself that its frames come evenly.
class VideoFrameSource : public FrameSource
{
public:
    VideoFrameSource() = default;
    ~VideoFrameSource() override;

    bool openVideo(const QString &path, QString *error);

    int frameCount() const override;
    bool isReady(int index) const override;
    int readCount() const override;
    bool takeExactCount() override;
    int statedFrameCount() const override { return m_statedCount; }
    QImage frameAt(int index) const override;
    QString frameLabel(int index) const override;
    QSize frameSize(int index) const override;
    double frameRate() const override;

    // True once every frame's timestamp is known.
    bool isIndexed() const { return m_exactCount.load(std::memory_order_acquire) > 0; }

private:
    void stopIndexing();
    void buildIndex(const std::string &path);

    // Which frame has this timestamp (ms): -1 when none does, or when it cannot
    // be told from another, as some files give two frames the same.
    int frameWithTimestamp(double timestamp) const;
    double timestampOf(int index) const;   // not a number for one that is not known

    // Leaves the capture positioned so that the next retrieve() returns frame
    // `index`. False when it cannot get there.
    bool seekTo(int index) const;

    mutable cv::VideoCapture m_capture;
    std::atomic<int> m_frameCount{0};
    int m_statedCount = 0;
    double m_fps = 0.0;
    QSize m_frameSize;
    // -1 before the first frame. After a frame that could not be decoded nobody
    // knows where the capture stands, and the next one has to seek.
    static constexpr int kPositionUnknown = -2;
    mutable int m_lastDecodedIndex = -1;

    // Timestamp of the first frame, which is not always 0 (B-frame delay,
    // edit lists), and whether the backend reports timestamps that advance at
    // all. Without them a seek cannot be checked and is taken as is.
    double m_firstTimestamp = 0.0;
    bool m_timestampsUsable = false;
    double m_evenMs = 0.0;      // from each frame to the next, when that is known beforehand

    // Grows while the scan thread reads.
    std::vector<double> m_timestamps;
    mutable std::mutex m_timestampsMutex;
    std::atomic<bool> m_scanning{false};
    std::atomic<int> m_exactCount{0};     // once it has read them all
    std::atomic<bool> m_stopIndex{false};
    QThread *m_indexThread = nullptr;
};

#endif // VIDEOFRAMESOURCE_H
