#ifndef CRASHTRACE_H
#define CRASHTRACE_H

// Says where a test program crashed: Windows only ends it. The numbers become names with
//   nm -C test_window.exe | sort        (built without -s)
#ifdef _WIN32
#include <windows.h>

#include <cstdio>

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
inline void watchForCrashes() { }
#endif

#endif // CRASHTRACE_H
