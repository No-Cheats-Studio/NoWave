#include "support/ProcessMemory.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(__linux__)
#include <fstream>
#include <unistd.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#endif

namespace nowave::test
{
std::optional<std::size_t> processMemoryBytes()
{
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX counters {};
    counters.cb = sizeof(counters);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                sizeof(counters))
        == 0)
        return std::nullopt;
    return static_cast<std::size_t>(counters.PrivateUsage);
#elif defined(__linux__)
#if defined(__GLIBC__)
    // glibc keeps freed blocks resident in its heap for reuse: once an mmap'ed block is freed it
    // raises the mmap threshold to that block's size (up to 32 MB), so later blocks up to that size
    // come from the heap and stay resident after free(). Handed back first (malloc_trim), the
    // reading counts the allocated blocks, not the free ones glibc keeps; the Windows heap gives
    // large blocks back on free by itself.
    malloc_trim(0);
#endif
    std::ifstream statm("/proc/self/statm");
    long pages = 0;
    long resident = 0;
    const long pageSize = sysconf(_SC_PAGESIZE);
    if (!(statm >> pages >> resident) || pageSize <= 0)
        return std::nullopt;
    return static_cast<std::size_t>(resident) * static_cast<std::size_t>(pageSize);
#else
    return std::nullopt;
#endif
}
} // namespace nowave::test
