// Interim output of the GPU raytracer: a three-band, pre-allocated 2x2 source-to-receiver IR
// matrix (amplitude taps). Phase-1 P05 replaces it with EnergyResponse and deletes this header.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

namespace nowave
{
/**
 * Channels are indexed by channelIndex(band, receiver, source). allocate() sets the capacity of
 * every channel; trace and clear() never reallocate. sampleLength is the valid sample count.
 * Not thread-safe: written by one thread, handed over by copy (see RaytracingWorker::IrSink).
 */
struct IrMatrix3Band
{
    static constexpr std::size_t kBandCount = 3;
    static constexpr std::size_t kRoutesPerBand = 4;
    static constexpr std::size_t kLeftFromLeft = 0;
    static constexpr std::size_t kLeftFromRight = 1;
    static constexpr std::size_t kRightFromLeft = 2;
    static constexpr std::size_t kRightFromRight = 3;

    static constexpr std::size_t channelIndex(std::size_t band, std::size_t receiver,
                                              std::size_t source) noexcept
    {
        return band * kRoutesPerBand + receiver * 2 + source;
    }

    std::array<std::vector<float>, kBandCount * kRoutesPerBand> channels;
    int sampleLength { 0 }; // valid sample count in each channel
    int sourceCount { 0 };
    int receiverCount { 0 };

    bool isEmpty() const noexcept { return sampleLength <= 0; }

    void allocate(int maxLength)
    {
        for (auto& channel : channels)
            channel.assign(static_cast<std::size_t>(std::max(maxLength, 0)), 0.0f);
        sampleLength = 0;
        sourceCount = 0;
        receiverCount = 0;
    }

    void clear() noexcept
    {
        for (auto& channel : channels)
            std::fill(channel.begin(), channel.end(), 0.0f);
        sampleLength = 0;
        sourceCount = 0;
        receiverCount = 0;
    }
};
} // namespace nowave
