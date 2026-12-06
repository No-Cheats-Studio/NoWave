// IR synthesis from octave-band energy: filter bank, energy fidelity, direct sound, determinism,
// decay, level normalisation and IR length. CPU only, no device needed.

#include "synthesis/OctaveFilterBank.h"
#include "synthesis/ReceiverDecorrelation.h"

#include <nowave/synthesis/IrLength.h>
#include <nowave/synthesis/IrSynthesizer.h>
#include <nowave/synthesis/LevelNormalizer.h>

#include "support/Schroeder.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <numbers>
#include <random>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

using namespace nowave;
using Catch::Matchers::WithinAbs;

namespace
{
constexpr double kSampleRate = 48000.0;

/** Every band decays exponentially with the given T60; the first bin carries `peak`. */
EnergyResponse exponentialDecay(double t60, int bins, float peak = 1.0e-3f, int sources = 1, int receivers = 1)
{
    EnergyResponse er;
    er.resize(sources, receivers, bins);
    for (int s = 0; s < sources; ++s)
        for (int r = 0; r < receivers; ++r)
            for (int b = 0; b < kBandCount; ++b)
                for (int j = 0; j < bins; ++j)
                {
                    const double t = (j + 0.5) * er.binSeconds;
                    er.energyAt(s, r, b, j) = static_cast<float>(peak * std::pow(10.0, -6.0 * t / t60));
                }
    return er;
}

double energyOf(const float* p, std::size_t begin, std::size_t end)
{
    double e = 0.0;
    for (std::size_t n = begin; n < end; ++n)
        e += static_cast<double>(p[n]) * p[n];
    return e;
}

double pathEnergy(const ImpulseResponseSet& irs, int receiver, int source)
{
    return energyOf(irs.path(receiver, source), 0, static_cast<std::size_t>(irs.length));
}
} // namespace

TEST_CASE("Filter bank: bands sum to a Dirac and white noise stays flat", "[synthesis]")
{
    OctaveFilterBank bank(kSampleRate);
    const int d = bank.delay();

    // The sum of the band filters is exactly a delayed Dirac.
    for (int n = 0; n < bank.numTaps(); ++n)
    {
        double sum = 0.0;
        for (int b = 0; b < kBandCount; ++b)
            sum += bank.taps(b)[static_cast<std::size_t>(n)];
        CHECK_THAT(sum, WithinAbs(n == d ? 1.0 : 0.0, 1e-12));
    }

    // Flat magnitude response of the summed bands from 63 Hz to 16 kHz (1/3-octave probes), and
    // every band is a real band-pass: it passes its own centre and rejects two octaves away.
    const auto response = [&](int band, double f)
    {
        std::complex<double> h {};
        for (int n = 0; n < bank.numTaps(); ++n)
            h += bank.taps(band)[static_cast<std::size_t>(n)]
                 * std::polar(1.0, -2.0 * std::numbers::pi * f / kSampleRate * (n - d));
        return h;
    };
    for (double f = 63.0; f <= 16000.0; f *= std::pow(2.0, 1.0 / 3.0))
    {
        std::complex<double> total {};
        for (int b = 0; b < kBandCount; ++b)
            total += response(b, f);
        CHECK_THAT(20.0 * std::log10(std::abs(total)), WithinAbs(0.0, 0.5));
    }
    for (int b = 0; b < kBandCount; ++b)
    {
        CHECK(std::abs(response(b, kBandCenters[b])) > 0.9);
        if (b >= 2)
            CHECK(std::abs(response(b, kBandCenters[b] / 4.0)) < 0.1);
    }

    // Noise through all six bands and summed comes back unchanged (delay compensated).
    std::vector<float> noise(20000);
    unsigned state = 12345u;
    for (float& v : noise)
    {
        state = state * 1664525u + 1013904223u;
        v = static_cast<float>(state >> 8) / 8388608.0f - 1.0f;
    }
    std::vector<float> sum(noise.size(), 0.0f), band(noise.size());
    for (int b = 0; b < kBandCount; ++b)
    {
        bank.apply(b, noise, band);
        for (std::size_t n = 0; n < sum.size(); ++n)
            sum[n] += band[n];
    }
    double maxError = 0.0;
    for (std::size_t n = 0; n < noise.size(); ++n)
        maxError = std::max(maxError, static_cast<double>(std::abs(sum[n] - noise[n])));
    CHECK(maxError < 1e-4);
}

TEST_CASE("Filter bank: the overlap-add filter equals the direct convolution", "[synthesis]")
{
    // Phase-1 P09 (review R1-W2): apply() filters in short FFT blocks; every signal length, also
    // shorter than the filter and across block boundaries, must give the direct convolution.
    OctaveFilterBank bank(kSampleRate);
    const int taps = bank.numTaps();
    const int d = bank.delay();
    std::mt19937 random(5);
    std::uniform_real_distribution<float> uniform(-1.0f, 1.0f);
    for (const int length : { 1, 50, taps - 1, taps, 2 * taps + 3, 9 * taps + 17, 48000 })
    {
        std::vector<float> x(static_cast<std::size_t>(length));
        for (float& v : x)
            v = uniform(random);
        for (const int band : { 0, 3, kBandCount - 1 })
        {
            std::vector<float> y(x.size(), 99.0f);
            bank.apply(band, x, y);
            const auto& h = bank.taps(band);
            double worst = 0.0;
            for (int n = 0; n < length; n += std::max(1, length / 997))
            {
                double expected = 0.0;
                for (int k = 0; k < taps; ++k)
                {
                    const int i = n + d - k;
                    if (i >= 0 && i < length)
                        expected += h[static_cast<std::size_t>(k)] * x[static_cast<std::size_t>(i)];
                }
                worst = std::max(worst, std::abs(expected - y[static_cast<std::size_t>(n)]));
            }
            INFO("length " << length << ", band " << band << ": largest error " << worst);
            CHECK(worst < 1e-5);
        }
    }
}

