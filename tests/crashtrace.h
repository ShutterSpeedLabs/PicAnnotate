#ifndef CRASHTRACE_H
#define CRASHTRACE_H

// Says where a test program crashed. On Windows the numbers become names with
//   nm -C test_window.exe | sort        (built without -s)
#include <cstdio>

#ifdef _WIN32
#include <windows.h>

inline LONG CALLBACK tellCrash(EXCEPTION_POINTERS *what)
{
    if (what->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION)
        return EXCEPTION_CONTINUE_SEARCH;
    static bool told = false;
    if (told)
        return EXCEPTION_CONTINUE_SEARCH;
    told = true;
    void *frames[48];
    const USHORT count = RtlCaptureStackBackTrace(0, 48, frames, nullptr);
    std::printf("CRASH at %p, reading or writing %p, thread %lu\n", what->ExceptionRecord->ExceptionAddress, reinterpret_cast<void *>(what->ExceptionRecord->ExceptionInformation[1]), GetCurrentThreadId());
    for (USHORT i = 0; i < count; ++i) {
        HMODULE module = nullptr;
        char name[MAX_PATH] = "?";
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<char *>(frames[i]), &module);
        GetModuleFileNameA(module, name, MAX_PATH);
        const char *file = name;
        for (const char *c = name; *c; ++c)
            file = *c == '\\' ? c + 1 : file;
        std::printf("  %s+0x%llx\n", file, static_cast<unsigned long long>(static_cast<char *>(frames[i]) - reinterpret_cast<char *>(module)));
    }
    std::fflush(stdout);
    return EXCEPTION_CONTINUE_SEARCH;
}

inline void watchForCrashes()
{
    AddVectoredExceptionHandler(1, tellCrash);
}
#else
#include <csignal>
#include <initializer_list>

#include <execinfo.h>
#include <pthread.h>
#include <unistd.h>

// The names are in the program itself here. A full stack ends a program in the same way, so
// this one runs on a stack of its own.
inline void tellCrash(int signal, siginfo_t *what, void *)
{
    char line[160];
    const int length = std::snprintf(line, sizeof line, "CRASH: signal %d at %p, thread %p, this stack at %p\n", signal, what->si_addr, reinterpret_cast<void *>(pthread_self()), static_cast<void *>(line));
    [[maybe_unused]] const auto told = ::write(1, line, size_t(length));
    void *frames[64];
    backtrace_symbols_fd(frames, backtrace(frames, 64), 1);
    std::signal(signal, SIG_DFL);
    std::raise(signal);
}

inline void watchForCrashes()
{
    static char room[256 * 1024];
    stack_t own{};
    own.ss_sp = room;
    own.ss_size = sizeof room;
    sigaltstack(&own, nullptr);
    struct sigaction action{};
    action.sa_sigaction = tellCrash;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    for (int signal : {SIGSEGV, SIGBUS, SIGILL, SIGABRT})
        sigaction(signal, &action, nullptr);
}
#endif

#endif // CRASHTRACE_H
