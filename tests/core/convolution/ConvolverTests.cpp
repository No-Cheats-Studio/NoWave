// Zero-latency convolution (phase-1 plan, P03): equality with a double-precision direct
// convolution for all IR lengths, block sizes and sample rates, zero latency, the 25 ms crossfade
// (linear weights, level-compensated since P5-06b), allocation freedom of the audio thread and the
// lock-free kernel handover under
// stress. Phase-3 plan, P3-03: sparse kernel sets ([sparse]: only non-zero paths are stored) and
// the tag per set ([serial]: audibleTag()). P3-08b: sources with an input ([inputs]: delay lines
// only for them, the measured memory, setActiveInputs()). All tests use only the public interface
// (Convolver, KernelSet).

#include <nowave/ImpulseResponseSet.h>
#include <nowave/convolution/Convolver.h>

#include "support/AllocationCounter.h"
#include "support/ProcessMemory.h"

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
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

using Signal = std::function<double(std::int64_t)>;

// Expected output of a crossfade from y1 to y2 over [start, start + fade) (P5-06b), computed
// independently in double: the linear mix (1 - w) y1 + w y2, scaled by
// sqrt(((1 - w) P1 + w P2) / power of the linear mix) with P1, P2 and the cross power summed
// since the start, the gain within [1, Convolver::kMaxCrossfadeGain] (1 for silence).
// Index n - start.
std::vector<double> crossfadeReference(const Signal& y1, const Signal& y2, std::int64_t start, int fade)
{
    std::vector<double> out(static_cast<std::size_t>(fade));
    double p1 = 0.0, p2 = 0.0, cross = 0.0;
    for (int i = 0; i < fade; ++i)
    {
        const double a = y1(start + i);
        const double b = y2(start + i);
        p1 += a * a;
        p2 += b * b;
        cross += a * b;
        const double w = static_cast<double>(i) / fade;
        const double line = (1.0 - w) * p1 + w * p2;
        const double mixed = (1.0 - w) * (1.0 - w) * p1 + w * w * p2 + 2.0 * w * (1.0 - w) * cross;
        const double gain = mixed > 0.0 && line > mixed
                                ? std::min(std::sqrt(line / mixed), Convolver::kMaxCrossfadeGain)
                                : 1.0;
        out[static_cast<std::size_t>(i)] = gain * ((1.0 - w) * a + w * b);
    }
    return out;
}

// The crossfadeReference() as a signal over [start, start + fade).
Signal crossfadeSignal(const Signal& y1, const Signal& y2, std::int64_t start, int fade)
{
    auto values = std::make_shared<std::vector<double>>(crossfadeReference(y1, y2, start, fade));
    return [values, start](std::int64_t n) { return (*values)[static_cast<std::size_t>(n - start)]; };
}

// Old IR h1 plays, h2 is submitted at the current position; checks the warm-up bound, h1 before
// the crossfade, the compensated mix of y1 and y2 during it (crossfadeReference()) and h2 after it.
// expectedFade: the crossfade length in samples; crossfadeSeconds 0 keeps the default limits.
void checkCrossfade(double rate, int irLength, double maxIrSeconds, int block, int expectedFade,
                    double crossfadeSeconds = 0.0)
{
    const auto h1 = makeImpulseResponse(irLength, 11);
    const auto h2 = makeImpulseResponse(irLength, 12);
    Convolver conv;
    ConvolverLimits limits { rate, 1, 1, maxIrSeconds };
    if (crossfadeSeconds > 0.0)
        limits.crossfadeSeconds = crossfadeSeconds;
    REQUIRE(conv.prepare(limits));
    const int fade = conv.crossfadeLength();
    REQUIRE(fade == expectedFade);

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
    CHECK(stream.errorDb(std::max<std::int64_t>(0, start - 2000), start, y1) <= -80.0);
    CHECK(stream.errorDb(start, start + fade, crossfadeSignal(y1, y2, start, fade)) <= -80.0);
    CHECK(stream.errorDb(start + fade, start + fade + 3000, y2) <= -80.0);
}

// (receiver, source) of a path.
struct PathIndex
{
    int receiver, source;
};

// receivers x sources set in which only `paths` carry an impulse response (all others stay zero).
ImpulseResponseSet makeSparseSet(double rate, int receivers, int sources, int length,
                                 const std::vector<PathIndex>& paths, std::uint64_t seed)
{
    ImpulseResponseSet set;
    set.sampleRate = rate;
    set.resize(receivers, sources, length);
    for (const auto& p : paths)
    {
        const auto h = makeImpulseResponse(length, seed + 100u * p.receiver + p.source);
        std::copy(h.begin(), h.end(), set.path(p.receiver, p.source));
    }
    return set;
}

// Largest |actual - expected| over the whole signal and the peak |expected|.
struct Deviation
{
    double maxError = 0.0;
    double peak = 0.0;
};

Deviation deviation(const std::vector<float>& actual, const std::vector<double>& expected)
{
    Deviation d;
    for (std::size_t n = 0; n < expected.size(); ++n)
    {
        d.maxError = std::max(d.maxError, std::abs(actual[n] - expected[n]));
        d.peak = std::max(d.peak, std::abs(expected[n]));
    }
    return d;
}

// Feeds counter-based noise to every source of a convolver block by block and records the input
// and the output of every receiver (the multichannel NoiseStream).
class MultiNoiseStream
{
public:
    MultiNoiseStream(Convolver& conv, int sources, int receivers, std::uint64_t seed)
        : input(static_cast<std::size_t>(sources)), output(static_cast<std::size_t>(receivers)),
          conv_(conv), seed_(seed)
    {
    }

    void run(int samples, int block)
    {
        for (int done = 0; done < samples;)
        {
            const int n = std::min(block, samples - done);
            step(n);
            done += n;
        }
    }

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

    std::int64_t position() const noexcept { return static_cast<std::int64_t>(output[0].size()); }

