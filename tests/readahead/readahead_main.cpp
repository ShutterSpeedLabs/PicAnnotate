// The frame cache's worker must end cleanly. A crash while a thread ends is
// swallowed by Windows' loader (the process can still exit with 0), so count
// access violations as they are raised instead of trusting the exit code.
#include "core/framecache.h"
#include "core/imagefoldersource.h"
#include <QDir>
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
    std::printf("%d rounds, %d frames read ahead, %d access violations: %s\n", rounds, decoded,
                int(g_violations), g_violations == 0 && decoded >= 100 ? "PASS" : "FAIL");
    std::printf("1 checks, %d failures\n", g_violations == 0 && decoded >= 100 ? 0 : 1);
    std::fflush(stdout);
    return g_violations == 0 && decoded >= 100 ? 0 : 1;
}
