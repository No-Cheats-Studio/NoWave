// Reverberation time from an impulse response (Schroeder backward integration + linear fit) and
// the IIR octave band filter of the RT60 tests (P5-07, merged from Q10Rt60Test and
// Rt60DiagnosisTest by P5-07b).
#pragma once

#include <array>
#include <span>
#include <vector>

namespace nowave::test
{
/**
 * Energy decay curve in dB: backward-integrated squared IR, normalised to 0 dB at the first
 * sample. Empty if the IR is empty or carries no energy.
 */
std::vector<double> energyDecayCurveDb(std::span<const float> ir);

/**
 * T60 in seconds, extrapolated from a least-squares line through the decay curve between
 * startDb and endDb (e.g. -5 and -25 dB). Returns -1 if fewer than 10 samples fall in that range
 * or the curve does not decay.
 */
double measureRt60(std::span<const float> ir, double sampleRate, double startDb, double endDb);

/**
 * Digital Butterworth band pass of order 2 x 4 between centre/sqrt2 and centre*sqrt2 (bilinear
 * transform, prewarped), the design of scipy.signal.butter(4, [lo, hi], 'band'): four sections
 * with the numerator 1 - z^-2 and a common gain.
 */
struct OctaveBandFilter
{
    struct Section
    {
        double a1 = 0.0, a2 = 0.0; // denominator 1 + a1 z^-1 + a2 z^-2
    };
    std::array<Section, 4> sections {};
    double gain = 1.0;

    /** |H| at `frequency`. */
    double magnitude(double frequency, double sampleRate) const;
    /** x filtered (transposed direct form II in double precision), same length. */
    std::vector<float> apply(std::span<const float> x) const;
};

OctaveBandFilter octaveBandFilter(double centre, double sampleRate);

/** octaveBandFilter(centre, sampleRate).apply(x). */
std::vector<float> octaveBand(std::span<const float> x, double centre, double sampleRate);

/** T30 of the octave band around `centre`: octaveBand, then measureRt60 between -5 and -35 dB. */
double octaveBandT30(std::span<const float> ir, double centre, double sampleRate);
} // namespace nowave::test
