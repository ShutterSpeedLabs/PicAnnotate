#ifndef FRAMECACHE_H
#define FRAMECACHE_H

#include <QHash>
#include <QImage>
#include <QVector>

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>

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
// whose position is state, and two threads must never use it at once.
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

    // Decodes these frames in the background, in order, unless they are cached
    // already. Replaces any request not yet started.
    void prefetch(const QVector<int> &indices);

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

    // Decodes with the source lock held. Empty if the source changed meanwhile.
    QImage decode(const std::shared_ptr<FrameSource> &source, std::uint64_t generation, int index);
    void insert(std::uint64_t generation, int index, const QImage &image);
    void evictLocked();
    void workerLoop();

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
    bool m_working = false;
    bool m_stop = false;
    std::condition_variable m_wake;
    std::condition_variable m_idle;
    // A QThread, not a std::thread: decoding uses Qt (QImageReader, QFile), which
    // ties data to the thread. With MinGW that data is already freed when a
    // std::thread ends, and Qt's own cleanup then reads a null pointer.
    std::unique_ptr<QThread> m_worker;
};

#endif // FRAMECACHE_H
