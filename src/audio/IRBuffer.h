#pragma once

#include <nowave/ImpulseResponseSet.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>

namespace nowave
{
/**
 * One slot of the IR queue: a pre-allocated 2x2 source-to-receiver IR matrix in three band
 * channels per route (the band layout of CrossfadeConvolver) plus its copy as JUCE convolution
 * buffers. Written exclusively by the raytracing worker thread (through the IR sink); read
 * exclusively by the audio thread after ownership transfer via IRUpdateQueue. Never allocates on
 * the audio thread.
 *
 * Interim state of phase 1 (P05 to P10): the core delivers one broadband IR per path, which goes
 * into all three band channels of its route. The crossover bands of CrossfadeConvolver sum to an
 * allpass, so the result is the input convolved with the broadband IR. The IR is cut to the slot
 * capacity (IRUpdateQueue::kMaxIRSamples, assumption A15); P11 replaces this class.
 */
struct IRBuffer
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
    std::array<juce::AudioBuffer<float>, kBandCount * kRoutesPerBand> convolutionBuffers;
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

    /**
     * Copies the broadband IRs of the first 2 x 2 paths into all band channels of their routes,
     * cut to the channel capacity (worker thread; reuses the channel storage). An empty set
     * leaves the slot empty ("stay dry").
     */
    void assignBroadband(const ImpulseResponseSet& irs)
    {
        clear();
        const std::size_t capacity = channels[0].size();
        if (irs.empty() || capacity == 0)
            return;

        const int sources = std::min(irs.numSources, 2);
        const int receivers = std::min(irs.numReceivers, 2);
        const auto length = std::min(static_cast<std::size_t>(irs.length), capacity);
        for (int receiver = 0; receiver < receivers; ++receiver)
            for (int source = 0; source < sources; ++source)
            {
                const float* path = irs.path(receiver, source);
                for (std::size_t band = 0; band < kBandCount; ++band)
                    std::copy_n(path, length,
                                channels[channelIndex(band, static_cast<std::size_t>(receiver),
                                                      static_cast<std::size_t>(source))]
                                    .begin());
            }
        sampleLength = static_cast<int>(length);
        sourceCount = sources;
        receiverCount = receivers;
    }

    bool prepareConvolutionBuffers()
    {
        if (isEmpty())
            return false;

        for (const auto& channel : channels)
            if (channel.size() < static_cast<size_t>(sampleLength))
                return false;

        for (size_t route = 0; route < channels.size(); ++route)
        {
            auto& buffer = convolutionBuffers[route];
            buffer.setSize(1, sampleLength, false, false, true);
            std::copy_n(channels[route].begin(), sampleLength, buffer.getWritePointer(0));
        }
        return true;
    }

    bool hasPreparedConvolutionBuffers() const noexcept
    {
        if (isEmpty())
            return false;
        for (const auto& buffer : convolutionBuffers)
            if (buffer.getNumChannels() != 1 || buffer.getNumSamples() != sampleLength)
                return false;
        return true;
    }
};
} // namespace nowave
