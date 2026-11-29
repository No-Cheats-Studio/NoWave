// IR synthesis from octave-band energy: filter bank, energy fidelity, direct sound, determinism,
// decay, level normalisation and IR length. CPU only, no device needed.

#include "synthesis/OctaveFilterBank.h"

#include <nowave/synthesis/IrLength.h>
#include <nowave/synthesis/IrSynthesizer.h>
#include <nowave/synthesis/LevelNormalizer.h>

#include "support/Schroeder.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <random>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace nowave;
using Catch::Matchers::WithinAbs;

namespace
{
constexpr double kSampleRate = 48000.0;

/** Every band decays exponentially with the given T60; the first bin carries `peak`. */
EnergyResponse exponentialDecay(double t60, int bins, float peak = 1.0e-3f, int sources = 1, int receivers = 1)
{
    EnergyResponse er;
    er.resize(sources, receivers, bins);
    for (int s = 0; s < sources; ++s)
        for (int r = 0; r < receivers; ++r)
            for (int b = 0; b < kBandCount; ++b)
                for (int j = 0; j < bins; ++j)
                {
                    const double t = (j + 0.5) * er.binSeconds;
                    er.energyAt(s, r, b, j) = static_cast<float>(peak * std::pow(10.0, -6.0 * t / t60));
                }
    return er;
}

double energyOf(const float* p, std::size_t begin, std::size_t end)
{
    double e = 0.0;
    for (std::size_t n = begin; n < end; ++n)
        e += static_cast<double>(p[n]) * p[n];
    return e;
}

double pathEnergy(const ImpulseResponseSet& irs, int receiver, int source)
{
    return energyOf(irs.path(receiver, source), 0, static_cast<std::size_t>(irs.length));
}
} // namespace

TEST_CASE("Filter bank: bands sum to a Dirac and white noise stays flat", "[synthesis]")
{
    OctaveFilterBank bank(kSampleRate);
    const int d = bank.delay();

    // The sum of the band filters is exactly a delayed Dirac.
    for (int n = 0; n < bank.numTaps(); ++n)
    {
        double sum = 0.0;
        for (int b = 0; b < kBandCount; ++b)
            sum += bank.taps(b)[static_cast<std::size_t>(n)];
        CHECK_THAT(sum, WithinAbs(n == d ? 1.0 : 0.0, 1e-12));
    }

    // Flat magnitude response of the summed bands from 63 Hz to 16 kHz (1/3-octave probes), and
    // every band is a real band-pass: it passes its own centre and rejects two octaves away.
    const auto response = [&](int band, double f)
    {
        std::complex<double> h {};
        for (int n = 0; n < bank.numTaps(); ++n)
            h += bank.taps(band)[static_cast<std::size_t>(n)]
                 * std::polar(1.0, -2.0 * std::numbers::pi * f / kSampleRate * (n - d));
        return h;
    };
    for (double f = 63.0; f <= 16000.0; f *= std::pow(2.0, 1.0 / 3.0))
    {
        std::complex<double> total {};
        for (int b = 0; b < kBandCount; ++b)
            total += response(b, f);
        CHECK_THAT(20.0 * std::log10(std::abs(total)), WithinAbs(0.0, 0.5));
    }
    for (int b = 0; b < kBandCount; ++b)
    {
        CHECK(std::abs(response(b, kBandCenters[b])) > 0.9);
        if (b >= 2)
            CHECK(std::abs(response(b, kBandCenters[b] / 4.0)) < 0.1);
    }

    // Noise through all six bands and summed comes back unchanged (delay compensated).
    std::vector<float> noise(20000);
    unsigned state = 12345u;
    for (float& v : noise)
    {
        state = state * 1664525u + 1013904223u;
        v = static_cast<float>(state >> 8) / 8388608.0f - 1.0f;
    }
    std::vector<float> sum(noise.size(), 0.0f), band(noise.size());
    for (int b = 0; b < kBandCount; ++b)
    {
        bank.apply(b, noise, band);
        for (std::size_t n = 0; n < sum.size(); ++n)
            sum[n] += band[n];
    }
    double maxError = 0.0;
    for (std::size_t n = 0; n < noise.size(); ++n)
        maxError = std::max(maxError, static_cast<double>(std::abs(sum[n] - noise[n])));
    CHECK(maxError < 1e-4);
}