TEST_CASE("Synthesis can be cancelled; a set flag stops it within a fraction of a second",
          "[synthesis]")
{
    // Phase-1 P09 (review R1-W2): stop() of the engine must not wait for a long synthesis.
    auto er = exponentialDecay(2.0, 10000, 1.0e-3f, 8, 8); // 64 paths of 10 s
    SynthesisSettings settings;
    settings.sampleRate = kSampleRate;
    settings.lengthSamples = 10 * 48000;
    std::atomic<bool> cancel { true };
    settings.cancel = &cancel;
    CHECK(synthesizeIr(er, settings).empty());
    CHECK(synthesizeBand(er, 0, 0, 0, settings).empty());

    cancel = false;
    std::thread canceller(
        [&]
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            cancel = true;
        });
    const auto start = std::chrono::steady_clock::now();
    const auto cancelled = synthesizeIr(er, settings);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    canceller.join();
    INFO("returned after " << seconds << " s");
    CHECK(cancelled.empty());
    CHECK(seconds < 1.0); // uncancelled this synthesis takes several seconds

    // A flag that stays false changes nothing (bit-identical).
    auto small = exponentialDecay(0.6, 300, 1.0e-3f, 2, 1);
    small.directAt(1, 0) = { 0.004f, 0.3f, true };
    SynthesisSettings plain;
    plain.sampleRate = kSampleRate;
    plain.lengthSamples = 300 * 48;
    SynthesisSettings watched = plain;
    std::atomic<bool> never { false };
    watched.cancel = &never;
    CHECK(synthesizeIr(small, plain).data == synthesizeIr(small, watched).data);
}

TEST_CASE("Synthesis follows the energy histogram per band", "[synthesis]")
{
    const auto er = exponentialDecay(1.0, 1200);
    SynthesisSettings settings;
    settings.sampleRate = kSampleRate;
    settings.lengthSamples = 1200 * 48;

    for (int band = 0; band < kBandCount; ++band)
    {
        const auto y = synthesizeBand(er, 0, 0, band, settings);
        // 125/250 Hz: 50 ms windows within 1 dB; from 500 Hz: 10 ms windows within 0.5 dB.
        const int windowBins = band < 2 ? 50 : 10;
        const double toleranceDb = band < 2 ? 1.0 : 0.5;
        double worstDb = 0.0;
        for (int w = 0; w + windowBins <= er.numBins; w += windowBins)
        {
            double expected = 0.0;
            for (int j = w; j < w + windowBins; ++j)
                expected += er.energyAt(0, 0, band, j);
            const double measured = energyOf(y.data(), static_cast<std::size_t>(w) * 48,
                                             static_cast<std::size_t>(w + windowBins) * 48);
            worstDb = std::max(worstDb, std::abs(10.0 * std::log10(measured / expected)));
        }
        INFO("band " << band << " worst window deviation " << worstDb << " dB");
        CHECK(worstDb <= toleranceDb);
    }
}

TEST_CASE("Direct sound is a Dirac of amplitude sqrt(energy) at the exact sample", "[synthesis]")
{
    EnergyResponse er;
    er.resize(2, 1, 100);  // all histograms stay zero: only the direct sound remains
    er.directAt(0, 0) = { 0.01234f, 0.37f, true };
    er.directAt(1, 0) = { 0.02f, 0.9f, false };  // blocked: absent

    SynthesisSettings settings;
    settings.sampleRate = kSampleRate;
    settings.lengthSamples = 4800;
    const auto irs = synthesizeIr(er, settings);

    const int expectedSample = static_cast<int>(std::llround(0.01234 * kSampleRate));
    const float* direct = irs.path(0, 0);
    for (int n = 0; n < irs.length; ++n)
    {
        if (n == expectedSample)
            CHECK_THAT(direct[n], WithinAbs(std::sqrt(0.37), 1e-6));
        else
            CHECK(direct[n] == 0.0f);
    }
    CHECK(pathEnergy(irs, 0, 1) == 0.0);
}

TEST_CASE("Synthesis is deterministic and seed dependent", "[synthesis]")
{
    auto er = exponentialDecay(0.6, 400, 1.0e-3f, 2, 2);
    er.directAt(0, 1) = { 0.005f, 0.5f, true };
    SynthesisSettings settings;
    settings.sampleRate = kSampleRate;
    settings.lengthSamples = 400 * 48;
    settings.seed = 7;

    const auto a = synthesizeIr(er, settings);
    const auto b = synthesizeIr(er, settings);
    REQUIRE(a.data.size() == 2u * 2u * static_cast<std::size_t>(settings.lengthSamples));
    CHECK(a.data == b.data);  // bit-identical

    settings.seed = 8;
    const auto c = synthesizeIr(er, settings);
    CHECK(a.data != c.data);

    // Paths of different source/receiver draw different sequences.
    const float* p00 = a.path(0, 0);
    const float* p01 = a.path(0, 1);
    bool differ = false;
    for (int n = 0; n < a.length && !differ; ++n)
        differ = p00[n] != p01[n];
    CHECK(differ);
}

TEST_CASE("Synthesised decay reproduces T60 per octave", "[synthesis]")
{
    const auto er = exponentialDecay(1.0, 1500);
    SynthesisSettings settings;
    settings.sampleRate = kSampleRate;
    settings.lengthSamples = 1500 * 48;

    for (int band = 0; band < kBandCount; ++band)
    {
        const auto y = synthesizeBand(er, 0, 0, band, settings);
        const double t60 = test::measureRt60(y, kSampleRate, -5.0, -25.0);
        INFO("band " << band << " T60 " << t60);
        CHECK_THAT(t60, WithinAbs(1.0, 0.03));
    }

    const auto irs = synthesizeIr(er, settings);
    const double broadband = test::measureRt60({ irs.path(0, 0), static_cast<std::size_t>(irs.length) },
                                               kSampleRate, -5.0, -25.0);
    CHECK_THAT(broadband, WithinAbs(1.0, 0.03));
}

