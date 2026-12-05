// [engine][.q10rt60]: reverberation time before and after the Q10 scattering change (P4-08,
// review R5-M1, package P4-12). Hidden: runs only on request (`nowave_tests_engine "[.q10rt60]"`).
//
// For every preset the engine renders the impulse response on the CPU (default emitters, default
// rays and bounces, fixed seeds) twice: with the built-in materials, and with the scattering of
// the six materials that P4-08 changed set back to the value they handed to the simulation before
// (the simulation uses the mean of the 500 Hz and 1 kHz band, MaterialDefinition::toAcoustic()).
// T30 per octave band (125 Hz .. 4 kHz) comes from the Schroeder decay of the band-filtered IR.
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

void fft(std::vector<std::complex<double>>& x, bool inverse)
{
    const std::size_t n = x.size();
    for (std::size_t i = 1, j = 0; i < n; ++i)
    {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap(x[i], x[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1)
    {
        const double angle = (inverse ? 2.0 : -2.0) * std::numbers::pi / static_cast<double>(len);
        const std::complex<double> step = std::polar(1.0, angle);
        for (std::size_t i = 0; i < n; i += len)
        {
            std::complex<double> w = 1.0;
            for (std::size_t k = 0; k < len / 2; ++k, w *= step)
            {
                const auto a = x[i + k];
                const auto b = x[i + k + len / 2] * w;
                x[i + k] = a + b;
                x[i + k + len / 2] = a - b;
            }
        }
    }
    if (inverse)
        for (auto& v : x)
            v /= static_cast<double>(n);
}

/** T30 of the octave band around `centre`: ideal band mask in the spectrum, Schroeder -5..-35 dB. */
double bandT30(const std::vector<std::complex<double>>& spectrum, std::size_t n, double rate, double centre,
               std::size_t length)
{
    const auto lo = static_cast<std::size_t>(std::ceil(centre / std::numbers::sqrt2 * static_cast<double>(n) / rate));
    const auto hi = static_cast<std::size_t>(std::ceil(centre * std::numbers::sqrt2 * static_cast<double>(n) / rate));
    std::vector<std::complex<double>> filtered(n);
    for (std::size_t bin = lo; bin < hi && bin < n / 2; ++bin)
    {
        filtered[bin] = spectrum[bin];
        filtered[n - bin] = std::conj(spectrum[bin]);
    }
    fft(filtered, true);
    std::vector<float> band(length);
    for (std::size_t i = 0; i < length; ++i)
        band[i] = static_cast<float>(filtered[i].real());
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
    const std::size_t length = static_cast<std::size_t>(irs.length);
    std::size_t n = 1;
    while (n < length)
        n <<= 1;
    std::vector<std::complex<double>> spectrum(n);
    const float* ir = irs.path(0, 0);
    for (std::size_t i = 0; i < length; ++i)
        spectrum[i] = ir[i];
    fft(spectrum, false);

    Measured measured;
    measured.seconds = irs.durationSeconds();
    measured.broadband = test::measureRt60(std::span<const float>(ir, length), irs.sampleRate, -5.0, -35.0);
    for (std::size_t band = 0; band < kCentres.size(); ++band)
        measured.t30[band] = bandT30(spectrum, n, irs.sampleRate, kCentres[band], length);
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