TEST_CASE("Filter bank: the overlap-add filter equals the direct convolution", "[synthesis]")
{
    // Phase-1 P09 (review R1-W2): apply() filters in short FFT blocks; every signal length, also
    // shorter than the filter and across block boundaries, must give the direct convolution.
    OctaveFilterBank bank(kSampleRate);
    const int taps = bank.numTaps();
    const int d = bank.delay();
    std::mt19937 random(5);
    std::uniform_real_distribution<float> uniform(-1.0f, 1.0f);
    for (const int length : { 1, 50, taps - 1, taps, 2 * taps + 3, 9 * taps + 17, 48000 })
    {
        std::vector<float> x(static_cast<std::size_t>(length));
        for (float& v : x)
            v = uniform(random);
        for (const int band : { 0, 3, kBandCount - 1 })
        {
            std::vector<float> y(x.size(), 99.0f);
            bank.apply(band, x, y);
            const auto& h = bank.taps(band);
            double worst = 0.0;
            for (int n = 0; n < length; n += std::max(1, length / 997))
            {
                double expected = 0.0;
                for (int k = 0; k < taps; ++k)
                {
                    const int i = n + d - k;
                    if (i >= 0 && i < length)
                        expected += h[static_cast<std::size_t>(k)] * x[static_cast<std::size_t>(i)];
                }
                worst = std::max(worst, std::abs(expected - y[static_cast<std::size_t>(n)]));
            }
            INFO("length " << length << ", band " << band << ": largest error " << worst);
            CHECK(worst < 1e-5);
        }
    }
}

TEST_CASE("Synthesis can be cancelled; a set flag stops it within a fraction of a second",
          "[synthesis]")
{
    // Phase-1 P09 (review R1-W2): stop() of the engine must not wait for a long synthesis.
    auto er = exponentialDecay(2.0, 10000, 1.0e-3f, 8, 8); // 64 paths of 10 s
    SynthesisSettings settings;
    settings.sampleRate = kSampleRate;
    settings.lengthSamples = 10 * 48000;
    std::atomic<bool> cancel { true };
    settings.cancel = &cancel;
    CHECK(synthesizeIr(er, settings).empty());
    CHECK(synthesizeBand(er, 0, 0, 0, settings).empty());

    cancel = false;
    std::thread canceller(
        [&]
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            cancel = true;
        });
    const auto start = std::chrono::steady_clock::now();
    const auto cancelled = synthesizeIr(er, settings);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    canceller.join();
    INFO("returned after " << seconds << " s");
    CHECK(cancelled.empty());
    CHECK(seconds < 1.0); // uncancelled this synthesis takes several seconds

    // A flag that stays false changes nothing (bit-identical).
    auto small = exponentialDecay(0.6, 300, 1.0e-3f, 2, 1);
    small.directAt(1, 0) = { 0.004f, 0.3f, true };
    SynthesisSettings plain;
    plain.sampleRate = kSampleRate;
    plain.lengthSamples = 300 * 48;
    SynthesisSettings watched = plain;
    std::atomic<bool> never { false };
    watched.cancel = &never;
    CHECK(synthesizeIr(small, plain).data == synthesizeIr(small, watched).data);
}

TEST_CASE("Synthesis follows the energy histogram per band", "[synthesis]")
{
    const auto er = exponentialDecay(1.0, 1200);
    SynthesisSettings settings;
    settings.sampleRate = kSampleRate;
    settings.lengthSamples = 1200 * 48;

    for (int band = 0; band < kBandCount; ++band)
    {
        const auto y = synthesizeBand(er, 0, 0, band, settings);
        // 125/250 Hz: 50 ms windows within 1 dB; from 500 Hz: 10 ms windows within 0.5 dB.
        const int windowBins = band < 2 ? 50 : 10;
        const double toleranceDb = band < 2 ? 1.0 : 0.5;
        double worstDb = 0.0;
        for (int w = 0; w + windowBins <= er.numBins; w += windowBins)
        {
            double expected = 0.0;
            for (int j = w; j < w + windowBins; ++j)
                expected += er.energyAt(0, 0, band, j);
            const double measured = energyOf(y.data(), static_cast<std::size_t>(w) * 48,
                                             static_cast<std::size_t>(w + windowBins) * 48);
            worstDb = std::max(worstDb, std::abs(10.0 * std::log10(measured / expected)));
        }
        INFO("band " << band << " worst window deviation " << worstDb << " dB");
        CHECK(worstDb <= toleranceDb);
    }
}

