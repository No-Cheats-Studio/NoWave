#pragma once

#include <nowave/sim/IrMatrix3Band.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>

namespace nowave
{
/**
 * The raytracer's three-band 2x2 IR matrix (IrMatrix3Band) plus its copy as JUCE convolution
 * buffers. Written exclusively by the raytracing worker thread (through the IR sink);
 * read exclusively by the audio thread after ownership transfer via IRUpdateQueue.
 * Never allocates on the audio thread.
 */
struct IRBuffer : IrMatrix3Band
{
    std::array<juce::AudioBuffer<float>, kBandCount * kRoutesPerBand> convolutionBuffers;

    /** Copies the worker's IR into this slot (worker thread; reuses the channel storage). */
    void assign(const IrMatrix3Band& source)
    {
        static_cast<IrMatrix3Band&>(*this) = source;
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
