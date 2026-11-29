// Zero-latency convolution (phase-1 plan, P03): equality with a double-precision direct
// convolution for all IR lengths, block sizes and sample rates, zero latency, the linear 25 ms
// crossfade, allocation freedom of the audio thread and the lock-free kernel handover under
// stress. All tests use only the public interface (Convolver, KernelSet).

#include <nowave/ImpulseResponseSet.h>
#include <nowave/convolution/Convolver.h>

#include "support/AllocationCounter.h"

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>

using namespace nowave;

namespace
{
// Counter-based white noise in [-1, 1): the value depends only on (seed, index), so references
// can be computed at any sample without storing the signal.
float noiseAt(std::uint64_t seed, std::int64_t index) noexcept
{
    std::uint64_t z = seed * 0x9E3779B97F4A7C15ull + static_cast<std::uint64_t>(index)
                      + 0x632BE59BD9B4E019ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return static_cast<float>(static_cast<double>(z >> 40) / 16777216.0 * 2.0 - 1.0);
}

// Exponentially decaying noise with a unit direct sound; the tail stays audible to the end
// (-26 dB in amplitude), so a missing or misplaced late partition shows up in the error.
std::vector<float> makeImpulseResponse(int length, std::uint64_t seed)
{
    std::vector<float> h(static_cast<std::size_t>(length));
    const double decay = std::max(1.0, length / 3.0);
    for (int n = 0; n < length; ++n)
        h[n] = noiseAt(seed, n) * static_cast<float>(std::exp(-n / decay));
    if (length > 0)
        h[0] = 1.0f;
    return h;
}

ImpulseResponseSet makeSet(double rate, int receivers, int sources, int length, std::uint64_t seed)
{
    ImpulseResponseSet set;
    set.sampleRate = rate;
    set.resize(receivers, sources, length);
    for (int r = 0; r < receivers; ++r)
        for (int s = 0; s < sources; ++s)
        {
            const auto h = makeImpulseResponse(length, seed + 100u * r + s);
            std::copy(h.begin(), h.end(), set.path(r, s));
        }
    return set;
}

ImpulseResponseSet makeSet(double rate, const std::vector<float>& h)
{
    ImpulseResponseSet set;
    set.sampleRate = rate;
    set.resize(1, 1, static_cast<int>(h.size()));
    std::copy(h.begin(), h.end(), set.path(0, 0));
    return set;
}

// Host block sizes: fixed, or log-uniformly random in 1..8192 (changing from call to call).
class BlockSizes
{
public:
    static BlockSizes fixed(int size) { return BlockSizes(size, 0); }
    static BlockSizes random(std::uint64_t seed) { return BlockSizes(0, seed); }

