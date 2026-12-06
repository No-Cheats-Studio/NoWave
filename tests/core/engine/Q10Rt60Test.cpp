// [engine][.q10rt60]: reverberation time before and after the Q10 scattering change (P4-08,
// review R5-M1, package P4-12). Hidden: runs only on request (`nowave_tests_engine "[.q10rt60]"`).
//
// For every preset the engine renders the impulse response on the CPU (default emitters, default
// rays and bounces, fixed seeds) twice: with the built-in materials, and with the scattering of
// the six materials that P4-08 changed set back to the value they handed to the simulation before
// (the simulation uses the mean of the 500 Hz and 1 kHz band, MaterialDefinition::toAcoustic()).
// T30 per octave band (125 Hz .. 4 kHz) comes from the Schroeder decay of the band-filtered IR
// (IIR Butterworth octave filter since P5-07; phase-4-q10.md still shows the values of the former
// ideal FFT mask, which read too long for short IRs, see phase-5-rt60.md).
// The table goes to stdout and, if NOWAVE_Q10RT60_OUT names a file, to that file. The test fails
// if a preset is not deterministic (new rendered twice differs) or the "old" patch changed nothing
// in a preset that uses a changed material with a different value.

#include <nowave/engine/Engine.h>
#include <nowave/sim/EmitterLayout.h>
#include <nowave/scene/RoomPresets.h>

#include "support/Schroeder.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <vector>

using namespace nowave;

namespace
{
constexpr std::array<double, 6> kCentres { 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0 };

// Scattering per band before P4-08 (git show f085a0e^:core/resources/materials/<id>.json).
struct OldScattering
{
    const char* id;
    std::array<float, 6> bands;
};
constexpr std::array<OldScattering, 6> kOld {
    OldScattering { "brick_painted", { 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.3036f } },
    OldScattering { "brick_rough", { 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.3036f } },
    OldScattering { "ceiling_tile", { 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1537f } },
    OldScattering { "curtain_heavy", { 0.2f, 0.2f, 0.2f, 0.2262f, 0.5887f, 0.8836f } },
    OldScattering { "curtain_light", { 0.2f, 0.2f, 0.2f, 0.2262f, 0.5887f, 0.8836f } },
    OldScattering { "upholstery", { 0.3f, 0.3f, 0.3f, 0.3f, 0.5887f, 0.8836f } },
};

std::string environment(const char* name)
{
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    std::string result;
    if (_dupenv_s(&value, &size, name) == 0 && value != nullptr)
    {
        result = value;
        std::free(value);
    }
    return result;
#else
    const char* value = std::getenv(name);
    return value ? value : "";
#endif
}

// Octave band filter (P5-07, H2): digital Butterworth band pass of order 2 x 4 between
// centre/sqrt2 and centre*sqrt2 (bilinear transform, prewarped; the design of
// scipy.signal.butter(4, band)). Until P5-07 this test masked the spectrum with an ideal band
// (FFT length = next power of two): the sinc tails of the mask and the circular wrap raised the
// end of short IRs (studio 500 Hz: 0.47 s reported, 0.17 s with this filter; phase-5-rt60.md).
struct OctaveSection
{
    double a1 = 0.0, a2 = 0.0; // numerator 1 - z^-2 for every section
};

std::vector<float> octaveBand(std::span<const float> x, double centre, double rate)
{
    constexpr int kOrder = 4;
    const double fs2 = 2.0 * rate;
    const double wl = fs2 * std::tan(std::numbers::pi * centre / std::numbers::sqrt2 / rate);
    const double wh = fs2 * std::tan(std::numbers::pi * centre * std::numbers::sqrt2 / rate);
    const double bw = wh - wl;
    std::complex<double> denominator = 1.0;
    std::vector<OctaveSection> sections;
    for (int k = 0; k < kOrder; ++k)
    {
        const std::complex<double> p = std::polar(1.0, std::numbers::pi * (2.0 * k + kOrder + 1) / (2.0 * kOrder));
        const std::complex<double> a = p * (bw / 2.0);
        const std::complex<double> d = std::sqrt(a * a - wl * wh);
        for (const std::complex<double> s : { a + d, a - d })
        {
            denominator *= fs2 - s;
            const std::complex<double> z = (fs2 + s) / (fs2 - s);
            if (z.imag() > 0.0)
                sections.push_back({ -2.0 * z.real(), std::norm(z) });
        }
    }
    const double gain = std::real(std::pow(bw, kOrder) * std::pow(fs2, kOrder) / denominator);
    std::vector<double> y(x.size());
    for (std::size_t i = 0; i < x.size(); ++i)
        y[i] = gain * static_cast<double>(x[i]);
    for (const OctaveSection& s : sections)
    {
        double z1 = 0.0, z2 = 0.0; // transposed direct form II
        for (double& v : y)
        {
            const double in = v;
            const double out = in + z1;
            z1 = z2 - s.a1 * out;
            z2 = -in - s.a2 * out;
            v = out;
        }
    }
    std::vector<float> result(y.size());
    for (std::size_t i = 0; i < y.size(); ++i)
        result[i] = static_cast<float>(y[i]);
    return result;
}

/** T30 of the octave band around `centre`: IIR octave filter, Schroeder -5..-35 dB. */
double bandT30(std::span<const float> ir, double rate, double centre)
{
    const std::vector<float> band = octaveBand(ir, centre, rate);
    return test::measureRt60(std::span<const float>(band), rate, -5.0, -35.0);
}

struct Measured
{
    std::array<double, 6> t30 {};
    double broadband { 0.0 };
    double seconds { 0.0 };
};

Measured render(const std::shared_ptr<const RoomMesh>& mesh)
{
    EngineConfig config;
    config.sampleRate = 48000.0;
    config.maxBlockSize = 512;
    config.numSources = 1;
    config.numReceivers = 1;
    config.device = DeviceId::cpu();
    config.cpuThreads = 3;
    Engine engine(config);
    engine.setScene(mesh);
    const EmitterLayout layout = makeEmitterLayout(EmitterTypeSetup {});
    REQUIRE(engine.setEmitters(layout.sources, layout.receivers));
    engine.setSettings(SimulationSettings {});
    const SimulationResult result = engine.simulate();
    INFO(result.error);
    REQUIRE(result.status == SimulationStatus::Ready);
    REQUIRE(result.impulseResponses != nullptr);

    const ImpulseResponseSet& irs = *result.impulseResponses;
    const std::span<const float> ir(irs.path(0, 0), static_cast<std::size_t>(irs.length));

    Measured measured;
    measured.seconds = irs.durationSeconds();
    measured.broadband = test::measureRt60(ir, irs.sampleRate, -5.0, -35.0);
    for (std::size_t band = 0; band < kCentres.size(); ++band)
        measured.t30[band] = bandT30(ir, irs.sampleRate, kCentres[band]);
    return measured;
}

/** Copy of the preset mesh; `old` sets the scattering of the six changed materials back. Returns the count patched. */
std::shared_ptr<const RoomMesh> presetMesh(RoomPresetId preset, bool old, int& patched)
{
    const auto mesh = RoomPresets::createMesh(preset);
    REQUIRE(mesh != nullptr);
    auto copy = std::make_shared<RoomMesh>(*mesh);
    patched = 0;
    if (old)
    {
        for (AcousticMaterial& material : copy->materials)
            for (const OldScattering& entry : kOld)
                if (material.id == entry.id)
                {
                    const float value = 0.5f * (entry.bands[2] + entry.bands[3]); // midFrequencyScattering
                    if (value != material.scattering)
                        ++patched;
                    material.scattering = value;
                }
    }
    return copy;
}
} // namespace