    /** Double-precision output of receiver r at sample n for the impulse responses irs. */
    double reference(const ImpulseResponseSet& irs, int r, std::int64_t n) const
    {
        double acc = 0.0;
        const std::int64_t mEnd = std::min<std::int64_t>(irs.length, n + 1);
        for (int s = 0; s < irs.numSources; ++s)
        {
            const float* h = irs.path(r, s);
            const float* x = input[static_cast<std::size_t>(s)].data();
            for (std::int64_t m = 0; m < mEnd; ++m)
                acc += static_cast<double>(h[m]) * x[n - m];
        }
        return acc;
    }

    double errorDb(int r, std::int64_t begin, std::int64_t end,
                   const std::function<double(std::int64_t)>& expected) const
    {
        double err = 0.0, ref = 0.0;
        for (std::int64_t n = begin; n < end; ++n)
        {
            const double e = expected(n);
            const double d = output[static_cast<std::size_t>(r)][n] - e;
            err += d * d;
            ref += e * e;
        }
        if (ref == 0.0)
            return err == 0.0 ? -300.0 : 300.0;
        return 10.0 * std::log10(err / ref + 1e-300);
    }

    std::vector<std::vector<float>> input;
    std::vector<std::vector<float>> output;

private:
    void step(int n)
    {
        const std::size_t start = output[0].size();
        std::vector<const float*> in(input.size());
        std::vector<float*> out(output.size());
        for (std::size_t s = 0; s < input.size(); ++s)
        {
            for (int i = 0; i < n; ++i)
                input[s].push_back(noiseAt(seed_ + s, static_cast<std::int64_t>(start) + i));
            in[s] = input[s].data() + start;
        }
        for (std::size_t r = 0; r < output.size(); ++r)
        {
            output[r].resize(start + n);
            out[r] = output[r].data() + start;
        }
        conv_.process(in.data(), out.data(), n);
    }

    Convolver& conv_;
    std::uint64_t seed_;
};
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

TEST_CASE("Crossfade switches to new impulse responses within 25 ms (linear weights, level-compensated)",
          "[convolution]")
{
    checkCrossfade(48000.0, 5000, 0.25, 333, 1200); // 25 ms by default
}

TEST_CASE("Crossfade with the largest FFT stage waits for its warm-up", "[convolution]")
{
    checkCrossfade(96000.0, 40000, 1.0, 512, 2400);
}

// P5-06d: the JUCE adapter blends its input routing along with the kernel switch and needs 200 ms.
TEST_CASE("Crossfade length follows ConvolverLimits::crossfadeSeconds (P5-06d)", "[convolution]")
{
    checkCrossfade(48000.0, 5000, 0.25, 333, 9600, 0.2);
    checkCrossfade(44100.0, 3000, 0.25, 1000, 44100, 1.0); // the longest

    const auto lengthFor = [](double rate, double seconds)
    {
        Convolver conv;
        ConvolverLimits limits { rate, 1, 1, 0.1 };
        limits.crossfadeSeconds = seconds;
        return conv.prepare(limits) ? conv.crossfadeLength() : -1;
    };
    CHECK(lengthFor(96000.0, 0.2) == 19200);
    CHECK(lengthFor(48000.0, 1e-6) == 1); // at least one sample
    CHECK(lengthFor(48000.0, 0.0) == -1);
    CHECK(lengthFor(48000.0, -0.025) == -1);
    CHECK(lengthFor(48000.0, std::nan("")) == -1);
    CHECK(lengthFor(48000.0, 1.5) == -1);
    CHECK(lengthFor(48000.0, HUGE_VAL) == -1);
}