    int next() noexcept
    {
        if (fixed_ > 0)
            return fixed_;
        const double u = 0.5 * (static_cast<double>(noiseAt(seed_, counter_++)) + 1.0);
        return std::clamp(static_cast<int>(std::pow(8192.0, u)), 1, 8192);
    }

private:
    BlockSizes(int fixedSize, std::uint64_t seed) : fixed_(fixedSize), seed_(seed) {}
    int fixed_;
    std::uint64_t seed_;
    std::int64_t counter_ = 0;
};

using Channels = std::vector<std::vector<float>>;

Channels runConvolver(Convolver& conv, const Channels& in, int numReceivers, BlockSizes sizes)
{
    const int total = static_cast<int>(in.front().size());
    Channels out(static_cast<std::size_t>(numReceivers), std::vector<float>(in.front().size()));
    std::vector<const float*> ip(in.size());
    std::vector<float*> op(out.size());
    for (int pos = 0; pos < total;)
    {
        const int n = std::min(sizes.next(), total - pos);
        for (std::size_t s = 0; s < in.size(); ++s)
            ip[s] = in[s].data() + pos;
        for (std::size_t r = 0; r < out.size(); ++r)
            op[r] = out[r].data() + pos;
        conv.process(ip.data(), op.data(), n);
        pos += n;
    }
    return out;
}

// Input for the equality tests: dense noise for short IRs; for long IRs dense noise at the start
// and in the middle plus single impulses (keeps the double reference affordable). Zero from
// `inputLength` on, so the full tail of the convolution is checked.
std::vector<float> makeInput(int total, int inputLength, bool dense, std::uint64_t seed)
{
    std::vector<float> x(static_cast<std::size_t>(total), 0.0f);
    const int mid = inputLength / 2;
    for (int n = 0; n < inputLength; ++n)
        if (dense || n < 2048 || (n >= mid && n < mid + 1024) || n % 701 == 350)
            x[n] = noiseAt(seed, n);
    return x;
}

// out[r][n] = sum over s, m of h[r][s][m] * in[s][n - m], in double (zero input samples skipped).
std::vector<std::vector<double>> directConvolution(const ImpulseResponseSet& irs,
                                                   const Channels& in)
{
    const std::size_t total = in.front().size();
    std::vector<std::vector<double>> out(static_cast<std::size_t>(irs.numReceivers),
                                         std::vector<double>(total, 0.0));
    for (int s = 0; s < irs.numSources; ++s)
        for (std::size_t k = 0; k < total; ++k)
        {
            const double xk = in[s][k];
            if (xk == 0.0)
                continue;
            const std::size_t mEnd = std::min<std::size_t>(irs.length, total - k);
            for (int r = 0; r < irs.numReceivers; ++r)
            {
                const float* h = irs.path(r, s);
                double* y = out[r].data() + k;
                for (std::size_t m = 0; m < mEnd; ++m)
                    y[m] += xk * h[m];
            }
        }
    return out;
}

// Error energy relative to the reference energy in dB over [begin, end).
double errorDb(const std::vector<float>& actual, const std::vector<double>& expected,
               std::size_t begin, std::size_t end)
{
    double err = 0.0, ref = 0.0;
    for (std::size_t n = begin; n < end; ++n)
    {
        const double d = actual[n] - expected[n];
        err += d * d;
        ref += expected[n] * expected[n];
    }
    if (ref == 0.0)
        return err == 0.0 ? -300.0 : 300.0;
    return 10.0 * std::log10(err / ref + 1e-300);
}

// Feeds counter-based noise to a 1x1 convolver block by block and records input and output.
class NoiseStream
{
public:
    NoiseStream(Convolver& conv, std::uint64_t seed) : conv_(conv), seed_(seed) {}

    void run(int samples, int block)
    {
        for (int done = 0; done < samples;)
        {
            const int n = std::min(block, samples - done);
            step(n);
            done += n;
        }
    }

    /** Processes blocks until `done()` is true; false if that took more than `limit` samples. */
    bool runUntil(const std::function<bool()>& done, int block, int limit)
    {
        for (int processed = 0; !done(); processed += block)
        {
            if (processed > limit)
                return false;
            step(block);
        }
        return true;
    }

    std::int64_t position() const noexcept { return static_cast<std::int64_t>(output.size()); }

    /** Double-precision convolution of the recorded input with h at sample n. */
    double reference(const std::vector<float>& h, std::int64_t n) const
    {
        double acc = 0.0;
        const auto size = static_cast<std::int64_t>(h.size());
        const std::int64_t mEnd = std::min<std::int64_t>(size, n + 1);
        for (std::int64_t m = 0; m < mEnd; ++m)
            acc += static_cast<double>(h[m]) * input[n - m];
        return acc;
    }

    /** Error of the recorded output against expected(n) over [begin, end) in dB. */
    double errorDb(std::int64_t begin, std::int64_t end,
                   const std::function<double(std::int64_t)>& expected) const
    {
        double err = 0.0, ref = 0.0;
        for (std::int64_t n = begin; n < end; ++n)
        {
            const double e = expected(n);
            const double d = output[n] - e;
            err += d * d;
            ref += e * e;
        }
        if (ref == 0.0)
            return err == 0.0 ? -300.0 : 300.0;
        return 10.0 * std::log10(err / ref + 1e-300);
    }

    std::vector<float> input;
    std::vector<float> output;

private:
    void step(int n)
    {
        const std::size_t start = input.size();
        for (int i = 0; i < n; ++i)
            input.push_back(noiseAt(seed_, static_cast<std::int64_t>(start) + i));
        output.resize(start + n);
        const float* in[1] = { input.data() + start };
        float* out[1] = { output.data() + start };
        conv_.process(in, out, n);
    }

