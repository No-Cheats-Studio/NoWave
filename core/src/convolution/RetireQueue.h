// Single-producer/single-consumer queue of pointers with a fixed capacity: lock-free, no
// allocation after construction. The audio thread pushes retired kernel sets, the submitting
// thread pops and frees them.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>

namespace nowave::convolution
{
template <typename T, std::size_t Capacity>
class RetireQueue
{
    static_assert(Capacity > 0);

public:
    /** Producer side. False if the queue is full (the caller keeps the pointer). */
    bool push(T* item) noexcept
    {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail - head_.load(std::memory_order_acquire) == Capacity)
            return false;
        slots_[tail % Capacity] = item;
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    /** Consumer side. nullptr if empty. */
    T* pop() noexcept
    {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        if (head == tail_.load(std::memory_order_acquire))
            return nullptr;
        T* item = slots_[head % Capacity];
        head_.store(head + 1, std::memory_order_release);
        return item;
    }

private:
    std::array<T*, Capacity> slots_ {};
    alignas(64) std::atomic<std::size_t> head_ { 0 }; // written by the consumer
    alignas(64) std::atomic<std::size_t> tail_ { 0 }; // written by the producer
};
} // namespace nowave::convolution