// ------------------------------------------------------------ receiver decorrelation (P5-07c)
namespace
{
/** sum a b / sqrt(sum a^2 sum b^2). */
double correlation(const std::vector<float>& a, const std::vector<float>& b)
{
    double ab = 0.0;
    double aa = 0.0;
    double bb = 0.0;
    for (std::size_t n = 0; n < a.size(); ++n)
    {
        ab += static_cast<double>(a[n]) * b[n];
        aa += static_cast<double>(a[n]) * a[n];
        bb += static_cast<double>(b[n]) * b[n];
    }
    return ab / std::sqrt(aa * bb);
}

/** Largest deviation in dB of the energy per window of `windowBins` bins from the histogram. */
double worstWindowDb(const std::vector<float>& y, const EnergyResponse& er, int source, int receiver, int band,
                     int windowBins)
{
    double worst = 0.0;
    for (int w = 0; w + windowBins <= er.numBins; w += windowBins)
    {
        double expected = 0.0;
        for (int j = w; j < w + windowBins; ++j)
            expected += er.energyAt(source, receiver, band, j);
        const double measured = energyOf(y.data(), static_cast<std::size_t>(w) * 48,
                                         static_cast<std::size_t>(w + windowBins) * 48);
        worst = std::max(worst, std::abs(10.0 * std::log10(measured / expected)));
    }
    return worst;
}

double histogramEnergy(const EnergyResponse& er, int source, int receiver, int band)
{
    double sum = 0.0;
    for (int j = 0; j < er.numBins; ++j)
        sum += er.energyAt(source, receiver, band, j);
    return sum;
}
} // namespace

TEST_CASE("Receiver decorrelation: uncorrelated pairs, unchanged energies, symmetric, identical signals finite",
          "[synthesis][decorrelation]")
{
    std::mt19937 random(11u);
    std::uniform_real_distribution<float> uniform(-1.0f, 1.0f);
    const auto noise = [&](std::size_t length)
    {
        std::vector<float> v(length);
        for (float& x : v)
            x = uniform(random);
        return v;
    };
    const auto energy = [](const std::vector<float>& v) { return energyOf(v.data(), 0, v.size()); };
    const auto distance = [](const std::vector<float>& a, const std::vector<float>& b)
    {
        double d = 0.0;
        double e = 0.0;
        for (std::size_t n = 0; n < a.size(); ++n)
        {
            d += (static_cast<double>(a[n]) - b[n]) * (static_cast<double>(a[n]) - b[n]);
            e += static_cast<double>(b[n]) * b[n];
        }
        return std::sqrt(d / e); // relative to b
    };

    // Two signals with rho about -0.6 and four times the energy in the second.
    const auto u = noise(4096);
    const auto w = noise(4096);
    std::vector<float> b(u.size());
    for (std::size_t n = 0; n < b.size(); ++n)
        b[n] = 2.0f * (-0.6f * u[n] + 0.8f * w[n]);
    INFO("rho before " << correlation(u, b));
    std::vector<std::vector<float>> pair { u, b };
    REQUIRE(decorrelateReceivers(pair));
    CHECK(std::abs(correlation(pair[0], pair[1])) <= 1e-6);
    CHECK_THAT(energy(pair[0]) / energy(u), WithinAbs(1.0, 1e-6));
    CHECK_THAT(energy(pair[1]) / energy(b), WithinAbs(1.0, 1e-6));
    // Symmetric: both move by the same relative amount (Gram-Schmidt would keep the first), and
    // swapped inputs give swapped outputs.
    const double moved0 = distance(pair[0], u);
    const double moved1 = distance(pair[1], b);
    INFO("relative change " << moved0 << " / " << moved1);
    CHECK(moved0 > 0.1);
    CHECK_THAT(moved1, WithinAbs(moved0, 1e-6));
    std::vector<std::vector<float>> swapped { b, u };
    REQUIRE(decorrelateReceivers(swapped));
    CHECK(distance(swapped[0], pair[1]) <= 1e-6);
    CHECK(distance(swapped[1], pair[0]) <= 1e-6);

    // Eight signals sharing a common part (rho about 0.2 between all of them).
    const auto common = noise(2048);
    std::vector<std::vector<float>> eight;
    for (int i = 0; i < 8; ++i)
    {
        auto s = noise(2048);
        for (std::size_t n = 0; n < s.size(); ++n)
            s[n] = static_cast<float>(1 + i) * (s[n] + 0.5f * common[n]);
        eight.push_back(std::move(s));
    }
    const auto before = eight;
    REQUIRE(decorrelateReceivers(eight));
    for (std::size_t i = 0; i < 8; ++i)
    {
        CHECK_THAT(energy(eight[i]) / energy(before[i]), WithinAbs(1.0, 1e-6));
        for (std::size_t j = i + 1; j < 8; ++j)
        {
            INFO("signals " << i << "/" << j << ": rho before " << correlation(before[i], before[j]));
            CHECK(std::abs(correlation(eight[i], eight[j])) <= 1e-6);
        }
    }

    // Nearly collinear signals (rho 0.99): the eigenvalue floor decorrelates them only in part in
    // one call (to about 0.8), so each moves by about a quarter of its amplitude; R^(-1/2) in full
    // would replace both by their tenfold amplified difference (rho 0, moved by 0.7).
    std::vector<float> close(u.size());
    for (std::size_t n = 0; n < close.size(); ++n)
        close[n] = 0.99f * u[n] + 0.141f * w[n];
    std::vector<std::vector<float>> nearly { u, close };
    INFO("nearly collinear: rho before " << correlation(u, close));
    REQUIRE(decorrelateReceivers(nearly));
    const double rhoNearly = correlation(nearly[0], nearly[1]);
    const double movedNearly = distance(nearly[0], u);
    INFO("rho after " << rhoNearly << ", relative change " << movedNearly);
    CHECK(rhoNearly > 0.5);
    CHECK(movedNearly < 0.4);
    CHECK_THAT(energy(nearly[1]) / energy(close), WithinAbs(1.0, 1e-6));

    // Identical and opposite signals cannot be decorrelated: the floor keeps them as they are
    // (an eigenvalue of 0 inverted in full would make R^(-1/2) infinite and the result NaN).
    std::vector<float> minusU(u.size());
    std::transform(u.begin(), u.end(), minusU.begin(), [](float v) { return -v; });
    std::vector<std::vector<float>> collinear { u, u, minusU };
    decorrelateReceivers(collinear);
    CHECK(distance(collinear[0], u) <= 1e-5);
    CHECK(distance(collinear[1], u) <= 1e-5);
    CHECK(distance(collinear[2], minusU) <= 1e-5);

    // Silent and non-finite signals stay untouched and out; with fewer than two signals carrying
    // energy nothing changes.
    const std::vector<float> zeros(u.size(), 0.0f);
    std::vector<float> invalid = w;
    invalid[7] = std::numeric_limits<float>::quiet_NaN();
    std::vector<std::vector<float>> mixed { u, zeros, invalid, b };
    REQUIRE(decorrelateReceivers(mixed));
    CHECK(mixed[1] == zeros);
    CHECK(std::isnan(mixed[2][7]));
    CHECK(std::equal(mixed[2].begin(), mixed[2].begin() + 7, w.begin()));
    CHECK(std::abs(correlation(mixed[0], mixed[3])) <= 1e-6);
    std::vector<std::vector<float>> lonely { u, zeros, invalid };
    CHECK_FALSE(decorrelateReceivers(lonely));
    CHECK(lonely[0] == u);
    std::vector<std::vector<float>> none;
    CHECK_FALSE(decorrelateReceivers(none));
}