    Convolver& conv_;
    std::uint64_t seed_;
};

bool fadeFinished(const Convolver& conv)
{
    return conv.crossfadeStart() >= 0 && conv.phase() == ConvolverPhase::Idle;
}

// Old IR h1 plays, h2 is submitted at the current position; checks the warm-up bound, h1 before
// the crossfade, the linear mix (1 - w) y1 + w y2 during it and h2 after it.
void checkCrossfade(double rate, int irLength, double maxIrSeconds, int block)
{
    const auto h1 = makeImpulseResponse(irLength, 11);
    const auto h2 = makeImpulseResponse(irLength, 12);
    Convolver conv;
    REQUIRE(conv.prepare({ rate, 1, 1, maxIrSeconds }));
    const int fade = conv.crossfadeLength();
    REQUIRE(fade == static_cast<int>(std::lround(0.025 * rate)));

    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h1))));
    NoiseStream stream(conv, 5);
    stream.run(irLength + 20000, block);
    CHECK(conv.phase() == ConvolverPhase::Idle);
    CHECK(conv.crossfadeStart() == -1); // first set on a fresh convolver: no crossfade

    const std::int64_t pickup = stream.position();
    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h2))));
    REQUIRE(stream.runUntil([&] { return fadeFinished(conv); }, block,
                            Convolver::kMaxWarmUpSamples + fade + 2 * block));
    stream.run(4000, block);

    const std::int64_t start = conv.crossfadeStart();
    INFO("pickup " << pickup << ", crossfade start " << start << ", length " << fade);
    CHECK(start >= pickup);
    CHECK(start - pickup <= Convolver::kMaxWarmUpSamples + 64);

    const auto y1 = [&](std::int64_t n) { return stream.reference(h1, n); };
    const auto y2 = [&](std::int64_t n) { return stream.reference(h2, n); };
    const auto mix = [&](std::int64_t n)
    {
        const double w = static_cast<double>(n - start) / fade;
        return (1.0 - w) * y1(n) + w * y2(n);
    };
    CHECK(stream.errorDb(std::max<std::int64_t>(0, start - 2000), start, y1) <= -80.0);
    CHECK(stream.errorDb(start, start + fade, mix) <= -80.0);
    CHECK(stream.errorDb(start + fade, start + fade + 3000, y2) <= -80.0);
}
} // namespace

TEST_CASE("Convolution equals a direct convolution for all IR lengths and block sizes",
          "[convolution]")
{
    const int lengths[] = { 1, 63, 64, 1000, 48000, 480000 };
    const int blockSizes[] = { 1, 7, 64, 333, 512, 8192, 0 /* random */ };
    const double rates[] = { 44100.0, 96000.0, 192000.0 };
    int caseIndex = 0;
    for (const int length : lengths)
    {
        const bool dense = length <= 4096;
        const int inputLength = dense ? 30000 : 40000;
        const int total = inputLength + length;
        const Channels in { makeInput(total, inputLength, dense, 3 + length) };
        ImpulseResponseSet irs = makeSet(48000.0, 1, 1, length, 1000 + length);
        const auto expected = directConvolution(irs, in);

        for (const int block : blockSizes)
        {
            // Sample rates in rotation; 480000 samples only fit 10 s from 48 kHz on.
            double rate = rates[caseIndex % 3];
            if (length > kMaxIrSeconds * rate)
                rate = rates[1 + caseIndex % 2];
            const bool tightLimit = caseIndex % 2 == 0;
            ++caseIndex;
            irs.sampleRate = rate;

            Convolver conv;
            REQUIRE(conv.prepare({ rate, 1, 1, tightLimit ? length / rate : kMaxIrSeconds }));
            REQUIRE(conv.submit(conv.makeKernels(irs)));
            const auto out = runConvolver(conv, in, 1,
                                          block > 0 ? BlockSizes::fixed(block)
                                                    : BlockSizes::random(77 + length));
            const double err = errorDb(out[0], expected[0], 0, static_cast<std::size_t>(total));
            INFO("IR length " << length << ", block " << (block > 0 ? block : -1) << ", rate "
                              << rate << ", tight limit " << tightLimit << ", error " << err
                              << " dB");
            CHECK(err <= -80.0);
        }
    }
}

TEST_CASE("Several sources and receivers are routed and summed per receiver", "[convolution]")
{
    struct Layout
    {
        int sources, receivers, length;
        double rate;
    };
    const Layout layouts[] = { { 3, 2, 20000, 48000.0 }, { 2, 3, 6000, 44100.0 },
                               { 8, 8, 3000, 96000.0 } };
    for (const auto& layout : layouts)
    {
        const int inputLength = 10000;
        const int total = inputLength + layout.length;
        Channels in;
        for (int s = 0; s < layout.sources; ++s)
            in.push_back(makeInput(total, inputLength, false, 50 + s));
        const auto irs = makeSet(layout.rate, layout.receivers, layout.sources, layout.length, 7);
        const auto expected = directConvolution(irs, in);

        for (const int block : { 333, 0 })
        {
            Convolver conv;
            REQUIRE(conv.prepare({ layout.rate, layout.sources, layout.receivers, 0.5 }));
            REQUIRE(conv.submit(conv.makeKernels(irs)));
            const auto out = runConvolver(conv, in, layout.receivers,
                                          block > 0 ? BlockSizes::fixed(block)
                                                    : BlockSizes::random(5));
            for (int r = 0; r < layout.receivers; ++r)
            {
                const double err = errorDb(out[r], expected[r], 0, static_cast<std::size_t>(total));
                INFO(layout.sources << "x" << layout.receivers << ", receiver " << r << ", block "
                                    << block << ", error " << err << " dB");
                CHECK(err <= -80.0);
            }
        }
    }
}