// P5-06d: a caller that maps the receivers differently for the old and the new set (the JUCE
// adapter) reads the two sets apart and crossfades after its mapping. Two convolvers with the same
// sets, input and host blocks (random sizes 1..8192, so crossfades end inside a block): one mixes,
// one splits. Before and after the crossfade the split output is the mixed one and the incoming
// channels are silent with weight kNoCrossfade; during it out is the old set, incoming the new one,
// the weight rises linearly from 0, and CrossfadeLaw on the pair gives the mixed output. A reset()
// in the middle of a crossfade ends it at once also for the split output.
TEST_CASE("Split output: playing set, incoming set and weight; CrossfadeLaw on them equals process() (P5-06d)",
          "[convolution]")
{
    const double rate = 48000.0;
    constexpr int kSources = 2, kReceivers = 2, kLength = 1000;
    const auto setA = makeSet(rate, kReceivers, kSources, kLength, 91);
    const auto setB = makeSet(rate, kReceivers, kSources, kLength, 92);
    ConvolverLimits limits { rate, kSources, kReceivers, 0.1 };
    limits.crossfadeSeconds = 0.1;
    Convolver mixed, split;
    REQUIRE(mixed.prepare(limits));
    REQUIRE(split.prepare(limits));
    const int fade = split.crossfadeLength();
    REQUIRE(fade == 4800);

    constexpr int kTotal = 30000;
    Channels in(kSources, std::vector<float>(kTotal));
    for (int s = 0; s < kSources; ++s)
        for (int n = 0; n < kTotal; ++n)
            in[s][n] = noiseAt(95 + s, n);
    Channels outMixed(kReceivers, std::vector<float>(kTotal)), outSplit = outMixed, incoming = outMixed;
    std::vector<float> weight(kTotal, 0.5f);
    BlockSizes sizes = BlockSizes::random(96);
    std::int64_t pos = 0;
    const auto run = [&](std::int64_t until)
    {
        while (pos < until)
        {
            const int n = static_cast<int>(std::min<std::int64_t>(sizes.next(), until - pos));
            const float* ip[kSources] = { in[0].data() + pos, in[1].data() + pos };
            float* om[kReceivers] = { outMixed[0].data() + pos, outMixed[1].data() + pos };
            float* os[kReceivers] = { outSplit[0].data() + pos, outSplit[1].data() + pos };
            float* inc[kReceivers] = { incoming[0].data() + pos, incoming[1].data() + pos };
            mixed.process(ip, om, n);
            split.process(ip, os, n, ConvolverSwitchOutput { inc, weight.data() + pos });
            pos += n;
        }
    };

    REQUIRE(mixed.submit(mixed.makeKernels(setA)));
    REQUIRE(split.submit(split.makeKernels(setA)));
    run(8000);
    REQUIRE(mixed.submit(mixed.makeKernels(setB)));
    REQUIRE(split.submit(split.makeKernels(setB)));
    run(22000);
    REQUIRE(fadeFinished(split));
    const std::int64_t start = split.crossfadeStart();
    REQUIRE(mixed.crossfadeStart() == start);
    REQUIRE(start + fade <= 20000);
    INFO("crossfade " << start << " .. " << start + fade);

    const auto refA = directConvolution(setA, in);
    const auto refB = directConvolution(setB, in);
    const auto window = [](const std::vector<double>& y, std::int64_t from, std::int64_t to)
    { return std::vector<double>(y.begin() + from, y.begin() + to); };
    const auto part = [](const std::vector<float>& x, std::int64_t from, std::int64_t to)
    { return std::vector<float>(x.begin() + from, x.begin() + to); };
    std::size_t outsideMismatches = 0, outsideNotSilent = 0, weightOff = 0;
    for (std::int64_t n = 0; n < 22000; ++n)
    {
        const bool fading = n >= start && n < start + fade;
        const float w = static_cast<float>(n - start) / static_cast<float>(fade);
        if (fading ? std::abs(weight[n] - w) > 1e-6f : weight[n] != ConvolverSwitchOutput::kNoCrossfade)
            ++weightOff;
        if (!fading)
            for (int r = 0; r < kReceivers; ++r)
            {
                outsideMismatches += outSplit[r][n] != outMixed[r][n] ? 1u : 0u;
                outsideNotSilent += incoming[r][n] != 0.0f ? 1u : 0u;
            }
    }
    CHECK(weightOff == 0);
    CHECK(outsideMismatches == 0);
    CHECK(outsideNotSilent == 0);
    for (int r = 0; r < kReceivers; ++r)
    {
        INFO("receiver " << r);
        const std::size_t a = static_cast<std::size_t>(start), b = static_cast<std::size_t>(start + fade);
        CHECK(errorDb(part(outSplit[r], start, start + fade), window(refA[r], start, start + fade), 0, b - a)
              <= -80.0);
        CHECK(errorDb(part(incoming[r], start, start + fade), window(refB[r], start, start + fade), 0, b - a)
              <= -80.0);
        CrossfadeLaw law;
        std::vector<float> remixed(b - a);
        for (std::size_t i = 0; i < b - a; ++i)
            remixed[i] = law.next(weight[a + i], outSplit[r][a + i], incoming[r][a + i]);
        std::vector<double> expected(outMixed[r].begin() + start, outMixed[r].begin() + start + fade);
        CHECK(errorDb(remixed, expected, 0, b - a) <= -120.0);
        CHECK(errorDb(outSplit[r], refB[r], b, 22000) <= -80.0);
    }

    // reset() in the middle of the next crossfade: no crossfade any more, the new set plays.
    REQUIRE(split.submit(split.makeKernels(setA)));
    while (split.phase() != ConvolverPhase::Crossfading && pos < kTotal - 2000)
        run(pos + 64);
    REQUIRE(split.phase() == ConvolverPhase::Crossfading);
    split.reset();
    const std::int64_t afterReset = pos;
    run(afterReset + 1500);
    std::size_t notSilent = 0, weightAfterReset = 0;
    for (std::int64_t n = afterReset; n < pos; ++n)
    {
        weightAfterReset += weight[n] != ConvolverSwitchOutput::kNoCrossfade ? 1u : 0u;
        for (int r = 0; r < kReceivers; ++r)
            notSilent += incoming[r][n] != 0.0f ? 1u : 0u;
    }
    CHECK(split.phase() == ConvolverPhase::Idle);
    CHECK(weightAfterReset == 0);
    CHECK(notSilent == 0);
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

// P5-06b (R4a L3): the linear mix of two uncorrelated outputs sinks by 3 dB in the middle of the
// crossfade. With the level compensation no 5-ms window falls more than 1 dB below the lower or
// rises more than 1 dB above the higher of the two levels in that window (the R2-5a criterion).
TEST_CASE("Crossfade between uncorrelated impulse responses keeps the level (P5-06b)", "[convolution]")
{
    for (const double rate : { 44100.0, 48000.0, 96000.0 })
    {
        const int length = static_cast<int>(rate / 10.0);
        const auto h1 = makeImpulseResponse(length, 71); // independent tails: correlation ~ 0.004
        const auto h2 = makeImpulseResponse(length, 72);
        Convolver conv;
        REQUIRE(conv.prepare({ rate, 1, 1, 0.25 }));
        REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h1))));
        NoiseStream stream(conv, 9);
        stream.run(length + 5000, 256);
        REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h2))));
        REQUIRE(stream.runUntil([&] { return fadeFinished(conv); }, 256, Convolver::kMaxWarmUpSamples + 4096));
        stream.run(1000, 256);

        const std::int64_t start = conv.crossfadeStart();
        const int fade = conv.crossfadeLength();
        const int window = static_cast<int>(std::lround(0.005 * rate));
        double lowest = 0.0, highest = -100.0;
        for (std::int64_t from = start; from + window <= start + fade; from += window)
        {
            double out = 0.0, p1 = 0.0, p2 = 0.0;
            for (std::int64_t n = from; n < from + window; ++n)
            {
                const double a = stream.reference(h1, n);
                const double b = stream.reference(h2, n);
                out += static_cast<double>(stream.output[n]) * stream.output[n];
                p1 += a * a;
                p2 += b * b;
            }
            lowest = std::min(lowest, 10.0 * std::log10(out / std::min(p1, p2)));
            highest = std::max(highest, 10.0 * std::log10(out / std::max(p1, p2)));
        }
        INFO(rate << " Hz: lowest window " << lowest << " dB below min, highest " << highest << " dB above max");
        CHECK(lowest >= -1.0);
        CHECK(highest <= 1.0);
        CHECK(stream.errorDb(start + fade, stream.position(), [&](std::int64_t n) { return stream.reference(h2, n); })
              <= -80.0);
    }
}

