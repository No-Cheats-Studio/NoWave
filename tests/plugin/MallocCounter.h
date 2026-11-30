// Counts calls of the C heap functions (malloc, calloc, realloc, free and the _aligned_ variants)
// on the current thread. Complements nowave::test::ScopedAllocationCounter, which only sees the
// global operator new/delete: JUCE (HeapBlock, AudioBuffer::setSize) and PFFFT allocate with
// malloc directly.
//
// Windows: the import table of the test program is patched once, so every call from code linked
// into the program (plugin, JUCE, core, PFFFT) goes through a counting wrapper. Calls from other
// DLLs are not counted.
// glibc (Linux, P3-08): the program defines malloc, calloc, realloc, free, memalign, aligned_alloc
// and posix_memalign itself (interposition) and forwards to glibc's __libc_* functions; every call
// in the process is counted (valloc/pvalloc are not).
// macOS: mallocCountingAvailable() is false and the counters stay 0.
#pragma once

#include <cstddef>

namespace nowave::test
{
/** True if the C heap functions of this program are counted (patches the import table once). */
bool mallocCountingAvailable() noexcept;

/** Counts on the constructing thread while alive. Not nestable on the same thread. */
class ScopedMallocCounter
{
public:
    ScopedMallocCounter() noexcept;
    ~ScopedMallocCounter();

    ScopedMallocCounter(const ScopedMallocCounter&) = delete;
    ScopedMallocCounter& operator=(const ScopedMallocCounter&) = delete;

    /** malloc, calloc, realloc and the aligned variants since construction. */
    std::size_t allocations() const noexcept;
    /** free (and _aligned_free) calls with a non-null pointer since construction. */
    std::size_t deallocations() const noexcept;
};
} // namespace nowave::test