TEST_CASE("Direct sound is a Dirac of amplitude sqrt(energy) at the exact sample", "[synthesis]")
{
    EnergyResponse er;
    er.resize(2, 1, 100);  // all histograms stay zero: only the direct sound remains
    er.directAt(0, 0) = { 0.01234f, 0.37f, true };
    er.directAt(1, 0) = { 0.02f, 0.9f, false };  // blocked: absent

    SynthesisSettings settings;
    settings.sampleRate = kSampleRate;
    settings.lengthSamples = 4800;
    const auto irs = synthesizeIr(er, settings);

    const int expectedSample = static_cast<int>(std::llround(0.01234 * kSampleRate));
    const float* direct = irs.path(0, 0);
    for (int n = 0; n < irs.length; ++n)
    {
        if (n == expectedSample)
            CHECK_THAT(direct[n], WithinAbs(std::sqrt(0.37), 1e-6));
        else
            CHECK(direct[n] == 0.0f);
    }
    CHECK(pathEnergy(irs, 0, 1) == 0.0);
}

TEST_CASE("Synthesis is deterministic and seed dependent", "[synthesis]")
{
    auto er = exponentialDecay(0.6, 400, 1.0e-3f, 2, 2);
    er.directAt(0, 1) = { 0.005f, 0.5f, true };
    SynthesisSettings settings;
    settings.sampleRate = kSampleRate;
    settings.lengthSamples = 400 * 48;
    settings.seed = 7;

    const auto a = synthesizeIr(er, settings);
    const auto b = synthesizeIr(er, settings);
    REQUIRE(a.data.size() == 2u * 2u * static_cast<std::size_t>(settings.lengthSamples));
    CHECK(a.data == b.data);  // bit-identical

    settings.seed = 8;
    const auto c = synthesizeIr(er, settings);
    CHECK(a.data != c.data);

    // Paths of different source/receiver draw different sequences.
    const float* p00 = a.path(0, 0);
    const float* p01 = a.path(0, 1);
    bool differ = false;
    for (int n = 0; n < a.length && !differ; ++n)
        differ = p00[n] != p01[n];
    CHECK(differ);
}

TEST_CASE("Synthesised decay reproduces T60 per octave", "[synthesis]")
{
    const auto er = exponentialDecay(1.0, 1500);
    SynthesisSettings settings;
    settings.sampleRate = kSampleRate;
    settings.lengthSamples = 1500 * 48;

    for (int band = 0; band < kBandCount; ++band)
    {
        const auto y = synthesizeBand(er, 0, 0, band, settings);
        const double t60 = test::measureRt60(y, kSampleRate, -5.0, -25.0);
        INFO("band " << band << " T60 " << t60);
        CHECK_THAT(t60, WithinAbs(1.0, 0.03));
    }

    const auto irs = synthesizeIr(er, settings);
    const double broadband = test::measureRt60({ irs.path(0, 0), static_cast<std::size_t>(irs.length) },
                                               kSampleRate, -5.0, -25.0);
    CHECK_THAT(broadband, WithinAbs(1.0, 0.03));
}