TEST_CASE("Synthesis decorrelates the receivers of a source per band; each keeps its energy and decay (P5-07c)",
          "[synthesis][decorrelation]")
{
    // 2 sources x 3 receivers, receiver r with (1 + r) times the energy. Independent noise per
    // receiver alone leaves the receivers correlated by chance, most in the low bands (few degrees
    // of freedom); the plugin's mono downmix of two receivers loses 10 log10(1 + rho) for rho < 0.
    for (const double t60 : { 1.0, 0.3 })
    {
        const int bins = static_cast<int>(std::lround(1200.0 * t60));
        auto er = exponentialDecay(t60, bins, 1.0e-3f, 2, 3);
        for (int k = 0; k < 2; ++k)
            for (int r = 0; r < 3; ++r)
                for (int b = 0; b < kBandCount; ++b)
                    for (int j = 0; j < bins; ++j)
                        er.energyAt(k, r, b, j) *= static_cast<float>(1 + r);
        er.directAt(1, 2) = { 0.004f, 0.2f, true };
        SynthesisSettings settings;
        settings.sampleRate = kSampleRate;
        settings.lengthSamples = bins * 48;

        const auto irs = synthesizeIr(er, settings);
        double worstRho = 0.0;
        std::array<double, kBandCount> worstBandDb {};
        for (int k = 0; k < 2; ++k)
        {
            std::vector<std::vector<float>> path(3, std::vector<float>(static_cast<std::size_t>(settings.lengthSamples), 0.0f));
            for (int band = 0; band < kBandCount; ++band)
            {
                std::vector<std::vector<float>> y;
                for (int m = 0; m < 3; ++m)
                    y.push_back(synthesizeBand(er, k, m, band, settings));
                for (int a = 0; a < 3; ++a)
                    for (int b = a + 1; b < 3; ++b)
                    {
                        const double rho = correlation(y[static_cast<std::size_t>(a)], y[static_cast<std::size_t>(b)]);
                        worstRho = std::max(worstRho, std::abs(rho));
                        INFO("T60 " << t60 << " s, source " << k << ", band " << band << ", receivers " << a << "/" << b
                                    << ": rho " << rho);
                        CHECK(std::abs(rho) <= 1e-4);
                    }
                for (int m = 0; m < 3; ++m)
                {
                    const auto& signal = y[static_cast<std::size_t>(m)];
                    // Energy per window: 10 ms windows from 500 Hz within 0.5 dB as in "Synthesis follows
                    // the energy histogram per band" (measured with the refit: <= 0.12 dB; one
                    // decorrelation pass without it: up to 2.0 dB). 125/250 Hz in 50 ms windows within
                    // 2 dB: the plain fit alone already reaches 1.0 dB (T60 1 s) and 1.66 dB (0.3 s) at
                    // 250 Hz for these seeds.
                    const int windowBins = band < 2 ? 50 : 10;
                    const double toleranceDb = band < 2 ? 2.0 : 0.5;
                    const double worstDb = worstWindowDb(signal, er, k, m, band, windowBins);
                    const double totalDb = 10.0 * std::log10(energyOf(signal.data(), 0, signal.size())
                                                             / histogramEnergy(er, k, m, band));
                    INFO("T60 " << t60 << " s, source " << k << ", receiver " << m << ", band " << band
                                << ": worst window " << worstDb << " dB, total " << totalDb << " dB");
                    worstBandDb[static_cast<std::size_t>(band)] = std::max(worstBandDb[static_cast<std::size_t>(band)], worstDb);
                    CHECK(worstDb <= toleranceDb);
                    CHECK(std::abs(totalDb) <= 0.1);
                    if (t60 == 1.0)
                        CHECK_THAT(test::measureRt60(signal, kSampleRate, -5.0, -25.0), WithinAbs(1.0, 0.03));
                    for (std::size_t n = 0; n < signal.size(); ++n)
                        path[static_cast<std::size_t>(m)][n] += signal[n];
                }
            }
            // synthesizeIr is the sum of the decorrelated bands plus the direct sound, bit for bit.
            if (k == 1)
                path[2][static_cast<std::size_t>(std::llround(0.004 * kSampleRate))] += static_cast<float>(std::sqrt(0.2));
            for (int m = 0; m < 3; ++m)
            {
                INFO("source " << k << ", receiver " << m);
                const auto& expected = path[static_cast<std::size_t>(m)];
                CHECK(std::equal(expected.begin(), expected.end(), irs.path(m, k)));
            }
        }
        std::printf("decorrelation, T60 %.1f s: largest |rho| between receivers %.2e, worst window per band (dB)",
                    t60, worstRho);
        for (const double d : worstBandDb)
            std::printf(" %.2f", d);
        std::printf("\n");
    }
}

