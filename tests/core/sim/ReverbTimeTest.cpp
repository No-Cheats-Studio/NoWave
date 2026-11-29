// Validates the GPU raytracer and its CPU port against the classical reverberation-time formulas
// in a shoebox room, per octave band: T60 from the Schroeder decay of each band's energy histogram
// (direct sound included) against Eyring, +-20 %. Without a Vulkan GPU the GPU tests are skipped.

#include "SimTestScenes.h"

#include "support/Schroeder.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <span>
#include <vector>

using namespace nowave;
using namespace nowave::test;

namespace
{
const Shoebox kRoom { 6.0f, 4.0f, 5.0f };

// Absorption per band around a mid value; the 500 Hz and 1 kHz bands carry the mid value, so
// they compare with the former three-band test (phase-1 P01-11).
BandAbsorption spreadAround(float mid)
{
    return { mid - 0.05f, mid - 0.025f, mid, mid, mid + 0.05f, mid + 0.10f };
}

// Traces the shoebox and checks every band's T60 against Eyring, tolerance +-20 %.
void checkReverbTime(Backend backend, float midAbsorption, float scattering, int bounces)
{
    const BandAbsorption absorption = spreadAround(midAbsorption);
    const auto raytracer =
        prepareBackend(backend, makeShoeboxMesh(kRoom, makeMaterial(absorption, scattering)));

    TraceRequest request;
    request.emitters.sources = { emitter({ 1.5f, 1.2f, 1.0f }, { 0.0f, 0.0f, 1.0f }) };
    request.emitters.receivers = { emitter({ 4.2f, 1.5f, 3.6f }, { 0.0f, 0.0f, -1.0f }) };
    request.raysPerSource = kMaxRayCount / 2;
    request.maxBounces = bounces;
    request.maxSeconds = 1.5;
    const EnergyResponse response = traceOrFail(*raytracer, request);

    const DirectPath& direct = response.directAt(0, 0);
    REQUIRE(direct.visible);
    const auto directBin = static_cast<std::size_t>(direct.delaySeconds / response.binSeconds);
    REQUIRE(directBin < static_cast<std::size_t>(response.numBins));

    for (int band = 0; band < kBandCount; ++band)
    {
        // Amplitude-like sequence whose squares are the bin energies (Schroeder squares them).
        std::vector<float> amplitude(static_cast<std::size_t>(response.numBins));
        const float* histogram = response.histogram(0, 0, band);
        for (int bin = 0; bin < response.numBins; ++bin)
        {
            double energy = histogram[bin];
            if (static_cast<std::size_t>(bin) == directBin)
                energy += direct.energy;
            amplitude[static_cast<std::size_t>(bin)] = static_cast<float>(std::sqrt(energy));
        }
        const double measured =
            measureRt60(std::span<const float>(amplitude), 1.0 / response.binSeconds, -5.0, -25.0);
        const double alpha = absorption[static_cast<std::size_t>(band)];
        const double eyring = eyringRt60(kRoom.volume(), kRoom.surface(), alpha);
        const double error = measured > 0.0 ? (measured - eyring) / eyring : 1.0;
        std::printf("band %4.0f Hz, alpha=%.3f scatter=%.2f: measured T60=%.3f s, "
                    "Eyring=%.3f s, deviation=%+.1f %%\n",
                    kBandCenters[static_cast<std::size_t>(band)], alpha, scattering, measured,
                    eyring, error * 100.0);

        INFO("band " << band << ": measured T60 " << measured << " s, Eyring " << eyring << " s");
        CHECK(measured > 0.0);
        CHECK(std::abs(error) <= 0.20);
    }
}
} // namespace

TEST_CASE("RT60 of a shoebox matches Eyring in all bands, alpha around 0.20", "[sim][gpu][rt60]")
{
    checkReverbTime(Backend::Gpu, 0.20f, 0.30f, 64);
}

TEST_CASE("RT60 of a shoebox matches Eyring in all bands, alpha around 0.35", "[sim][gpu][rt60]")
{
    checkReverbTime(Backend::Gpu, 0.35f, 0.30f, 48);
}

TEST_CASE("RT60 of a shoebox matches Eyring in all bands, alpha around 0.50", "[sim][gpu][rt60]")
{
    checkReverbTime(Backend::Gpu, 0.50f, 0.30f, 32);
}

TEST_CASE("CPU: RT60 of a shoebox matches Eyring in all bands, alpha around 0.20", "[sim][cpu][rt60]")
{
    checkReverbTime(Backend::Cpu, 0.20f, 0.30f, 64);
}

TEST_CASE("CPU: RT60 of a shoebox matches Eyring in all bands, alpha around 0.35", "[sim][cpu][rt60]")
{
    checkReverbTime(Backend::Cpu, 0.35f, 0.30f, 48);
}

TEST_CASE("CPU: RT60 of a shoebox matches Eyring in all bands, alpha around 0.50", "[sim][cpu][rt60]")
{
    checkReverbTime(Backend::Cpu, 0.50f, 0.30f, 32);
}