TEST_CASE("Zero latency: an impulse returns the impulse response from its first sample",
          "[convolution]")
{
    const int length = 48000;
    const auto h = makeImpulseResponse(length, 9);
    const std::int64_t second = 70037; // later impulse, not aligned to any FFT block
    for (const int block : { 1, 64, 333, 8192 })
    {
        Convolver conv;
        REQUIRE(conv.prepare({ 48000.0, 1, 1, 1.0 }));
        REQUIRE(conv.submit(conv.makeKernels(makeSet(48000.0, h))));
        Channels in { std::vector<float>(130000, 0.0f) };
        in[0][0] = 1.0f;
        in[0][second] = 1.0f;
        const auto out = runConvolver(conv, in, 1, BlockSizes::fixed(block));

        std::vector<double> expected(out[0].size(), 0.0);
        for (int n = 0; n < length; ++n)
        {
            expected[n] += h[n];
            expected[second + n] += h[n];
        }
        INFO("block " << block);
        CHECK(std::abs(out[0][0] - h[0]) <= 1e-6);
        CHECK(std::abs(out[0][second - 1]) <= 1e-6);
        CHECK(std::abs(out[0][second] - h[0]) <= 1e-6);
        CHECK(errorDb(out[0], expected, 0, length) <= -80.0);
        CHECK(errorDb(out[0], expected, second, second + length) <= -80.0);
    }
}

TEST_CASE("Crossfade switches linearly to new impulse responses within 25 ms", "[convolution]")
{
    checkCrossfade(48000.0, 5000, 0.25, 333);
}

TEST_CASE("Crossfade with the largest FFT stage waits for its warm-up", "[convolution]")
{
    checkCrossfade(96000.0, 40000, 1.0, 512);
}

TEST_CASE("Crossfade between identical impulse responses keeps the level", "[convolution]")
{
    const double rate = 48000.0;
    const auto h = makeImpulseResponse(5000, 21);
    Convolver conv;
    REQUIRE(conv.prepare({ rate, 1, 1, 0.25 }));
    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h))));
    NoiseStream stream(conv, 6);
    stream.run(25000, 256);
    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h))));
    REQUIRE(stream.runUntil([&] { return fadeFinished(conv); }, 256, 40000));
    stream.run(2000, 256);

    const std::int64_t start = conv.crossfadeStart();
    const int fade = conv.crossfadeLength();
    const int quarter = fade / 4;
    for (int q = 0; q < 4; ++q)
    {
        double outEnergy = 0.0, refEnergy = 0.0;
        for (std::int64_t n = start + q * quarter; n < start + (q + 1) * quarter; ++n)
        {
            outEnergy += static_cast<double>(stream.output[n]) * stream.output[n];
            const double y = stream.reference(h, n);
            refEnergy += y * y;
        }
        const double levelDb = 10.0 * std::log10(outEnergy / refEnergy);
        INFO("quarter " << q << " of the crossfade: level " << levelDb << " dB");
        CHECK(std::abs(levelDb) <= 0.01);
    }
    CHECK(stream.errorDb(20000, stream.position(),
                         [&](std::int64_t n) { return stream.reference(h, n); })
          <= -80.0);
}