TEST_CASE("Decorrelation leaves a silent receiver silent and keeps short, nearly collinear bands finite",
          "[synthesis][decorrelation]")
{
    // Receiver 1 has only its direct sound: its bands stay zero, receivers 0 and 2 are decorrelated.
    auto er = exponentialDecay(0.5, 600, 1.0e-3f, 1, 3);
    for (int b = 0; b < kBandCount; ++b)
        std::fill(er.histogram(0, 1, b), er.histogram(0, 1, b) + er.numBins, 0.0f);
    er.directAt(0, 1) = { 0.003f, 0.5f, true };
    SynthesisSettings settings;
    settings.sampleRate = kSampleRate;
    settings.lengthSamples = 600 * 48;
    for (int band = 0; band < kBandCount; ++band)
    {
        const auto y0 = synthesizeBand(er, 0, 0, band, settings);
        const auto y1 = synthesizeBand(er, 0, 1, band, settings);
        const auto y2 = synthesizeBand(er, 0, 2, band, settings);
        INFO("band " << band);
        CHECK(std::all_of(y1.begin(), y1.end(), [](float v) { return v == 0.0f; }));
        CHECK(std::abs(correlation(y0, y2)) <= 1e-4);
    }

    // Out of range: empty, nothing synthesised.
    CHECK(synthesizeBand(er, 1, 0, 0, settings).empty());
    CHECK(synthesizeBand(er, 0, 3, 0, settings).empty());
    CHECK(synthesizeBand(er, 0, -1, 0, settings).empty());
    CHECK(synthesizeBand(er, 0, 0, kBandCount, settings).empty());

    // One bin of energy per band: the low bands are little more than the band filter's response,
    // so the two receivers are nearly collinear (rho +0.93, -0.85, +0.92 at 125 to 500 Hz without
    // decorrelation). The eigenvalue floor limits the first pass (decorrelated in part, amplified
    // by at most 3.2), the second pass after the refit removes the rest: finite, bounded, at their
    // energy and uncorrelated.
    EnergyResponse burst;
    burst.resize(1, 2, 200);
    for (int m = 0; m < 2; ++m)
        for (int b = 0; b < kBandCount; ++b)
            burst.energyAt(0, m, b, 20) = 1.0e-3f;
    SynthesisSettings burstSettings = settings;
    burstSettings.lengthSamples = 200 * 48;
    for (int band = 0; band < kBandCount; ++band)
    {
        const auto y0 = synthesizeBand(burst, 0, 0, band, burstSettings);
        const auto y1 = synthesizeBand(burst, 0, 1, band, burstSettings);
        const double rho = correlation(y0, y1);
        for (const auto* y : { &y0, &y1 })
        {
            const double energy = energyOf(y->data(), 0, y->size());
            float peak = 0.0f;
            for (const float v : *y)
                peak = std::max(peak, std::abs(v));
            INFO("band " << band << ": rho " << rho << ", energy " << energy << ", peak " << peak);
            CHECK(std::isfinite(energy));
            CHECK(std::abs(10.0 * std::log10(energy / 1.0e-3)) <= 0.5);
            CHECK(peak <= 0.1f); // sqrt(1e-3) = 0.032 for all energy in one sample
        }
        CHECK(std::abs(rho) <= 1e-4);
        std::printf("decorrelation, one-bin burst band %d: rho %+.3f\n", band, rho);
    }
}

TEST_CASE("Normalisation sets the summed path energy per receiver to one", "[synthesis]")
{
    EnergyResponse er;
    er.resize(2, 2, 200);
    for (int s = 0; s < 2; ++s)
        for (int r = 0; r < 2; ++r)
        {
            er.directAt(s, r) = { 0.004f + 0.001f * static_cast<float>(s), 0.3f + 0.4f * static_cast<float>(r + 2 * s), true };
            for (int b = 0; b < kBandCount; ++b)
                for (int j = 0; j < 200; ++j)
                    er.energyAt(s, r, b, j) = (0.002f + 0.001f * static_cast<float>(s + 2 * r)) * std::exp(-0.03f * static_cast<float>(j));
        }
    SynthesisSettings settings;
    settings.sampleRate = kSampleRate;
    settings.lengthSamples = 200 * 48;
    const auto raw = synthesizeIr(er, settings);

    const auto sumPerReceiver = [](const ImpulseResponseSet& irs, int receiver)
    {
        double sum = 0.0;
        for (int k = 0; k < irs.numSources; ++k)
            sum += pathEnergy(irs, receiver, k);
        return sum;
    };

    // Without normalisation the energy is whatever the simulation delivered (far from 1).
    auto none = raw;
    normalize(none, NormalizationMode::None);
    CHECK(none.data == raw.data);
    for (int m = 0; m < 2; ++m)
        CHECK(std::abs(sumPerReceiver(none, m) - 1.0) > 0.1);

    auto normalised = raw;
    normalize(normalised, NormalizationMode::PerReceiver);
    for (int m = 0; m < 2; ++m)
        CHECK_THAT(sumPerReceiver(normalised, m), WithinAbs(1.0, 1e-4));

    // A silent receiver stays silent (no division by zero).
    ImpulseResponseSet silent;
    silent.resize(1, 1, 16);
    normalize(silent, NormalizationMode::PerReceiver);
    CHECK(pathEnergy(silent, 0, 0) == 0.0);
}