// P5-06b: outputs in opposite phase cancel in the middle of any crossfade; the compensation stays
// within its bound (gain 2) there instead of growing without limit (the reference has the bound;
// without it the output would keep the full old level through the middle), and never exceeds the
// old level.
TEST_CASE("Crossfade to the inverted impulse response keeps the gain bounded (P5-06b)", "[convolution]")
{
    const double rate = 48000.0;
    const auto h1 = makeImpulseResponse(3000, 81);
    auto h2 = h1;
    for (float& tap : h2)
        tap = -tap;
    Convolver conv;
    REQUIRE(conv.prepare({ rate, 1, 1, 0.25 }));
    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h1))));
    NoiseStream stream(conv, 10);
    stream.run(8000, 128);
    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h2))));
    REQUIRE(stream.runUntil([&] { return fadeFinished(conv); }, 128, Convolver::kMaxWarmUpSamples + 4096));
    stream.run(1000, 128);

    const std::int64_t start = conv.crossfadeStart();
    const int fade = conv.crossfadeLength();
    const auto y1 = [&](std::int64_t n) { return stream.reference(h1, n); };
    const auto y2 = [&](std::int64_t n) { return stream.reference(h2, n); };
    CHECK(stream.errorDb(start, start + fade, crossfadeSignal(y1, y2, start, fade)) <= -80.0);
    double peakRatio = 0.0; // |out| / |y1| = gain x |1 - 2w| = min(1, 2 |1 - 2w|)
    for (std::int64_t n = start; n < start + fade; ++n)
        if (std::abs(y1(n)) > 1e-3)
            peakRatio = std::max(peakRatio, std::abs(static_cast<double>(stream.output[n])) / std::abs(y1(n)));
    INFO("largest |out| / |old| during the crossfade: " << peakRatio);
    CHECK(peakRatio <= 1.0 + 1e-3);
    CHECK(stream.errorDb(start + fade, stream.position(), y2) <= -80.0);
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
                         std::int64_t start) { return crossfadeSignal(y(a), y(b), start, fade); };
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
    // Fade-in from silence: gain min(1 / sqrt(w), 2), the power rises along the line w x P.
    CHECK(stream.errorDb(start, start + fade,
                         crossfadeSignal([](std::int64_t) { return 0.0; },
                                         [&](std::int64_t n) { return stream.reference(h, n); }, start, fade))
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
    const auto setSparse = makeSparseSet(rate, 2, 2, 30000, { { 1, 0 } }, 63); // 1 of 4 paths
    ImpulseResponseSet empty;
    empty.sampleRate = rate;
    empty.resize(2, 2, 0);
    ImpulseResponseSet zeros; // length 500, no stored path
    zeros.sampleRate = rate;
    zeros.resize(2, 2, 500);

    constexpr int kMaxBlock = 8192;
    std::vector<float> inData(2 * kMaxBlock), outData(2 * kMaxBlock);
    const float* in[2] = { inData.data(), inData.data() + kMaxBlock };
    float* out[2] = { outData.data(), outData.data() + kMaxBlock };
    // Every other block with the split output (P5-06d), which must not allocate either.
    std::vector<float> incomingData(2 * kMaxBlock), weightData(kMaxBlock);
    float* incoming[2] = { incomingData.data(), incomingData.data() + kMaxBlock };
    const ConvolverSwitchOutput split { incoming, weightData.data() };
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
            if (k % 2 == 0)
                conv.process(in, out, n, split);
            else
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
        const ImpulseResponseSet& next = i % 3 == 0 ? setA : (i % 3 == 1 ? setSparse : setB);
        REQUIRE(conv.submit(conv.makeKernels(next), static_cast<std::uint64_t>(i + 1)));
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
    conv.collectRetired();
    REQUIRE(conv.submit(conv.makeKernels(setSparse), 7));
    processFor(60000, false);
    REQUIRE(conv.submit(conv.makeKernels(zeros), 8));
    processFor(60000, false);
    energy = 0.0;
    processFor(5000, false);
    CHECK(energy == 0.0); // the all-zero set is silent too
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
    int tagsBackwards = 0;
    std::uint64_t lastTag = 0;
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
                    else if (!conv.submit(std::move(kernels), static_cast<std::uint64_t>(i + 1)))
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
                const std::uint64_t tag = conv.audibleTag(); // newer sets carry larger tags
                tagsBackwards += tag < lastTag ? 1 : 0;
                lastTag = tag;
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
        CHECK(conv.audibleTag() == 10000); // tag of the last submitted set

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
    CHECK(tagsBackwards == 0);
    // pending + playing + incoming + held back + retire queue (4) + the set being made
    CHECK(maxLive.load() <= 9);
}

// ------------------------------------------------------------------ sparse kernel sets (P3-03)