TEST_CASE("A set submitted during a crossfade waits until the crossfade has ended", "[convolution]")
{
    const double rate = 48000.0;
    const auto h1 = makeImpulseResponse(5000, 31);
    const auto h2 = makeImpulseResponse(5000, 32);
    const auto h3 = makeImpulseResponse(5000, 33);
    Convolver conv;
    REQUIRE(conv.prepare({ rate, 1, 1, 0.25 }));
    const int fade = conv.crossfadeLength();
    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h1))));
    NoiseStream stream(conv, 7);
    stream.run(20000, 64);

    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h2))));
    REQUIRE(stream.runUntil([&] { return conv.phase() == ConvolverPhase::Crossfading; }, 64,
                            Convolver::kMaxWarmUpSamples + 128));
    const std::int64_t start2 = conv.crossfadeStart();
    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h3)))); // waits for the end of this fade
    REQUIRE(stream.runUntil([&] { return conv.crossfadeStart() > start2 && fadeFinished(conv); },
                            64, Convolver::kMaxWarmUpSamples + 3 * fade));
    stream.run(4000, 64);
    const std::int64_t start3 = conv.crossfadeStart();
    INFO("second crossfade " << start2 << ", third crossfade " << start3);

    const auto y = [&](const std::vector<float>& h)
    { return [&stream, &h](std::int64_t n) { return stream.reference(h, n); }; };
    const auto mix = [&](const std::vector<float>& a, const std::vector<float>& b,
                         std::int64_t start)
    {
        return [&stream, &a, &b, start, fade](std::int64_t n)
        {
            const double w = static_cast<double>(n - start) / fade;
            return (1.0 - w) * stream.reference(a, n) + w * stream.reference(b, n);
        };
    };
    CHECK(start3 >= start2 + fade);
    CHECK(stream.errorDb(start2, start2 + fade, mix(h1, h2, start2)) <= -80.0);
    CHECK(stream.errorDb(start2 + fade, start3, y(h2)) <= -80.0);
    CHECK(stream.errorDb(start3, start3 + fade, mix(h2, h3, start3)) <= -80.0);
    CHECK(stream.errorDb(start3 + fade, stream.position(), y(h3)) <= -80.0);
}

TEST_CASE("The first set fades in when input is already running", "[convolution]")
{
    const double rate = 44100.0;
    const auto h = makeImpulseResponse(3000, 41);
    Convolver conv;
    REQUIRE(conv.prepare({ rate, 1, 1, 0.5 }));
    NoiseStream stream(conv, 8);
    stream.run(5000, 128);
    const std::int64_t pickup = stream.position();
    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h))));
    REQUIRE(stream.runUntil([&] { return fadeFinished(conv); }, 128, 40000));
    stream.run(3000, 128);

    const std::int64_t start = conv.crossfadeStart();
    const int fade = conv.crossfadeLength();
    CHECK(start >= pickup);
    CHECK(stream.errorDb(0, start, [](std::int64_t) { return 0.0; }) == -300.0); // silence
    CHECK(stream.errorDb(start, start + fade,
                         [&](std::int64_t n)
                         { return static_cast<double>(n - start) / fade * stream.reference(h, n); })
          <= -80.0);
    CHECK(stream.errorDb(start + fade, stream.position(),
                         [&](std::int64_t n) { return stream.reference(h, n); })
          <= -80.0);
}

TEST_CASE("Reset forgets the input history and finishes a crossfade at once", "[convolution]")
{
    const double rate = 48000.0;
    const int length = 3000;
    const auto h1 = makeImpulseResponse(length, 51);
    const auto h2 = makeImpulseResponse(length, 52);
    Convolver conv;
    REQUIRE(conv.prepare({ rate, 1, 1, 0.1 }));
    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h1))));

    const auto impulseResponseAfterReset = [&](const std::vector<float>& h)
    {
        conv.reset();
        CHECK(conv.position() == 0);
        CHECK(conv.phase() == ConvolverPhase::Idle);
        Channels in { std::vector<float>(length + 1000, 0.0f) };
        in[0][0] = 1.0f;
        const auto out = runConvolver(conv, in, 1, BlockSizes::fixed(100));
        std::vector<double> expected(in[0].size(), 0.0);
        std::copy(h.begin(), h.end(), expected.begin());
        CHECK(std::abs(out[0][0] - h[0]) <= 1e-6);
        CHECK(errorDb(out[0], expected, 0, expected.size()) <= -80.0);
    };

    NoiseStream stream(conv, 9);
    stream.run(10000, 256);
    impulseResponseAfterReset(h1);

    // Reset during a crossfade: the new set takes over at once.
    NoiseStream stream2(conv, 10);
    stream2.run(10000, 64);
    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h2))));
    REQUIRE(stream2.runUntil([&] { return conv.phase() == ConvolverPhase::Crossfading; }, 64,
                             Convolver::kMaxWarmUpSamples + 128));
    impulseResponseAfterReset(h2);
    CHECK(conv.crossfadeStart() == -1);

    // An empty set (length 0) fades to silence.
    ImpulseResponseSet empty;
    empty.sampleRate = rate;
    empty.resize(1, 1, 0);
    NoiseStream stream3(conv, 11);
    stream3.run(5000, 64);
    REQUIRE(conv.submit(conv.makeKernels(empty)));
    REQUIRE(stream3.runUntil([&] { return fadeFinished(conv); }, 64, 40000));
    const std::int64_t silentFrom = stream3.position();
    stream3.run(3000, 64);
    CHECK(stream3.errorDb(silentFrom, stream3.position(), [](std::int64_t) { return 0.0; })
          == -300.0);
}