TEST_CASE("Normalisation per source group: every group reaches each receiver with the energy 1 (P3-Q2)",
          "[synthesis][level][sources]")
{
    // 2 receivers x 5 sources of different energy; groups 0 0 1 3 3 (group 2 has no source).
    ImpulseResponseSet raw;
    raw.resize(2, 5, 64);
    std::mt19937 random(7u);
    std::uniform_real_distribution<float> uniform(-1.0f, 1.0f);
    for (int m = 0; m < 2; ++m)
        for (int k = 0; k < 5; ++k)
            for (int n = 0; n < raw.length; ++n)
                raw.path(m, k)[n] = 0.1f * static_cast<float>(k + 1 + 3 * m) * uniform(random);
    const std::vector<std::uint8_t> groups { 0, 0, 1, 3, 3 };

    auto grouped = raw;
    normalize(grouped, NormalizationMode::PerReceiver, groups);
    for (int m = 0; m < 2; ++m)
    {
        double energy[4] = {};
        for (int k = 0; k < 5; ++k)
            energy[groups[static_cast<std::size_t>(k)]] += pathEnergy(grouped, m, k);
        for (const int g : { 0, 1, 3 })
            CHECK_THAT(energy[g], WithinAbs(1.0, 1e-6));
        // The shares inside a group stay as simulated (one scale per group and receiver; the
        // scaled samples are rounded to float, hence 1e-6 relative).
        const double before = pathEnergy(raw, m, 0) / pathEnergy(raw, m, 1);
        CHECK_THAT(pathEnergy(grouped, m, 0) / pathEnergy(grouped, m, 1), WithinAbs(before, 1e-6 * before));
    }

    // Counter-check: one group for all (the phase-1 rule) gives each group far less than 1.
    auto oneGroup = raw;
    normalize(oneGroup, NormalizationMode::PerReceiver);
    for (int m = 0; m < 2; ++m)
        CHECK(pathEnergy(oneGroup, m, 0) + pathEnergy(oneGroup, m, 1) < 0.5);

    // Empty groups and all-zero groups are the phase-1 rule bit for bit: the reference is the
    // formula as it stood before groups (sum over all sources per receiver, one float scale).
    auto reference = raw;
    for (int m = 0; m < reference.numReceivers; ++m)
    {
        double sum = 0.0;
        for (int k = 0; k < reference.numSources; ++k)
            for (int n = 0; n < reference.length; ++n)
                sum += static_cast<double>(reference.path(m, k)[n]) * static_cast<double>(reference.path(m, k)[n]);
        const float scale = static_cast<float>(1.0 / std::sqrt(sum));
        for (int k = 0; k < reference.numSources; ++k)
            for (int n = 0; n < reference.length; ++n)
                reference.path(m, k)[n] *= scale;
    }
    CHECK(oneGroup.data == reference.data);
    auto zeros = raw;
    normalize(zeros, NormalizationMode::PerReceiver, std::vector<std::uint8_t>(5, 0));
    CHECK(zeros.data == reference.data);

    // A group without energy stays silent; the others are still normalised.
    auto partlySilent = raw;
    std::fill(partlySilent.path(1, 2), partlySilent.path(1, 2) + partlySilent.length, 0.0f);
    normalize(partlySilent, NormalizationMode::PerReceiver, groups);
    CHECK(pathEnergy(partlySilent, 1, 2) == 0.0);
    CHECK_THAT(pathEnergy(partlySilent, 1, 3) + pathEnergy(partlySilent, 1, 4), WithinAbs(1.0, 1e-6));

    // None ignores the groups; a wrong number of groups throws and changes nothing.
    auto none = raw;
    normalize(none, NormalizationMode::None, groups);
    CHECK(none.data == raw.data);
    auto wrong = raw;
    CHECK_THROWS_AS(normalize(wrong, NormalizationMode::PerReceiver, std::vector<std::uint8_t> { 0, 1 }),
                    std::invalid_argument);
    CHECK(wrong.data == raw.data);
}

TEST_CASE("IR length follows the -60 dB criterion, the 10 s cap and the budget", "[synthesis]")
{
    constexpr std::size_t kUnlimited = std::numeric_limits<std::size_t>::max();

    // T60 = 1 s: the energy is 60 dB down after 1.0 s, plus 10 % = 1.1 s.
    const auto decay = exponentialDecay(1.0, 3000);
    auto length = estimateIrLength(decay, 60.0, kMaxIrSeconds, kUnlimited, 4, kSampleRate);
    CHECK(std::abs(length.samples - static_cast<int>(1.1 * kSampleRate)) <= 96);  // within two bins
    CHECK_FALSE(length.truncated);

    // A weaker criterion ends earlier.
    const auto shorter = estimateIrLength(decay, 30.0, kMaxIrSeconds, kUnlimited, 4, kSampleRate);
    CHECK(std::abs(shorter.samples - static_cast<int>(0.55 * kSampleRate)) <= 96);  // within two bins

    // The loudest path and band decide: a quiet, long tail in one band does not stretch the IR.
    auto uneven = exponentialDecay(1.0, 3000, 1.0f, 2, 1);
    for (int j = 0; j < 3000; ++j)
        uneven.energyAt(1, 0, 3, j) = 1.0e-9f;
    length = estimateIrLength(uneven, 60.0, kMaxIrSeconds, kUnlimited, 2, kSampleRate);
    CHECK(std::abs(length.samples - static_cast<int>(1.1 * kSampleRate)) <= 96);  // within two bins

    // Cap at 10 s.
    const auto longDecay = exponentialDecay(100.0, 20000);
    length = estimateIrLength(longDecay, 60.0, kMaxIrSeconds, kUnlimited, 4, kSampleRate);
    CHECK(length.samples == static_cast<int>(kMaxIrSeconds * kSampleRate));
    CHECK(length.truncated);

    // The memory budget shortens further and flags it: 4 paths of exactly 1 s of floats.
    const std::size_t oneSecond = 4u * sizeof(float) * static_cast<std::size_t>(kSampleRate);
    length = estimateIrLength(decay, 60.0, kMaxIrSeconds, oneSecond, 4, kSampleRate);
    CHECK(length.samples == static_cast<int>(kSampleRate));
    CHECK(length.truncated);

    // Minimum 0.1 s, and a visible direct sound beyond the tail extends it.
    EnergyResponse tiny = exponentialDecay(0.01, 5);
    length = estimateIrLength(tiny, 60.0, kMaxIrSeconds, kUnlimited, 1, kSampleRate);
    CHECK(length.samples == static_cast<int>(0.1 * kSampleRate));
    CHECK_FALSE(length.truncated);
    tiny.directAt(0, 0) = { 0.3f, 1.0f, true };
    length = estimateIrLength(tiny, 60.0, kMaxIrSeconds, kUnlimited, 1, kSampleRate);
    CHECK(length.samples > static_cast<int>(0.3 * kSampleRate));
}

