// LevelMeter (P3-13 step 2): peak and RMS per channel from the audio thread (atomics, no lock, no
// allocation), shown and falling by kDecayDbPerSecond in the UI timer.

#include "plugin/MallocCounter.h"
#include "standalone/LevelMeter.h"
#include "support/AllocationCounter.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <numbers>
#include <thread>
#include <vector>

using namespace nowave::standalone;
using Catch::Approx;

TEST_CASE("Level meter: peak and RMS of the blocks, shown at once and falling in the UI timer", "[standalone][meter]")
{
    constexpr int n = 480; // 10 periods of 1 kHz at 48 kHz; sample 12 of each period is the crest
    std::vector<float> sine(n), dc(n, -0.25f);
    for (int s = 0; s < n; ++s)
        sine[static_cast<std::size_t>(s)] = 0.5f * static_cast<float>(std::sin(2.0 * std::numbers::pi * s / 48.0));
    const std::array<const float*, 3> block { sine.data(), dc.data(), nullptr };

    LevelMeter meter(3);
    REQUIRE(meter.numChannels() == 3);
    meter.process(block.data(), 3, n);
    meter.update(0.0);
    CHECK(meter.level(0).peak == Approx(0.5f).margin(1e-6));
    CHECK(meter.level(0).rms == Approx(0.5f / std::sqrt(2.0f)).epsilon(1e-4));
    CHECK(meter.level(1).peak == Approx(0.25f).margin(1e-7));
    CHECK(meter.level(1).rms == Approx(0.25f).epsilon(1e-6));
    CHECK(meter.level(2).peak == 0.0f); // nullptr = silence
    CHECK(meter.level(2).rms == 0.0f);

    // No new blocks: 1 s falls by kDecayDbPerSecond (20 dB), half a second by another 10 dB.
    const auto fallen = [](float level, double db) { return level * static_cast<float>(std::pow(10.0, -db / 20.0)); };
    meter.update(1.0);
    CHECK(meter.level(0).peak == Approx(fallen(0.5f, 20.0)).epsilon(1e-4));
    CHECK(meter.level(0).rms == Approx(fallen(0.5f / std::sqrt(2.0f), 20.0)).epsilon(1e-4));
    meter.update(0.5);
    CHECK(meter.level(1).peak == Approx(fallen(0.25f, 30.0)).epsilon(1e-4));

    // A level above the shown one shows at once.
    meter.process(block.data(), 3, n);
    meter.update(0.25);
    CHECK(meter.level(0).peak == Approx(0.5f).margin(1e-6));

    // Several blocks between two timer ticks: the largest peak, the RMS over all their samples.
    std::vector<float> one(n, 1.0f), zero(n, 0.0f);
    const std::array<const float*, 1> loud { one.data() }, quiet { zero.data() };
    LevelMeter single(1);
    single.process(loud.data(), 1, n);
    single.process(quiet.data(), 1, n);
    single.update(0.0);
    CHECK(single.level(0).peak == 1.0f);
    CHECK(single.level(0).rms == Approx(std::sqrt(0.5f)).epsilon(1e-6));

    // Bounds: extra channels ignored, unknown channels read zero, NaN and inf never shown.
    std::vector<float> broken { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 0.125f };
    const std::array<const float*, 2> withBroken { broken.data(), broken.data() };
    LevelMeter guard(1);
    guard.process(withBroken.data(), 2, 3);
    guard.process(nullptr, 1, 3);
    guard.process(withBroken.data(), 1, 0);
    guard.update(0.0);
    CHECK(guard.level(0).peak == 0.125f);
    CHECK(std::isfinite(guard.level(0).rms));
    CHECK(guard.level(1).peak == 0.0f);
    CHECK(guard.level(-1).peak == 0.0f);
    guard.reset();
    CHECK(guard.level(0).peak == 0.0f);
    guard.update(0.0);
    CHECK(guard.level(0).peak == 0.0f);

    CHECK(LevelMeter(0).numChannels() == 1);
    CHECK(LevelMeter(1000).numChannels() == LevelMeter::kMaxChannels);
}

TEST_CASE("Level meter: the audio thread adds blocks while the UI timer reads, without allocation", "[standalone][meter]")
{
    constexpr int blocks = 40000;
    constexpr int n = 64;
    LevelMeter meter(LevelMeter::kMaxChannels);
    std::vector<std::vector<float>> data(LevelMeter::kMaxChannels, std::vector<float>(n, 0.25f));
    std::vector<float> crest(n, 0.25f);
    crest[17] = -0.9f;
    std::vector<const float*> pointers;
    for (const auto& channel : data)
        pointers.push_back(channel.data());
    std::vector<const float*> withCrest = pointers;
    withCrest[5] = crest.data();
    (void) nowave::test::mallocCountingAvailable(); // patch once, on this thread

    std::atomic<bool> done { false };
    std::size_t allocations = 0;
    std::thread audio([&] {
        const nowave::test::ScopedAllocationCounter heap;
        const nowave::test::ScopedMallocCounter cHeap;
        for (int b = 0; b < blocks; ++b)
            meter.process(b == blocks / 2 ? withCrest.data() : pointers.data(), LevelMeter::kMaxChannels, n);
        allocations = heap.allocations() + heap.deallocations() + cHeap.allocations() + cHeap.deallocations();
        done.store(true, std::memory_order_release);
    });

    float highest = 0.0f;
    float lowestShownRms = 1.0f;
    int ticks = 0;
    while (!done.load(std::memory_order_acquire))
    {
        meter.update(0.0); // no fall: every level shown is one that arrived
        highest = std::max(highest, meter.level(5).peak);
        if (meter.level(0).rms > 0.0f)
            lowestShownRms = std::min(lowestShownRms, meter.level(0).rms);
        ++ticks;
        std::this_thread::yield();
    }
    audio.join();
    meter.update(0.0);
    highest = std::max(highest, meter.level(5).peak);

    INFO(ticks << " UI ticks");
    CHECK(allocations == 0);
    CHECK(highest == 0.9f); // the one crest block is never lost
    CHECK(meter.level(0).peak == 0.25f);
    CHECK(meter.level(0).rms == Approx(0.25f).epsilon(1e-5)); // a constant signal: every window is exact
    CHECK(lowestShownRms == Approx(0.25f).epsilon(1e-5));
    CHECK(ticks > 10);
}