TEST_CASE("Q10 RT60 report: T30 per octave band before and after the P4-08 scattering change",
          "[engine][.q10rt60]")
{
    const std::array<std::pair<RoomPresetId, const char*>, 5> presets {
        std::pair { RoomPresetId::Studio, "studio" },
        std::pair { RoomPresetId::LivingRoom, "living_room" },
        std::pair { RoomPresetId::Classroom, "classroom" },
        std::pair { RoomPresetId::ConcertHall, "concert_hall" },
        std::pair { RoomPresetId::GlassAtrium, "glass_atrium" },
    };

    std::string table = "preset;band_hz;t30_old_s;t30_new_s;delta_pct;patched_materials\n";
    char line[256];
    for (const auto& [preset, key] : presets)
    {
        int patched = 0;
        int unused = 0;
        const Measured now = render(presetMesh(preset, false, unused));
        const Measured again = render(presetMesh(preset, false, unused));
        const Measured before = render(presetMesh(preset, true, patched));

        // Deterministic: the same scene renders the same IR.
        for (std::size_t band = 0; band < 6; ++band)
            CHECK(again.t30[band] == now.t30[band]);
        CHECK(again.broadband == now.broadband);

        for (std::size_t band = 0; band < 7; ++band)
        {
            const double a = band < 6 ? before.t30[band] : before.broadband;
            const double b = band < 6 ? now.t30[band] : now.broadband;
            const double delta = a > 0.0 ? (b - a) / a * 100.0 : 0.0;
            std::snprintf(line, sizeof line, "%s;%s;%.4f;%.4f;%+.2f;%d\n", key,
                          band < 6 ? std::to_string(static_cast<int>(kCentres[band])).c_str() : "broadband", a, b, delta,
                          patched);
            table += line;
        }
        // The patch must have changed something where the preset uses a changed value.
        if (patched > 0)
            CHECK((before.broadband != now.broadband || before.t30 != now.t30));
    }
    std::fputs(table.c_str(), stdout);
    const std::string out = environment("NOWAVE_Q10RT60_OUT");
    if (!out.empty())
        std::ofstream(out) << table;
}
