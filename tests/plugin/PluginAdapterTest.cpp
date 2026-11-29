// Building blocks of the JUCE adapter NoWave::juce and the plugin's audio chain (phase-1 P11):
// channel routing (plan 3.8 with the power-preserving downmix), the device menu, the status line
// and the allocation-free EQ (same coefficients as juce::dsp::IIR).

#include "audio/ChannelEQ.h"

#include <nowave/juce/DeviceMenu.h>
#include <nowave/juce/EngineAudioBridge.h>

#include <juce_dsp/juce_dsp.h>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace nowave;
using namespace nowave::juce_adapter;

namespace
{
constexpr double kRate = 48000.0;

std::vector<float> noise(std::uint32_t seed, int n)
{
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> distribution(-std::sqrt(3.0f), std::sqrt(3.0f));
    std::vector<float> values(static_cast<std::size_t>(n));
    for (auto& value : values)
        value = distribution(random);
    return values;
}

double powerOf(const float* x, int from, int to)
{
    double sum = 0.0;
    for (int i = from; i < to; ++i)
        sum += static_cast<double>(x[i]) * x[i];
    return sum / static_cast<double>(to - from);
}

double db(double powerRatio)
{
    return 10.0 * std::log10(powerRatio);
}
} // namespace

TEST_CASE("Power-preserving downmix: uncorrelated, identical, opposite, silence and NaN", "[plugin]")
{
    const int n = static_cast<int>(2.0 * kRate);
    const int settled = static_cast<int>(1.0 * kRate); // 5 time constants
    const auto a = noise(1u, n);
    const auto b = noise(2u, n);
    std::vector<float> out(static_cast<std::size_t>(n));
    PowerPreservingDownmix downmix;
    downmix.prepare(kRate);

    SECTION("uncorrelated: the mean power, gain 1/sqrt(2)")
    {
        downmix.process(a.data(), b.data(), out.data(), n);
        const double mean = 0.5 * (powerOf(a.data(), settled, n) + powerOf(b.data(), settled, n));
        INFO("level " << db(powerOf(out.data(), settled, n) / mean) << " dB, gain " << downmix.gain());
        CHECK(std::abs(db(powerOf(out.data(), settled, n) / mean)) < 0.1);
        CHECK(std::abs(downmix.gain() - 0.70710678f) < 0.02f);
    }
    SECTION("identical: the channel itself, gain 1/2")
    {
        downmix.process(a.data(), a.data(), out.data(), n);
        CHECK(downmix.gain() == 0.5f);
        double maxError = 0.0;
        for (int i = settled; i < n; ++i)
            maxError = std::max(maxError, static_cast<double>(std::abs(out[static_cast<std::size_t>(i)] - a[static_cast<std::size_t>(i)])));
        CHECK(maxError < 1.0e-6);
    }
    SECTION("opposite: silence at the upper clamp, no blow-up")
    {
        std::vector<float> minus(a.size());
        for (std::size_t i = 0; i < a.size(); ++i)
            minus[i] = -a[i];
        downmix.process(a.data(), minus.data(), out.data(), n);
        CHECK(downmix.gain() == 0.70710678f);
        CHECK(powerOf(out.data(), 0, n) == 0.0);
    }
    SECTION("silence keeps the gain; out may alias an input")
    {
        downmix.process(a.data(), a.data(), out.data(), n);
        REQUIRE(downmix.gain() == 0.5f);
        std::vector<float> zeros(static_cast<std::size_t>(n), 0.0f);
        downmix.process(zeros.data(), zeros.data(), zeros.data(), n);
        CHECK(downmix.gain() == 0.5f);
        std::vector<float> aliased = a;
        downmix.process(aliased.data(), a.data(), aliased.data(), 64);
        CHECK(std::abs(aliased[10] - a[10]) < 1.0e-6f);
    }
    SECTION("NaN in the input does not stick")
    {
        std::vector<float> broken = a;
        broken[100] = std::numeric_limits<float>::quiet_NaN();
        downmix.process(broken.data(), b.data(), out.data(), 512);
        downmix.process(a.data(), b.data(), out.data(), n);
        for (int i = 0; i < n; ++i)
            REQUIRE(std::isfinite(out[static_cast<std::size_t>(i)]));
        CHECK(std::abs(downmix.gain() - 0.70710678f) < 0.02f);
    }
    SECTION("reset() returns to 1/sqrt(2)")
    {
        downmix.process(a.data(), a.data(), out.data(), n);
        downmix.reset();
        CHECK(downmix.gain() == 0.70710678f);
    }
}

