// Counts heap allocations and deallocations made through the global operator new/delete on the
// current thread. Used to prove that real-time code (the audio thread) neither allocates nor
// frees. Only usable in test programs created with nowave_add_test(... ALLOC_COUNTER): the
// replacement operators live in AllocationCounter.cpp.
//
// Not counted: malloc/free called directly (e.g. by C libraries) and other threads.
#pragma once

#include <cstddef>

namespace nowave::test
{
/**
 * Counts on the constructing thread while alive. Read the counts before making assertions, since
 * the test framework itself may allocate. Not nestable on the same thread.
 */
class ScopedAllocationCounter
{
public:
    ScopedAllocationCounter() noexcept;
    ~ScopedAllocationCounter();

    ScopedAllocationCounter(const ScopedAllocationCounter&) = delete;
    ScopedAllocationCounter& operator=(const ScopedAllocationCounter&) = delete;

    /** operator new / new[] calls on this thread since construction. */
    std::size_t allocations() const noexcept;
    /** operator delete / delete[] calls (with a non-null pointer) on this thread since construction. */
    std::size_t deallocations() const noexcept;
};
} // namespace nowave::test
