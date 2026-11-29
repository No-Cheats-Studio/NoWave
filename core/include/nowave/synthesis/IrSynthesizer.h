// Deterministic IR synthesis from octave-band energy histograms (phase-1 plan 3.6).
#pragma once

#include <nowave/EnergyResponse.h>
#include <nowave/ImpulseResponseSet.h>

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
};

/**
 * One broadband IR per source/receiver path. Per band a random sequence is weighted so that the
 * energy per bin matches the histogram (sum of squared samples per bin = bin energy), band
 * filtered with a linear-phase, delay-compensated filter bank and summed. The direct sound is
 * added unfiltered as a Dirac of amplitude sqrt(energy) at the nearest sample of its delay.
 * Same input and settings give bit-identical output. Allocates; not for the audio thread.
 */
ImpulseResponseSet synthesizeIr(const EnergyResponse& energy, const SynthesisSettings& settings);

/**
 * Diagnostic: the filtered band signal of one path before summation (no direct sound), with the
 * same seed and processing as synthesizeIr. `lengthSamples` as in the settings.
 */
std::vector<float> synthesizeBand(const EnergyResponse& energy, int source, int receiver, int band,
                                  const SynthesisSettings& settings);
} // namespace nowave