// ---------------------------------------------------------------------------------------------
// Statistical continuation of the late decay (phase-5 P5-07b, decision P5-Q11 A2).

namespace
{
/** exponentialDecay(t60) with every bin from `cut` on set to 0 (the traced orders run out). */
EnergyResponse truncatedDecay(double t60, int bins, int cut, int bounces, float peak = 1.0e-3f)
{
    EnergyResponse er = exponentialDecay(t60, bins, peak);
    er.bounces = bounces;
    for (int b = 0; b < kBandCount; ++b)
        std::fill(er.histogram(0, 0, b) + cut, er.histogram(0, 0, b) + bins, 0.0f);
    return er;
}

DecayContinuation uniformContinuation(double t60, double meanFreeTime)
{
    DecayContinuation c;
    c.t60Seconds.fill(t60);
    c.meanFreeTimeSeconds = meanFreeTime;
    return c;
}

double binTime(int j) { return (j + 0.5) * 0.001; }
} // namespace

TEST_CASE("Decay continuation: a truncated decay is continued at its rate and level from the window's end",
          "[synthesis][rt60]")
{
    // T60 1 s, 10 bounces, mean free time 20 ms: window [5, 7] tau = bins 100 .. 139, continued from bin 140.
    const EnergyResponse traced = truncatedDecay(1.0, 3000, 140, 10);
    EnergyResponse er = traced;
    CHECK(continueDecay(er, uniformContinuation(1.0, 0.020), 60.0) == kBandCount);
    for (int b = 0; b < kBandCount; ++b)
    {
        INFO("band " << b);
        const float* h = er.histogram(0, 0, b);
        // Before the window's end nothing changes.
        CHECK(std::equal(h, h + 140, traced.histogram(0, 0, b)));
        // The continuation is the traced exponential itself (same rate, same level: no jump).
        for (int j = 140; j < 990; ++j)
        {
            const double expected = 1.0e-3 * std::pow(10.0, -6.0 * binTime(j));
            if (std::abs(h[j] / expected - 1.0) > 1e-4)
            {
                FAIL_CHECK("bin " << j << ": " << h[j] << " instead of " << expected);
                break;
            }
        }
        // It ends 60 dB under the maximum (bin 0 at 1e-3): t60 = 1 s.
        const int last = static_cast<int>(std::find(h + 140, h + 3000, 0.0f) - h) - 1;
        CHECK(std::abs(binTime(last) - 1.0) <= 0.002);
    }
    // The IR length follows the continuation: 0.154 s traced, 1.1 s continued.
    const auto lengthTraced = estimateIrLength(traced, 60.0, kMaxIrSeconds, std::size_t(1) << 30, 1, kSampleRate);
    const auto lengthContinued = estimateIrLength(er, 60.0, kMaxIrSeconds, std::size_t(1) << 30, 1, kSampleRate);
    CHECK(std::abs(lengthTraced.samples - static_cast<int>(0.154 * kSampleRate)) <= 96);
    CHECK(std::abs(lengthContinued.samples - static_cast<int>(1.1 * kSampleRate)) <= 96);

    // Deterministic.
    EnergyResponse again = traced;
    continueDecay(again, uniformContinuation(1.0, 0.020), 60.0);
    CHECK(again.energy == er.energy);
}

TEST_CASE("Decay continuation: another rate keeps the window energy and continues with that rate", "[synthesis][rt60]")
{
    // Traced at T60 0.5 s, continued with 1.5 s: the exponential carries the traced energy of the
    // window (bins 100 .. 139) and decays with 1.5 s from bin 140 on.
    const EnergyResponse traced = truncatedDecay(0.5, 4000, 140, 10);
    EnergyResponse er = traced;
    REQUIRE(continueDecay(er, uniformContinuation(1.5, 0.020), 60.0) == kBandCount);
    const float* h = er.histogram(0, 0, 2);
    const double step = std::pow(10.0, -6.0 * 0.001 / 1.5);
    for (int j = 141; j < 600; ++j)
        if (std::abs(h[j] / h[j - 1] / step - 1.0) > 1e-5)
        {
            FAIL_CHECK("bin " << j << " does not decay with 1.5 s");
            break;
        }
    double windowTraced = 0.0, windowFit = 0.0;
    for (int j = 100; j < 140; ++j)
    {
        windowTraced += traced.energyAt(0, 0, 2, j);
        windowFit += h[140] * std::pow(step, j - 140);
    }
    CHECK(std::abs(windowFit / windowTraced - 1.0) < 1e-5);
    // Level at the window's end: between the traced level there and the level of the window's start.
    CHECK(h[140] > traced.energyAt(0, 0, 2, 139));
    CHECK(h[140] < traced.energyAt(0, 0, 2, 100));
    // Only the window counts: energy before it does not move the continuation.
    EnergyResponse early = traced;
    for (int b = 0; b < kBandCount; ++b)
        early.energyAt(0, 0, b, 50) = 1.0f;
    REQUIRE(continueDecay(early, uniformContinuation(1.5, 0.020), 60.0) == kBandCount);
    CHECK(early.energyAt(0, 0, 2, 140) == h[140]);
}

