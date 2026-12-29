// The frame cache's worker must end cleanly. A crash while a thread ends is
// swallowed by Windows' loader (the process can still exit with 0), so count
// access violations as they are raised instead of trusting the exit code.
#include "core/framecache.h"
#include "core/imagefoldersource.h"
#include <QDir>
#include <QElapsedTimer>
#include <QThread>
#include <QGuiApplication>
#include <QImage>
#include <QTemporaryDir>
#include <atomic>
#include <cstdio>
static std::atomic<int> g_violations{0};
#ifdef Q_OS_WIN
#include <windows.h>
static LONG CALLBACK countViolations(EXCEPTION_POINTERS *e)
{
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) ++g_violations;
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif
int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
#ifdef Q_OS_WIN
    AddVectoredExceptionHandler(1, countViolations);
#endif
    QTemporaryDir dir;
    for (int i = 0; i < 12; ++i) {
        QImage img(320, 240, QImage::Format_RGB32);
        img.fill(QColor(i * 20, 90, 120));
        img.save(dir.path() + QStringLiteral("/f%1.png").arg(i, 2, 10, QChar('0')));
    }
    const int rounds = 25;
    int decoded = 0;
    for (int r = 0; r < rounds; ++r) {
        FrameCache cache;
        QString error;
        auto source = std::make_shared<ImageFolderSource>();
        if (!source->openFolder(dir.path(), &error)) { std::printf("open failed: %s\n", qPrintable(error)); return 2; }
        cache.setSource(source);
        cache.prefetch({0, 1, 2, 3, 4, 5});
        if (r % 5) cache.waitForPrefetch();   // every fifth round stops it mid-queue
        decoded += cache.cachedCount();
    }
    const bool clean = g_violations == 0 && decoded >= 100;
    std::printf("%d rounds, %d frames read ahead, %d access violations: %s\n", rounds, decoded, int(g_violations), clean ? "PASS" : "FAIL");

    // Images are read side by side, each once, and each number gets its own picture.
    QTemporaryDir large;
    for (int i = 0; i < 24; ++i) {
        QImage img(2400, 1600, QImage::Format_RGB32);
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                img.setPixel(x, y, qRgb((x * 7 + y * 3 + i * 10) & 255, (x ^ y) & 255, i * 10));
        img.save(large.path() + QStringLiteral("/g%1.jpg").arg(i, 2, 10, QChar('0')), "JPG", 92);
    }
    struct Counting : ImageFolderSource
    {
        mutable std::atomic<int> reads[24] = {};
        bool aside = true;
        bool readsSideBySide() const override { return aside; }
        QImage frameAt(int index) const override { ++reads[index]; return ImageFolderSource::frameAt(index); }
    };
    bool right = true;
    qint64 ms[2] = {0, 0};
    for (const bool aside : {false, true}) {
        FrameCache cache;
        QString error;
        auto source = std::make_shared<Counting>();
        source->aside = aside;
        right = source->openFolder(large.path(), &error) && right;
        cache.setSource(source);
        QElapsedTimer clock;
        clock.start();
        QVector<int> all;
        for (int i = 0; i < 24; ++i)
            all.append(i);
        for (int i = 0; i < 24; ++i) {
            cache.prefetch(all.mid(i, cache.goodLead()));
            const QImage image = cache.frame(i);
            right = right && image.size() == QSize(2400, 1600) && std::abs(qBlue(image.pixel(1200, 800)) - i * 10) < 12;
        }
        ms[aside] = clock.elapsed();
        cache.waitForPrefetch();
        for (int i = 0; i < 24; ++i)
            right = right && source->reads[i] == 1;
        // The source goes while they are at work.
        cache.prefetch(all);
        cache.setSource(nullptr);
        right = right && cache.frame(3).isNull();
    }
    std::printf("24 photos: %lld ms one after the other, %lld ms side by side with %d threads: %s\n", ms[0], ms[1], QThread::idealThreadCount(), right ? "PASS" : "FAIL");
    std::printf("2 checks, %d failures\n", (clean ? 0 : 1) + (right ? 0 : 1));
    std::fflush(stdout);
    return clean && right && g_violations == 0 ? 0 : 1;
}