TEST_CASE("Routing host channels <-> emitters follows plan 3.8 (mono into two sources unscaled)", "[plugin]")
{
    constexpr int n = 8;
    const float left[n] { 1, 2, 3, 4, 5, 6, 7, 8 };
    const float right[n] { -1, -2, -3, -4, -5, -6, -7, -8 };
    const float* stereo[2] { left, right };
    const float* mono[1] { left };
    float e0[n] {};
    float e1[n] {};
    float* emitters[2] { e0, e1 };
    PowerPreservingDownmix downmix;
    downmix.prepare(kRate);

    SECTION("stereo -> 2 sources: L, R")
    {
        routing::toSources(stereo, 2, emitters, 2, n, downmix);
        for (int i = 0; i < n; ++i)
        {
            CHECK(e0[i] == left[i]);
            CHECK(e1[i] == right[i]);
        }
    }
    SECTION("mono -> 2 sources: x into both, unscaled (E1, uncorrelated paths)")
    {
        routing::toSources(mono, 1, emitters, 2, n, downmix);
        for (int i = 0; i < n; ++i)
        {
            CHECK(e0[i] == left[i]);
            CHECK(e1[i] == left[i]);
        }
    }
    SECTION("mono -> 1 source: x; the unused source is cleared")
    {
        std::fill(e1, e1 + n, 9.0f);
        routing::toSources(mono, 1, emitters, 1, n, downmix);
        for (int i = 0; i < n; ++i)
        {
            CHECK(e0[i] == left[i]);
            CHECK(e1[i] == 0.0f);
        }
    }
    SECTION("stereo -> 1 source: the power-preserving sum (opposite channels cancel)")
    {
        routing::toSources(stereo, 2, emitters, 1, n, downmix);
        for (int i = 0; i < n; ++i)
            CHECK(e0[i] == 0.0f);
    }
    SECTION("receivers -> host")
    {
        float l[n] {};
        float r[n] {};
        float* host[2] { l, r };
        const float* receivers[2] { left, right };
        routing::toHost(receivers, 1, host, 2, n, downmix); // 1 receiver -> both channels
        for (int i = 0; i < n; ++i)
        {
            CHECK(l[i] == left[i]);
            CHECK(r[i] == left[i]);
        }
        routing::toHost(receivers, 2, host, 2, n, downmix); // 2 receivers -> L/R
        for (int i = 0; i < n; ++i)
        {
            CHECK(l[i] == left[i]);
            CHECK(r[i] == right[i]);
        }
        routing::toHost(receivers, 1, host, 1, n, downmix); // 1 receiver -> mono
        for (int i = 0; i < n; ++i)
            CHECK(l[i] == left[i]);
        const float* same[2] { left, left };
        routing::toHost(same, 2, host, 1, n, downmix); // 2 identical receivers -> mono: x
        CHECK(std::abs(l[n - 1] - left[n - 1]) < 1.0e-5f);
    }
    SECTION("dry: 2 -> 2 copy, 1 -> 2 copy, 2 -> 1 power-preserving, 1 -> 1 copy")
    {
        float l[n] {};
        float r[n] {};
        float* out[2] { l, r };
        routing::dry(stereo, 2, out, 2, n, downmix);
        CHECK((l[3] == left[3] && r[3] == right[3]));
        routing::dry(mono, 1, out, 2, n, downmix);
        CHECK((l[3] == left[3] && r[3] == left[3]));
        routing::dry(mono, 1, out, 1, n, downmix);
        CHECK(l[5] == left[5]);
        const float* same[2] { left, left };
        routing::dry(same, 2, out, 1, n, downmix);
        CHECK(std::abs(l[n - 1] - left[n - 1]) < 1.0e-5f); // L = R stays at its level in mono
    }
}

TEST_CASE("Device menu: Automatic first, every device, numbered duplicates", "[plugin][devices]")
{
    const std::string uuidA = "0123456789abcdef0123456789abcdef";
    const std::string uuidB = "fedcba9876543210fedcba9876543210";
    const std::vector<DeviceInfo> devices { { *DeviceId::gpu(uuidA), "GPU", DeviceKind::DiscreteGpu },
                                            { *DeviceId::gpu(uuidB), "GPU", DeviceKind::DiscreteGpu },
                                            { DeviceId::cpu(), "CPU", DeviceKind::Cpu } };
    const auto menu = makeDeviceMenu(devices);
    REQUIRE(menu.size() == 4);
    CHECK(menu[0].name == "Automatic");
    CHECK(menu[0].id == DeviceId::automatic());
    CHECK(menu[1].name == "GPU");
    CHECK(menu[2].name == "GPU (2)");
    CHECK(menu[2].id == *DeviceId::gpu(uuidB));
    CHECK(menu[3].name == "CPU");
    CHECK(deviceMenuIndex(menu, DeviceId::cpu()) == 3);
    CHECK(deviceMenuIndex(menu, *DeviceId::gpu(uuidB)) == 2);
    CHECK(deviceMenuIndex(menu, *DeviceId::gpu("00000000000000000000000000000000")) == 0);

    juce::ComboBox box;
    fillDeviceMenu(box, menu, DeviceId::cpu());
    CHECK(box.getNumItems() == 4);
    CHECK(box.getSelectedId() == 4);
    CHECK(box.getItemText(2) == "GPU (2)");
}

