// See MallocCounter.h. The wrappers forward to the original CRT functions; the counters are
// constant-initialised thread_local PODs, so the wrappers never allocate themselves.

#include "MallocCounter.h"

#include <cstdlib> // defines __GLIBC__ on glibc

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstring>
#endif

namespace
{
#if defined(__GLIBC__) && !defined(_WIN32)
// Initial-exec TLS: an access never calls __tls_get_addr, which may allocate (and would recurse).
#define NOWAVE_COUNTER_TLS __attribute__((tls_model("initial-exec")))
#else
#define NOWAVE_COUNTER_TLS
#endif
thread_local bool tlsCounting NOWAVE_COUNTER_TLS = false;
thread_local std::size_t tlsAllocations NOWAVE_COUNTER_TLS = 0;
thread_local std::size_t tlsDeallocations NOWAVE_COUNTER_TLS = 0;

#if defined(_WIN32)
using MallocFn = void*(__cdecl*)(std::size_t);
using CallocFn = void*(__cdecl*)(std::size_t, std::size_t);
using ReallocFn = void*(__cdecl*)(void*, std::size_t);
using FreeFn = void(__cdecl*)(void*);
using AlignedMallocFn = void*(__cdecl*)(std::size_t, std::size_t);
using AlignedReallocFn = void*(__cdecl*)(void*, std::size_t, std::size_t);

MallocFn realMalloc = nullptr;
CallocFn realCalloc = nullptr;
ReallocFn realRealloc = nullptr;
FreeFn realFree = nullptr;
AlignedMallocFn realAlignedMalloc = nullptr;
AlignedReallocFn realAlignedRealloc = nullptr;
FreeFn realAlignedFree = nullptr;

void countAllocation() noexcept
{
    if (tlsCounting)
        ++tlsAllocations;
}

void countDeallocation(const void* p) noexcept
{
    if (tlsCounting && p != nullptr)
        ++tlsDeallocations;
}

void* __cdecl hookMalloc(std::size_t size)
{
    countAllocation();
    return realMalloc(size);
}

void* __cdecl hookCalloc(std::size_t count, std::size_t size)
{
    countAllocation();
    return realCalloc(count, size);
}

void* __cdecl hookRealloc(void* p, std::size_t size)
{
    countAllocation();
    return realRealloc(p, size);
}

void __cdecl hookFree(void* p)
{
    countDeallocation(p);
    realFree(p);
}

void* __cdecl hookAlignedMalloc(std::size_t size, std::size_t alignment)
{
    countAllocation();
    return realAlignedMalloc(size, alignment);
}

void* __cdecl hookAlignedRealloc(void* p, std::size_t size, std::size_t alignment)
{
    countAllocation();
    return realAlignedRealloc(p, size, alignment);
}

void __cdecl hookAlignedFree(void* p)
{
    countDeallocation(p);
    realAlignedFree(p);
}

struct Hook
{
    const char* name;
    void* replacement;
    void** original;
};

// Replaces the import-table slots of the heap functions in the program's own module. Returns the
// number of patched slots (0: nothing to count, e.g. a statically linked CRT).
int patchImportTable() noexcept
{
    Hook hooks[] = {
        { "malloc", reinterpret_cast<void*>(&hookMalloc), reinterpret_cast<void**>(&realMalloc) },
        { "calloc", reinterpret_cast<void*>(&hookCalloc), reinterpret_cast<void**>(&realCalloc) },
        { "realloc", reinterpret_cast<void*>(&hookRealloc), reinterpret_cast<void**>(&realRealloc) },
        { "free", reinterpret_cast<void*>(&hookFree), reinterpret_cast<void**>(&realFree) },
        { "_aligned_malloc", reinterpret_cast<void*>(&hookAlignedMalloc),
          reinterpret_cast<void**>(&realAlignedMalloc) },
        { "_aligned_realloc", reinterpret_cast<void*>(&hookAlignedRealloc),
          reinterpret_cast<void**>(&realAlignedRealloc) },
        { "_aligned_free", reinterpret_cast<void*>(&hookAlignedFree),
          reinterpret_cast<void**>(&realAlignedFree) },
    };

    auto* base = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    if (base == nullptr)
        return 0;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (directory.VirtualAddress == 0)
        return 0;

    int patched = 0;
    for (const auto* descriptor = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
         descriptor->Name != 0; ++descriptor)
    {
        if (descriptor->OriginalFirstThunk == 0)
            continue;
        const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + descriptor->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + descriptor->FirstThunk);
        for (; names->u1.AddressOfData != 0; ++names, ++slots)
        {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                continue;
            const auto* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            for (const Hook& hook : hooks)
            {
                if (std::strcmp(reinterpret_cast<const char*>(byName->Name), hook.name) != 0)
                    continue;
                DWORD oldProtection = 0;
                if (!VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE,
                                    &oldProtection))
                    break;
                if (*hook.original == nullptr)
                    *hook.original = reinterpret_cast<void*>(slots->u1.Function);
                slots->u1.Function = reinterpret_cast<ULONG_PTR>(hook.replacement);
                VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), oldProtection, &oldProtection);
                ++patched;
                break;
            }
        }
    }
    return patched;
}
#elif defined(__GLIBC__)
void countAllocation() noexcept
{
    if (tlsCounting)
        ++tlsAllocations;
}