TEST_CASE("A sparse set sounds like the dense convolution with its zero paths",
          "[convolution][sparse]")
{
    struct Case
    {
        const char* name;
        int sources, receivers, length;
        double rate;
        std::vector<PathIndex> paths;
    };
    std::vector<PathIndex> all16;
    for (int r = 0; r < 2; ++r)
        for (int s = 0; s < 8; ++s)
            all16.push_back({ r, s });
    const Case cases[] = {
        { "8x2, 2 paths", 8, 2, 12000, 48000.0, { { 0, 0 }, { 1, 5 } } },
        { "8x2, 16 paths", 8, 2, 12000, 48000.0, all16 },
        { "3x3, receiver 1 and source 2 empty", 3, 3, 6000, 44100.0,
          { { 0, 0 }, { 0, 1 }, { 2, 0 }, { 2, 1 } } },
        { "2x2, one path to the second receiver", 2, 2, 3000, 96000.0, { { 1, 0 } } },
    };
    double worst = 0.0;
    for (const auto& c : cases)
    {
        ImpulseResponseSet irs = makeSparseSet(c.rate, c.receivers, c.sources, c.length, c.paths, 17);
        if (c.sources == 3)
        {
            // Path (0, 1): one non-zero sample at the very end; path (2, 1): silent FIR head and
            // first stages, only the late part. Both are non-empty and must be stored.
            float* last = irs.path(0, 1);
            std::fill(last, last + c.length, 0.0f);
            last[c.length - 1] = 0.5f;
            float* late = irs.path(2, 1);
            std::fill(late, late + 2500, 0.0f);
        }
        const int inputLength = 8000;
        const int total = inputLength + c.length;
        Channels in;
        for (int s = 0; s < c.sources; ++s)
            in.push_back(makeInput(total, inputLength, false, 140 + s)); // every source is fed
        const auto expected = directConvolution(irs, in);

        Convolver conv;
        REQUIRE(conv.prepare({ c.rate, c.sources, c.receivers, 0.25 }));
        const auto kernels = conv.makeKernels(irs);
        REQUIRE(kernels != nullptr);
        INFO(c.name);
        // The count and the equality below with every source fed pin the path list down: a
        // missing listed path or a wrong one changes the output, an extra one the count.
        CHECK(kernels->storedPaths() == static_cast<int>(c.paths.size()));
        CHECK(kernels->memoryBytes()
              == Convolver::kernelSetBytes(static_cast<int>(c.paths.size()), c.length));

        for (const int block : { 333, 0 })
        {
            Convolver run;
            REQUIRE(run.prepare({ c.rate, c.sources, c.receivers, 0.25 }));
            REQUIRE(run.submit(run.makeKernels(irs)));
            const auto out = runConvolver(run, in, c.receivers,
                                          block > 0 ? BlockSizes::fixed(block)
                                                    : BlockSizes::random(19));
            for (int r = 0; r < c.receivers; ++r)
            {
                const Deviation d = deviation(out[r], expected[r]);
                INFO("block " << block << ", receiver " << r << ": max deviation " << d.maxError
                              << ", peak " << d.peak);
                if (d.peak == 0.0)
                    CHECK(d.maxError == 0.0); // receiver without paths: exact silence
                else
                {
                    CHECK(d.maxError <= 1e-6 * d.peak);
                    worst = std::max(worst, d.maxError / d.peak);
                }
            }
        }
    }
    WARN("worst max deviation / peak " << worst);

    // Sensitivity of the comparison (plan P3-03, Gegenprobe): a set whose path list misses one
    // path (built here by zeroing that path) fails the same criterion on that receiver.
    const auto irs = makeSparseSet(48000.0, 2, 8, 12000, cases[0].paths, 17);
    ImpulseResponseSet missing = irs;
    std::fill(missing.path(1, 5), missing.path(1, 5) + missing.length, 0.0f);
    Channels in;
    for (int s = 0; s < 8; ++s)
        in.push_back(makeInput(8000 + 12000, 8000, false, 140 + s));
    const auto expected = directConvolution(irs, in);
    Convolver conv;
    REQUIRE(conv.prepare({ 48000.0, 8, 2, 0.25 }));
    auto wrong = conv.makeKernels(missing);
    REQUIRE(wrong != nullptr);
    CHECK(wrong->storedPaths() == 1);
    REQUIRE(conv.submit(std::move(wrong)));
    const auto out = runConvolver(conv, in, 2, BlockSizes::fixed(333));
    const Deviation kept = deviation(out[0], expected[0]);
    const Deviation lost = deviation(out[1], expected[1]);
    CHECK(kept.maxError <= 1e-6 * kept.peak);
    CHECK(lost.maxError > 1e-1 * lost.peak);
}

TEST_CASE("Sparse sets hold memory only for their stored paths", "[convolution][sparse]")
{
    const double rate = 48000.0;
    const int length = 3 * 48000;
    CHECK(Convolver::kernelSetBytes(2, length) < Convolver::kernelSetBytes(16, length) / 4);

    Convolver conv;
    REQUIRE(conv.prepare({ rate, 8, 2, 3.0 }));
    const auto sparse =
        conv.makeKernels(makeSparseSet(rate, 2, 8, length, { { 0, 0 }, { 1, 1 } }, 3));
    const auto dense = conv.makeKernels(makeSet(rate, 2, 8, length, 4));
    REQUIRE(sparse != nullptr);
    REQUIRE(dense != nullptr);
    CHECK(sparse->storedPaths() == 2);
    CHECK(dense->storedPaths() == 16);
    CHECK(sparse->memoryBytes() == Convolver::kernelSetBytes(2, length));
    CHECK(dense->memoryBytes() == Convolver::kernelSetBytes(16, length));
    CHECK(sparse->memoryBytes() < dense->memoryBytes() / 4);

    // Exactly zero is empty (also -0.0f); any other value keeps the path, however small.
    ImpulseResponseSet negativeZero;
    negativeZero.sampleRate = rate;
    negativeZero.resize(2, 8, 1000);
    negativeZero.path(0, 3)[500] = -0.0f;
    const auto negativeZeroSet = conv.makeKernels(negativeZero);
    REQUIRE(negativeZeroSet != nullptr);
    CHECK(negativeZeroSet->storedPaths() == 0);
    ImpulseResponseSet tiny = negativeZero;
    tiny.path(1, 7)[999] = 1e-30f;
    const auto tinySet = conv.makeKernels(tiny);
    REQUIRE(tinySet != nullptr);
    CHECK(tinySet->storedPaths() == 1);

    ImpulseResponseSet zeros;
    zeros.sampleRate = rate;
    zeros.resize(2, 8, 5000);
    const auto zeroSet = conv.makeKernels(zeros);
    REQUIRE(zeroSet != nullptr);
    CHECK(zeroSet->storedPaths() == 0);
    CHECK(zeroSet->memoryBytes() == 0);
    CHECK(Convolver::kernelSetBytes(3, 0) == 0);
}

TEST_CASE("An all-zero set fades to silence after its warm-up", "[convolution][sparse]")
{
    const double rate = 48000.0;
    Convolver conv;
    REQUIRE(conv.prepare({ rate, 1, 1, 0.5 }));
    const int fade = conv.crossfadeLength();
    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, makeImpulseResponse(20000, 23)))));
    NoiseStream stream(conv, 24);
    stream.run(30000, 128);
    const auto zeros = makeSet(rate, std::vector<float>(20000, 0.0f)); // stores no path
    REQUIRE(conv.submit(conv.makeKernels(zeros), 5));
    REQUIRE(stream.runUntil([&] { return fadeFinished(conv); }, 128,
                            Convolver::kMaxWarmUpSamples + fade + 256));
    CHECK(conv.audibleTag() == 5);
    const std::int64_t silentFrom = stream.position();
    stream.run(3000, 128);
    CHECK(stream.errorDb(silentFrom, stream.position(), [](std::int64_t) { return 0.0; })
          == -300.0);
}

