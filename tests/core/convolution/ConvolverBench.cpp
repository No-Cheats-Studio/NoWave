// Real-time benchmark of the zero-latency convolver (phase-1 plan, P03): 2x2 paths, 3 s impulse
// responses at 48 kHz, host block 64. Measures every process() call with a steady clock while
// blocks are processed back to back, once in steady state and once while new kernel sets are
// warming up and crossfading. Acceptance: mean load <= 5 % of one core, maximum block time below
// the block duration. Tagged [bench]: excluded by default, run with ctest -L bench.
//
// Sparse kernel sets (phase-3 plan, P3-03): 2x2 dense against 8x2 with 2 and with 16 stored
// paths, 3 s, 48 kHz, block 256. Acceptance: 8x2/2 <= 1.3 x and 8x2/16 <= 4.5 x the mean block
// time of 2x2 dense.

#include <nowave/ImpulseResponseSet.h>
#include <nowave/convolution/Convolver.h>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

using namespace nowave;

namespace
{
float benchNoise(std::uint64_t seed, std::int64_t index) noexcept
{
    std::uint64_t z = seed * 0x9E3779B97F4A7C15ull + static_cast<std::uint64_t>(index)
                      + 0x632BE59BD9B4E019ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return static_cast<float>(static_cast<double>(z >> 40) / 16777216.0 * 2.0 - 1.0);
}

// receivers x sources set; only the paths from the first `occupiedSources` sources are non-zero.
ImpulseResponseSet benchSet(double rate, int receivers, int sources, int occupiedSources, int length,
                            std::uint64_t seed)
{
    ImpulseResponseSet set;
    set.sampleRate = rate;
    set.resize(receivers, sources, length);
    const double decay = length / 6.9; // -60 dB at the end
    for (int r = 0; r < receivers; ++r)
        for (int s = 0; s < occupiedSources; ++s)
        {
            float* h = set.path(r, s);
            for (int n = 0; n < length; ++n)
                h[n] = 0.5f * benchNoise(seed + 10u * r + s, n)
                       * static_cast<float>(std::exp(-n / decay));
        }
    return set;
}

struct BlockStats
{
    double meanUs = 0.0, p99Us = 0.0, p999Us = 0.0, maxUs = 0.0;
};

BlockStats statistics(std::vector<double> us)
{
    BlockStats st;
    if (us.empty())
        return st;
    double sum = 0.0;
    for (const double v : us)
        sum += v;
    st.meanUs = sum / static_cast<double>(us.size());
    std::sort(us.begin(), us.end());
    const auto at = [&](double q)
    {
        const auto index = static_cast<std::size_t>(q * static_cast<double>(us.size()));
        return us[std::min(us.size() - 1, index)];
    };
    st.p99Us = at(0.99);
    st.p999Us = at(0.999);
    st.maxUs = us.back();
    return st;
}

// Raises the priority of the measuring thread like a host's audio thread (less preemption noise).
class ScopedHighPriority
{
public:
    ScopedHighPriority()
    {
#if defined(_WIN32)
        previous_ = GetThreadPriority(GetCurrentThread());
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#endif
    }
    ~ScopedHighPriority()
    {
#if defined(_WIN32)
        SetThreadPriority(GetCurrentThread(), previous_);
#endif
    }

private:
    int previous_ = 0;
};
} // namespace

TEST_CASE("Benchmark: 2x2 paths, 3 s impulse responses, 48 kHz, block 64", "[convolution][bench]")
{
    constexpr double kRate = 48000.0;
    constexpr int kBlock = 64;
    constexpr int kPaths = 2;
    constexpr int kLength = 3 * 48000;
    const double blockUs = 1e6 * kBlock / kRate;

    Convolver conv;
    REQUIRE(conv.prepare({ kRate, kPaths, kPaths, 3.0 }));
    const auto irs1 = benchSet(kRate, kPaths, kPaths, kPaths, kLength, 1);
    const auto irs2 = benchSet(kRate, kPaths, kPaths, kPaths, kLength, 2);
    REQUIRE(conv.submit(conv.makeKernels(irs1)));

    std::vector<float> inData(kPaths * kBlock), outData(kPaths * kBlock);
    const float* in[kPaths] = { inData.data(), inData.data() + kBlock };
    float* out[kPaths] = { outData.data(), outData.data() + kBlock };
    std::int64_t pos = 0;
    double sink = 0.0;
    const auto timedBlock = [&]() -> double
    {
        for (int s = 0; s < kPaths; ++s)
            for (int i = 0; i < kBlock; ++i)
                inData[s * kBlock + i] = benchNoise(90 + s, pos + i);
        const auto t0 = std::chrono::steady_clock::now();
        conv.process(in, out, kBlock);
        const auto t1 = std::chrono::steady_clock::now();
        sink += outData[0];
        pos += kBlock;
        return std::chrono::duration<double, std::micro>(t1 - t0).count();
    };

    ScopedHighPriority priority;
    const int blocksPerSecond = static_cast<int>(kRate) / kBlock;
    for (int b = 0; b < 2 * blocksPerSecond; ++b) // warm-up: fills the delay lines, faults in pages
        timedBlock();

    std::vector<double> steady;
    steady.reserve(30 * blocksPerSecond);
    for (int b = 0; b < 30 * blocksPerSecond; ++b)
        steady.push_back(timedBlock());

    // Kernel changes: a new set every second (warm-up up to 0.68 s, then 25 ms crossfade).
    std::vector<double> changing;
    changing.reserve(8 * blocksPerSecond);
    for (int change = 0; change < 8; ++change)
    {
        REQUIRE(conv.submit(conv.makeKernels(change % 2 == 0 ? irs2 : irs1)));
        for (int b = 0; b < blocksPerSecond; ++b)
            changing.push_back(timedBlock());
        conv.collectRetired();
    }
    CHECK(conv.crossfadeStart() >= 0);

    const BlockStats s = statistics(steady);
    const BlockStats c = statistics(changing);
    std::printf("[bench] convolver 2x2, IR 3 s, 48 kHz, block 64 (block duration %.1f us), output "
                "checksum %.3g\n",
                blockUs, sink);
    std::printf("[bench] steady   : mean %.2f us (load %.2f %%), p99 %.1f us, p99.9 %.1f us, max "
                "%.1f us (%.1f %% of the block duration)\n",
                s.meanUs, 100.0 * s.meanUs / blockUs, s.p99Us, s.p999Us, s.maxUs,
                100.0 * s.maxUs / blockUs);
    std::printf("[bench] changing : mean %.2f us (load %.2f %%), p99 %.1f us, p99.9 %.1f us, max "
                "%.1f us (%.1f %% of the block duration)\n",
                c.meanUs, 100.0 * c.meanUs / blockUs, c.p99Us, c.p999Us, c.maxUs,
                100.0 * c.maxUs / blockUs);
    std::fflush(stdout);

    CHECK(s.meanUs / blockUs <= 0.05);
    CHECK(s.maxUs < blockUs);
    CHECK(c.maxUs < blockUs);
}

