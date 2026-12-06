// Building blocks of the JUCE adapter NoWave::juce and the plugin's audio chain (phase-1 P11,
// phase-3 P3-07): channel routing (plan 3.8 with the power-preserving downmix, one source group per
// bus), the routing switch together with the IR (review R2-5a, overwritten pairs R4a-M2), the 4
// input buses and the convolver inputs sized by them (R4a-M1), the source gains, the lifecycle of
// the parameter thread and of the engine thread (R2-5b, P3-Q12), the device menu, the status line
// and the allocation-free EQ (same coefficients as juce::dsp::IIR).

#include "MallocCounter.h"
#include "audio/ChannelEQ.h"
#include "support/AllocationCounter.h"
#include "support/ProcessMemory.h"

#include <nowave/convolution/Convolver.h>
#include <nowave/juce/DeviceMenu.h>
#include <nowave/juce/EngineAudioBridge.h>
#include <nowave/juce/ParameterBridge.h>
#include <nowave/scene/RoomPresets.h>

#include <juce_dsp/juce_dsp.h>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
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

TEST_CASE("Routing a bus into its two slots and receivers to the host (mono into two slots unscaled)", "[plugin]")
{
    constexpr int n = 8;
    const float left[n] { 1, 2, 3, 4, 5, 6, 7, 8 };
    const float right[n] { -1, -2, -3, -4, -5, -6, -7, -8 };
    const float* stereo[2] { left, right };
    const float* mono[1] { left };
    float e0[n] {};
    float e1[n] {};
    float* slots[2] { e0, e1 };
    PowerPreservingDownmix downmix;
    downmix.prepare(kRate);
    using routing::GroupRouting;

    SECTION("stereo, two emitters: L, R")
    {
        routing::toSources(stereo, 2, slots, GroupRouting::Split, n, downmix);
        for (int i = 0; i < n; ++i)
        {
            CHECK(e0[i] == left[i]);
            CHECK(e1[i] == right[i]);
        }
    }
    SECTION("mono, either mode: x into both slots, unscaled (E1, uncorrelated paths)")
    {
        for (const auto mode : { GroupRouting::Split, GroupRouting::Mono })
        {
            std::fill(e0, e0 + n, 9.0f);
            std::fill(e1, e1 + n, 9.0f);
            routing::toSources(mono, 1, slots, mode, n, downmix);
            for (int i = 0; i < n; ++i)
            {
                CHECK(e0[i] == left[i]);
                CHECK(e1[i] == left[i]);
            }
        }
    }
    SECTION("stereo, one emitter: the power-preserving sum (opposite channels cancel); R stays on slot 2g + 1")
    {
        routing::toSources(stereo, 2, slots, GroupRouting::Mono, n, downmix);
        for (int i = 0; i < n; ++i)
        {
            CHECK(e0[i] == 0.0f);
            CHECK(e1[i] == right[i]); // complete input history for a later two-emitter IR (R2-5a)
        }
    }
    SECTION("a bus without channels: both slots silent")
    {
        std::fill(e0, e0 + n, 9.0f);
        std::fill(e1, e1 + n, 9.0f);
        routing::toSources(nullptr, 0, slots, GroupRouting::Split, n, downmix);
        for (int i = 0; i < n; ++i)
            CHECK((e0[i] == 0.0f && e1[i] == 0.0f));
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

TEST_CASE("Routing layout of an IR set: slots and receivers with a non-zero sample", "[plugin][serial]")
{
    ImpulseResponseSet irs;
    irs.sampleRate = kRate;
    irs.resize(2, EngineAudioBridge::kNumSources, 16);
    CHECK(EngineAudioBridge::routingOf(irs) == EngineAudioBridge::RoutingLayout {});
    irs.path(0, 0)[15] = 0.5f;  // main input, one emitter, one receiver
    irs.path(0, 3)[0] = -1.0f;  // sidechain 1, second slot
    CHECK(EngineAudioBridge::routingOf(irs) == EngineAudioBridge::RoutingLayout { 0x09, false });
    irs.path(1, 6)[7] = 1.0e-30f; // sidechain 3, first slot, second receiver
    CHECK(EngineAudioBridge::routingOf(irs) == EngineAudioBridge::RoutingLayout { 0x49, true });
    irs.path(1, 6)[7] = -0.0f; // -0 is silent
    CHECK(EngineAudioBridge::routingOf(irs) == EngineAudioBridge::RoutingLayout { 0x09, false });
}

// ---------------------------------------------------------------------------------------------
// Review R2-5a: routing and IR switch without a jump. Uses only the main-input API, so the same
// test runs against the adapter before P3-07 (counter-check).
// ---------------------------------------------------------------------------------------------
namespace
{
constexpr int kJumpBlock = 512;
constexpr double kJumpRate = 48000.0; // the registered R2-5a case; window = 240 samples = 5 ms

int windowOf(double rate) { return static_cast<int>(std::lround(0.005 * rate)); } // 5 ms, P5-06
constexpr int kTones = 100;       // 200 Hz ... 20 kHz
constexpr int kLevelWindows = 20; // 100 ms for the steady old and new levels
constexpr double kMaxDipDb = 1.0;
// P5-06d: every transition keeps this reserve against kMaxDipDb (the package goal).
constexpr double kMinReserveDb = 0.3;
// P5-06d: each kernel set plays with its own receiver mapping and the input routing blends along
// with the kernel crossfade. A transition that leaves the input of the slots alone (mono feed,
// stereo L = R, same output type) is then the plain level-compensated kernel crossfade. Before,
// the new set played with the old receiver mapping until after the crossfade (96 kHz, mono, 1 out,
// Microphone -> Ears: -0.98 dB).
constexpr double kMaxDipSameInputDb = 0.2;

// One period (5 ms) of a sum of constant sines at k x 200 Hz with fixed random phases. Every 5-ms
// window holds whole periods of every tone, so a steady output has the same RMS in each window;
// the 100 tones average the room's frequency response (a single sine would measure one random
// peak or notch of it).
std::vector<float> multiTone(std::uint32_t seed, int kWindow)
{
    std::mt19937 random(seed);
    std::uniform_real_distribution<double> phase(0.0, 2.0 * 3.14159265358979323846);
    std::vector<double> sum(static_cast<std::size_t>(kWindow), 0.0);
    for (int k = 1; k <= kTones; ++k)
    {
        const double p = phase(random);
        for (int i = 0; i < kWindow; ++i)
            sum[static_cast<std::size_t>(i)] += std::sin(2.0 * 3.14159265358979323846 * k * i / kWindow + p);
    }
    double power = 0.0;
    for (const double x : sum)
        power += x * x;
    const double scale = 0.25 / std::sqrt(power / kWindow);
    std::vector<float> table(sum.size());
    for (std::size_t i = 0; i < sum.size(); ++i)
        table[i] = static_cast<float>(scale * sum[i]);
    return table;
}

enum class Feed
{
    Mono,            // mono bus
    StereoSame,      // stereo bus, L = R
    StereoDifferent  // stereo bus, L and R with other phases
};

SimulationSetup setupOf(OutputType output, InputType input)
{
    SimulationSetup setup;
    setup.outputType = output;
    setup.inputType = input;
    return setup;
}

struct TransitionResult
{
    std::array<double, 2> oldLevel {};
    std::array<double, 2> newLevel {};
    std::array<double, 2> worstDb {}; // lowest window during the switch relative to min(old, new)
    bool published = false;
    bool audible = false;
};

// The bridge with a parameter bridge on the studio room, fed with the multi-tone; records the
// output power per channel and 5-ms window.
class SwitchRig
{
public:
    SwitchRig(Feed feed, int outputs, const SimulationSetup& start, double rate = kJumpRate)
        : feed(feed), outputs(outputs), rate(rate), kWindow(windowOf(rate)), current(start), left(multiTone(11u, windowOf(rate))),
          right(feed == Feed::StereoDifferent ? multiTone(29u, windowOf(rate)) : left)
    {
        bridge.engine().setDevice(DeviceId::cpu());
        params = std::make_unique<ParameterBridge>(bridge.engine(), [this]
                                                   {
                                                       const std::lock_guard<std::mutex> lock(setupMutex);
                                                       return current;
                                                   });
        bridge.engine().setScene(RoomPresets::createMesh(RoomPresetId::Studio));
        prepared = bridge.prepare(rate, kJumpBlock, inputs(), outputs);
        in.assign(2, std::vector<float>(kJumpBlock));
        out.assign(2, std::vector<float>(kJumpBlock));
    }

    int inputs() const noexcept { return feed == Feed::Mono ? 1 : 2; }

    /** Waits for the first IR and plays until the output is steady. */
    bool settle()
    {
        if (!prepared || !waitPublished(0))
            return false;
        playUntilAudible(bridge.engine().publishedIrSerial());
        play(steadySamples());
        return true;
    }

    TransitionResult switchTo(const SimulationSetup& to)
    {
        TransitionResult result;
        const std::size_t before = windows[0].size();
        const std::uint64_t oldSerial = bridge.engine().publishedIrSerial();
        {
            const std::lock_guard<std::mutex> lock(setupMutex);
            current = to;
        }
        params->push();
        const std::size_t first = windows[0].size(); // the first window that may see the switch
        result.published = waitPublished(oldSerial);
        if (!result.published)
            return result;
        result.audible = playUntilAudible(bridge.engine().publishedIrSerial());
        play(steadySamples());
        const std::size_t end = windows[0].size();
        for (int ch = 0; ch < outputs; ++ch)
        {
            const auto& w = windows[static_cast<std::size_t>(ch)];
            const auto mean = [&](std::size_t from, std::size_t to)
            {
                double sum = 0.0;
                for (std::size_t i = from; i < to; ++i)
                    sum += w[i];
                return sum / static_cast<double>(to - from);
            };
            const double oldLevel = mean(before - kLevelWindows, before);
            const double newLevel = mean(end - kLevelWindows, end);
            double worst = std::numeric_limits<double>::infinity();
            for (std::size_t i = first; i < end - kLevelWindows; ++i)
                worst = std::min(worst, w[i]);
            result.oldLevel[static_cast<std::size_t>(ch)] = oldLevel;
            result.newLevel[static_cast<std::size_t>(ch)] = newLevel;
            result.worstDb[static_cast<std::size_t>(ch)] = db(worst / std::min(oldLevel, newLevel));
        }
        return result;
    }

    EngineAudioBridge& audioBridge() noexcept { return bridge; }

private:
    // From the crossfade start until the output is steady: the kernel crossfade with the routing
    // blend of a group along with it (P5-06d), then the room response of the new routing rings in.
    int steadySamples() const
    {
        return static_cast<int>((bridge.engine().tailSeconds() + 0.3 + EngineAudioBridge::kCrossfadeSeconds) * rate);
    }

    void block()
    {
        for (int i = 0; i < kJumpBlock; ++i)
        {
            const auto t = static_cast<std::size_t>((position + i) % kWindow);
            in[0][static_cast<std::size_t>(i)] = left[t];
            in[1][static_cast<std::size_t>(i)] = right[t];
        }
        const float* inPtr[2] { in[0].data(), in[1].data() };
        float* outPtr[2] { out[0].data(), out[1].data() };
        bridge.process(inPtr, outPtr, kJumpBlock);
        for (int i = 0; i < kJumpBlock; ++i)
        {
            for (int ch = 0; ch < outputs; ++ch)
            {
                const double x = out[static_cast<std::size_t>(ch)][static_cast<std::size_t>(i)];
                sums[static_cast<std::size_t>(ch)] += x * x;
            }
            if (++inWindow == kWindow)
            {
                for (int ch = 0; ch < outputs; ++ch)
                {
                    windows[static_cast<std::size_t>(ch)].push_back(sums[static_cast<std::size_t>(ch)] / kWindow);
                    sums[static_cast<std::size_t>(ch)] = 0.0;
                }
                inWindow = 0;
            }
        }
        position += kJumpBlock;
    }

    void play(int samples)
    {
        for (int done = 0; done < samples; done += kJumpBlock)
            block();
    }

    // Plays (paced, so the simulation thread runs) until an IR newer than `oldSerial` is published.
    bool waitPublished(std::uint64_t oldSerial)
    {
        using namespace std::chrono_literals;
        const auto deadline = std::chrono::steady_clock::now() + 60s;
        while (bridge.engine().publishedIrSerial() == oldSerial)
        {
            if (std::chrono::steady_clock::now() > deadline
                || bridge.engine().status().status == SimulationStatus::Failed)
                return false;
            block();
            std::this_thread::sleep_for(1ms);
        }
        return true;
    }

    // Plays until the IR `serial` is audible (warm-up and crossfade start), at most 5 s of audio.
    bool playUntilAudible(std::uint64_t serial)
    {
        for (int done = 0; done < static_cast<int>(5.0 * rate); done += kJumpBlock)
        {
            if (bridge.engine().audibleIrSerial() >= serial)
                return true;
            block();
        }
        return bridge.engine().audibleIrSerial() >= serial;
    }

    const Feed feed;
    const int outputs;
    const double rate;
    const int kWindow; // 5-ms window in samples
    std::mutex setupMutex;
    SimulationSetup current;
    const std::vector<float> left;
    const std::vector<float> right;
    EngineAudioBridge bridge;
    std::unique_ptr<ParameterBridge> params;
    bool prepared = false;
    std::vector<std::vector<float>> in;
    std::vector<std::vector<float>> out;
    std::array<std::vector<double>, 2> windows;
    std::array<double, 2> sums {};
    long long position = 0;
    int inWindow = 0;
};

const char* feedName(Feed feed)
{
    switch (feed)
    {
    case Feed::Mono: return "mono";
    case Feed::StereoSame: return "stereo L = R";
    case Feed::StereoDifferent: return "stereo L != R";
    }
    return "?";
}
} // namespace

namespace
{
// All R2-5a transitions at one sample rate; the lowest 5-ms window is reported per channel.
void runSwitchCases(double rate, const char* tag)
{
    struct Step
    {
        OutputType output;
        InputType input;
        const char* name;
    };
    struct Case
    {
        Feed feed;
        int outputs;
        std::vector<Step> steps; // steps[0] is the start
    };
    const std::vector<Case> cases {
        { Feed::Mono, 2,
          { { OutputType::Vocal, InputType::Microphone, "Vocal/Microphone" },
            { OutputType::SpeakerBox, InputType::Microphone, "SpeakerBox/Microphone" },
            { OutputType::Vocal, InputType::Microphone, "Vocal/Microphone" },
            { OutputType::Vocal, InputType::Ears, "Vocal/Ears" },
            { OutputType::Vocal, InputType::Microphone, "Vocal/Microphone" } } },
        { Feed::StereoSame, 2,
          { { OutputType::Vocal, InputType::Microphone, "Vocal/Microphone" },
            { OutputType::SpeakerBox, InputType::Microphone, "SpeakerBox/Microphone" },
            { OutputType::Vocal, InputType::Microphone, "Vocal/Microphone" } } },
        { Feed::StereoDifferent, 2,
          { { OutputType::Vocal, InputType::Microphone, "Vocal/Microphone" },
            { OutputType::SpeakerBox, InputType::Microphone, "SpeakerBox/Microphone" },
            { OutputType::Vocal, InputType::Microphone, "Vocal/Microphone" } } },
        // P5-06c: the routing blend with two receivers (-1.17 dB at 48 kHz before the level-compensated blend).
        { Feed::StereoDifferent, 2,
          { { OutputType::Vocal, InputType::Ears, "Vocal/Ears" },
            { OutputType::SpeakerBox, InputType::Ears, "SpeakerBox/Ears" },
            { OutputType::Vocal, InputType::Ears, "Vocal/Ears" } } },
        { Feed::Mono, 1,
          { { OutputType::Vocal, InputType::Microphone, "Vocal/Microphone" },
            { OutputType::Vocal, InputType::Ears, "Vocal/Ears" },
            { OutputType::Vocal, InputType::Microphone, "Vocal/Microphone" } } },
    };

    int failures = 0;
    double worstOverall = 0.0, worstSameInput = 0.0;
    for (const Case& c : cases)
    {
        SwitchRig rig(c.feed, c.outputs, setupOf(c.steps[0].output, c.steps[0].input), rate);
        REQUIRE(rig.settle());
        for (std::size_t s = 1; s < c.steps.size(); ++s)
        {
            const Step& from = c.steps[s - 1];
            const Step& to = c.steps[s];
            INFO(feedName(c.feed) << " in, " << c.outputs << " out: " << from.name << " -> " << to.name);
            const TransitionResult result = rig.switchTo(setupOf(to.output, to.input));
            REQUIRE(result.published);
            REQUIRE(result.audible);
            // Vocal <-> SpeakerBox with L != R changes the input of the first slot (sum <-> L).
            const bool sameInput = c.feed != Feed::StereoDifferent || from.output == to.output;
            for (int ch = 0; ch < c.outputs; ++ch)
            {
                const auto k = static_cast<std::size_t>(ch);
                std::printf("%s %6.0f Hz %-13s %d out %-22s -> %-22s ch %d: old %+6.2f dB new %+6.2f dB, lowest window "
                            "%+7.2f dB below min\n",
                            tag, rate, feedName(c.feed), c.outputs, from.name, to.name, ch, db(result.oldLevel[k]),
                            db(result.newLevel[k]), result.worstDb[k]);
                INFO("channel " << ch << ": lowest 5-ms window " << result.worstDb[k] << " dB relative to min(old "
                                << db(result.oldLevel[k]) << " dB, new " << db(result.newLevel[k]) << " dB)");
                CHECK(result.oldLevel[k] > 0.0);
                CHECK(result.newLevel[k] > 0.0);
                CHECK(result.worstDb[k] >= -kMaxDipDb);
                if (!(result.worstDb[k] >= -kMaxDipDb))
                    ++failures;
                CHECK(result.worstDb[k] >= kMinReserveDb - kMaxDipDb);
                if (sameInput)
                {
                    CHECK(result.worstDb[k] >= -kMaxDipSameInputDb);
                    worstSameInput = std::min(worstSameInput, result.worstDb[k]);
                }
                worstOverall = std::min(worstOverall, result.worstDb[k]);
            }
        }
    }
    std::printf("%s %.0f Hz: %d channel transitions with a dip below -%.1f dB, lowest window %+.2f dB "
                "(reserve %+.2f dB), without an input change %+.2f dB\n",
                tag, rate, failures, kMaxDipDb, worstOverall, worstOverall + kMaxDipDb, worstSameInput);
}
} // namespace

TEST_CASE("Switching Vocal <-> SpeakerBox and Microphone <-> Ears: no 5-ms window falls more than 1 dB "
          "below the old and the new level (R2-5a)",
          "[plugin][serial]")
{
    runSwitchCases(kJumpRate, "R2-5a");
}

// P5-06 (R4a L3): the same transitions at 44.1 and 96 kHz (window = round(0.005 x rate) samples; 48 kHz is the
// R2-5a case above). Red at 44.1 kHz before P5-06b (-1.08 dB: the linear kernel crossfade of weakly correlated
// old and new outputs); since the level-compensated crossfade part of the normal suite. The stereo routing
// blend (downmix <-> L) is level-compensated as well since P5-06c; since P5-06d it runs along with a 200-ms
// kernel crossfade and each kernel set has its own receiver mapping (96 kHz before: -0.98 dB, mono Microphone -> Ears).
TEST_CASE("Switch jump at other sample rates (R4a L3)", "[l3][plugin][serial]")
{
    for (const double rate : { 44100.0, 96000.0 })
        runSwitchCases(rate, "L3");
}
// --- end of the R2-5a test ---------------------------------------------------------------------

namespace
{
// Waits (paced) until the engine has published an IR newer than `before` and the bridge routes it.
template <typename Play>
bool waitRouted(EngineAudioBridge& bridge, std::uint64_t before, Play play)
{
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + 60s;
    while (std::chrono::steady_clock::now() < deadline)
    {
        play();
        const std::uint64_t published = bridge.engine().publishedIrSerial();
        if (published > before && bridge.routingSerial() >= published)
            return true;
        if (published == before)
            std::this_thread::sleep_for(1ms);
    }
    return false;
}

ParameterBridge::Setup withSidechain(OutputType mainType, int group, bool enabled, OutputType type)
{
    ParameterBridge::Setup setup;
    setup.main.outputType = mainType;
    setup.main.inputType = InputType::Microphone;
    auto& sidechain = setup.groups[static_cast<std::size_t>(group)];
    sidechain.enabled = enabled;
    sidechain.type = type;
    sidechain.pose.position = { 0.5f, 1.5f, -1.0f }; // apart from the main source
    sidechain.pose.yawDegrees = 45.0f;
    return setup;
}
} // namespace

TEST_CASE("4 input buses with 0 to 2 channels: allocation-free through IR handovers, blends and gain changes",
          "[plugin][buses]")
{
#if defined(_WIN32)
    REQUIRE(test::mallocCountingAvailable()); // otherwise the C heap would not be checked
#endif
    std::mutex setupMutex;
    ParameterBridge::Setup setup = withSidechain(OutputType::Vocal, 1, false, OutputType::Vocal);
    EngineAudioBridge bridge;
    bridge.engine().setDevice(DeviceId::cpu());
    ParameterBridge params(bridge.engine(), [&]
                           {
                               const std::lock_guard<std::mutex> lock(setupMutex);
                               return setup;
                           });
    bridge.engine().setScene(RoomPresets::createMesh(RoomPresetId::Studio));

    constexpr int kMaxBlock = 4096;
    std::array<std::vector<float>, 8> inputs;
    for (std::size_t k = 0; k < inputs.size(); ++k)
        inputs[k] = noise(100u + static_cast<std::uint32_t>(k), kMaxBlock);
    std::array<std::vector<float>, 2> outputs { std::vector<float>(kMaxBlock), std::vector<float>(kMaxBlock) };

    std::size_t allocations = 0;
    long long blocks = 0;
    const auto counted = [&](int n)
    {
        const float* channels[4][2] {};
        const float* const* busIn[4] {};
        const BusChannels buses = bridge.busChannels();
        for (int b = 0; b < 4; ++b)
        {
            for (int ch = 0; ch < buses.of(b); ++ch)
                channels[b][ch] = inputs[static_cast<std::size_t>(2 * b + ch)].data();
            busIn[b] = buses.of(b) > 0 ? channels[b] : nullptr;
        }
        float* out[2] { outputs[0].data(), outputs[1].data() };
        const test::ScopedAllocationCounter heap;
        const test::ScopedMallocCounter cHeap;
        bridge.process(busIn, out, n);
        allocations += heap.allocations() + heap.deallocations() + cHeap.allocations() + cHeap.deallocations();
        ++blocks;
    };
    const auto change = [&](const ParameterBridge::Setup& next)
    {
        const std::uint64_t before = bridge.engine().publishedIrSerial();
        {
            const std::lock_guard<std::mutex> lock(setupMutex);
            setup = next;
        }
        params.push();
        return waitRouted(bridge, before, [&] { counted(512); });
    };

    struct Layout
    {
        BusChannels buses;
        int outputs;
    };
    const Layout layouts[] { { { 1, { 0, 0, 0 } }, 1 }, { { 2, { 2, 2, 2 } }, 2 }, { { 2, { 1, 0, 2 } }, 1 },
                             { { 1, { 2, 1, 0 } }, 2 } };
    int round = 0;
    for (const Layout& layout : layouts)
    {
        INFO("main " << layout.buses.main << ", sidechains " << layout.buses.sidechain[0] << "/"
                     << layout.buses.sidechain[1] << "/" << layout.buses.sidechain[2] << ", " << layout.outputs
                     << " out");
        REQUIRE(bridge.prepare(kRate, 512, layout.buses, layout.outputs));
        if (round == 0)
            REQUIRE(waitRouted(bridge, 0, [&] { counted(512); }));
        for (const int n : { 1, 64, 512, kMaxBlock })
            for (int b = 0; b < (n == 1 ? 64 : 8); ++b)
                counted(n);
        // Blends while the audio runs: sidechain 1 on as SpeakerBox with the main input as
        // SpeakerBox (a group switches to two emitters, a second receiver), then back.
        auto next = withSidechain(round % 2 == 0 ? OutputType::SpeakerBox : OutputType::Vocal, 1, round % 2 == 0,
                                  OutputType::SpeakerBox);
        next.main.inputType = round % 2 == 0 ? InputType::Ears : InputType::Microphone;
        CHECK(change(next));
        CHECK(bridge.setSourceGain(1, round % 2 == 0 ? 0.25f : 1.0f));
        CHECK(bridge.setSourceGain(3, 2.0f));
        for (int b = 0; b < 40; ++b)
            counted(b % 3 == 0 ? 37 : 512);
        ++round;
    }
    INFO(blocks << " blocks");
    CHECK(allocations == 0);
    CHECK_FALSE(bridge.setSourceGain(0, 0.5f)); // the main input keeps the gain 1
    CHECK_FALSE(bridge.setSourceGain(4, 0.5f));
    CHECK_FALSE(bridge.setSourceGain(1, -1.0f));
    CHECK_FALSE(bridge.setSourceGain(2, std::numeric_limits<float>::quiet_NaN()));
    BusChannels invalid;
    invalid.sidechain[1] = 3;
    CHECK_FALSE(bridge.prepare(kRate, 512, invalid, 2));
    invalid = BusChannels {};
    invalid.main = 0;
    CHECK_FALSE(bridge.prepare(kRate, 512, invalid, 2));
}

TEST_CASE("A sidechain source does not change the level of the main input (P3-Q2, +-0.2 dB)", "[plugin][sources]")
{
    std::mutex setupMutex;
    ParameterBridge::Setup setup = withSidechain(OutputType::Vocal, 1, false, OutputType::Vocal);
    EngineAudioBridge bridge;
    bridge.engine().setDevice(DeviceId::cpu());
    ParameterBridge params(bridge.engine(), [&]
                           {
                               const std::lock_guard<std::mutex> lock(setupMutex);
                               return setup;
                           });
    bridge.engine().setScene(RoomPresets::createMesh(RoomPresetId::Studio));
    BusChannels buses;
    buses.main = 2;
    buses.sidechain = { 2, 0, 0 };
    REQUIRE(bridge.prepare(kRate, 512, buses, 2));

    // Uncorrelated stereo noise on the main input, a silent sidechain bus.
    const auto mainL = noise(7u, 512 * 16);
    const auto mainR = noise(8u, 512 * 16);
    const std::vector<float> silence(512, 0.0f);
    std::array<std::vector<float>, 2> outputs { std::vector<float>(512), std::vector<float>(512) };
    long long position = 0;
    const auto block = [&]() -> double
    {
        const auto offset = static_cast<std::size_t>(position % (512 * 16));
        const float* mainBus[2] { mainL.data() + offset, mainR.data() + offset };
        const float* sideBus[2] { silence.data(), silence.data() };
        const float* const* busIn[4] { mainBus, sideBus, nullptr, nullptr };
        float* out[2] { outputs[0].data(), outputs[1].data() };
        bridge.process(busIn, out, 512);
        position += 512;
        return powerOf(outputs[0].data(), 0, 512) + powerOf(outputs[1].data(), 0, 512);
    };
    const auto level = [&]()
    {
        const int settle = static_cast<int>((bridge.engine().tailSeconds() + 0.5) * kRate / 512);
        for (int b = 0; b < settle; ++b)
            block();
        double sum = 0.0;
        const int measured = static_cast<int>(2.0 * kRate / 512);
        for (int b = 0; b < measured; ++b)
            sum += block();
        return sum / measured;
    };

    REQUIRE(waitRouted(bridge, 0, [&] { block(); }));
    const double alone = level();
    const auto withType = [&](OutputType type)
    {
        const std::uint64_t before = bridge.engine().publishedIrSerial();
        {
            const std::lock_guard<std::mutex> lock(setupMutex);
            setup = withSidechain(OutputType::Vocal, 1, true, type);
        }
        params.push();
        REQUIRE(waitRouted(bridge, before, [&] { block(); }));
        return level();
    };
    const double withVocal = withType(OutputType::Vocal);
    const double withSpeakerBox = withType(OutputType::SpeakerBox);
    std::printf("P3-Q2 main input alone %+.3f dB, with sidechain Vocal %+.3f dB, SpeakerBox %+.3f dB\n", db(alone),
                db(withVocal), db(withSpeakerBox));
    CHECK(std::abs(db(withVocal / alone)) <= 0.2);
    CHECK(std::abs(db(withSpeakerBox / alone)) <= 0.2);
    // The sidechain is traced (its slots carry paths) and its gain reaches it.
    const auto irs = bridge.engine().impulseResponses();
    REQUIRE(irs != nullptr);
    CHECK(EngineAudioBridge::routingOf(*irs).slotMask == 0x0d); // main: slot 0, sidechain 1: slots 2 and 3
}

TEST_CASE("ParameterBridge: no thread before start(), none after stop(), idle polling throttled",
          "[plugin][idle][lifecycle]")
{
    using namespace std::chrono_literals;
    Engine engine(EngineAudioBridge::defaultConfig());
    std::atomic<int> provided { 0 };
    ParameterBridge params(engine, [&]
                           {
                               provided.fetch_add(1);
                               return SimulationSetup {};
                           });
    CHECK(provided.load() == 1); // pushed once on construction
    CHECK_FALSE(params.isRunning());
    std::this_thread::sleep_for(100ms);
    CHECK(params.wakeups() == 0);
    CHECK(provided.load() == 1);

    params.start();
    params.start(); // idempotent: one thread
    CHECK(params.isRunning());
    // The first second after a change (the push on construction counts as one) the thread waits the
    // short period (20 ms), then the idle period (100 ms). The phases are told apart by the period
    // the thread waited, not by wake-ups per second: how late a timed wait ends is up to the OS (on
    // the macOS runner each one ended about 80 ms late, 12 instead of about 50 in the first 1.2 s).
    std::this_thread::sleep_for(400ms);
    CHECK(params.idleWakeups() == 0); // still inside the first second: short waits only
    std::this_thread::sleep_for(ParameterBridge::kIdleAfter - 200ms);
    const std::uint64_t busy = params.busyWakeups();
    CHECK(busy >= 1);
    // ... then idle waits only: at most 25 wake-ups in 2 s (instead of 100), none of the short period.
    const std::uint64_t before = params.wakeups();
    const std::uint64_t idleBefore = params.idleWakeups();
    std::this_thread::sleep_for(2s);
    const std::uint64_t idle = params.wakeups() - before;
    std::printf("ParameterBridge: %llu short waits in the first 1.2 s, %llu wake-ups in 2 s idle\n",
                static_cast<unsigned long long>(busy), static_cast<unsigned long long>(idle));
    CHECK(params.busyWakeups() == busy);
    CHECK(params.idleWakeups() - idleBefore >= 1);
    CHECK(idle <= 25);

    params.stop();
    params.stop(); // idempotent
    CHECK_FALSE(params.isRunning());
    const std::uint64_t stopped = params.wakeups();
    const int providedStopped = provided.load();
    std::this_thread::sleep_for(300ms);
    CHECK(params.wakeups() == stopped); // no thread polls any more
    CHECK(provided.load() == providedStopped);

    params.start(); // again after stop(): it wakes up again (an idle wait of 100 ms plus what the OS adds)
    const auto restartDeadline = std::chrono::steady_clock::now() + 2s;
    while (params.wakeups() == stopped && std::chrono::steady_clock::now() < restartDeadline)
        std::this_thread::sleep_for(10ms);
    CHECK(params.wakeups() > stopped);
    params.stop();
    CHECK_FALSE(params.isRunning());
}

TEST_CASE("ParameterBridge pushes the 8 slots: the main input in group 0, sidechains in their groups",
          "[plugin][sources]")
{
    const auto main = ParameterBridge::emittersOf(SimulationSetup {});
    REQUIRE(main.sources.size() == static_cast<std::size_t>(kMaxSources));
    REQUIRE(main.slots.size() == static_cast<std::size_t>(kMaxSources));
    CHECK(main.slots[0] == SourceSlot { true, 0 });
    CHECK_FALSE(main.slots[1].active); // Vocal: one emitter
    for (int s = 2; s < kMaxSources; ++s)
        CHECK_FALSE(main.slots[static_cast<std::size_t>(s)].active);
    // Slot 0 and the receivers equal the phase-1 layout.
    const auto phase1 = makeEmitterLayout(SimulationSetup {});
    CHECK(main.sources[0].position == phase1.sources[0].position);
    CHECK(main.receivers.size() == phase1.receivers.size());

    const auto both = ParameterBridge::emittersOf(withSidechain(OutputType::SpeakerBox, 2, true, OutputType::SpeakerBox));
    CHECK(both.slots[0] == SourceSlot { true, 0 });
    CHECK(both.slots[1] == SourceSlot { true, 0 });
    CHECK(both.slots[4] == SourceSlot { true, 2 });
    CHECK(both.slots[5] == SourceSlot { true, 2 });
    CHECK_FALSE(both.slots[2].active);
}

TEST_CASE("EngineAudioBridge::release() stops the simulation thread, prepare() starts it again (P3-Q12)",
          "[plugin][lifecycle]")
{
    using namespace std::chrono_literals;
    EngineAudioBridge bridge;
    bridge.engine().setDevice(DeviceId::cpu());
    ParameterBridge params(bridge.engine(), [] { return SimulationSetup {}; });
    bridge.engine().setScene(RoomPresets::createMesh(RoomPresetId::Studio));
    REQUIRE(bridge.prepare(kRate, 512, 2, 2));
    const auto deadline = std::chrono::steady_clock::now() + 60s;
    while (bridge.engine().status().status != SimulationStatus::Ready && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(5ms);
    REQUIRE(bridge.engine().status().status == SimulationStatus::Ready);
    const auto traces = bridge.engine().status().traces;
    const double tail = bridge.engine().tailSeconds();
    REQUIRE(tail > 0.0);

    bridge.release();
    // A changed room while released: nothing is traced (no thread), the IR stays.
    bridge.engine().setScene(RoomPresets::createMesh(RoomPresetId::LivingRoom));
    std::this_thread::sleep_for(300ms);
    CHECK(bridge.engine().status().traces == traces);
    CHECK(bridge.engine().tailSeconds() == tail);

    // prepare() starts the thread again and the pending change is traced.
    REQUIRE(bridge.prepare(kRate, 512, 2, 2));
    const auto again = std::chrono::steady_clock::now() + 60s;
    while (bridge.engine().status().traces == traces && std::chrono::steady_clock::now() < again)
        std::this_thread::sleep_for(5ms);
    CHECK(bridge.engine().status().traces == traces + 1);
}

// --- Review R4a: overwritten routing pairs (M2) and convolver inputs sized by the buses (M1) ---

namespace
{
// Waits (without audio, so a set that warms up stays in its warm-up) until an IR newer than the
// current one is published.
bool waitNewIr(const EngineAudioBridge& bridge, std::uint64_t before)
{
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + 60s;
    while (bridge.engine().publishedIrSerial() == before)
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

// Process memory in MB (1e6 bytes), nullopt if the system does not report it.
std::optional<double> memoryMb()
{
    const auto bytes = test::processMemoryBytes();
    if (!bytes)
        return std::nullopt;
    return static_cast<double>(*bytes) / 1.0e6;
}

// FFT delay lines of one source group (2 slots) for the longest IR: about 2 floats per IR sample.
double sourceGroupMb(double sampleRate)
{
    return 2.0 * 2.0 * sizeof(float) * kMaxIrSeconds * sampleRate / 1.0e6;
}

// Waits until the first pass of the started thread has ended without a room (its compute device
// exists from then on, so it does not count towards a later memory reading).
bool waitNoRoom(const EngineAudioBridge& bridge)
{
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    while (bridge.engine().status().status != SimulationStatus::NoRoom)
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}
} // namespace

TEST_CASE("Routing of an IR whose pair was overwritten while it warmed up: the newest pair applies, the right "
          "channel does not stay silent (R4a-M2)",
          "[plugin][serial]")
{
    std::mutex setupMutex;
    SimulationSetup setup = setupOf(OutputType::Vocal, InputType::Ears);
    EngineAudioBridge bridge;
    bridge.engine().setDevice(DeviceId::cpu());
    ParameterBridge params(bridge.engine(), [&]
                           {
                               const std::lock_guard<std::mutex> lock(setupMutex);
                               return setup;
                           });
    bridge.engine().setScene(RoomPresets::createMesh(RoomPresetId::Studio));
    REQUIRE(bridge.prepare(kRate, 512, 1, 2));

    const auto input = noise(41u, 512 * 16);
    std::array<std::vector<float>, 2> out { std::vector<float>(512), std::vector<float>(512) };
    long long position = 0;
    std::array<double, 2> energy {};
    const auto play = [&](int n)
    {
        const auto offset = static_cast<std::size_t>(position % (512 * 15));
        const float* in[1] { input.data() + offset };
        float* o[2] { out[0].data(), out[1].data() };
        bridge.process(in, o, n);
        for (std::size_t ch = 0; ch < 2; ++ch)
            energy[ch] += powerOf(out[ch].data(), 0, n) * n;
        position += n;
    };
    const auto change = [&](auto edit)
    {
        const std::uint64_t before = bridge.engine().publishedIrSerial();
        {
            const std::lock_guard<std::mutex> lock(setupMutex);
            edit(setup);
        }
        params.push();
        return waitNewIr(bridge, before);
    };

    // T1: Ears (two receivers), played until no newer IR waits and the crossfade has ended.
    REQUIRE(waitRouted(bridge, 0, [&] { play(512); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(300)); // a pass still due ends now
    for (int i = 0; i < 400 && bridge.engine().audibleIrSerial() != bridge.engine().publishedIrSerial(); ++i)
        play(512);
    for (int i = 0; i < 20; ++i)
        play(512);
    const std::uint64_t ears = bridge.engine().audibleIrSerial();
    REQUIRE(ears == bridge.engine().publishedIrSerial());
    REQUIRE(bridge.routingSerial() == ears);

    // T2: the microphone (one receiver). One tick picks it up; its warm-up starts.
    REQUIRE(change([](SimulationSetup& s) { s.inputType = InputType::Microphone; }));
    const std::uint64_t microphone = bridge.engine().publishedIrSerial();
    play(EngineAudioBridge::kRoutingTickSamples);
    REQUIRE(bridge.engine().audibleIrSerial() == ears);
    // T3 .. T6 while T2 warms up (no audio, so the warm-up does not advance): with T2 these are 5
    // IRs, one more than the 4 places of the routing store, so T2's pair is overwritten.
    for (int k = 1; k <= 4; ++k)
        REQUIRE(change([k](SimulationSetup& s) { s.source.position.z = 0.05f * static_cast<float>(k); }));
    const std::uint64_t newest = bridge.engine().publishedIrSerial();
    REQUIRE(newest >= microphone + 4);
    REQUIRE(bridge.engine().audibleIrSerial() == ears);

    // T2 becomes audible (its crossfade starts) ...
    for (int i = 0; i < 4000 && bridge.engine().audibleIrSerial() == ears; ++i)
        play(EngineAudioBridge::kRoutingTickSamples);
    REQUIRE(bridge.engine().audibleIrSerial() == microphone);
    // ... and plays alone after its crossfade (P5-06d: the receiver mapping switches with it), while
    // T6 warms up.
    const int fade = static_cast<int>(std::lround(EngineAudioBridge::kCrossfadeSeconds * kRate));
    for (int done = 0; done < fade + 2 * EngineAudioBridge::kRoutingTickSamples;
         done += EngineAudioBridge::kRoutingTickSamples)
        play(EngineAudioBridge::kRoutingTickSamples);
    energy = {};
    for (int i = 0; i < 8; ++i)
        play(EngineAudioBridge::kRoutingTickSamples);
    REQUIRE(bridge.engine().audibleIrSerial() == microphone); // still T2 (T6 not yet audible)

    std::printf("R4a-M2: T2 audible with T%llu's routing; left %+.2f dB, right %+.2f dB\n",
                static_cast<unsigned long long>(bridge.routingSerial() - microphone + 2), db(energy[0] / 512.0),
                db(energy[1] / 512.0));
    INFO("routing serial " << bridge.routingSerial() << ", audible " << microphone << ", newest " << newest);
    CHECK(bridge.routingSerial() == newest);
    REQUIRE(energy[0] > 0.0);
    // One receiver on a stereo output: the right channel repeats the left one, it is not the silent
    // second receiver of the Ears routing.
    CHECK(energy[1] == energy[0]);
}

TEST_CASE("Convolver inputs follow the buses: the main input alone holds one source group, sidechains with "
          "channels add theirs (R4a-M1, F9 B)",
          "[plugin][buses][memory]")
{
    if (!memoryMb())
        SKIP("the system does not report the process memory");
    BusChannels mainOnly;
    mainOnly.main = 2;
    BusChannels oneSidechain = mainOnly;
    oneSidechain.sidechain = { 2, 0, 0 };
    BusChannels allSidechains = mainOnly;
    allSidechains.sidechain = { 2, 1, 2 };
    for (const double rate : { 48000.0, 192000.0 })
    {
        INFO(rate << " Hz");
        const double group = sourceGroupMb(rate);
        {
            // The first bridge of a process also pays one-time costs: on Windows about 18 MB at its
            // first prepare() (which starts the simulation thread), still held after the bridge is
            // destroyed, independent of the buses. A throwaway bridge pays them, with its steps
            // printed; the bridge measured below then shows its own memory.
            const double c0 = *memoryMb();
            auto cold = std::make_unique<EngineAudioBridge>();
            const double c1 = *memoryMb();
            cold->engine().setDevice(DeviceId::cpu());
            REQUIRE(cold->prepare(rate, 512, mainOnly, 2));
            const double c2 = *memoryMb();
            REQUIRE(waitNoRoom(*cold));
            const double c3 = *memoryMb();
            cold.reset();
            std::printf("R4a-M1 throwaway bridge at %.0f Hz: constructed +%.1f MB, prepared +%.1f MB, after its first "
                        "pass +%.1f MB, destroyed +%.1f MB\n",
                        rate, c1 - c0, c2 - c0, c3 - c0, *memoryMb() - c0);
        }
        const double start = *memoryMb();
        auto bridge = std::make_unique<EngineAudioBridge>();
        bridge->engine().setDevice(DeviceId::cpu());
        REQUIRE(bridge->prepare(rate, 512, mainOnly, 2));
        REQUIRE(waitNoRoom(*bridge));
        const double alone = *memoryMb() - start;
        REQUIRE(bridge->prepare(rate, 512, oneSidechain, 2));
        const double withOne = *memoryMb() - start;
        REQUIRE(bridge->prepare(rate, 512, allSidechains, 2));
        const double withAll = *memoryMb() - start;
        REQUIRE(bridge->prepare(rate, 512, mainOnly, 2));
        const double back = *memoryMb() - start;
        bridge.reset();
        std::printf("R4a-M1 bridge at %.0f Hz: main input %.1f MB, + sidechain 1 %.1f MB, + all 3 sidechains %.1f MB, "
                    "back to the main input %.1f MB (one source group %.1f MB)\n",
                    rate, alone, withOne, withAll, back, group);
        WARN("R4a-M1 " << rate << " Hz: main " << alone << " MB, +SC1 " << withOne << " MB, all " << withAll
                       << " MB, back " << back << " MB");
        // The main group's delay lines plus the rest of the convolver (FFT outputs, ring); before
        // F9 B all 4 groups, about 4 x group (35 MB at 48 kHz in the convolver test).
        CHECK(alone <= 1.5 * group + 2.0);
        CHECK(withOne >= alone + 0.7 * group);
        CHECK(withOne <= alone + 1.3 * group);
        CHECK(withAll >= alone + 2.6 * group);
        CHECK(back <= alone + 0.5 * group + 2.0);
    }
}

TEST_CASE("A sidechain bus gets channels: prepare at the same rate sizes the inputs, the IR plays on from the "
          "first sample (R4a-M1, F9 B)",
          "[plugin][buses][memory]")
{
    const ParameterBridge::Setup setup = withSidechain(OutputType::Vocal, 1, true, OutputType::Vocal);
    EngineAudioBridge bridge;
    bridge.engine().setDevice(DeviceId::cpu());
    ParameterBridge params(bridge.engine(), [&] { return setup; });
    bridge.engine().setScene(RoomPresets::createMesh(RoomPresetId::Studio));
    BusChannels buses;
    buses.main = 1; // the sidechain bus has no channels yet: its slots get no input
    REQUIRE(bridge.prepare(kRate, 512, buses, 2));

    constexpr int kLength = 512 * 8;
    const auto mainIn = noise(31u, kLength);
    const auto sideIn = noise(32u, kLength);
    std::array<std::vector<float>, 2> out { std::vector<float>(kLength), std::vector<float>(kLength) };
    const auto play = [&](bool sidechain)
    {
        for (int pos = 0; pos < kLength; pos += 512)
        {
            const float* mainBus[1] { mainIn.data() + pos };
            const float* sideBus[1] { sideIn.data() + pos };
            const float* const* busIn[4] { mainBus, sidechain ? sideBus : nullptr, nullptr, nullptr };
            float* o[2] { out[0].data() + pos, out[1].data() + pos };
            bridge.process(busIn, o, 512);
        }
    };
    REQUIRE(waitRouted(bridge, 0, [&] { play(false); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(300)); // a pass still due ends now
    for (int i = 0; i < 100 && bridge.engine().audibleIrSerial() != bridge.engine().publishedIrSerial(); ++i)
        play(false);
    play(false); // past the crossfade
    const auto irs = bridge.engine().impulseResponses();
    REQUIRE(irs != nullptr);
    const std::uint64_t audible = bridge.engine().audibleIrSerial();
    REQUIRE(audible == bridge.engine().publishedIrSerial());
    const std::uint64_t routed = bridge.routingSerial();
    REQUIRE(EngineAudioBridge::routingOf(*irs).slotMask == 0x05); // main: slot 0, sidechain 1: slot 2

    // The host changes the buses while inactive (releaseResources: release() and reset()).
    bridge.release();
    bridge.reset();
    const auto before = memoryMb(); // the stopped thread has freed its compute device
    buses.sidechain[0] = 1;
    REQUIRE(bridge.prepare(kRate, 512, buses, 2));
    const auto after = memoryMb();
    play(true);

    // No resynthesis, no new kernel set: the same IR plays with the same routing.
    CHECK(bridge.engine().impulseResponses() == irs);
    CHECK(bridge.engine().audibleIrSerial() == audible);
    CHECK(bridge.routingSerial() == routed);
    if (before && after)
    {
        std::printf("R4a-M1: sidechain 1 gets channels: +%.1f MB (one source group %.1f MB)\n", *after - *before,
                    sourceGroupMb(kRate));
        CHECK(*after - *before >= 0.7 * sourceGroupMb(kRate));
        CHECK(*after - *before <= 1.3 * sourceGroupMb(kRate) + 1.0);
    }

    // From the first sample on: the direct convolution of the new inputs (both slots of a group get
    // the mono bus) with the playing IR; nothing of the old delay lines, no gap, no jump.
    const auto reference = [&](int n)
    {
        double sum = 0.0;
        for (int s = 0; s < 4; ++s)
        {
            const float* x = s < 2 ? mainIn.data() : sideIn.data();
            const float* h = irs->path(0, s);
            for (int k = 0; k <= n && k < irs->length; ++k)
                sum += static_cast<double>(h[k]) * x[n - k];
        }
        return sum;
    };
    double peak = 0.0;
    double worst = 0.0;
    for (int n = 0; n < kLength; ++n)
    {
        const double expected = reference(n);
        peak = std::max(peak, std::abs(expected));
        worst = std::max(worst, std::abs(expected - out[0][static_cast<std::size_t>(n)]));
    }
    std::printf("R4a-M1: after the new prepare the output differs from the direct convolution by %.1f dB of its "
                "peak\n",
                db(worst * worst / (peak * peak)));
    REQUIRE(peak > 0.0);
    CHECK(worst <= 1.0e-3 * peak);
    CHECK(out[1] == out[0]); // one receiver on a stereo output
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
