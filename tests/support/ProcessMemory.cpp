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
