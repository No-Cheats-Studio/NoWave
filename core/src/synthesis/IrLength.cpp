#include <nowave/synthesis/IrLength.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace nowave
{
namespace
{
constexpr double kMinSeconds = 0.1;
constexpr double kTailMargin = 1.1;
} // namespace

IrLength estimateIrLength(const EnergyResponse& energy, double dynamicRangeDb, double capSeconds,
                          std::size_t budgetBytes, int routes, double sampleRate)
{
    double naturalSeconds = 0.0;

    if (!energy.empty() && !energy.energy.empty())
    {
        float maxEnergy = 0.0f;
        for (float e : energy.energy)
            maxEnergy = std::max(maxEnergy, e);

        if (maxEnergy > 0.0f)
        {
            const double threshold = static_cast<double>(maxEnergy) * std::pow(10.0, -dynamicRangeDb / 10.0);
            int lastBin = -1;
            const std::size_t bins = static_cast<std::size_t>(energy.numBins);
            for (std::size_t base = 0; base < energy.energy.size(); base += bins)
            {
                for (std::size_t j = bins; j-- > 0;)
                {
                    if (static_cast<double>(energy.energy[base + j]) > threshold)
                    {
                        lastBin = std::max(lastBin, static_cast<int>(j));
                        break;
                    }
                }
            }
            naturalSeconds = (lastBin + 1) * energy.binSeconds * kTailMargin;
        }
        for (const DirectPath& d : energy.direct)
            if (d.visible)
                naturalSeconds = std::max(naturalSeconds, static_cast<double>(d.delaySeconds) + 1.0 / sampleRate);
    }
    naturalSeconds = std::max(naturalSeconds, kMinSeconds);

    IrLength result;
    double seconds = naturalSeconds;
    if (seconds > capSeconds)
    {
        seconds = capSeconds;
        result.truncated = true;
    }
    long long samples = static_cast<long long>(std::ceil(seconds * sampleRate));

    const long long perSampleBytes = static_cast<long long>(sizeof(float)) * std::max(routes, 1);
    const long long budgetSamples = static_cast<long long>(budgetBytes / static_cast<std::size_t>(perSampleBytes));
    if (samples > budgetSamples)
    {
        samples = budgetSamples;
        result.truncated = true;
    }
    result.samples = static_cast<int>(std::max<long long>(samples, 0));
    return result;
}

int continueDecay(EnergyResponse& energy, const DecayContinuation& continuation, double dynamicRangeDb) noexcept
{
    const double tau = continuation.meanFreeTimeSeconds;
    const int orders = energy.bounces;
    if (energy.empty() || energy.energy.empty() || orders < 1 || !(tau > 0.0) || !std::isfinite(tau)
        || !(energy.binSeconds > 0.0))
        return 0;

    float maxEnergy = 0.0f;
    for (const float e : energy.energy)
        maxEnergy = std::max(maxEnergy, e);
    if (!(maxEnergy > 0.0f))
        return 0;
    const double threshold = static_cast<double>(maxEnergy) * std::pow(10.0, -dynamicRangeDb / 10.0);

    // Complete orders until about K = N - 3 mean free times (few bounces: half of them); the
    // window covers the last two mean free times before that.
    const double lastOrder = std::max(orders - 3.0, 0.5 * orders);
    const double firstOrder = std::max(lastOrder - 2.0, 0.0);
    const double dt = energy.binSeconds;
    const int bins = energy.numBins;
    // Bin j covers [j dt, (j + 1) dt); its centre (j + 0.5) dt lies in the window from bin ceil(t / dt - 0.5).
    const auto firstBinAt = [&](double seconds) {
        return static_cast<int>(std::clamp(std::ceil(seconds / dt - 0.5), 0.0, static_cast<double>(bins)));
    };
    const int nominalTo = firstBinAt(lastOrder * tau);
    const int nominalSpan = std::max(nominalTo - firstBinAt(firstOrder * tau), kMinFitBins);
    const int nominalFrom = std::max(nominalTo - nominalSpan, 0);

    int continued = 0;
    for (int source = 0; source < energy.numSources; ++source)
        for (int receiver = 0; receiver < energy.numReceivers; ++receiver)
            for (int band = 0; band < kBandCount; ++band)
            {
                const double t60 = continuation.t60Seconds[static_cast<std::size_t>(band)];
                if (!(t60 > 0.0) || !std::isfinite(t60))
                    continue;
                float* h = energy.histogram(source, receiver, band);
                int firstEnergy = 0;
                while (firstEnergy < bins && !(h[firstEnergy] > 0.0f))
                    ++firstEnergy;
                const int from = std::max(nominalFrom, firstEnergy);
                const int to = std::min(from + nominalSpan, bins);
                if (to - from < kMinFitBins)
                    continue;

                // Shape relative to the window's first bin (1 there): no underflow for late windows.
                const double step = std::exp(-6.0 * std::numbers::ln10 / t60 * dt);
                double traced = 0.0;
                double shape = 0.0;
                double weight = 1.0;
                for (int j = from; j < to; ++j, weight *= step)
                {
                    traced += static_cast<double>(h[j]);
                    shape += weight;
                }
                if (!(traced > 0.0))
                    continue;
                double value = traced / shape * weight; // the exponential at bin `to`
                for (int j = to; j < bins && value >= threshold && value > 0.0; ++j, value *= step)
                    h[j] = std::max(h[j], static_cast<float>(value));
                ++continued;
            }
    return continued;
}
} // namespace nowave
