// Replacement global operator new/delete that count calls per thread (see AllocationCounter.h).
// Compiled only into test programs that ask for it (nowave_add_test(... ALLOC_COUNTER)).

#include "support/AllocationCounter.h"

#include <cstdlib>
#include <new>

#if defined(_MSC_VER)
#include <malloc.h>
#endif

namespace
{
// Constant-initialised PODs: safe to touch from operator new at any point of a thread's life.
thread_local bool tlsCounting = false;
thread_local std::size_t tlsAllocations = 0;
thread_local std::size_t tlsDeallocations = 0;

void* allocate(std::size_t size) noexcept
{
    if (tlsCounting)
        ++tlsAllocations;
    return std::malloc(size == 0 ? 1 : size);
}

void* allocateAligned(std::size_t size, std::align_val_t align) noexcept
{
    if (tlsCounting)
        ++tlsAllocations;
    auto alignment = static_cast<std::size_t>(align);
    if (size == 0)
        size = 1;
#if defined(_MSC_VER)
    return _aligned_malloc(size, alignment);
#else
    if (alignment < sizeof(void*))
        alignment = sizeof(void*);
    void* p = nullptr;
    return posix_memalign(&p, alignment, size) == 0 ? p : nullptr;
#endif
}

void release(void* p) noexcept
{
    if (p != nullptr && tlsCounting)
        ++tlsDeallocations;
    std::free(p);
}

void releaseAligned(void* p) noexcept
{
    if (p != nullptr && tlsCounting)
        ++tlsDeallocations;
#if defined(_MSC_VER)
    _aligned_free(p);
#else
    std::free(p);
#endif
}

void* allocateOrThrow(std::size_t size)
{
    if (void* p = allocate(size))
        return p;
    throw std::bad_alloc();
}

void* allocateAlignedOrThrow(std::size_t size, std::align_val_t align)
{
    if (void* p = allocateAligned(size, align))
        return p;
    throw std::bad_alloc();
}
} // namespace

namespace nowave::test
{
ScopedAllocationCounter::ScopedAllocationCounter() noexcept
{
    tlsAllocations = 0;
    tlsDeallocations = 0;
    tlsCounting = true;
}

ScopedAllocationCounter::~ScopedAllocationCounter()
{
    tlsCounting = false;
}

std::size_t ScopedAllocationCounter::allocations() const noexcept { return tlsAllocations; }
std::size_t ScopedAllocationCounter::deallocations() const noexcept { return tlsDeallocations; }
} // namespace nowave::test

// ------------------------------------------------------------------ replaceable global operators
void* operator new(std::size_t size) { return allocateOrThrow(size); }
void* operator new[](std::size_t size) { return allocateOrThrow(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return allocate(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return allocate(size); }

void* operator new(std::size_t size, std::align_val_t align) { return allocateAlignedOrThrow(size, align); }
void* operator new[](std::size_t size, std::align_val_t align) { return allocateAlignedOrThrow(size, align); }
void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept
{
    return allocateAligned(size, align);
}
void* operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept
{
    return allocateAligned(size, align);
}

void operator delete(void* p) noexcept { release(p); }
void operator delete[](void* p) noexcept { release(p); }
void operator delete(void* p, std::size_t) noexcept { release(p); }
void operator delete[](void* p, std::size_t) noexcept { release(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { release(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { release(p); }

void operator delete(void* p, std::align_val_t) noexcept { releaseAligned(p); }
void operator delete[](void* p, std::align_val_t) noexcept { releaseAligned(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { releaseAligned(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { releaseAligned(p); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { releaseAligned(p); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { releaseAligned(p); }
