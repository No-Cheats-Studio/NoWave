#include "standalone/RoutingMatrix.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <system_error>

namespace nowave::standalone
{
namespace
{
constexpr std::string_view kTextTag = "nowave-routing 1";
constexpr std::size_t kMasks = kBusChannels + kOutputChannels;
constexpr std::size_t kMaxTextBytes = 256; // "nowave-routing 1" plus 10 x (1 + 16 hex digits)

bool inRange(int value, int count) noexcept { return value >= 0 && value < count; }

std::uint64_t bit(int deviceChannel) noexcept { return std::uint64_t { 1 } << deviceChannel; }

void setBit(std::uint64_t& mask, int deviceChannel, bool on) noexcept
{
    if (on)
        mask |= bit(deviceChannel);
    else
        mask &= ~bit(deviceChannel);
}
} // namespace

bool RoutingState::input(int deviceInput, int busChannel) const noexcept
{
    return inRange(deviceInput, kMaxDeviceChannels) && inRange(busChannel, kBusChannels)
        && (inputs[static_cast<std::size_t>(busChannel)] & bit(deviceInput)) != 0;
}

void RoutingState::setInput(int deviceInput, int busChannel, bool on) noexcept
{
    if (inRange(deviceInput, kMaxDeviceChannels) && inRange(busChannel, kBusChannels))
        setBit(inputs[static_cast<std::size_t>(busChannel)], deviceInput, on);
}

bool RoutingState::output(int processorOutput, int deviceOutput) const noexcept
{
    return inRange(processorOutput, kOutputChannels) && inRange(deviceOutput, kMaxDeviceChannels)
        && (outputs[static_cast<std::size_t>(processorOutput)] & bit(deviceOutput)) != 0;
}

void RoutingState::setOutput(int processorOutput, int deviceOutput, bool on) noexcept
{
    if (inRange(processorOutput, kOutputChannels) && inRange(deviceOutput, kMaxDeviceChannels))
        setBit(outputs[static_cast<std::size_t>(processorOutput)], deviceOutput, on);
}

RoutingState RoutingState::defaults() noexcept
{
    RoutingState state;
    state.setInput(0, 0, true);
    state.setInput(1, 1, true);
    state.setOutput(0, 0, true);
    state.setOutput(1, 1, true);
    return state;
}

std::string RoutingState::toText() const
{
    std::string text(kTextTag);
    const auto append = [&text](std::uint64_t mask) {
        char digits[16];
        const auto written = std::to_chars(digits, digits + sizeof(digits), mask, 16); // 16 digits fit
        text += ' ';
        text.append(digits, written.ptr);
    };
    for (const auto mask : inputs)
        append(mask);
    for (const auto mask : outputs)
        append(mask);
    return text;
}

std::optional<RoutingState> RoutingState::fromText(std::string_view text)
{
    if (text.size() > kMaxTextBytes || !text.starts_with(kTextTag))
        return std::nullopt;
    text.remove_prefix(kTextTag.size());

    std::array<std::uint64_t, kMasks> masks {};
    for (auto& mask : masks)
    {
        // Exactly one space, then 1 to 16 lower-case hex digits (as toText writes them).
        if (text.empty() || text.front() != ' ')
            return std::nullopt;
        text.remove_prefix(1);
        const auto digits = std::min(text.find(' '), text.size());
        if (digits == 0 || digits > 16)
            return std::nullopt;
        for (std::size_t i = 0; i < digits; ++i)
            if (const char c = text[i]; !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
                return std::nullopt;
        const auto parsed = std::from_chars(text.data(), text.data() + digits, mask, 16);
        if (parsed.ec != std::errc() || parsed.ptr != text.data() + digits)
            return std::nullopt;
        text.remove_prefix(digits);
    }
    if (!text.empty())
        return std::nullopt;

    RoutingState state;
    std::copy_n(masks.begin(), kBusChannels, state.inputs.begin());
    std::copy_n(masks.begin() + kBusChannels, kOutputChannels, state.outputs.begin());
    return state;
}

RoutingMatrix::RoutingMatrix(const RoutingState& initial) noexcept : current(initial)
{
    slots.fill(initial);
}

void RoutingMatrix::set(const RoutingState& next) noexcept
{
    current = next;
    slots[writeIndex] = next;
    // Release: the slot is complete before the reader can take it. Acquire: the reader has
    // finished with the slot we get back (it released it with its own exchange).
    const auto previous = shared.exchange(static_cast<std::uint8_t>(writeIndex | kNewFlag), std::memory_order_acq_rel);
    writeIndex = static_cast<std::uint8_t>(previous & kIndexMask);
}

void RoutingMatrix::setInput(int deviceInput, int busChannel, bool on) noexcept
{
    auto next = current;
    next.setInput(deviceInput, busChannel, on);
    set(next);
}

void RoutingMatrix::setOutput(int processorOutput, int deviceOutput, bool on) noexcept
{
    auto next = current;
    next.setOutput(processorOutput, deviceOutput, on);
    set(next);
}

const RoutingState& RoutingMatrix::acquire() noexcept
{
    if ((shared.load(std::memory_order_relaxed) & kNewFlag) != 0)
    {
        const auto previous = shared.exchange(readIndex, std::memory_order_acq_rel);
        readIndex = static_cast<std::uint8_t>(previous & kIndexMask);
    }
    return slots[readIndex];
}

void routeInputs(const RoutingState& state, const float* const* deviceInputs, const int* inputChannelNumbers,
                 int numDeviceInputs, float* const* busChannels, int numSamples) noexcept
{
    if (numSamples <= 0)
        return;
    const auto n = static_cast<std::size_t>(numSamples);
    for (int b = 0; b < kBusChannels; ++b)
    {
        float* bus = busChannels[b];
        if (bus == nullptr)
            continue;
        std::fill_n(bus, n, 0.0f);
        const auto mask = state.inputs[static_cast<std::size_t>(b)];
        if (mask == 0)
            continue;
        for (int i = 0; i < numDeviceInputs; ++i)
        {
            const int channel = inputChannelNumbers[i];
            const float* in = deviceInputs[i];
            if (in == nullptr || !inRange(channel, kMaxDeviceChannels) || (mask & bit(channel)) == 0)
                continue;
            for (std::size_t s = 0; s < n; ++s)
                bus[s] += in[s];
        }
    }
}

void routeOutputs(const RoutingState& state, const float* const* processorOutputs, float* const* deviceOutputs,
                  const int* outputChannelNumbers, int numDeviceOutputs, int numSamples) noexcept
{
    if (numSamples <= 0)
        return;
    const auto n = static_cast<std::size_t>(numSamples);
    for (int j = 0; j < numDeviceOutputs; ++j)
    {
        float* out = deviceOutputs[j];
        if (out == nullptr)
            continue;
        std::fill_n(out, n, 0.0f);
        const int channel = outputChannelNumbers[j];
        if (!inRange(channel, kMaxDeviceChannels))
            continue;
        for (int o = 0; o < kOutputChannels; ++o)
        {
            const float* source = processorOutputs[o];
            if (source == nullptr || (state.outputs[static_cast<std::size_t>(o)] & bit(channel)) == 0)
                continue;
            for (std::size_t s = 0; s < n; ++s)
                out[s] += source[s];
        }
    }
}
} // namespace nowave::standalone