TEST_CASE("Invalid limits and foreign or mismatched kernel sets are rejected", "[convolution]")
{
    const int base = KernelSet::liveCount();
    Convolver conv;
    CHECK_FALSE(conv.isPrepared());
    CHECK(conv.makeKernels(makeSet(48000.0, 1, 2, 100, 1)) == nullptr); // not prepared

    CHECK_FALSE(conv.prepare({ 8000.0, 2, 1, 1.0 }));
    CHECK_FALSE(conv.prepare({ 200000.0, 2, 1, 1.0 }));
    CHECK_FALSE(conv.prepare({ 48000.0, 0, 1, 1.0 }));
    CHECK_FALSE(conv.prepare({ 48000.0, 2, kMaxReceivers + 1, 1.0 }));
    CHECK_FALSE(conv.prepare({ 48000.0, 2, 1, 0.0 }));
    CHECK_FALSE(conv.prepare({ 48000.0, 2, 1, kMaxIrSeconds + 0.5 }));
    CHECK_FALSE(conv.isPrepared());

    REQUIRE(conv.prepare({ 48000.0, 2, 1, 0.5 }));
    CHECK(conv.isPrepared());
    CHECK(conv.maxIrLength() == 24000);
    CHECK(conv.makeKernels(makeSet(48000.0, 1, 1, 100, 1)) == nullptr);   // 1 source, needs 2
    CHECK(conv.makeKernels(makeSet(48000.0, 2, 2, 100, 1)) == nullptr);   // 2 receivers, needs 1
    CHECK(conv.makeKernels(makeSet(44100.0, 1, 2, 100, 1)) == nullptr);   // other sample rate
    CHECK(conv.makeKernels(makeSet(48000.0, 1, 2, 24001, 1)) == nullptr); // too long
    ImpulseResponseSet broken = makeSet(48000.0, 1, 2, 100, 1);
    broken.data.resize(150); // fewer samples than numPaths() * length
    CHECK(conv.makeKernels(broken) == nullptr);
    CHECK_FALSE(conv.submit(nullptr));

    auto fits = conv.makeKernels(makeSet(48000.0, 1, 2, 24000, 1));
    REQUIRE(fits != nullptr);
    CHECK(fits->numSources() == 2);
    CHECK(fits->numReceivers() == 1);
    CHECK(fits->length() == 24000);
    CHECK(fits->sampleRate() == 48000.0);
    CHECK(fits->memoryBytes() >= 2u * 24000u * sizeof(float));

    Convolver other;
    REQUIRE(other.prepare({ 48000.0, 2, 1, 0.5 }));
    CHECK_FALSE(other.submit(conv.makeKernels(makeSet(48000.0, 1, 2, 100, 1)))); // foreign set
    auto stale = conv.makeKernels(makeSet(48000.0, 1, 2, 100, 1));
    REQUIRE(stale != nullptr);
    REQUIRE(conv.prepare({ 48000.0, 2, 1, 0.5 }));
    CHECK_FALSE(conv.submit(std::move(stale))); // made before the last prepare()

    CHECK(KernelSet::liveCount() == base + 1); // only `fits`; rejected sets were freed
    fits.reset();
    CHECK(KernelSet::liveCount() == base);
}

