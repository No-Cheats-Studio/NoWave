#include <nowave/synthesis/IrSynthesizer.h>

#include "synthesis/OctaveFilterBank.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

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

/** Rescales y so that its energy per block follows the target; gains are interpolated between block centres. */
void fitEnergy(std::vector<float>& y, const std::vector<double>& target, int blockSamples)
{
    const std::size_t length = y.size();
    const std::size_t block = static_cast<std::size_t>(std::max(blockSamples, 1));
    const std::size_t numBlocks = (length + block - 1) / block;
    if (numBlocks == 0)
        return;

    std::vector<double> blockTarget(numBlocks, 0.0);
    for (std::size_t n = 0; n < length; ++n)
        blockTarget[n / block] += target[n];

    std::vector<double> gain(numBlocks);
    for (int iteration = 0; iteration < kFitIterations; ++iteration)
    {
        std::vector<double> measured(numBlocks, 0.0);
        for (std::size_t n = 0; n < length; ++n)
            measured[n / block] += static_cast<double>(y[n]) * static_cast<double>(y[n]);
        for (std::size_t i = 0; i < numBlocks; ++i)
        {
            if (!(blockTarget[i] > 0.0))
                gain[i] = 0.0;
            else if (!(measured[i] > 0.0))
                gain[i] = 1.0;
            else
                gain[i] = std::min(std::sqrt(blockTarget[i] / measured[i]), kMaxFitGain);
        }
        for (std::size_t n = 0; n < length; ++n)
        {
            // Gain nodes sit at the block centres.
            const double pos = (static_cast<double>(n) + 0.5) / static_cast<double>(block) - 0.5;
            const double clamped = std::clamp(pos, 0.0, static_cast<double>(numBlocks - 1));
            const std::size_t i0 = static_cast<std::size_t>(clamped);
            const std::size_t i1 = std::min(i0 + 1, numBlocks - 1);
            const double t = clamped - static_cast<double>(i0);
            // Geometric interpolation keeps an exponential decay exponential; a zero gain
            // (silent block) falls back to a linear ramp.
            const double g = gain[i0] > 0.0 && gain[i1] > 0.0
                                 ? std::pow(gain[i0], 1.0 - t) * std::pow(gain[i1], t)
                                 : gain[i0] * (1.0 - t) + gain[i1] * t;
            y[n] = static_cast<float>(y[n] * g);
        }
    }
}

std::vector<float> synthesizeBandWith(OctaveFilterBank& bank, const EnergyResponse& energy, int source,
                                      int receiver, int band, const SynthesisSettings& settings, int length)
{
    const auto variance = sampleVariance(energy, source, receiver, band, settings.sampleRate, length);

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

    const double blockSeconds = kFitBlockSeconds[static_cast<std::size_t>(band)];
    fitEnergy(y, variance, static_cast<int>(std::lround(blockSeconds * settings.sampleRate)));
    return y;
}
} // namespace

std::vector<float> synthesizeBand(const EnergyResponse& energy, int source, int receiver, int band,
                                  const SynthesisSettings& settings)
{
    OctaveFilterBank bank(settings.sampleRate);
    return synthesizeBandWith(bank, energy, source, receiver, band, settings, resolveLength(energy, settings));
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

    for (int m = 0; m < energy.numReceivers; ++m)
    {
        for (int k = 0; k < energy.numSources; ++k)
        {
            float* out = irs.path(m, k);
            for (int band = 0; band < kBandCount; ++band)
            {
                const auto y = synthesizeBandWith(bank, energy, k, m, band, settings, length);
                for (int n = 0; n < length; ++n)
                    out[n] += y[static_cast<std::size_t>(n)];
            }

            const DirectPath& direct = energy.directAt(k, m);
            if (direct.visible && direct.energy > 0.0f)
            {
                const long long n = std::llround(static_cast<double>(direct.delaySeconds) * settings.sampleRate);
                if (n >= 0 && n < length)
                    out[n] += static_cast<float>(std::sqrt(static_cast<double>(direct.energy)));
            }
        }
    }
    return irs;
}
} // namespace nowave