TEST_CASE("Switching from 2 to 16 paths and back crossfades without a jump",
          "[convolution][sparse]")
{
    const double rate = 48000.0;
    const int length = 2000;
    const int block = 333;
    const auto sparse = makeSparseSet(rate, 2, 8, length, { { 0, 0 }, { 1, 1 } }, 31);
    const auto dense = makeSet(rate, 2, 8, length, 32);
    Convolver conv;
    REQUIRE(conv.prepare({ rate, 8, 2, 0.1 }));
    const int fade = conv.crossfadeLength();

    REQUIRE(conv.submit(conv.makeKernels(sparse), 1));
    MultiNoiseStream stream(conv, 8, 2, 33);
    stream.run(6000, block);
    CHECK(conv.audibleTag() == 1);

    REQUIRE(conv.submit(conv.makeKernels(dense), 2));
    REQUIRE(stream.runUntil([&] { return fadeFinished(conv); }, block,
                            Convolver::kMaxWarmUpSamples + fade + 2 * block));
    const std::int64_t toDense = conv.crossfadeStart();
    CHECK(conv.audibleTag() == 2);
    stream.run(3000, block);

    REQUIRE(conv.submit(conv.makeKernels(sparse), 3));
    REQUIRE(stream.runUntil([&] { return conv.crossfadeStart() > toDense && fadeFinished(conv); },
                            block, Convolver::kMaxWarmUpSamples + fade + 2 * block));
    const std::int64_t toSparse = conv.crossfadeStart();
    CHECK(conv.audibleTag() == 3);
    stream.run(2000, block);

    for (int r = 0; r < 2; ++r)
    {
        const auto y = [&stream, r](const ImpulseResponseSet& irs)
        { return [&stream, &irs, r](std::int64_t n) { return stream.reference(irs, r, n); }; };
        const auto mix = [&y, fade](const ImpulseResponseSet& a, const ImpulseResponseSet& b,
                                    std::int64_t start) { return crossfadeSignal(y(a), y(b), start, fade); };
        INFO("receiver " << r << ", crossfades at " << toDense << " and " << toSparse);
        CHECK(stream.errorDb(r, toDense - 1000, toDense, y(sparse)) <= -80.0);
        CHECK(stream.errorDb(r, toDense, toDense + fade, mix(sparse, dense, toDense)) <= -80.0);
        CHECK(stream.errorDb(r, toDense + fade, toDense + fade + 1500, y(dense)) <= -80.0);
        CHECK(stream.errorDb(r, toSparse - 1000, toSparse, y(dense)) <= -80.0);
        CHECK(stream.errorDb(r, toSparse, toSparse + fade, mix(dense, sparse, toSparse)) <= -80.0);
        CHECK(stream.errorDb(r, toSparse + fade, stream.position(), y(sparse)) <= -80.0);
    }
}

// ------------------------------------------------------------------------ tag per set (P3-03)

TEST_CASE("audibleTag() changes exactly when the crossfade starts", "[convolution][serial]")
{
    const double rate = 48000.0;
    const auto h1 = makeImpulseResponse(3000, 91);
    const auto h2 = makeImpulseResponse(3000, 92);
    const auto h3 = makeImpulseResponse(3000, 93);
    Convolver conv;
    REQUIRE(conv.prepare({ rate, 1, 1, 0.1 }));
    CHECK(conv.audibleTag() == 0);
    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h1)), 7));
    CHECK(conv.audibleTag() == 0); // waiting is not audible
    NoiseStream stream(conv, 13);
    stream.run(1, 1);
    CHECK(conv.audibleTag() == 7); // no input history: takes over at once, without a crossfade
    CHECK(conv.crossfadeStart() == -1);
    stream.run(10000, 64);

    // Block 1: the tag changes in the very sample the crossfade starts; block 333: in the call
    // that contains the start. Never during the warm-up, not one call early or late.
    std::uint64_t tag = 7;
    for (const int block : { 1, 333 })
    {
        const std::uint64_t before = tag;
        tag += 2;
        const std::int64_t previousStart = conv.crossfadeStart();
        REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, block == 1 ? h2 : h3)), tag));
        bool warmedUp = false, jumped = false;
        int calls = 0;
        while (!(conv.crossfadeStart() != previousStart && conv.phase() == ConvolverPhase::Idle))
        {
            REQUIRE(++calls * block <= Convolver::kMaxWarmUpSamples + 2 * conv.crossfadeLength());
            stream.run(block, block);
            INFO("block " << block << ", position " << stream.position() << ", crossfade start "
                          << conv.crossfadeStart());
            if (conv.crossfadeStart() == previousStart)
            {
                CHECK(conv.audibleTag() == before);
                warmedUp = warmedUp || conv.phase() == ConvolverPhase::WarmingUp;
                continue;
            }
            CHECK(conv.audibleTag() == tag);
            if (!jumped)
            {
                jumped = true;
                CHECK(conv.crossfadeStart() >= stream.position() - block); // inside this call
                CHECK(conv.crossfadeStart() <= stream.position());
            }
        }
        CHECK(warmedUp);
        CHECK(jumped);
        CHECK(conv.audibleTag() == tag);
    }

    // reset() during a warm-up: the incoming set plays from then on, and its tag with it.
    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h1)), 21));
    stream.run(64, 64);
    REQUIRE(conv.phase() == ConvolverPhase::WarmingUp);
    CHECK(conv.audibleTag() == tag);
    conv.reset();
    CHECK(conv.phase() == ConvolverPhase::Idle);
    CHECK(conv.audibleTag() == 21);

    // prepare() drops every set.
    REQUIRE(conv.prepare({ rate, 1, 1, 0.1 }));
    CHECK(conv.audibleTag() == 0);

    // The first set while input is already running fades in from silence: tag at the fade start.
    NoiseStream running(conv, 14);
    running.run(5000, 64);
    REQUIRE(conv.submit(conv.makeKernels(makeSet(rate, h2)), 31));
    REQUIRE(running.runUntil([&] { return conv.phase() == ConvolverPhase::WarmingUp; }, 64, 64));
    CHECK(conv.audibleTag() == 0);
    REQUIRE(running.runUntil([&] { return conv.crossfadeStart() >= 0; }, 64,
                             Convolver::kMaxWarmUpSamples + 64));
    CHECK(conv.audibleTag() == 31);
}