TEST_CASE("Each Convolver counts its own live kernel sets; kernelSetBytes predicts their size",
          "[convolution]")
{
    // Phase-1 P09 (review R1-W4): the engine bounds its memory with these two numbers.
    auto conv = std::make_unique<Convolver>();
    Convolver other;
    REQUIRE(conv->prepare({ 48000.0, 1, 1, 1.0 }));
    REQUIRE(other.prepare({ 48000.0, 1, 1, 1.0 }));
    CHECK(conv->liveKernelSets() == 0);

    for (const int length : { 0, 1, 128, 129, 300, 5000, 48000 })
    {
        INFO("length " << length);
        const auto set = conv->makeKernels(makeSet(48000.0, 1, 1, length, 3));
        REQUIRE(set != nullptr);
        CHECK(set->memoryBytes() == Convolver::kernelSetBytes(1, length));
        CHECK(conv->liveKernelSets() == 1);
    }
    CHECK(Convolver::kernelSetBytes(6, 48000) == 6 * Convolver::kernelSetBytes(1, 48000));
    CHECK(Convolver::kernelSetBytes(0, 48000) == 0);
    CHECK(conv->liveKernelSets() == 0);

    // Held, pending, playing and retired sets all count; the other Convolver is unaffected.
    auto first = conv->makeKernels(makeSet(48000.0, 1, 1, 300, 4));
    auto second = conv->makeKernels(makeSet(48000.0, 1, 1, 300, 5));
    CHECK(conv->liveKernelSets() == 2);
    CHECK(other.liveKernelSets() == 0);
    REQUIRE(conv->submit(std::move(first)));
    NoiseStream stream(*conv, 9);
    stream.run(256, 64); // picks up the first set
    CHECK(conv->liveKernelSets() == 2);
    REQUIRE(conv->submit(std::move(second)));
    REQUIRE(stream.runUntil([&] { return fadeFinished(*conv); }, 64, 40000));
    stream.run(64, 64);
    CHECK(conv->liveKernelSets() == 2); // the first set waits in the retire queue
    CHECK(conv->collectRetired() == 1);
    CHECK(conv->liveKernelSets() == 1);

    // A set that outlives its Convolver keeps a valid counter.
    auto orphan = conv->makeKernels(makeSet(48000.0, 1, 1, 300, 6));
    REQUIRE(orphan != nullptr);
    conv.reset();
    orphan.reset();
    CHECK(other.liveKernelSets() == 0);
}

TEST_CASE("Allocation counter detects an allocation in the measuring window", "[convolution]")
{
    std::size_t allocations = 0, deallocations = 0;
    {
        test::ScopedAllocationCounter counter;
        float* volatile p = new float[64];
        p[0] = 1.0f;
        delete[] p;
        allocations = counter.allocations();
        deallocations = counter.deallocations();
    }
    CHECK(allocations == 1);
    CHECK(deallocations == 1);
}

TEST_CASE("The audio thread neither allocates nor frees", "[convolution]")
{
    const double rate = 48000.0;
    Convolver conv;
    REQUIRE(conv.prepare({ rate, 2, 2, 1.0 }));
    const auto setA = makeSet(rate, 2, 2, 30000, 61);
    const auto setB = makeSet(rate, 2, 2, 500, 62);
    ImpulseResponseSet empty;
    empty.sampleRate = rate;
    empty.resize(2, 2, 0);

    constexpr int kMaxBlock = 8192;
    std::vector<float> inData(2 * kMaxBlock), outData(2 * kMaxBlock);
    const float* in[2] = { inData.data(), inData.data() + kMaxBlock };
    float* out[2] = { outData.data(), outData.data() + kMaxBlock };
    const int pattern[] = { 1, 64, 333, 8192, 5, 512, 2048 };
    std::int64_t inputIndex = 0, lastStart = -1;
    std::size_t allocations = 0, deallocations = 0;
    int crossfades = 0;
    double energy = 0.0;

    // Everything inside runs on this (audio) thread under the allocation counter. submit() and
    // collectRetired() stay outside: they belong to the producer and may free.
    const auto processFor = [&](int samples, bool resetInCrossfade)
    {
        test::ScopedAllocationCounter counter;
        int k = 0;
        for (int done = 0; done < samples;)
        {
            const int n = std::min(pattern[k++ % 7], samples - done);
            for (int s = 0; s < 2; ++s)
                for (int i = 0; i < n; ++i)
                    inData[s * kMaxBlock + i] = noiseAt(70 + s, inputIndex + i);
            conv.process(in, out, n);
            for (int r = 0; r < 2; ++r)
                for (int i = 0; i < n; ++i)
                    energy += static_cast<double>(out[r][i]) * out[r][i];
            if (conv.crossfadeStart() != lastStart)
            {
                lastStart = conv.crossfadeStart();
                crossfades += lastStart >= 0 ? 1 : 0;
            }
            if (resetInCrossfade && conv.phase() == ConvolverPhase::Crossfading)
            {
                conv.reset();
                resetInCrossfade = false;
            }
            inputIndex += n;
            done += n;
        }
        allocations += counter.allocations();
        deallocations += counter.deallocations();
    };

    REQUIRE(conv.submit(conv.makeKernels(setA)));
    processFor(20000, false); // fresh pickup
    CHECK(energy > 0.0);
    REQUIRE(conv.submit(conv.makeKernels(setB)));
    processFor(60000, false); // warm-up, crossfade, retire
    for (int i = 0; i < 6; ++i) // no collectRetired(): the retire queue runs full
    {
        REQUIRE(conv.submit(conv.makeKernels(i % 2 == 0 ? setA : setB)));
        processFor(60000, false);
    }
    const int collected = conv.collectRetired();
    CHECK(collected >= 1);
    processFor(60000, false); // the held-back set is retired, the waiting set is taken
    REQUIRE(conv.submit(conv.makeKernels(empty)));
    processFor(60000, false);
    energy = 0.0;
    processFor(5000, false);
    CHECK(energy == 0.0); // the empty set is silent
    REQUIRE(conv.submit(conv.makeKernels(setA)));
    processFor(60000, true); // reset() in the middle of a crossfade

    INFO("crossfades " << crossfades << ", collected " << collected);
    CHECK(crossfades >= 5);
    CHECK(allocations == 0);
    CHECK(deallocations == 0);
}

