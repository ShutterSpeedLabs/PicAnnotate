#ifndef PARALLELFOR_H
#define PARALLELFOR_H

#include <QThread>

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <vector>

// Runs work(0) ... work(count - 1) on several threads and returns when all are
// done. `progress`, if given, is called on the calling thread now and then, at least
// once, with (done, count); returning false stops the rest. Returns false when stopped.
//
// For reading many small files: the disk and the decoder wait on each other
// less when a few are under way at once. work() must only touch its own item.
template<typename Work>
bool parallelFor(int count, const Work &work, const std::function<bool(int, int)> &progress = {})
{
    if (count <= 0)
        return true;
    const int hardware = QThread::idealThreadCount();
    const int threads = std::min(count, std::clamp(hardware, 2, 12));
    std::atomic<int> next{0};
    std::atomic<int> done{0};
    std::atomic<bool> stop{false};

    // Qt's threads, not std::thread: Qt has to take in a thread it did not start
    // when that first touches an image reader, which costs far more than the
    // reading.
    std::vector<std::unique_ptr<QThread>> pool;
    pool.reserve(threads);
    for (int t = 0; t < threads; ++t) {
        pool.emplace_back(QThread::create([&] {
            for (int i = next++; i < count && !stop; i = next++) {
                work(i);
                ++done;
            }
        }));
        pool.back()->start();
    }
    if (progress) {
        // Once at least: little work is over before anybody could ask for it to stop.
        do {
            if (!progress(done, count))
                stop = true;
            for (int i = 0; i < 10 && done < count && !stop; ++i)
                QThread::msleep(5);
        } while (!stop && done < count);
    }
    for (const std::unique_ptr<QThread> &thread : pool)
        thread->wait();
    return !stop;
}

#endif // PARALLELFOR_H