TEST_CASE("A set replaced while waiting never reports its tag", "[convolution][serial]")
{
    const double rate = 48000.0;
    const auto setA = makeSet(rate, makeImpulseResponse(3000, 95));
    const auto setB = makeSet(rate, makeImpulseResponse(3000, 96));
    Convolver conv;
    REQUIRE(conv.prepare({ rate, 1, 1, 0.1 }));
    NoiseStream stream(conv, 15);
    std::vector<std::uint64_t> seen; // audibleTag() after every call
    const auto note = [&] { seen.push_back(conv.audibleTag()); };
    const auto runUntil = [&](const std::function<bool()>& done)
    {
        for (int processed = 0; !done(); processed += 64)
        {
            if (processed > Convolver::kMaxWarmUpSamples + 4 * conv.crossfadeLength())
                return false;
            stream.run(64, 64);
            note();
        }
        return true;
    };

    note();
    REQUIRE(conv.submit(conv.makeKernels(setA), 1));
    note();
    REQUIRE(runUntil([&] { return stream.position() >= 8000; }));

    // Replaced before the audio thread took it.
    REQUIRE(conv.submit(conv.makeKernels(setB), 2));
    note();
    REQUIRE(conv.submit(conv.makeKernels(setA), 3));
    note();
    REQUIRE(runUntil([&] { return conv.audibleTag() == 3 && fadeFinished(conv); }));

    // Replaced while another set is fading in: the newest waiting set follows that crossfade.
    REQUIRE(conv.submit(conv.makeKernels(setB), 4));
    note();
    REQUIRE(runUntil([&] { return conv.phase() == ConvolverPhase::Crossfading; }));
    REQUIRE(conv.submit(conv.makeKernels(setA), 5));
    note();
    REQUIRE(conv.submit(conv.makeKernels(setB), 6));
    note();
    REQUIRE(runUntil([&]
                     { return conv.audibleTag() == 6 && conv.phase() == ConvolverPhase::Idle; }));
    CHECK(conv.collectRetired() >= 1);

    std::vector<std::uint64_t> distinct = seen;
    distinct.erase(std::unique(distinct.begin(), distinct.end()), distinct.end());
    CHECK(distinct == std::vector<std::uint64_t> { 0, 1, 3, 4, 6 });
}

// -------------------------------------------- sources with an input (P3-08b, review R4a-M1)
namespace
{
// Runs a convolver with every input (`all`, the reference) and one with fewer inputs (`some`)
// over the same blocks. `some` gets noise on every source, `all` only on the sources in `fed`
// (silence elsewhere), so a source without an input must sound silent. Records the largest
// |some - all| and the peak of `all`, and counts the heap use of some.process().
class InputPair
{
public:
    static constexpr int kSources = 8;
    static constexpr int kReceivers = 2;
    static constexpr int kMaxBlock = 8192;

    InputPair(Convolver& all, Convolver& some)
        : inAll(kSources * kMaxBlock), inSome(kSources * kMaxBlock), outAll(kReceivers * kMaxBlock),
          outSome(kReceivers * kMaxBlock), all_(all), some_(some)
    {
    }

    void run(std::uint32_t fed, int samples, BlockSizes& sizes)
    {
        const float* pa[kSources];
        const float* ps[kSources];
        float* oa[kReceivers];
        float* os[kReceivers];
        for (int s = 0; s < kSources; ++s)
        {
            pa[s] = inAll.data() + s * kMaxBlock;
            ps[s] = inSome.data() + s * kMaxBlock;
        }
        for (int r = 0; r < kReceivers; ++r)
        {
            oa[r] = outAll.data() + r * kMaxBlock;
            os[r] = outSome.data() + r * kMaxBlock;
        }
        for (int done = 0; done < samples;)
        {
            const int n = std::min(sizes.next(), samples - done);
            for (int s = 0; s < kSources; ++s)
                for (int i = 0; i < n; ++i)
                {
                    const float v = noiseAt(500u + static_cast<std::uint64_t>(s), position + i);
                    inSome[static_cast<std::size_t>(s * kMaxBlock + i)] = v;
                    inAll[static_cast<std::size_t>(s * kMaxBlock + i)] = ((fed >> s) & 1u) != 0 ? v : 0.0f;
                }
            all_.process(pa, oa, n);
            {
                test::ScopedAllocationCounter counter;
                some_.process(ps, os, n);
                heapUse += counter.allocations() + counter.deallocations();
            }
            for (int r = 0; r < kReceivers; ++r)
                for (int i = 0; i < n; ++i)
                {
                    const double a = oa[r][i];
                    maxError = std::max(maxError, std::abs(static_cast<double>(os[r][i]) - a));
                    peak = std::max(peak, std::abs(a));
                }
            position += n;
            done += n;
        }
    }

    double maxError = 0.0;
    double peak = 0.0;
    std::size_t heapUse = 0;
    std::int64_t position = 0;

private:
    std::vector<float> inAll, inSome, outAll, outSome;
    Convolver& all_;
    Convolver& some_;
};
} // namespace

TEST_CASE("Active inputs: a source without an input is silent, the others sound as with every input",
          "[convolution][inputs]")
{
    const double rate = 48000.0;
    const auto irs = makeSet(rate, 2, 8, 6000, 401); // all 16 paths carry an impulse response
    constexpr std::uint32_t kFed = 0b00100011u;     // sources 0, 1 and 5
    Convolver all;
    Convolver some;
    REQUIRE(all.prepare({ rate, 8, 2, 0.25 }));
    REQUIRE(some.prepare({ rate, 8, 2, 0.25, kFed | 0xff00u })); // bits from numSources on are ignored
    CHECK(all.limits().activeInputs == 0xffu);
    CHECK(some.limits().activeInputs == kFed);
    REQUIRE(all.submit(all.makeKernels(irs)));
    REQUIRE(some.submit(some.makeKernels(irs)));

    InputPair pair(all, some);
    BlockSizes sizes = BlockSizes::random(402);
    pair.run(kFed, 30000, sizes);
    INFO("max deviation " << pair.maxError << ", peak " << pair.peak);
    CHECK(pair.peak > 1.0);
    CHECK(pair.maxError <= 1e-6 * pair.peak);
    CHECK(pair.heapUse == 0);

    // At least one of the sources must have an input.
    Convolver none;
    CHECK_FALSE(none.prepare({ rate, 8, 2, 0.25, 0u }));
    CHECK_FALSE(none.prepare({ rate, 2, 1, 0.25, 0b100u })); // only a source beyond numSources
    CHECK_FALSE(none.isPrepared());
    CHECK_FALSE(none.setActiveInputs(0b1u)); // not prepared
}