TEST_CASE("Normalisation sets the summed path energy per receiver to one", "[synthesis]")
{
    EnergyResponse er;
    er.resize(2, 2, 200);
    for (int s = 0; s < 2; ++s)
        for (int r = 0; r < 2; ++r)
        {
            er.directAt(s, r) = { 0.004f + 0.001f * static_cast<float>(s), 0.3f + 0.4f * static_cast<float>(r + 2 * s), true };
            for (int b = 0; b < kBandCount; ++b)
                for (int j = 0; j < 200; ++j)
                    er.energyAt(s, r, b, j) = (0.002f + 0.001f * static_cast<float>(s + 2 * r)) * std::exp(-0.03f * static_cast<float>(j));
        }
    SynthesisSettings settings;
    settings.sampleRate = kSampleRate;
    settings.lengthSamples = 200 * 48;
    const auto raw = synthesizeIr(er, settings);

    const auto sumPerReceiver = [](const ImpulseResponseSet& irs, int receiver)
    {
        double sum = 0.0;
        for (int k = 0; k < irs.numSources; ++k)
            sum += pathEnergy(irs, receiver, k);
        return sum;
    };

    // Without normalisation the energy is whatever the simulation delivered (far from 1).
    auto none = raw;
    normalize(none, NormalizationMode::None);
    CHECK(none.data == raw.data);
    for (int m = 0; m < 2; ++m)
        CHECK(std::abs(sumPerReceiver(none, m) - 1.0) > 0.1);

    auto normalised = raw;
    normalize(normalised, NormalizationMode::PerReceiver);
    for (int m = 0; m < 2; ++m)
        CHECK_THAT(sumPerReceiver(normalised, m), WithinAbs(1.0, 1e-4));

    // A silent receiver stays silent (no division by zero).
    ImpulseResponseSet silent;
    silent.resize(1, 1, 16);
    normalize(silent, NormalizationMode::PerReceiver);
    CHECK(pathEnergy(silent, 0, 0) == 0.0);
}

TEST_CASE("Normalisation per source group: every group reaches each receiver with the energy 1 (P3-Q2)",
          "[synthesis][level][sources]")
{
    // 2 receivers x 5 sources of different energy; groups 0 0 1 3 3 (group 2 has no source).
    ImpulseResponseSet raw;
    raw.resize(2, 5, 64);
    std::mt19937 random(7u);
    std::uniform_real_distribution<float> uniform(-1.0f, 1.0f);
    for (int m = 0; m < 2; ++m)
        for (int k = 0; k < 5; ++k)
            for (int n = 0; n < raw.length; ++n)
                raw.path(m, k)[n] = 0.1f * static_cast<float>(k + 1 + 3 * m) * uniform(random);
    const std::vector<std::uint8_t> groups { 0, 0, 1, 3, 3 };

    auto grouped = raw;
    normalize(grouped, NormalizationMode::PerReceiver, groups);
    for (int m = 0; m < 2; ++m)
    {
        double energy[4] = {};
        for (int k = 0; k < 5; ++k)
            energy[groups[static_cast<std::size_t>(k)]] += pathEnergy(grouped, m, k);
        for (const int g : { 0, 1, 3 })
            CHECK_THAT(energy[g], WithinAbs(1.0, 1e-6));
        // The shares inside a group stay as simulated (one scale per group and receiver; the
        // scaled samples are rounded to float, hence 1e-6 relative).
        const double before = pathEnergy(raw, m, 0) / pathEnergy(raw, m, 1);
        CHECK_THAT(pathEnergy(grouped, m, 0) / pathEnergy(grouped, m, 1), WithinAbs(before, 1e-6 * before));
    }

    // Counter-check: one group for all (the phase-1 rule) gives each group far less than 1.
    auto oneGroup = raw;
    normalize(oneGroup, NormalizationMode::PerReceiver);
    for (int m = 0; m < 2; ++m)
        CHECK(pathEnergy(oneGroup, m, 0) + pathEnergy(oneGroup, m, 1) < 0.5);

    // Empty groups and all-zero groups are the phase-1 rule bit for bit: the reference is the
    // formula as it stood before groups (sum over all sources per receiver, one float scale).
    auto reference = raw;
    for (int m = 0; m < reference.numReceivers; ++m)
    {
        double sum = 0.0;
        for (int k = 0; k < reference.numSources; ++k)
            for (int n = 0; n < reference.length; ++n)
                sum += static_cast<double>(reference.path(m, k)[n]) * static_cast<double>(reference.path(m, k)[n]);
        const float scale = static_cast<float>(1.0 / std::sqrt(sum));
        for (int k = 0; k < reference.numSources; ++k)
            for (int n = 0; n < reference.length; ++n)
                reference.path(m, k)[n] *= scale;
    }
    CHECK(oneGroup.data == reference.data);
    auto zeros = raw;
    normalize(zeros, NormalizationMode::PerReceiver, std::vector<std::uint8_t>(5, 0));
    CHECK(zeros.data == reference.data);

    // A group without energy stays silent; the others are still normalised.
    auto partlySilent = raw;
    std::fill(partlySilent.path(1, 2), partlySilent.path(1, 2) + partlySilent.length, 0.0f);
    normalize(partlySilent, NormalizationMode::PerReceiver, groups);
    CHECK(pathEnergy(partlySilent, 1, 2) == 0.0);
    CHECK_THAT(pathEnergy(partlySilent, 1, 3) + pathEnergy(partlySilent, 1, 4), WithinAbs(1.0, 1e-6));

    // None ignores the groups; a wrong number of groups throws and changes nothing.
    auto none = raw;
    normalize(none, NormalizationMode::None, groups);
    CHECK(none.data == raw.data);
    auto wrong = raw;
    CHECK_THROWS_AS(normalize(wrong, NormalizationMode::PerReceiver, std::vector<std::uint8_t> { 0, 1 }),
                    std::invalid_argument);
    CHECK(wrong.data == raw.data);
}