TEST_CASE("Decay continuation keeps strong taps, shifts the window behind a late first arrival and caps at the last bin",
          "[synthesis][rt60]")
{
    // A strong tap after the window's end stays (max, not replace).
    EnergyResponse spike = truncatedDecay(1.0, 2000, 140, 10);
    spike.energyAt(0, 0, 3, 400) = 0.5f;
    continueDecay(spike, uniformContinuation(1.0, 0.020), 60.0);
    CHECK(spike.energyAt(0, 0, 3, 400) == 0.5f);
    CHECK(spike.energyAt(0, 0, 3, 401) > 0.0f);

    // First energy at bin 300 (after the nominal window 100 .. 139): the window shifts to 300 .. 339.
    EnergyResponse late = truncatedDecay(1.0, 3000, 340, 10);
    for (int b = 0; b < kBandCount; ++b)
        std::fill(late.histogram(0, 0, b), late.histogram(0, 0, b) + 300, 0.0f);
    const EnergyResponse lateTraced = late;
    REQUIRE(continueDecay(late, uniformContinuation(1.0, 0.020), 60.0) == kBandCount);
    CHECK(std::equal(late.histogram(0, 0, 0), late.histogram(0, 0, 0) + 340, lateTraced.histogram(0, 0, 0)));
    CHECK(std::abs(late.energyAt(0, 0, 0, 340) / (1.0e-3 * std::pow(10.0, -6.0 * binTime(340))) - 1.0) < 1e-4);

    // A tiny room (mean free time 2 ms): the window [5, 7] tau = bins 10 .. 13 widens to 8 bins (6 .. 13).
    EnergyResponse tiny = truncatedDecay(1.0, 2000, 14, 10);
    for (int b = 0; b < kBandCount; ++b)
        std::fill(tiny.histogram(0, 0, b), tiny.histogram(0, 0, b) + 6, 0.0f); // nothing before the window
    REQUIRE(continueDecay(tiny, uniformContinuation(1.0, 0.002), 60.0) == kBandCount);
    CHECK(std::abs(tiny.energyAt(0, 0, 0, 14) / (1.0e-3 * std::pow(10.0, -6.0 * binTime(14))) - 1.0) < 1e-4);

    // Few bounces (4): window [0, 2] tau = bins 0 .. 39, continued from bin 40.
    EnergyResponse few = truncatedDecay(1.0, 2000, 40, 4);
    REQUIRE(continueDecay(few, uniformContinuation(1.0, 0.020), 60.0) == kBandCount);
    CHECK(std::abs(few.energyAt(0, 0, 1, 40) / (1.0e-3 * std::pow(10.0, -6.0 * binTime(40))) - 1.0) < 1e-4);

    // A very long decay stops at the last bin (no overrun, finite values).
    EnergyResponse longDecay = truncatedDecay(100.0, 1000, 140, 10);
    REQUIRE(continueDecay(longDecay, uniformContinuation(100.0, 0.020), 60.0) == kBandCount);
    CHECK(longDecay.energyAt(0, 0, 5, 999) > 0.0f);
    CHECK(std::all_of(longDecay.energy.begin(), longDecay.energy.end(), [](float e) { return std::isfinite(e); }));
}

TEST_CASE("Decay continuation leaves histograms without bounces, room, decay or window energy as they are",
          "[synthesis][rt60]")
{
    const EnergyResponse traced = truncatedDecay(1.0, 2000, 140, 10);
    const auto unchanged = [&](const DecayContinuation& c, int bounces) {
        EnergyResponse er = traced;
        er.bounces = bounces;
        const int continued = continueDecay(er, c, 60.0);
        return continued == 0 && er.energy == traced.energy;
    };
    CHECK(unchanged(uniformContinuation(1.0, 0.020), 0));                                         // no reflections traced
    CHECK(unchanged(uniformContinuation(1.0, 0.0), 10));                                          // not a closed room
    CHECK(unchanged(uniformContinuation(1.0, std::numeric_limits<double>::quiet_NaN()), 10));
    CHECK(unchanged(uniformContinuation(1.0, std::numeric_limits<double>::infinity()), 10));
    CHECK(unchanged(uniformContinuation(0.0, 0.020), 10));                                        // no Eyring decay
    CHECK(unchanged(uniformContinuation(std::numeric_limits<double>::infinity(), 0.020), 10));
    CHECK(unchanged(uniformContinuation(std::numeric_limits<double>::quiet_NaN(), 0.020), 10));

    // Only the bands with a decay are continued.
    EnergyResponse partly = traced;
    DecayContinuation c = uniformContinuation(1.0, 0.020);
    c.t60Seconds[2] = 0.0;
    CHECK(continueDecay(partly, c, 60.0) == kBandCount - 1);
    CHECK(std::equal(partly.histogram(0, 0, 2), partly.histogram(0, 0, 2) + 2000, traced.histogram(0, 0, 2)));
    CHECK(partly.energyAt(0, 0, 3, 500) > 0.0f);

    // No energy in the window (a silent band) or an empty response: nothing to anchor.
    EnergyResponse silent = traced;
    std::fill(silent.histogram(0, 0, 4), silent.histogram(0, 0, 4) + 2000, 0.0f);
    CHECK(continueDecay(silent, uniformContinuation(1.0, 0.020), 60.0) == kBandCount - 1);
    CHECK(std::all_of(silent.histogram(0, 0, 4), silent.histogram(0, 0, 4) + 2000, [](float e) { return e == 0.0f; }));
    EnergyResponse empty;
    empty.bounces = 10;
    CHECK(continueDecay(empty, uniformContinuation(1.0, 0.020), 60.0) == 0);
    EnergyResponse zeros;
    zeros.resize(1, 1, 100);
    zeros.bounces = 10;
    CHECK(continueDecay(zeros, uniformContinuation(1.0, 0.020), 60.0) == 0);

    // The direct sound is not touched.
    EnergyResponse direct = traced;
    direct.directAt(0, 0) = { 0.01f, 0.25f, true };
    continueDecay(direct, uniformContinuation(1.0, 0.020), 60.0);
    CHECK(direct.directAt(0, 0).energy == 0.25f);
    CHECK(direct.directAt(0, 0).delaySeconds == 0.01f);
}