TEST_CASE("setActiveInputs() keeps the kernel sets and plays on as after reset(), also mid-switch",
          "[convolution][inputs]")
{
    const double rate = 48000.0;
    const auto setA = makeSet(rate, 2, 8, 6000, 411);
    const auto setB = makeSet(rate, 2, 8, 6000, 412);
    Convolver all;
    Convolver some;
    REQUIRE(all.prepare({ rate, 8, 2, 0.25 }));
    REQUIRE(some.prepare({ rate, 8, 2, 0.25, 0b11u })); // the main input of the plugin only
    REQUIRE(all.submit(all.makeKernels(setA), 1));
    REQUIRE(some.submit(some.makeKernels(setA), 1));
    InputPair pair(all, some);
    BlockSizes sizes = BlockSizes::random(413);
    pair.run(0b11u, 20000, sizes);
    CHECK(some.audibleTag() == 1);

    // A new set starts its warm-up; the inputs change in the middle of the switch (a sidechain
    // bus gets channels: prepareToPlay). The reference forgets its history at the same sample.
    REQUIRE(all.submit(all.makeKernels(setB), 2));
    REQUIRE(some.submit(some.makeKernels(setB), 2));
    pair.run(0b11u, 300, sizes);
    REQUIRE(some.phase() == ConvolverPhase::WarmingUp);
    REQUIRE(some.setActiveInputs(0xffu));
    all.reset();
    CHECK(some.limits().activeInputs == 0xffu);
    CHECK(some.phase() == ConvolverPhase::Idle);
    CHECK(some.audibleTag() == 2); // the incoming set plays at once, as after reset()
    CHECK(some.liveKernelSets() == all.liveKernelSets());
    pair.run(0xffu, 20000, sizes); // from the first sample on: no gap, no fade from silence

    // Back to one input; an unchanged mask changes nothing (the history stays).
    REQUIRE(some.setActiveInputs(0b1u));
    all.reset();
    pair.run(0b1u, 10000, sizes);
    REQUIRE(some.setActiveInputs(0b1u | 0x100u)); // same inputs: no reset, so no reset() in `all`
    pair.run(0b1u, 10000, sizes);
    INFO("max deviation " << pair.maxError << ", peak " << pair.peak);
    CHECK(pair.peak > 1.0);
    CHECK(pair.maxError <= 1e-6 * pair.peak);
    CHECK(pair.heapUse == 0);

    // Rejected masks leave everything as it was.
    CHECK_FALSE(some.setActiveInputs(0u));
    CHECK_FALSE(some.setActiveInputs(0x100u)); // no source of the 8
    CHECK(some.limits().activeInputs == 0b1u);
    pair.run(0b1u, 5000, sizes);
    CHECK(pair.maxError <= 1e-6 * pair.peak);
}

TEST_CASE("Memory of Convolver::prepare grows with the sources that have an input (R4a-M1)",
          "[convolution][inputs][memory]")
{
    if (!test::processMemoryBytes())
        SKIP("the system reports no process memory");
    // A single reading of the process memory is not reproducible: a Convolver that is destroyed
    // leaves committed heap behind and the next one is built partly from it, so the same
    // prepare() shows 17.2 or 18.9 MB for the same limits (the margin of the 1.6x bound is
    // 1.5 %). The readings therefore (a) keep every Convolver alive until the end of a rate, so
    // no reading is served from memory freed by an earlier one, and (b) repeat each limit
    // kRuns times, interleaved with the others, and use the median. The bounds stay as they were.
    constexpr int kRuns = 3;
    const auto median = [](std::vector<double> values)
    {
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    for (const double rate : { 48000.0, 192000.0 })
    {
        const std::array<ConvolverLimits, 4> configs { {
            { rate, 2, 2, kMaxIrSeconds },
            { rate, 8, 2, kMaxIrSeconds },
            { rate, 8, 2, kMaxIrSeconds, 0b11u },
            { rate, 8, 2, kMaxIrSeconds, 0b1111u },
        } };
        std::vector<std::unique_ptr<Convolver>> alive;
        std::array<std::vector<double>, 4> readings;
        for (int run = 0; run < kRuns; ++run)
            for (std::size_t c = 0; c < configs.size(); ++c)
            {
                const std::size_t before = *test::processMemoryBytes();
                alive.push_back(std::make_unique<Convolver>());
                REQUIRE(alive.back()->prepare(configs[c]));
                const std::size_t after = *test::processMemoryBytes();
                readings[c].push_back(after > before ? static_cast<double>(after - before) / 1.0e6 : 0.0);
            }
        const double twoByTwo = median(readings[0]);
        const double allEight = median(readings[1]);
        const double mainOnly = median(readings[2]);
        const double withSidechain = median(readings[3]);
        WARN("Convolver::prepare at " << rate << " Hz, 10 s, median of " << kRuns << ": 2x2 " << twoByTwo
                                      << " MB, 8x2 all inputs " << allEight << " MB, 8x2 main input "
                                      << mainOnly << " MB, 8x2 main + 1 sidechain " << withSidechain << " MB");
        // 8 x 2 with the 2 slots of the main input costs what 2 x 2 costs; every further input
        // pair adds its delay lines (about 2 floats per IR sample per source).
        CHECK(mainOnly <= 1.1 * twoByTwo + 1.0);
        CHECK(allEight >= 2.8 * mainOnly);
        CHECK(withSidechain >= 1.6 * mainOnly);
        CHECK(withSidechain <= 2.4 * mainOnly);
    }
}
