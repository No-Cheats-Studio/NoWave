#include <nowave/synthesis/IrLength.h>

#include <algorithm>
#include <cmath>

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
} // namespace nowave
