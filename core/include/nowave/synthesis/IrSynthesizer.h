// Deterministic IR synthesis from octave-band energy histograms (phase-1 plan 3.6).
#pragma once

#include <nowave/EnergyResponse.h>
#include <nowave/ImpulseResponseSet.h>

#include <atomic>
#include <cstdint>
#include <vector>

namespace nowave
{
struct SynthesisSettings
{
    double sampleRate = 48000.0;
    int lengthSamples = 0;       // samples per path; 0 = the full histogram duration
    std::uint32_t seed = 1;      // base seed; combined with source, receiver and band
    bool truncated = false;      // copied to ImpulseResponseSet::truncated
    /**
     * Optional cancellation (phase-1 P09): checked before every band of every path and between
     * the energy-fit iterations. Once *cancel is true, synthesizeIr returns an empty set and
     * synthesizeBand an empty vector; the caller discards the result. The flag must outlive the call.
     */
    const std::atomic<bool>* cancel = nullptr;
};

/**
 * One broadband IR per source/receiver path. Per band a random sequence is weighted so that the
 * energy per bin matches the histogram (sum of squared samples per bin = bin energy), band
 * filtered with a linear-phase, delay-compensated filter bank and summed. Per band the receivers
 * of a source are decorrelated (P5-07c): sum_n h_a[n] h_b[n] = 0 for the band signals of any two
 * receivers, each keeping its energy histogram, so a power-preserving sum of two receivers keeps
 * the level. The direct sound is added unfiltered as a Dirac of amplitude sqrt(energy) at the
 * nearest sample of its delay. Same input and settings give bit-identical output. Allocates; not
 * for the audio thread. Returns an empty set if settings.cancel is set during the call.
 */
ImpulseResponseSet synthesizeIr(const EnergyResponse& energy, const SynthesisSettings& settings);

/**
 * Diagnostic: the filtered band signal of one path before summation (no direct sound), with the
 * same seed and processing as synthesizeIr, including the decorrelation from the other receivers
 * of the source (so it synthesizes all of them). `lengthSamples` as in the settings. Empty for a
 * source, receiver or band out of range.
 */
std::vector<float> synthesizeBand(const EnergyResponse& energy, int source, int receiver, int band,
                                  const SynthesisSettings& settings);
} // namespace nowave
