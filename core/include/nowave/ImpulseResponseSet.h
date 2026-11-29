// Output of the IR synthesis and input of the convolution: one broadband IR per path.
// Frozen interface: changes only after agreement (phase-1 plan 3.2).
#pragma once

#include <cassert>
#include <cstddef>
#include <vector>

namespace nowave
{
/**
 * Impulse responses for every receiver/source path, all of the same length and sample rate.
 *
 * Layout of `data`: [receiver][source][sample]; each path is `length` contiguous samples.
 */
struct ImpulseResponseSet
{
    double sampleRate = 48000.0;
    int numSources = 0;
    int numReceivers = 0;
    int length = 0;          // samples per path
    std::vector<float> data;
    bool truncated = false;  // shortened by the IR length limit or the memory budget

    /** Sets the dimensions and zeroes all samples. Allocates; not for the audio thread. */
    void resize(int receivers, int sources, int samplesPerPath)
    {
        assert(receivers >= 0 && sources >= 0 && samplesPerPath >= 0);
        numReceivers = receivers;
        numSources = sources;
        length = samplesPerPath;
        data.assign(static_cast<std::size_t>(receivers) * static_cast<std::size_t>(sources)
                        * static_cast<std::size_t>(samplesPerPath),
                    0.0f);
    }

    bool empty() const noexcept { return length <= 0 || numSources <= 0 || numReceivers <= 0; }
    int numPaths() const noexcept { return numSources * numReceivers; }
    double durationSeconds() const noexcept { return sampleRate > 0.0 ? length / sampleRate : 0.0; }

    std::size_t offset(int receiver, int source) const noexcept
    {
        assert(receiver >= 0 && receiver < numReceivers && source >= 0 && source < numSources);
        return (static_cast<std::size_t>(receiver) * static_cast<std::size_t>(numSources)
                + static_cast<std::size_t>(source))
               * static_cast<std::size_t>(length);
    }

    /** The `length` samples of the path from `source` to `receiver`. */
    float* path(int receiver, int source) noexcept { return data.data() + offset(receiver, source); }
    const float* path(int receiver, int source) const noexcept
    {
        return data.data() + offset(receiver, source);
    }
};
} // namespace nowave
