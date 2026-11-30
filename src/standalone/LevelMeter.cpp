#include "standalone/LevelMeter.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>

namespace nowave::standalone
{
namespace
{
// A UI that does not read (meter window closed) lets the count grow; past this the energy word
// starts again with the newest block instead of overflowing.
constexpr std::uint32_t kMaxPendingSamples = std::uint32_t { 1 } << 30;

std::uint64_t pack(float sumOfSquares, std::uint32_t samples) noexcept
{
    return (static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(sumOfSquares)) << 32) | samples;
}

float sumOf(std::uint64_t word) noexcept { return std::bit_cast<float>(static_cast<std::uint32_t>(word >> 32)); }

std::uint32_t samplesOf(std::uint64_t word) noexcept { return static_cast<std::uint32_t>(word); }
} // namespace

LevelMeter::LevelMeter(int numChannels)
    : channelCount(std::clamp(numChannels, 1, kMaxChannels)),
      channels(std::make_unique<Channel[]>(static_cast<std::size_t>(channelCount)))
{
}

void LevelMeter::process(const float* const* data, int numChannels, int numSamples) noexcept
{
    if (data == nullptr || numSamples <= 0)
        return;
    const auto samples = static_cast<std::uint32_t>(std::min<std::int64_t>(numSamples, kMaxPendingSamples));
    const int count = std::min(numChannels, channelCount);
    for (int c = 0; c < count; ++c)
    {
        float blockPeak = 0.0f;
        float blockSum = 0.0f;
        if (const float* x = data[c])
        {
            for (std::uint32_t s = 0; s < samples; ++s)
            {
                const float magnitude = std::fabs(x[s]);
                if (!(magnitude <= 1.0e15f)) // NaN, inf or absurd values do not reach the display
                    continue;
                blockPeak = std::max(blockPeak, magnitude);
                blockSum += magnitude * magnitude;
            }
        }

        auto& channel = channels[static_cast<std::size_t>(c)];
        float peak = channel.peak.load(std::memory_order_relaxed);
        while (blockPeak > peak && !channel.peak.compare_exchange_weak(peak, blockPeak, std::memory_order_relaxed))
        {
        }

        auto word = channel.energy.load(std::memory_order_relaxed);
        for (;;)
        {
            const auto pending = samplesOf(word);
            const auto next = pending >= kMaxPendingSamples ? pack(blockSum, samples)
                                                            : pack(sumOf(word) + blockSum, pending + samples);
            if (channel.energy.compare_exchange_weak(word, next, std::memory_order_relaxed))
                break;
        }
    }
}

void LevelMeter::update(double elapsedSeconds) noexcept
{
    const double seconds = std::isfinite(elapsedSeconds) ? std::max(elapsedSeconds, 0.0) : 0.0;
    const auto fall = static_cast<float>(std::pow(10.0, -static_cast<double>(kDecayDbPerSecond) * seconds / 20.0));
    for (int c = 0; c < channelCount; ++c)
    {
        auto& channel = channels[static_cast<std::size_t>(c)];
        const float peak = channel.peak.exchange(0.0f, std::memory_order_relaxed);
        const auto word = channel.energy.exchange(0, std::memory_order_relaxed);
        const auto samples = samplesOf(word);
        const float rms = samples > 0 ? std::sqrt(std::max(sumOf(word), 0.0f) / static_cast<float>(samples)) : 0.0f;
        channel.shown.peak = std::max(peak, channel.shown.peak * fall);
        channel.shown.rms = std::max(rms, channel.shown.rms * fall);
    }
}

LevelMeter::Level LevelMeter::level(int channel) const noexcept
{
    if (channel < 0 || channel >= channelCount)
        return {};
    return channels[static_cast<std::size_t>(channel)].shown;
}

void LevelMeter::reset() noexcept
{
    for (int c = 0; c < channelCount; ++c)
    {
        auto& channel = channels[static_cast<std::size_t>(c)];
        channel.peak.store(0.0f, std::memory_order_relaxed);
        channel.energy.store(0, std::memory_order_relaxed);
        channel.shown = {};
    }
}
} // namespace nowave::standalone