TEST_CASE("Kernel handover survives 10000 submits during processing", "[convolution]")
{
    const int base = KernelSet::liveCount();
    const double rate = 48000.0;
    const auto irA = makeImpulseResponse(300, 81);
    const auto irB = makeImpulseResponse(300, 82);
    const auto setA = makeSet(rate, irA);
    const auto setB = makeSet(rate, irB);
    const std::uint64_t seed = 12;

    std::atomic<bool> producerDone { false };
    std::atomic<int> rejected { 0 }, missing { 0 }, maxLive { 0 };
    std::size_t allocations = 0, deallocations = 0;
    int crossfades = 0;
    std::int64_t blocks = 0;
    {
        Convolver conv;
        REQUIRE(conv.prepare({ rate, 1, 1, 0.01 }));
        std::thread producer(
            [&]
            {
                for (int i = 0; i < 10000; ++i)
                {
                    auto kernels = conv.makeKernels(i % 2 == 0 ? setA : setB);
                    if (kernels == nullptr)
                        ++missing;
                    else if (!conv.submit(std::move(kernels)))
                        ++rejected;
                    conv.collectRetired();
                    const int live = KernelSet::liveCount() - base;
                    int seen = maxLive.load();
                    while (live > seen && !maxLive.compare_exchange_weak(seen, live))
                    {
                    }
                }
                producerDone.store(true);
            });

        float inBuf[64], outBuf[64];
        const float* in[1] = { inBuf };
        float* out[1] = { outBuf };
        std::int64_t pos = 0, lastStart = -1;
        {
            test::ScopedAllocationCounter counter;
            while (!producerDone.load())
            {
                for (int i = 0; i < 64; ++i)
                    inBuf[i] = noiseAt(seed, pos + i);
                conv.process(in, out, 64);
                pos += 64;
                ++blocks;
                if (conv.crossfadeStart() != lastStart)
                {
                    lastStart = conv.crossfadeStart();
                    ++crossfades;
                }
            }
            allocations = counter.allocations();
            deallocations = counter.deallocations();
        }
        producer.join();

        // The last submitted set (irB) must take over and play correctly.
        std::vector<float> tail;
        for (int b = 0; b < 400; ++b)
        {
            for (int i = 0; i < 64; ++i)
                inBuf[i] = noiseAt(seed, pos + i);
            conv.process(in, out, 64);
            tail.insert(tail.end(), outBuf, outBuf + 64);
            pos += 64;
        }
        conv.collectRetired();
        CHECK(conv.phase() == ConvolverPhase::Idle);
        CHECK(KernelSet::liveCount() - base <= 2);

        double err = 0.0, ref = 0.0;
        const std::int64_t tailStart = pos - static_cast<std::int64_t>(tail.size());
        for (std::int64_t n = pos - 3000; n < pos; ++n)
        {
            double y = 0.0;
            for (int m = 0; m < 300; ++m)
                y += static_cast<double>(irB[m]) * noiseAt(seed, n - m);
            const double d = tail[n - tailStart] - y;
            err += d * d;
            ref += y * y;
        }
        CHECK(10.0 * std::log10(err / ref + 1e-300) <= -80.0);
    }
    INFO("audio blocks " << blocks << ", crossfades " << crossfades << ", max live sets "
                         << maxLive.load());
    CHECK(KernelSet::liveCount() == base);
    CHECK(rejected.load() == 0);
    CHECK(missing.load() == 0);
    CHECK(allocations == 0);
    CHECK(deallocations == 0);
    CHECK(crossfades >= 10);
    // pending + playing + incoming + held back + retire queue (4) + the set being made
    CHECK(maxLive.load() <= 9);
}