TEST_CASE("IR length follows the -60 dB criterion, the 10 s cap and the budget", "[synthesis]")
{
    constexpr std::size_t kUnlimited = std::numeric_limits<std::size_t>::max();

    // T60 = 1 s: the energy is 60 dB down after 1.0 s, plus 10 % = 1.1 s.
    const auto decay = exponentialDecay(1.0, 3000);
    auto length = estimateIrLength(decay, 60.0, kMaxIrSeconds, kUnlimited, 4, kSampleRate);
    CHECK(std::abs(length.samples - static_cast<int>(1.1 * kSampleRate)) <= 96);  // within two bins
    CHECK_FALSE(length.truncated);

    // A weaker criterion ends earlier.
    const auto shorter = estimateIrLength(decay, 30.0, kMaxIrSeconds, kUnlimited, 4, kSampleRate);
    CHECK(std::abs(shorter.samples - static_cast<int>(0.55 * kSampleRate)) <= 96);  // within two bins

    // The loudest path and band decide: a quiet, long tail in one band does not stretch the IR.
    auto uneven = exponentialDecay(1.0, 3000, 1.0f, 2, 1);
    for (int j = 0; j < 3000; ++j)
        uneven.energyAt(1, 0, 3, j) = 1.0e-9f;
    length = estimateIrLength(uneven, 60.0, kMaxIrSeconds, kUnlimited, 2, kSampleRate);
    CHECK(std::abs(length.samples - static_cast<int>(1.1 * kSampleRate)) <= 96);  // within two bins

    // Cap at 10 s.
    const auto longDecay = exponentialDecay(100.0, 20000);
    length = estimateIrLength(longDecay, 60.0, kMaxIrSeconds, kUnlimited, 4, kSampleRate);
    CHECK(length.samples == static_cast<int>(kMaxIrSeconds * kSampleRate));
    CHECK(length.truncated);

    // The memory budget shortens further and flags it: 4 paths of exactly 1 s of floats.
    const std::size_t oneSecond = 4u * sizeof(float) * static_cast<std::size_t>(kSampleRate);
    length = estimateIrLength(decay, 60.0, kMaxIrSeconds, oneSecond, 4, kSampleRate);
    CHECK(length.samples == static_cast<int>(kSampleRate));
    CHECK(length.truncated);

    // Minimum 0.1 s, and a visible direct sound beyond the tail extends it.
    EnergyResponse tiny = exponentialDecay(0.01, 5);
    length = estimateIrLength(tiny, 60.0, kMaxIrSeconds, kUnlimited, 1, kSampleRate);
    CHECK(length.samples == static_cast<int>(0.1 * kSampleRate));
    CHECK_FALSE(length.truncated);
    tiny.directAt(0, 0) = { 0.3f, 1.0f, true };
    length = estimateIrLength(tiny, 60.0, kMaxIrSeconds, kUnlimited, 1, kSampleRate);
    CHECK(length.samples > static_cast<int>(0.3 * kSampleRate));
}
