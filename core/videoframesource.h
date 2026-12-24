#ifndef VIDEOFRAMESOURCE_H
#define VIDEOFRAMESOURCE_H

#include "framesource.h"

#include <opencv2/videoio.hpp>

#include <atomic>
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
// started at open. Until it finishes, frame N is expected at N / fps, which is
// exact for constant-frame-rate video.
class VideoFrameSource : public FrameSource
{
public:
    VideoFrameSource() = default;
    ~VideoFrameSource() override;

    bool openVideo(const QString &path, QString *error);

    int frameCount() const override;
    QImage frameAt(int index) const override;
    QString frameLabel(int index) const override;
    QSize frameSize(int index) const override;
    double frameRate() const override;

    // True once every frame's timestamp is known.
    bool isIndexed() const { return m_indexReady.load(std::memory_order_acquire); }

private:
    void stopIndexing();
    static void buildIndex(const std::string &path, std::vector<double> *timestamps,
                           const std::atomic<bool> *stop);

    // Timestamp (ms) frame `index` should have, and half the gap to its
    // neighbours as the tolerance for calling a decoded frame a match.
    bool expectedTimestamp(int index, double *timestamp, double *tolerance) const;

    // Leaves the capture positioned so that the next retrieve() returns frame
    // `index`. False when it cannot get there.
    bool seekTo(int index) const;

    mutable cv::VideoCapture m_capture;
    int m_frameCount = 0;
    double m_fps = 0.0;
    QSize m_frameSize;
    mutable int m_lastDecodedIndex = -1;

    // Timestamp of the first frame, which is not always 0 (B-frame delay,
    // edit lists), and whether the backend reports timestamps that advance at
    // all. Without them a seek cannot be checked and is taken as is.
    double m_firstTimestamp = 0.0;
    bool m_timestampsUsable = false;

    // Filled by the scan thread, read only after m_indexReady is set.
    std::vector<double> m_timestamps;
    std::atomic<bool> m_indexReady{false};
    std::atomic<bool> m_stopIndex{false};
    QThread *m_indexThread = nullptr;
};

#endif // VIDEOFRAMESOURCE_H