TEST_CASE("Status line: state, device, CPU fallback and shortened IR", "[plugin]")
{
    EngineStatus status;
    CHECK(describeStatus(status).text == "Idle");
    CHECK(describeStatus(status).tone == StatusTone::Neutral);

    status.status = SimulationStatus::NoRoom;
    CHECK(describeStatus(status).text == "No room");
    CHECK(describeStatus(status).tone == StatusTone::Warning);

    status.status = SimulationStatus::Computing;
    status.activeDevice = DeviceInfo { DeviceId::cpu(), "CPU", DeviceKind::Cpu };
    CHECK(describeStatus(status).text == "Computing... | CPU");
    CHECK(describeStatus(status).tone == StatusTone::Busy);

    status.status = SimulationStatus::Ready;
    CHECK(describeStatus(status).text == "Ready | CPU");
    CHECK(describeStatus(status).tone == StatusTone::Good);

    status.fallbackActive = true;
    CHECK(describeStatus(status).text == "Ready | CPU | CPU fallback");
    CHECK(describeStatus(status).tone == StatusTone::Warning);
    CHECK(describeStatus(status).tooltip.contains("missing or failed"));

    status.fallbackActive = false;
    status.irTruncated = true;
    CHECK(describeStatus(status).text == "Ready | CPU | IR shortened");
    CHECK(describeStatus(status).tone == StatusTone::Warning);

    status.status = SimulationStatus::Failed;
    status.irTruncated = false;
    CHECK(describeStatus(status).text == "Failed | CPU");
    CHECK(describeStatus(status).tone == StatusTone::Error);

    status.status = SimulationStatus::NoDevice;
    status.activeDevice.reset();
    CHECK(describeStatus(status).text == "No device");
    CHECK(describeStatus(status).tone == StatusTone::Error);
}

// The filters of the EQ before P11 (ChannelEQ.cpp with juce::dsp::IIR, ReverbEngine.cpp): low shelf
// 200 Hz Q 0.707, peak Q 1, high shelf 8 kHz Q 0.707 (literal values, independent of ChannelEQ).
TEST_CASE("ChannelEQ: the filters of the former juce::dsp::IIR EQ, unity at 0 dB", "[plugin]")
{
    struct Case
    {
        ChannelEQ::Settings settings;
    };
    const Case cases[] = { { { -6.0f, 4.5f, 1000.0f, 9.0f } }, { { 18.0f, -18.0f, 5000.0f, -18.0f } },
                           { { -18.0f, 18.0f, 200.0f, 18.0f } } };
    for (const double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (const Case& c : cases)
        {
            const auto& set = c.settings;
            INFO(rate << " Hz, low " << set.lowGainDb << " dB, mid " << set.midGainDb << " dB at " << set.midFreqHz
                      << " Hz, high " << set.highGainDb << " dB");
            const auto gain = [](float db) { return static_cast<double>(juce::Decibels::decibelsToGain(db)); };
            using Coefficients = juce::dsp::IIR::Coefficients<double>;
            juce::dsp::IIR::Filter<double> low(Coefficients::makeLowShelf(rate, 200.0, 0.707, gain(set.lowGainDb)));
            juce::dsp::IIR::Filter<double> mid(
                Coefficients::makePeakFilter(rate, set.midFreqHz, 1.0, gain(set.midGainDb)));
            juce::dsp::IIR::Filter<double> high(
                Coefficients::makeHighShelf(rate, 8000.0, 0.707, gain(set.highGainDb)));

            ChannelEQ eq;
            eq.prepare(rate);
            eq.setSettings(set);
            std::vector<float> ours(4096, 0.0f);
            ours[0] = 1.0f;
            ours[100] = -0.5f;
            float* channel[1] { ours.data() };
            eq.process(channel, 1, static_cast<int>(ours.size()));

            double maxError = 0.0;
            for (std::size_t i = 0; i < ours.size(); ++i)
            {
                const double x = i == 0 ? 1.0 : (i == 100 ? -0.5 : 0.0);
                const double reference = high.processSample(mid.processSample(low.processSample(x)));
                maxError = std::max(maxError, std::abs(reference - static_cast<double>(ours[i])));
            }
            CHECK(maxError < 1.0e-5);
        }

    // 0 dB everywhere: the signal passes bit for bit; +12 dB low shelf lifts a 50 Hz sine.
    ChannelEQ eq;
    eq.prepare(kRate);
    auto signal = noise(5u, 4096);
    const auto original = signal;
    float* channels[1] { signal.data() };
    eq.process(channels, 1, static_cast<int>(signal.size()));
    CHECK(signal == original);

    ChannelEQ::Settings lifted;
    lifted.lowGainDb = 12.0f;
    eq.setSettings(lifted);
    std::vector<float> sine(static_cast<std::size_t>(kRate));
    for (std::size_t i = 0; i < sine.size(); ++i)
        sine[i] = static_cast<float>(std::sin(2.0 * 3.14159265358979 * 50.0 * static_cast<double>(i) / kRate));
    const double before = powerOf(sine.data(), 24000, 48000);
    float* sineChannel[1] { sine.data() };
    eq.process(sineChannel, 1, static_cast<int>(sine.size()));
    const double lift = db(powerOf(sine.data(), 24000, 48000) / before);
    INFO("lift at 50 Hz " << lift << " dB");
    CHECK(lift > 11.0);
    CHECK(lift < 12.5);
}
