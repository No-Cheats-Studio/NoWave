// Output of the raytracer: energy histograms per source, receiver and octave band.
// Frozen interface: changes only after agreement (phase-1 plan 3.2).
#pragma once

#include <nowave/types.h>

#include <cassert>
#include <cstddef>
#include <vector>

namespace nowave
{
/** Line-of-sight path from one source to one receiver. */
struct DirectPath
{
    float delaySeconds = 0.0f;
    float energy = 0.0f;   // same unit as EnergyResponse::energy
    bool visible = false;  // false if the path is blocked by geometry
};

/**
 * Energy arriving at each receiver from each source, per octave band, in time bins.
 *
 * Unit: energy relative to a point source with 1/d^2 spreading (1.0 = direct sound at 1 m).
 * Layout of `energy`: [source][receiver][band][bin], bins of `binSeconds` each.
 * Layout of `direct`: [source][receiver].
 */
struct EnergyResponse
{
    double binSeconds = 0.001;
    int numSources = 0;
    int numReceivers = 0;
    int numBins = 0;
    std::vector<float> energy;
    std::vector<DirectPath> direct;
    int rays = 0;     // rays traced per source
    int bounces = 0;  // maximum reflection order

    /** Sets the dimensions and zeroes all data. Allocates; not for the audio thread. */
    void resize(int sources, int receivers, int bins)
    {
        assert(sources >= 0 && receivers >= 0 && bins >= 0);
        numSources = sources;
        numReceivers = receivers;
        numBins = bins;
        energy.assign(static_cast<std::size_t>(sources) * static_cast<std::size_t>(receivers)
                          * static_cast<std::size_t>(kBandCount) * static_cast<std::size_t>(bins),
                      0.0f);
        direct.assign(static_cast<std::size_t>(sources) * static_cast<std::size_t>(receivers),
                      DirectPath {});
    }

    bool empty() const noexcept { return numBins <= 0 || numSources <= 0 || numReceivers <= 0; }
    double durationSeconds() const noexcept { return numBins * binSeconds; }

    std::size_t pathIndex(int source, int receiver) const noexcept
    {
        assert(source >= 0 && source < numSources && receiver >= 0 && receiver < numReceivers);
        return static_cast<std::size_t>(source) * static_cast<std::size_t>(numReceivers)
               + static_cast<std::size_t>(receiver);
    }

    std::size_t energyIndex(int source, int receiver, int band, int bin) const noexcept
    {
        assert(band >= 0 && band < kBandCount && bin >= 0 && bin < numBins);
        return (pathIndex(source, receiver) * static_cast<std::size_t>(kBandCount)
                + static_cast<std::size_t>(band))
                   * static_cast<std::size_t>(numBins)
               + static_cast<std::size_t>(bin);
    }

    float& energyAt(int source, int receiver, int band, int bin) noexcept
    {
        return energy[energyIndex(source, receiver, band, bin)];
    }
    float energyAt(int source, int receiver, int band, int bin) const noexcept
    {
        return energy[energyIndex(source, receiver, band, bin)];
    }

    /** First of `numBins` contiguous bins of one source/receiver/band histogram. */
    float* histogram(int source, int receiver, int band) noexcept
    {
        return energy.data() + energyIndex(source, receiver, band, 0);
    }
    const float* histogram(int source, int receiver, int band) const noexcept
    {
        return energy.data() + energyIndex(source, receiver, band, 0);
    }

    DirectPath& directAt(int source, int receiver) noexcept { return direct[pathIndex(source, receiver)]; }
    const DirectPath& directAt(int source, int receiver) const noexcept
    {
        return direct[pathIndex(source, receiver)];
    }
};
} // namespace nowave
