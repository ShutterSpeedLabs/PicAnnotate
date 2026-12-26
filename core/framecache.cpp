#include "framecache.h"

#include "framesource.h"

#include "../remote/remotedisk.h"

#include <QCoreApplication>
#include <QThread>

#include <algorithm>
#include <chrono>
#include <utility>

namespace {

// How long until a frame is tried again whose computer cannot be reached.
constexpr std::chrono::milliseconds kTryAgain(700);

bool isAway(const FrameSource &source, int index)
{
    return RemoteDisk::isRemote(source.framePath(index));
}

} // namespace

FrameCache::FrameCache() = default;

FrameCache::~FrameCache()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stop = true;
        m_pending.clear();
    }
    m_wake.notify_all();
    if (m_worker)
        m_worker->wait();
}

void FrameCache::setSource(std::shared_ptr<FrameSource> source)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_source = std::move(source);
    ++m_generation;
    m_entries.clear();
    m_usedBytes = 0;
    m_pending.clear();
    m_awaited = -1;
    m_cameIndex = -1;
    m_came = QImage();
}

QImage FrameCache::frame(int index)
{
    std::shared_ptr<FrameSource> source;
    std::uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_source || index < 0 || index >= m_source->frameCount())
            return QImage();
        auto it = m_entries.find(index);
        if (it != m_entries.end()) {
            it->lastUse = ++m_tick;
            return it->image;
        }
        if (index == m_awaited && qApp && QThread::currentThread() == qApp->thread())
            return QImage();
        source = m_source;
        generation = m_generation;
    }

    const QImage image = decode(source, generation, index);
    insert(generation, index, image);
    return image;
}

QImage FrameCache::frameSoon(int index, int waitMs, bool *coming)
{
    *coming = false;
    std::shared_ptr<FrameSource> source;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_awaited = -1;
        const QImage came = std::exchange(m_came, QImage());
        if (std::exchange(m_cameIndex, -1) == index && !came.isNull())
            return came;
        source = m_source;
        if (!source || index < 0 || index >= source->frameCount())
            return QImage();
    }
    if (!isAway(*source, index))
        return frame(index);

    std::unique_lock<std::mutex> lock(m_mutex);
    if (const auto it = m_entries.find(index); it != m_entries.end()) {
        it->lastUse = ++m_tick;
        return it->image;
    }
    m_awaited = index;
    m_lineDown = false;
    m_looking = true;
    startWorkerLocked();
    m_wake.notify_one();
    m_settled.wait_for(lock, std::chrono::milliseconds(waitMs), [this, index] { return m_awaited != index || m_lineDown; });
    m_looking = false;
    *coming = m_awaited == index;
    m_cameIndex = -1;
    return std::exchange(m_came, QImage());
}

void FrameCache::setOnArrived(const std::function<void(int)> &arrived)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_arrived = arrived;
}

bool FrameCache::isAwaited(int index) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return index >= 0 && m_awaited == index;
}

QImage FrameCache::decode(const std::shared_ptr<FrameSource> &source, std::uint64_t generation,
                          int index)
{
    std::unique_lock<std::mutex> decodeLock(m_decodeMutex, std::defer_lock);
    if (!isAway(*source, index))
        decodeLock.lock();
    {
        // The prefetcher may have decoded it while this thread waited.
        std::lock_guard<std::mutex> lock(m_mutex);
        if (generation != m_generation)
            return QImage();
        auto it = m_entries.find(index);
        if (it != m_entries.end()) {
            it->lastUse = ++m_tick;
            return it->image;
        }
    }
    return source->frameAt(index);
}

void FrameCache::insert(std::uint64_t generation, int index, const QImage &image)
{
    if (image.isNull())
        return;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (generation != m_generation || m_entries.contains(index))
        return;
    Entry entry;
    entry.image = image;
    entry.bytes = image.sizeInBytes();
    entry.lastUse = ++m_tick;
    m_entries.insert(index, entry);
    m_usedBytes += entry.bytes;
    evictLocked();
}

void FrameCache::evictLocked()
{
    // The newest frame always stays, even if it alone is over budget.
    while (m_usedBytes > m_budgetBytes && m_entries.size() > 1) {
        auto oldest = m_entries.begin();
        for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
            if (it->lastUse < oldest->lastUse)
                oldest = it;
        }
        m_usedBytes -= oldest->bytes;
        m_entries.erase(oldest);
    }
}

void FrameCache::prefetch(const QVector<int> &indices)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_source)
            return;
        m_pending.clear();
        for (int index : indices) {
            if (index >= 0 && index < m_source->frameCount() && !m_entries.contains(index))
                m_pending.append(index);
        }
        if (m_pending.isEmpty())
            return;
        startWorkerLocked();
    }
    m_wake.notify_one();
}

void FrameCache::startWorkerLocked()
{
    // Started on first use, so a project that never prefetches (an import,
    // a test) never has a thread.
    if (m_worker)
        return;
    m_worker.reset(QThread::create([this] { workerLoop(); }));
    m_worker->setObjectName(QStringLiteral("FramePrefetch"));
    m_worker->start();
}

void FrameCache::workerLoop()
{
    for (;;) {
        int index = -1;
        std::shared_ptr<FrameSource> source;
        std::uint64_t generation = 0;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            const auto isDue = [this] { return m_stop || !m_pending.isEmpty() || (m_awaited >= 0 && !m_lineDown); };
            if (m_awaited >= 0)
                m_wake.wait_for(lock, kTryAgain, isDue);
            else
                m_wake.wait(lock, isDue);
            if (m_stop)
                return;
            // What the window waits for goes first. With the line down, only once in a while.
            if (m_awaited >= 0 && (!m_lineDown || m_pending.isEmpty()))
                index = m_awaited;
            else if (!m_pending.isEmpty())
                index = m_pending.takeFirst();
            else
                continue;
            source = m_source;
            generation = m_generation;
            m_working = true;
        }

        std::function<void(int)> arrived;
        if (source) {
            // What is only read ahead waits for no connection: the next one that is wanted
            // would stand behind it.
            RemoteDisk::NoPatience quick;
            const QImage image = decode(source, generation, index);
            insert(generation, index, image);
            std::lock_guard<std::mutex> lock(m_mutex);
            if (index == m_awaited && generation == m_generation) {
                m_lineDown = image.isNull() && quick.lineFailed();
                if (!m_lineDown) {
                    m_awaited = -1;
                    m_cameIndex = index;
                    m_came = image;
                    if (!m_looking)
                        arrived = m_arrived;
                }
                m_settled.notify_all();
            }
        }
        if (arrived)
            arrived(index);
        // The last reference to a replaced source may be this one; it is
        // released here, off the UI thread, which is fine for every source.
        source.reset();

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_working = false;
            if (m_pending.isEmpty())
                m_idle.notify_all();
        }
    }
}

void FrameCache::waitForPrefetch()
{
    std::unique_lock<std::mutex> lock(m_mutex);
    m_idle.wait(lock, [this] { return m_pending.isEmpty() && !m_working; });
}

void FrameCache::setBudgetBytes(qint64 bytes)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_budgetBytes = std::max<qint64>(bytes, 16 * 1024 * 1024);
    evictLocked();
}

qint64 FrameCache::budgetBytes() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_budgetBytes;
}

qint64 FrameCache::usedBytes() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_usedBytes;
}

int FrameCache::cachedCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_entries.size();
}

bool FrameCache::contains(int index) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_entries.contains(index);
}