TEST_CASE("Benchmark: sparse 8x2 sets against a dense 2x2 set, 3 s, 48 kHz, block 256",
          "[convolution][bench]")
{
    constexpr double kRate = 48000.0;
    constexpr int kBlock = 256;
    constexpr int kLength = 3 * 48000;
    constexpr int kRounds = 3;
    constexpr int kMaxSourcesHere = 8;
    const double blockUs = 1e6 * kBlock / kRate;
    const int blocksPerSecond = static_cast<int>(kRate) / kBlock;

    struct Config
    {
        const char* name;
        int sources, receivers, occupiedSources, storedPaths;
    };
    const Config configs[] = { { "2x2 dense     ", 2, 2, 2, 4 },
                               { "8x2,  2 paths ", 8, 2, 1, 2 },
                               { "8x2, 16 paths ", 8, 2, 8, 16 } };
    constexpr int kConfigs = 3;

    std::unique_ptr<Convolver> conv[kConfigs];
    for (int c = 0; c < kConfigs; ++c)
    {
        const Config& cfg = configs[c];
        conv[c] = std::make_unique<Convolver>();
        REQUIRE(conv[c]->prepare({ kRate, cfg.sources, cfg.receivers, 3.0 }));
        auto kernels = conv[c]->makeKernels(
            benchSet(kRate, cfg.receivers, cfg.sources, cfg.occupiedSources, kLength, 3 + c));
        REQUIRE(kernels != nullptr);
        REQUIRE(kernels->storedPaths() == cfg.storedPaths);
        REQUIRE(conv[c]->submit(std::move(kernels)));
    }

    std::vector<float> inData(kMaxSourcesHere * kBlock), outData(kMaxSourcesHere * kBlock);
    const float* in[kMaxSourcesHere];
    float* out[kMaxSourcesHere];
    for (int s = 0; s < kMaxSourcesHere; ++s)
    {
        in[s] = inData.data() + s * kBlock;
        out[s] = outData.data() + s * kBlock;
    }
    std::int64_t pos[kConfigs] {};
    double sink = 0.0;
    const auto timedBlock = [&](int c) -> double
    {
        for (int s = 0; s < configs[c].sources; ++s)
            for (int i = 0; i < kBlock; ++i)
                inData[s * kBlock + i] = benchNoise(90 + s, pos[c] + i);
        const auto t0 = std::chrono::steady_clock::now();
        conv[c]->process(in, out, kBlock);
        const auto t1 = std::chrono::steady_clock::now();
        sink += outData[0];
        pos[c] += kBlock;
        return std::chrono::duration<double, std::micro>(t1 - t0).count();
    };

    ScopedHighPriority priority;
    for (int c = 0; c < kConfigs; ++c) // warm-up: fills the delay lines, faults in pages
        for (int b = 0; b < 2 * blocksPerSecond; ++b)
            timedBlock(c);

    // Rounds interleave the configurations; the best round mean per configuration is compared
    // (least disturbed by other processes).
    double best[kConfigs], worstMax[kConfigs] {};
    for (int c = 0; c < kConfigs; ++c)
        best[c] = 1e300;
    for (int round = 0; round < kRounds; ++round)
        for (int c = 0; c < kConfigs; ++c)
        {
            std::vector<double> us;
            us.reserve(6 * blocksPerSecond);
            for (int b = 0; b < 6 * blocksPerSecond; ++b)
                us.push_back(timedBlock(c));
            const BlockStats st = statistics(us);
            best[c] = std::min(best[c], st.meanUs);
            worstMax[c] = std::max(worstMax[c], st.maxUs);
        }

    std::printf("[bench] sparse sets, IR 3 s, 48 kHz, block 256 (block duration %.1f us), output "
                "checksum %.3g\n",
                blockUs, sink);
    for (int c = 0; c < kConfigs; ++c)
        std::printf("[bench] %s: best round mean %.2f us (load %.2f %%), max %.1f us, "
                    "%.2f x 2x2 dense\n",
                    configs[c].name, best[c], 100.0 * best[c] / blockUs, worstMax[c],
                    best[c] / best[0]);
    std::fflush(stdout);

    CHECK(best[1] <= 1.3 * best[0]);
    CHECK(best[2] <= 4.5 * best[0]);
}
