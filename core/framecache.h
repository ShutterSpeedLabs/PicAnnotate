#ifndef FRAMECACHE_H
#define FRAMECACHE_H

#include <QHash>
#include <QImage>
#include <QSet>
#include <QVector>

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

class FrameSource;
class QThread;

// Decoded frames of the open source, shared by everything that reads frames
// (canvas, tracker, SAM, model runs, exporters), so a frame stepped to by the
// tracker and then shown is decoded once.
//
// Least-recently-used frames are dropped once the byte budget is reached. A
// background thread decodes frames asked for with prefetch(), typically the
// next ones, so stepping through a folder or a video does not wait on decoding.
//
// Every decode goes through one lock: a video source keeps a single reader
// whose position is state, and two threads must never use it at once. Only an
// image file of another computer goes without it: fetching one can take long,
// and the window's thread must not stand behind that.
class FrameCache
{
public:
    FrameCache();
    ~FrameCache();

    FrameCache(const FrameCache &) = delete;
    FrameCache &operator=(const FrameCache &) = delete;

    // A new source (or none): drops every cached frame and any prefetch still
    // queued for the previous one.
    void setSource(std::shared_ptr<FrameSource> source);

    // The frame, from the cache or decoded now. Thread-safe.
    QImage frame(int index);

    // For the window, which must not stand still over an image of another computer:
    // the frame if it is here within `waitMs`. Else none, and `coming` says that it
    // is fetched in the background, over a line that is down as well, until it is
    // here or another one is asked for. Then the function below is called, on the
    // background thread. Meanwhile frame() gives the window's thread nothing for it.
    QImage frameSoon(int index, int waitMs, bool *coming);
    void setOnArrived(const std::function<void(int index)> &arrived);
    // Whether the window waits for this one: it is not here yet, and may still come.
    bool isAwaited(int index) const;

    // Decodes these frames in the background, in order, unless they are cached
    // already. Replaces any request not yet started.
    void prefetch(const QVector<int> &indices);

    // How many frames are worth reading ahead: as many as fit into half of the budget, and no
    // more than there are threads for. What is read too early is dropped before it is wanted.
    int goodLead() const;

    void setBudgetBytes(qint64 bytes);
    qint64 budgetBytes() const;

    // For tests and the status bar.
    qint64 usedBytes() const;
    int cachedCount() const;
    bool contains(int index) const;

    // Waits until the prefetch queue is empty (tests).
    void waitForPrefetch();

private:
    struct Entry
    {
        QImage image;
        qint64 bytes = 0;
        std::uint64_t lastUse = 0;
    };

    // Decodes, and keeps what comes of it. A video is read with the source lock held; of images
    // each is read by one thread, and another that wants it waits. Empty if the source changed.
    QImage decode(const std::shared_ptr<FrameSource> &source, std::uint64_t generation, int index);
    void insert(std::uint64_t generation, int index, const QImage &image);
    void evictLocked();
    void startWorkerLocked();
    void workerLoop();
    void helperLoop();
    void insertLocked(std::uint64_t generation, int index, const QImage &image);

    mutable std::mutex m_mutex;           // everything below except the decoder
    std::mutex m_decodeMutex;             // serialises access to the source
    std::shared_ptr<FrameSource> m_source;
    std::uint64_t m_generation = 0;
    QHash<int, Entry> m_entries;
    qint64 m_usedBytes = 0;
    qint64 m_budgetBytes = qint64(512) * 1024 * 1024;
    std::uint64_t m_tick = 0;

    // Prefetch queue: the latest request only.
    QVector<int> m_pending;
    int m_working = 0;
    QSet<int> m_reading;                  // images that a thread is at
    std::condition_variable m_read;
    std::vector<std::unique_ptr<QThread>> m_helpers;
    bool m_stop = false;
    std::condition_variable m_wake;
    std::condition_variable m_idle;

    // The frame that the window waits for, or -1.
    int m_awaited = -1;
    bool m_lineDown = false;              // the last try failed because of the connection
    bool m_looking = false;               // frameSoon() is waiting at this moment
    int m_cameIndex = -1;                 // it came: kept until the window takes it,
    QImage m_came;                        // as a large one may be dropped above at once
    std::condition_variable m_settled;
    std::function<void(int)> m_arrived;
    // A QThread, not a std::thread: decoding uses Qt (QImageReader, QFile), which
    // ties data to the thread. With MinGW that data is already freed when a
    // std::thread ends, and Qt's own cleanup then reads a null pointer.
    std::unique_ptr<QThread> m_worker;
};

#endif // FRAMECACHE_H
