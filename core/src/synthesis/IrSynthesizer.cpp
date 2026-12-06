#include <nowave/synthesis/IrSynthesizer.h>

#include "synthesis/OctaveFilterBank.h"
#include "synthesis/ReceiverDecorrelation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <utility>

namespace nowave
{
namespace
{
// Energy-fit blocks: the low bands have few degrees of freedom per time, so they are fitted over
// longer blocks (the filtered noise would otherwise be modulated at the block rate).
constexpr std::array<double, kBandCount> kFitBlockSeconds { 0.05, 0.02, 0.01, 0.01, 0.01, 0.01 };
constexpr int kFitIterations = 12;
constexpr double kMaxFitGain = 8.0;

struct SplitMix64
{
    std::uint64_t state;
    std::uint64_t next() noexcept
    {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
};

std::uint64_t pathSeed(std::uint32_t base, int source, int receiver, int band) noexcept
{
    SplitMix64 mix { base };
    std::uint64_t h = mix.next();
    for (const int v : { source, receiver, band })
    {
        mix.state = h ^ static_cast<std::uint64_t>(v + 1);
        h = mix.next();
    }
    return h;
}

int resolveLength(const EnergyResponse& energy, const SynthesisSettings& settings)
{
    if (settings.lengthSamples > 0)
        return settings.lengthSamples;
    return static_cast<int>(std::ceil(energy.durationSeconds() * settings.sampleRate));
}

/** Variance per sample such that the squared samples of a bin add up to the bin energy. */
std::vector<double> sampleVariance(const EnergyResponse& energy, int source, int receiver, int band,
                                   double sampleRate, int length)
{
    std::vector<double> variance(static_cast<std::size_t>(length), 0.0);
    const float* histogram = energy.histogram(source, receiver, band);
    for (int j = 0; j < energy.numBins; ++j)
    {
        const double e = histogram[j];
        if (!(e > 0.0))
            continue;
        const long long s0 = std::llround(j * energy.binSeconds * sampleRate);
        const long long s1 = std::min<long long>(std::llround((j + 1) * energy.binSeconds * sampleRate), length);
        if (s0 >= length)
            break;
        if (s1 <= s0)
        {
            variance[static_cast<std::size_t>(s0)] += e;
            continue;
        }
        for (long long n = s0; n < s1; ++n)
            variance[static_cast<std::size_t>(n)] += e / static_cast<double>(s1 - s0);
    }
    return variance;
}

bool cancelled(const SynthesisSettings& settings) noexcept
{
    return settings.cancel != nullptr && settings.cancel->load(std::memory_order_relaxed);
}

/**
 * y[n] *= g(n), with g interpolated between the block centres (block i has its centre at
 * pos = i, pos(n) = (n + 0.5) / block - 0.5): geometrically if both neighbours are positive (an
 * exponential decay stays exponential), linearly towards a zero gain (silent block), constant
 * before the first and after the last centre. Within a segment the gain is a geometric (or
 * arithmetic) sequence, so one pow per segment replaces two per sample (review R1-W2).
 */
void applyGains(std::vector<float>& y, const std::vector<double>& gain, std::size_t block)
{
    const std::size_t length = y.size();
    const std::size_t numBlocks = gain.size();
    // First sample with pos(n) >= i: n >= i * block + (block - 1) / 2, rounded up.
    const auto segmentStart = [&](std::size_t i) { return std::min(length, i * block + block / 2); };
    const auto scale = [&](std::size_t from, std::size_t to, double g)
    {
        for (std::size_t n = from; n < to; ++n)
            y[n] = static_cast<float>(y[n] * g);
    };

    scale(0, segmentStart(0), gain[0]);
    for (std::size_t i = 0; i + 1 < numBlocks; ++i)
    {
        const std::size_t from = segmentStart(i);
        const std::size_t to = segmentStart(i + 1);
        if (from >= to)
            continue;
        const double g0 = gain[i];
        const double g1 = gain[i + 1];
        const double invBlock = 1.0 / static_cast<double>(block);
        const double t0 = (static_cast<double>(from) + 0.5) * invBlock - 0.5 - static_cast<double>(i);
        if (g0 > 0.0 && g1 > 0.0)
        {
            const double ratio = g1 / g0;
            const double step = std::pow(ratio, invBlock);
            double g = g0 * std::pow(ratio, t0);
            for (std::size_t n = from; n < to; ++n, g *= step)
                y[n] = static_cast<float>(y[n] * g);
        }
        else
        {
            const double step = (g1 - g0) * invBlock;
            double g = g0 + (g1 - g0) * t0;
            for (std::size_t n = from; n < to; ++n, g += step)
                y[n] = static_cast<float>(y[n] * g);
        }
    }
    scale(segmentStart(numBlocks - 1), length, gain[numBlocks - 1]);
}

/** Rescales y so that its energy per block follows the target; gains are interpolated between block centres. */
void fitEnergy(std::vector<float>& y, const std::vector<double>& target, int blockSamples,
               const SynthesisSettings& settings)
{
    const std::size_t length = y.size();
    const std::size_t block = static_cast<std::size_t>(std::max(blockSamples, 1));
    const std::size_t numBlocks = (length + block - 1) / block;
    if (numBlocks == 0)
        return;

    std::vector<double> blockTarget(numBlocks, 0.0);
    for (std::size_t i = 0; i < numBlocks; ++i)
    {
        const std::size_t end = std::min(length, (i + 1) * block);
        double sum = 0.0;
        for (std::size_t n = i * block; n < end; ++n)
            sum += target[n];
        blockTarget[i] = sum;
    }

    std::vector<double> gain(numBlocks);
    for (int iteration = 0; iteration < kFitIterations; ++iteration)
    {
        if (cancelled(settings))
            return;
        for (std::size_t i = 0; i < numBlocks; ++i)
        {
            const std::size_t end = std::min(length, (i + 1) * block);
            double measured = 0.0;
            for (std::size_t n = i * block; n < end; ++n)
                measured += static_cast<double>(y[n]) * static_cast<double>(y[n]);
            if (!(blockTarget[i] > 0.0))
                gain[i] = 0.0;
            else if (!(measured > 0.0))
                gain[i] = 1.0;
            else
                gain[i] = std::min(std::sqrt(blockTarget[i] / measured), kMaxFitGain);
        }
        applyGains(y, gain, block);
    }
}

int fitBlockSamples(int band, const SynthesisSettings& settings)
{
    const double blockSeconds = kFitBlockSeconds[static_cast<std::size_t>(band)];
    return static_cast<int>(std::lround(blockSeconds * settings.sampleRate));
}

/** One band of one path, fitted to its histogram; `variance` receives the target per sample (for a refit). */
std::vector<float> synthesizeBandWith(OctaveFilterBank& bank, const EnergyResponse& energy, int source,
                                      int receiver, int band, const SynthesisSettings& settings, int length,
                                      std::vector<double>& variance)
{
    variance = sampleVariance(energy, source, receiver, band, settings.sampleRate, length);

    // Uniform noise with unit variance (no libm, identical on every platform).
    SplitMix64 rng { pathSeed(settings.seed, source, receiver, band) };
    const double invGain = 1.0 / bank.noiseGain(band);
    constexpr double kUniformScale = 2.0 * std::numbers::sqrt3 / 18446744073709551616.0;
    std::vector<float> x(static_cast<std::size_t>(length));
    for (std::size_t n = 0; n < x.size(); ++n)
    {
        const double u = static_cast<double>(rng.next()) * kUniformScale - std::numbers::sqrt3;
        x[n] = static_cast<float>(u * std::sqrt(variance[n]) * invGain);
    }

    std::vector<float> y(x.size());
    bank.apply(band, x, y);

    fitEnergy(y, variance, fitBlockSamples(band, settings), settings);
    return y;
}

/**
 * The band signals of source k at all receivers, each fitted to its histogram and decorrelated
 * from the others (P5-07c). One pass of decorrelateReceivers is not enough: its weights follow
 * the early, strong part of the band, so the quiet late part, where the receivers are correlated
 * differently, can rise by up to 1 / (1 - rho^2) (two receivers) and the decay bends. Hence fit,
 * decorrelate, fit again and decorrelate the small remainder: measured against the plain fit, the
 * second pass adds at most 0.12 dB to the energy of a 10 ms window (one pass: up to 2.0 dB) and
 * the receivers end uncorrelated to 1e-8. A single active receiver keeps exactly the samples of
 * the plain fit. Empty if the synthesis was cancelled on the way.
 */
std::vector<std::vector<float>> synthesizeSourceBand(OctaveFilterBank& bank, const EnergyResponse& energy,
                                                     int source, int band, const SynthesisSettings& settings,
                                                     int length)
{
    std::vector<std::vector<float>> signals(static_cast<std::size_t>(std::max(energy.numReceivers, 0)));
    std::vector<std::vector<double>> variance(signals.size());
    for (std::size_t m = 0; m < signals.size(); ++m)
    {
        if (cancelled(settings))
            return {};
        signals[m] = synthesizeBandWith(bank, energy, source, static_cast<int>(m), band, settings, length, variance[m]);
    }
    if (!cancelled(settings) && decorrelateReceivers(signals))
    {
        for (std::size_t m = 0; m < signals.size(); ++m)
            fitEnergy(signals[m], variance[m], fitBlockSamples(band, settings), settings);
        decorrelateReceivers(signals);
    }
    if (cancelled(settings))
        return {};
    return signals;
}
} // namespace

std::vector<float> synthesizeBand(const EnergyResponse& energy, int source, int receiver, int band,
                                  const SynthesisSettings& settings)
{
    if (source < 0 || source >= energy.numSources || receiver < 0 || receiver >= energy.numReceivers || band < 0
        || band >= kBandCount)
        return {};
    OctaveFilterBank bank(settings.sampleRate);
    auto signals = synthesizeSourceBand(bank, energy, source, band, settings, resolveLength(energy, settings));
    if (cancelled(settings) || signals.empty())
        return {};
    return std::move(signals[static_cast<std::size_t>(receiver)]);
}

ImpulseResponseSet synthesizeIr(const EnergyResponse& energy, const SynthesisSettings& settings)
{
    ImpulseResponseSet irs;
    irs.sampleRate = settings.sampleRate;
    irs.truncated = settings.truncated;
    if (energy.empty())
        return irs;

    const int length = resolveLength(energy, settings);
    irs.resize(energy.numReceivers, energy.numSources, length);
    OctaveFilterBank bank(settings.sampleRate);

    // Source by source: the receivers of a source are decorrelated per band (P5-07c). Every path
    // still adds its bands in order 0..5 and then the direct sound, so one receiver gives the very
    // same samples as before.
    for (int k = 0; k < energy.numSources; ++k)
    {
        for (int band = 0; band < kBandCount; ++band)
        {
            const auto signals = synthesizeSourceBand(bank, energy, k, band, settings, length);
            if (cancelled(settings) || signals.empty())
                return ImpulseResponseSet {};
            for (int m = 0; m < energy.numReceivers; ++m)
            {
                float* out = irs.path(m, k);
                const std::vector<float>& y = signals[static_cast<std::size_t>(m)];
                for (int n = 0; n < length; ++n)
                    out[n] += y[static_cast<std::size_t>(n)];
            }
        }

        for (int m = 0; m < energy.numReceivers; ++m)
        {
            float* out = irs.path(m, k);
            const DirectPath& direct = energy.directAt(k, m);
            if (direct.visible && direct.energy > 0.0f)
            {
                const long long n = std::llround(static_cast<double>(direct.delaySeconds) * settings.sampleRate);
                if (n >= 0 && n < length)
                    out[n] += static_cast<float>(std::sqrt(static_cast<double>(direct.energy)));
            }
        }
    }
    if (cancelled(settings))
        return ImpulseResponseSet {};
    return irs;
}
} // namespace nowave