void countDeallocation(const void* p) noexcept
{
    if (tlsCounting && p != nullptr)
        ++tlsDeallocations;
}
#endif
} // namespace

#if !defined(_WIN32) && defined(__GLIBC__)
// glibc (R2-6d): the test program defines the heap functions itself, so the dynamic linker binds
// every call in the process (plugin, JUCE, core, PFFFT, libstdc++'s operator new) to these
// wrappers; they count and forward to glibc's own implementations (__libc_*).
extern "C"
{
void* __libc_malloc(std::size_t size);
void* __libc_calloc(std::size_t count, std::size_t size);
void* __libc_realloc(void* p, std::size_t size);
void __libc_free(void* p);
void* __libc_memalign(std::size_t alignment, std::size_t size);

void* malloc(std::size_t size) __THROW
{
    countAllocation();
    return __libc_malloc(size);
}

void* calloc(std::size_t count, std::size_t size) __THROW
{
    countAllocation();
    return __libc_calloc(count, size);
}

void* realloc(void* p, std::size_t size) __THROW
{
    countAllocation();
    return __libc_realloc(p, size);
}

void free(void* p) __THROW
{
    countDeallocation(p);
    __libc_free(p);
}

void* memalign(std::size_t alignment, std::size_t size) __THROW
{
    countAllocation();
    return __libc_memalign(alignment, size);
}

void* aligned_alloc(std::size_t alignment, std::size_t size) __THROW
{
    countAllocation();
    return __libc_memalign(alignment, size);
}

int posix_memalign(void** out, std::size_t alignment, std::size_t size) __THROW
{
    countAllocation();
    if (alignment < sizeof(void*) || (alignment & (alignment - 1)) != 0)
        return 22; // EINVAL
    void* p = __libc_memalign(alignment, size);
    if (p == nullptr && size != 0)
        return 12; // ENOMEM
    *out = p;
    return 0;
}
}
#endif

namespace nowave::test
{
bool mallocCountingAvailable() noexcept
{
#if defined(_WIN32)
    static const int patched = patchImportTable();
    return patched > 0 && realMalloc != nullptr && realFree != nullptr;
#elif defined(__GLIBC__)
    return true; // the wrappers above replace the heap functions from the start
#else
    return false; // macOS: no counter (the zone allocator cannot be interposed this simply)
#endif
}

ScopedMallocCounter::ScopedMallocCounter() noexcept
{
    mallocCountingAvailable(); // patch before counting starts
    tlsAllocations = 0;
    tlsDeallocations = 0;
    tlsCounting = true;
}

ScopedMallocCounter::~ScopedMallocCounter()
{
    tlsCounting = false;
}

std::size_t ScopedMallocCounter::allocations() const noexcept { return tlsAllocations; }
std::size_t ScopedMallocCounter::deallocations() const noexcept { return tlsDeallocations; }
} // namespace nowave::test
