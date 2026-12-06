// RT60 diagnosis of the furnished presets (phase-5 plan P5-07, decision P4-12-5). Registered by
// P5-01; P5-07 adds the hidden case [.rt60diag] (hypotheses H1-H5, report phase-5-rt60.md).
// Hidden: runs only on request (`nowave_tests_engine "[.rt60diag]"`, about 40 s Release).
// P5-07b (decision P5-Q11 A2) adds the registered cases [engine][rt60] at the end: the room
// statistics behind the statistical late decay (scene/RoomStatistics.h) and the engine T30 of the
// five furnished presets at the default bounces within +-20 % of Eyring V1 (garage informative).
//
// Per preset:
// - engine: Engine::simulate() on the CPU (default emitters = the preset's keep-clear positions,
//   default rays, fixed seeds) at 10 (default) and 16 (maximum) bounces; T30, T20 and EDT per
//   octave band of the IR, band-filtered with an IIR Butterworth octave filter (order 2 x 4, as
//   scipy butter(4, band)); IR length. The default render runs twice and must be identical.
// - H2: the same engine IR measured with the former Q10 method (ideal FFT mask, FFT length = next
//   power of two) and with 4x zero padding, next to the IIR value.
// - trace: the CPU raytracer directly (as checkReverbTime) with the product's rays and receiver
//   radius at 4, 10, 16, 32, 64 and 128 bounces; the same values from the band histogram (direct
//   sound included), the time of the last bin, and the three strongest single taps ("spikes").
// - raystats: energy-weighted mean free path and loss per reflection of the traced ray paths
//   (32 bounces), as a predicted T60 per band for the bounce windows 1-9, 10-19, 20-31 and 1-31.
// - ref: a smooth reference (kMaxRayCount rays, receiver radius 0.5 m) at 10 .. 128 bounces, plus
//   the 10 and 128 bounce references through estimateIrLength and synthesizeIr (synthesis check),
//   and the product trace at 10 bounces synthesised with a 60 and a 100 dB dynamic range.
// - controls on the reference at 128 bounces, one variable each: furniture off, uniform
//   (area-weighted mean) absorption, scattering 1.0, and both.
// - Eyring twice: V1 as PresetSceneTests (V = floor triangles x height, S = all triangles), V2 with
//   the furniture volume taken off and the floor contact faces of the furniture removed from S.
// The table goes to stdout and, if NOWAVE_RT60DIAG_OUT names a directory, to rt60diag.csv,
// eyring.csv and notes.txt there, with the band histograms of every trace (hist_*, ref_*). The
// case fails while the engine T30 at default bounces is outside +-15 % of Eyring V1 at 500 Hz or
// 1 kHz (five furnished presets, the garage is informative), and if two engine renders differ.

#include <nowave/engine/Engine.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneBuilder.h>
#include <nowave/sim/EmitterLayout.h>
#include <nowave/synthesis/IrLength.h>
#include <nowave/synthesis/IrSynthesizer.h>

#include "SimTestScenes.h"
#include "scene/RoomStatistics.h"
#include "support/Schroeder.h"
#include "support/Shoebox.h"

#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace rt60diag
{
using namespace nowave;

constexpr std::array<double, 6> kOctaves { 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0 };
constexpr double kRate = 48000.0;

std::string env(const char* name)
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

// ------------------------------------------------------------------ octave filter (IIR)
// test::octaveBand (support/Schroeder): digital Butterworth band pass of order 2 x 4 between
// centre/sqrt2 and centre*sqrt2 (bilinear, prewarped), the design of scipy.signal.butter(4, band).
std::vector<float> bandFilter(std::span<const float> x, double centre, double rate)
{
    return test::octaveBand(x, centre, rate);
}

// ------------------------------------------------------------------ decay values
struct Decay
{
    double t30 = -1.0, t20 = -1.0, edt = -1.0;
};

Decay decayOf(std::span<const float> amplitude, double rate)
{
    return { test::measureRt60(amplitude, rate, -5.0, -35.0), test::measureRt60(amplitude, rate, -5.0, -25.0),
             test::measureRt60(amplitude, rate, 0.0, -10.0) };
}

std::array<Decay, 6> irDecay(std::span<const float> ir, double rate)
{
    std::array<Decay, 6> result {};
    for (std::size_t b = 0; b < kOctaves.size(); ++b)
    {
        const auto band = bandFilter(ir, kOctaves[b], rate);
        result[b] = decayOf(band, rate);
    }
    return result;
}

/** Band decay from the histogram of path (0, 0), direct sound in its bin (checkReverbTime). */
std::array<Decay, 6> histogramDecay(const EnergyResponse& response)
{
    std::array<Decay, 6> result {};
    const DirectPath& direct = response.directAt(0, 0);
    const auto directBin = static_cast<int>(direct.delaySeconds / response.binSeconds);
    for (int band = 0; band < kBandCount; ++band)
    {
        std::vector<float> amplitude(static_cast<std::size_t>(response.numBins));
        const float* histogram = response.histogram(0, 0, band);
        for (int bin = 0; bin < response.numBins; ++bin)
        {
            double energy = histogram[bin];
            if (direct.visible && bin == directBin)
                energy += direct.energy;
            amplitude[static_cast<std::size_t>(bin)] = static_cast<float>(std::sqrt(energy));
        }
        result[static_cast<std::size_t>(band)] = decayOf(amplitude, 1.0 / response.binSeconds);
    }
    return result;
}

double lastBinSeconds(const EnergyResponse& response)
{
    int last = -1;
    for (int band = 0; band < kBandCount; ++band)
    {
        const float* histogram = response.histogram(0, 0, band);
        for (int bin = response.numBins; bin-- > 0;)
            if (histogram[bin] > 0.0f)
            {
                last = std::max(last, bin);
                break;
            }
    }
    return (last + 1) * response.binSeconds;
}

// ------------------------------------------------------------------ Eyring
struct Eyring
{
    double volume = 0.0, surface = 0.0;
    double t500 = 0.0, t1k = 0.0;
};

double triangleArea(const RoomMesh& mesh, const Triangle& t, glm::vec3* normal = nullptr)
{
    const glm::vec3& a = mesh.vertices[t.i0].position;
    const glm::vec3& b = mesh.vertices[t.i1].position;
    const glm::vec3& c = mesh.vertices[t.i2].position;
    const glm::vec3 n = glm::cross(b - a, c - a);
    const double length = static_cast<double>(glm::length(n));
    if (normal != nullptr)
        *normal = length > 0.0 ? n / static_cast<float>(length) : glm::vec3(0.0f);
    return 0.5 * length;
}

double signedVolume(const RoomMesh& mesh, const Triangle& t)
{
    const glm::dvec3 a(mesh.vertices[t.i0].position);
    const glm::dvec3 b(mesh.vertices[t.i1].position);
    const glm::dvec3 c(mesh.vertices[t.i2].position);
    return glm::dot(a, glm::cross(b, c)) / 6.0;
}

/** V1: PresetSceneTests::eyring (floor triangles at y = 0 times the height, all triangles in S). */
Eyring eyringV1(const RoomMesh& mesh)
{
    double floorArea = 0.0, surface = 0.0, a500 = 0.0, a1k = 0.0;
    for (const Triangle& t : mesh.triangles)
    {
        const double area = triangleArea(mesh, t);
        surface += area;
        const glm::vec3& a = mesh.vertices[t.i0].position;
        const glm::vec3& b = mesh.vertices[t.i1].position;
        const glm::vec3& c = mesh.vertices[t.i2].position;
        if (a.y == 0.0f && b.y == 0.0f && c.y == 0.0f)
            floorArea += area;
        const AcousticMaterial& m = mesh.materials[t.materialId];
        a500 += area * static_cast<double>(m.absorption[2]);
        a1k += area * static_cast<double>(m.absorption[3]);
    }
    Eyring e;
    e.volume = floorArea * static_cast<double>(mesh.bounds.max.y);
    e.surface = surface;
    e.t500 = test::eyringRt60(e.volume, surface, a500 / surface);
    e.t1k = test::eyringRt60(e.volume, surface, a1k / surface);
    return e;
}

/** V2: air volume (shell volume minus the closed furniture hulls, divergence theorem) and the
 *  surface without the furniture's floor contact faces and the floor they cover. */
Eyring eyringV2(const BuiltScene& built)
{
    const RoomMesh& mesh = *built.mesh;
    std::vector<char> furniture(mesh.triangles.size(), 0);
    double furnitureVolume = 0.0;
    for (const FurnitureInstance& f : built.furniture)
    {
        double v = 0.0;
        for (std::uint32_t i = f.firstTriangle; i < f.firstTriangle + f.triangleCount && i < mesh.triangles.size(); ++i)
        {
            furniture[i] = 1;
            v += signedVolume(mesh, mesh.triangles[i]);
        }
        furnitureVolume += std::abs(v);
    }
    double shellVolume = 0.0, surface = 0.0, a500 = 0.0, a1k = 0.0, floorArea = 0.0, floorA500 = 0.0,
           floorA1k = 0.0, contact = 0.0, contactA500 = 0.0, contactA1k = 0.0;
    for (std::size_t i = 0; i < mesh.triangles.size(); ++i)
    {
        const Triangle& t = mesh.triangles[i];
        glm::vec3 n;
        const double area = triangleArea(mesh, t, &n);
        const AcousticMaterial& m = mesh.materials[t.materialId];
        surface += area;
        a500 += area * static_cast<double>(m.absorption[2]);
        a1k += area * static_cast<double>(m.absorption[3]);
        const bool atFloor = mesh.vertices[t.i0].position.y < 1e-3f && mesh.vertices[t.i1].position.y < 1e-3f
                             && mesh.vertices[t.i2].position.y < 1e-3f && std::abs(n.y) > 0.99f;
        if (furniture[i] == 0)
        {
            shellVolume += signedVolume(mesh, t);
            if (atFloor)
            {
                floorArea += area;
                floorA500 += area * static_cast<double>(m.absorption[2]);
                floorA1k += area * static_cast<double>(m.absorption[3]);
            }
        }
        else if (atFloor)
        {
            contact += area;
            contactA500 += area * static_cast<double>(m.absorption[2]);
            contactA1k += area * static_cast<double>(m.absorption[3]);
        }
    }
    const double floorAlpha500 = floorArea > 0.0 ? floorA500 / floorArea : 0.0;
    const double floorAlpha1k = floorArea > 0.0 ? floorA1k / floorArea : 0.0;
    Eyring e;
    e.volume = std::abs(shellVolume) - furnitureVolume;
    e.surface = surface - 2.0 * contact;
    const double s500 = a500 - contactA500 - contact * floorAlpha500;
    const double s1k = a1k - contactA1k - contact * floorAlpha1k;
    e.t500 = test::eyringRt60(e.volume, e.surface, s500 / e.surface);
    e.t1k = test::eyringRt60(e.volume, e.surface, s1k / e.surface);
    return e;
}

// ------------------------------------------------------------------ simulation paths
EmitterLayout presetEmitters()
{
    return makeEmitterLayout(EmitterTypeSetup {}); // the presets keep x = +-2 m, z = 0 clear
}

std::vector<float> engineIr(const std::shared_ptr<const RoomMesh>& mesh, int bounces)
{
    EngineConfig config;
    config.sampleRate = kRate;
    config.maxBlockSize = 512;
    config.numSources = 1;
    config.numReceivers = 1;
    config.device = DeviceId::cpu();
    config.cpuThreads = 3;
    Engine engine(config);
    engine.setScene(mesh);
    const EmitterLayout layout = presetEmitters();
    REQUIRE(engine.setEmitters(layout.sources, layout.receivers));
    SimulationSettings settings;
    settings.bounces = bounces;
    engine.setSettings(settings);
    const SimulationResult result = engine.simulate();
    INFO(result.error);
    REQUIRE(result.status == SimulationStatus::Ready);
    REQUIRE(result.impulseResponses != nullptr);
    const ImpulseResponseSet& irs = *result.impulseResponses;
    return { irs.path(0, 0), irs.path(0, 0) + irs.length };
}

/** Trace settings: the product's (default rays, receiver radius 0.2 m) or the smooth reference
 *  (kMaxRayCount rays, radius 0.5 m: many more sphere hits, near-field clamp at 0.5 m). */
struct TraceSetup
{
    int rays = kDefaultRayCount;
    float radius = kDefaultReceiverRadius;
};
constexpr TraceSetup kReference { kMaxRayCount, 0.5f };

EnergyResponse traceResponse(const RoomMesh& mesh, int bounces, TraceSetup setup = {},
                             std::vector<RayTap>* taps = nullptr, std::vector<RaySegment>* paths = nullptr)
{
    const auto raytracer = test::prepareBackend(test::Backend::Cpu, mesh);
    TraceRequest request;
    request.emitters = presetEmitters();
    request.raysPerSource = setup.rays;
    request.receiverRadius = setup.radius;
    request.maxBounces = bounces;
    request.maxSeconds = kMaxIrSeconds;
    request.recordRayPaths = paths != nullptr;
    return test::traceOrFail(*raytracer, request, taps, paths);
}

/** The largest reflected taps of path (0, 0): kind (1 specular, 2 diffuse), time and share of
 *  the reflected energy at 500 Hz. */
std::string topTaps(const std::vector<RayTap>& taps, int count)
{
    double total = 0.0;
    std::vector<const RayTap*> reflected;
    for (const RayTap& t : taps)
        if (t.kind != static_cast<std::int32_t>(RayTapKind::Direct) && t.source == 0 && t.receiver == 0)
        {
            total += t.energy[2];
            reflected.push_back(&t);
        }
    std::sort(reflected.begin(), reflected.end(), [](const RayTap* a, const RayTap* b) { return a->energy[2] > b->energy[2]; });
    std::string text;
    char line[160];
    std::size_t specular = 0;
    for (const RayTap* t : reflected)
        specular += t->kind == 1 ? 1 : 0;
    std::snprintf(line, sizeof line, "taps %zu (specular %zu)", reflected.size(), specular);
    text += line;
    for (int i = 0; i < count && i < static_cast<int>(reflected.size()); ++i)
    {
        std::snprintf(line, sizeof line, " | kind %d t %.4f s share %.1f %%", static_cast<int>(reflected[static_cast<std::size_t>(i)]->kind),
                      reflected[static_cast<std::size_t>(i)]->timeSeconds,
                      total > 0.0 ? reflected[static_cast<std::size_t>(i)]->energy[2] / total * 100.0 : 0.0);
        text += line;
    }
    return text;
}

/** Ray statistics from the recorded ray paths (reflectionIndex >= 0 = the ray's own segments,
 *  in order per ray): energy-weighted mean free path between reflections and the energy kept per
 *  reflection per band, over the reflections firstBounce .. lastBounce - 1. Predicted T60 of a
 *  diffuse decay = 60 / (-10 log10(kept) * c / meanFreePath). */
std::string rayStatistics(const std::vector<RaySegment>& segments, int firstBounce, int lastBounce)
{
    double weightedLength = 0.0, weight = 0.0;
    std::array<double, 6> before {}, after {};
    std::size_t pairs = 0;
    const RaySegment* previous = nullptr;
    for (const RaySegment& s : segments)
    {
        if (s.reflectionIndex < 0)
            continue;
        if (previous != nullptr && s.reflectionIndex == previous->reflectionIndex + 1
            && previous->reflectionIndex >= firstBounce && previous->reflectionIndex < lastBounce)
        {
            const double dx = previous->end[0] - previous->start[0], dy = previous->end[1] - previous->start[1],
                         dz = previous->end[2] - previous->start[2];
            double mean = 0.0;
            for (int b = 0; b < kBandCount; ++b)
                mean += previous->energy[b] / kBandCount;
            if (previous->reflectionIndex >= 1)
            {
                weightedLength += mean * std::sqrt(dx * dx + dy * dy + dz * dz);
                weight += mean;
            }
            for (std::size_t b = 0; b < 6; ++b)
            {
                before[b] += previous->energy[b];
                after[b] += s.energy[b];
            }
            ++pairs;
        }
        previous = &s;
    }
    const double mfp = weight > 0.0 ? weightedLength / weight : 0.0;
    char line[512];
    std::snprintf(line, sizeof line, "bounces %d-%d: pairs %zu mfp %.2f m, T60 pred", firstBounce, lastBounce - 1, pairs, mfp);
    std::string text = line;
    for (std::size_t b = 0; b < 6; ++b)
    {
        const double kept = before[b] > 0.0 ? after[b] / before[b] : 0.0;
        const double t60 = (kept > 0.0 && kept < 1.0 && mfp > 0.0)
                               ? 60.0 / (-10.0 * std::log10(kept) * kDefaultSpeedOfSound / mfp)
                               : -1.0;
        std::snprintf(line, sizeof line, " %.0f:%.3f", kOctaves[b], t60);
        text += line;
    }
    return text;
}

// ------------------------------------------------------------------ H2: the Q10 measurement
void fftInPlace(std::vector<std::complex<double>>& x, bool inverse)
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

/** T30 as Q10Rt60Test::bandT30 (ideal band mask in the spectrum), FFT length = pad x the next
 *  power of two >= the IR length; pad 1 is the P4-12 measurement. */
double maskT30(std::span<const float> ir, double centre, double rate, std::size_t pad)
{
    std::size_t n = 1;
    while (n < ir.size())
        n <<= 1;
    n *= pad;
    std::vector<std::complex<double>> spectrum(n);
    for (std::size_t i = 0; i < ir.size(); ++i)
        spectrum[i] = ir[i];
    fftInPlace(spectrum, false);
    const auto lo = static_cast<std::size_t>(std::ceil(centre / std::numbers::sqrt2 * static_cast<double>(n) / rate));
    const auto hi = static_cast<std::size_t>(std::ceil(centre * std::numbers::sqrt2 * static_cast<double>(n) / rate));
    std::vector<std::complex<double>> filtered(n);
    for (std::size_t bin = lo; bin < hi && bin < n / 2; ++bin)
    {
        filtered[bin] = spectrum[bin];
        filtered[n - bin] = std::conj(spectrum[bin]);
    }
    fftInPlace(filtered, true);
    std::vector<float> band(ir.size());
    for (std::size_t i = 0; i < ir.size(); ++i)
        band[i] = static_cast<float>(filtered[i].real());
    return test::measureRt60(std::span<const float>(band), rate, -5.0, -35.0);
}

std::vector<float> synthIr(const EnergyResponse& response, double dynamicRangeDb)
{
    const IrLength length = estimateIrLength(response, dynamicRangeDb, kMaxIrSeconds, std::size_t(1) << 30,
                                             response.numSources * response.numReceivers, kRate);
    SynthesisSettings settings;
    settings.sampleRate = kRate;
    settings.lengthSamples = length.samples;
    settings.seed = Engine::kSynthesisSeed;
    const ImpulseResponseSet irs = synthesizeIr(response, settings);
    return { irs.path(0, 0), irs.path(0, 0) + irs.length };
}

void writeHistogram(const std::string& dir, const std::string& name, const EnergyResponse& r)
{
    if (dir.empty())
        return;
    std::ofstream out(dir + "/" + name);
    const DirectPath& d = r.directAt(0, 0);
    out << "# binSeconds=" << r.binSeconds << " bounces=" << r.bounces << " rays=" << r.rays
        << " directDelay=" << d.delaySeconds << " directEnergy=" << d.energy << " visible=" << d.visible << "\n";
    out << "bin;e125;e250;e500;e1k;e2k;e4k\n";
    int last = static_cast<int>(lastBinSeconds(r) / r.binSeconds);
    char line[256];
    for (int bin = 0; bin < std::min(last + 1, r.numBins); ++bin)
    {
        std::snprintf(line, sizeof line, "%d;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g\n", bin, r.energyAt(0, 0, 0, bin),
                      r.energyAt(0, 0, 1, bin), r.energyAt(0, 0, 2, bin), r.energyAt(0, 0, 3, bin),
                      r.energyAt(0, 0, 4, bin), r.energyAt(0, 0, 5, bin));
        out << line;
    }
}

struct Row
{
    std::string preset, path;
    int bounces = 0;
    double seconds = 0.0;
    std::array<Decay, 6> decay {};
};

std::string rowsToCsv(const std::vector<Row>& rows)
{
    std::string text = "preset;path;bounces;band_hz;t30_s;t20_s;edt_s;length_s\n";
    char line[256];
    for (const Row& r : rows)
        for (std::size_t b = 0; b < kOctaves.size(); ++b)
        {
            std::snprintf(line, sizeof line, "%s;%s;%d;%d;%.4f;%.4f;%.4f;%.3f\n", r.preset.c_str(), r.path.c_str(),
                          r.bounces, static_cast<int>(kOctaves[b]), r.decay[b].t30, r.decay[b].t20, r.decay[b].edt,
                          r.seconds);
            text += line;
        }
    return text;
}

std::shared_ptr<RoomMesh> uniformAbsorption(const RoomMesh& mesh)
{
    std::array<double, 6> sum {};
    double surface = 0.0;
    for (const Triangle& t : mesh.triangles)
    {
        const double area = triangleArea(mesh, t);
        surface += area;
        for (std::size_t b = 0; b < 6; ++b)
            sum[b] += area * static_cast<double>(mesh.materials[t.materialId].absorption[b]);
    }
    auto copy = std::make_shared<RoomMesh>(mesh);
    for (AcousticMaterial& m : copy->materials)
        for (std::size_t b = 0; b < 6; ++b)
            m.absorption[b] = static_cast<float>(sum[b] / surface);
    return copy;
}

std::shared_ptr<RoomMesh> fullScattering(const RoomMesh& mesh)
{
    auto copy = std::make_shared<RoomMesh>(mesh);
    for (AcousticMaterial& m : copy->materials)
        m.scattering = 1.0f;
    return copy;
}

BuiltScene buildPreset(RoomPresetId id, bool furnished)
{
    Result<SceneDocument> scene = RoomPresets::sceneDocument(id);
    REQUIRE(scene.ok());
    SceneDocument document = *scene.value;
    document.furnishing.enabled = furnished;
    if (!furnished)
    {
        document.overrides.clear();
        document.added.clear();
    }
    Result<BuiltScene> built = buildScene(document);
    REQUIRE(built.ok());
    return std::move(*built.value);
}
} // namespace rt60diag

// Registered since P5-07b (the filter moved to support/Schroeder and serves the [rt60] cases).
TEST_CASE("RT60: the IIR octave filter of the RT60 tests matches the Butterworth design", "[engine][rt60]")
{
    using namespace rt60diag;
    for (const double centre : kOctaves)
    {
        const test::OctaveBandFilter filter = test::octaveBandFilter(centre, kRate);
        INFO("centre " << centre);
        CHECK(std::abs(filter.magnitude(centre, kRate) - 1.0) < 0.02);
        CHECK(std::abs(filter.magnitude(centre / std::numbers::sqrt2, kRate) - std::numbers::sqrt2 / 2.0) < 0.02);
        CHECK(std::abs(filter.magnitude(centre * std::numbers::sqrt2, kRate) - std::numbers::sqrt2 / 2.0) < 0.02);
        CHECK(filter.magnitude(centre * 4.0, kRate) < 0.01);
        CHECK(filter.magnitude(centre / 4.0, kRate) < 0.01);
    }
}

TEST_CASE("RT60 diagnosis: raytraced T30 of the furnished presets against Eyring", "[engine][.rt60diag]")
{
    using namespace rt60diag;
    const std::string dir = env("NOWAVE_RT60DIAG_OUT");
    const std::array<std::pair<RoomPresetId, const char*>, 6> presets {
        std::pair { RoomPresetId::Studio, "studio" },
        std::pair { RoomPresetId::LivingRoom, "living_room" },
        std::pair { RoomPresetId::Classroom, "classroom" },
        std::pair { RoomPresetId::ConcertHall, "concert_hall" },
        std::pair { RoomPresetId::GlassAtrium, "glass_atrium" },
        std::pair { RoomPresetId::ParkingGarage, "parking_garage" },
    };

    std::vector<Row> rows;
    std::string eyringText = "preset;variant;volume_m3;surface_m2;t500_s;t1k_s\n";
    std::string notes;
    char line[512];
    struct Verdict
    {
        std::string preset;
        double t500, t1k, e500, e1k;
    };
    std::vector<Verdict> verdicts;
    for (const auto& [preset, key] : presets)
    {
        const BuiltScene built = buildPreset(preset, true);
        const auto reference = RoomPresets::createMesh(preset);
        REQUIRE(reference != nullptr);
        CHECK(reference->triangles.size() == built.mesh->triangles.size());
        const BuiltScene bare = buildPreset(preset, false);
        const std::shared_ptr<const RoomMesh> mesh = built.mesh;

        const Eyring v1 = eyringV1(*mesh);
        const Eyring v2 = eyringV2(built);
        const Eyring v1bare = eyringV1(*bare.mesh);
        for (const auto& [name, e] : { std::pair { "V1", v1 }, std::pair { "V2", v2 }, std::pair { "V1_bare", v1bare } })
        {
            std::snprintf(line, sizeof line, "%s;%s;%.1f;%.1f;%.3f;%.3f\n", key, name, e.volume, e.surface, e.t500,
                          e.t1k);
            eyringText += line;
        }

        // Engine (the product path) at the default and the maximum bounces; the default twice.
        for (const int bounces : { kDefaultRayBounces, kMaxRayBounces })
        {
            const std::vector<float> ir = engineIr(mesh, bounces);
            Row row { key, "engine", bounces, static_cast<double>(ir.size()) / kRate, irDecay(ir, kRate) };
            rows.push_back(row);
            if (bounces == kDefaultRayBounces)
            {
                const std::vector<float> again = engineIr(mesh, bounces);
                CHECK(again == ir);
                verdicts.push_back({ key, row.decay[2].t30, row.decay[3].t30, v1.t500, v1.t1k });
                // H2: the Q10 measurement (ideal mask, FFT length = next power of two) against
                // 4x zero padding and the IIR filter, same IR.
                std::snprintf(line, sizeof line, "H2 %s: T30 500 Hz mask %.4f, mask 4x %.4f, iir %.4f | 1 kHz mask %.4f, mask 4x %.4f, iir %.4f\n",
                              key, maskT30(ir, 500.0, kRate, 1), maskT30(ir, 500.0, kRate, 4), row.decay[2].t30,
                              maskT30(ir, 1000.0, kRate, 1), maskT30(ir, 1000.0, kRate, 4), row.decay[3].t30);
                notes += line;
            }
        }

        // Raytracer histograms with the product's rays and radius.
        for (const int bounces : { 4, 10, 16, 32, 64, 128 })
        {
            std::vector<RayTap> taps;
            const EnergyResponse response = traceResponse(*mesh, bounces, {}, &taps);
            rows.push_back({ key, "trace", bounces, lastBinSeconds(response), histogramDecay(response) });
            writeHistogram(dir, std::string("hist_") + key + "_" + std::to_string(bounces) + ".csv", response);
            if (bounces == 10 || bounces == 16 || bounces == 128)
            {
                std::snprintf(line, sizeof line, "spikes %s %d: %s\n", key, bounces, topTaps(taps, 3).c_str());
                notes += line;
            }
        }

        // Ray statistics (product rays, 32 bounces).
        {
            std::vector<RaySegment> paths;
            traceResponse(*mesh, 32, {}, nullptr, &paths);
            for (const auto& [first, last] : { std::pair { 1, 10 }, std::pair { 10, 20 }, std::pair { 20, 32 }, std::pair { 1, 32 } })
            {
                std::snprintf(line, sizeof line, "raystats %s %s\n", key, rayStatistics(paths, first, last).c_str());
                notes += line;
            }
        }

        // Smooth reference (8192 rays, radius 0.5 m) at 10 .. 128 bounces, plus its synthesis.
        for (const int bounces : { 10, 16, 32, 64, 128 })
        {
            std::vector<RayTap> taps;
            const EnergyResponse response = traceResponse(*mesh, bounces, kReference, &taps);
            rows.push_back({ key, "ref", bounces, lastBinSeconds(response), histogramDecay(response) });
            writeHistogram(dir, std::string("ref_") + key + "_" + std::to_string(bounces) + ".csv", response);
            if (bounces == 10 || bounces == 128)
            {
                const std::vector<float> ir = synthIr(response, 60.0);
                rows.push_back({ key, "ref_synth", bounces, static_cast<double>(ir.size()) / kRate, irDecay(ir, kRate) });
                std::snprintf(line, sizeof line, "spikes ref %s %d: %s\n", key, bounces, topTaps(taps, 3).c_str());
                notes += line;
            }
            if (bounces == 10)
                for (const double range : { 60.0, 100.0 })
                {
                    const std::vector<float> ir = synthIr(traceResponse(*mesh, 10), range);
                    rows.push_back({ key, range == 60.0 ? "synth60" : "synth100", 10,
                                     static_cast<double>(ir.size()) / kRate, irDecay(ir, kRate) });
                }
        }

        // Controls on the reference at 128 bounces, one variable each.
        {
            const EnergyResponse r = traceResponse(*bare.mesh, 128, kReference);
            rows.push_back({ key, "ctl_bare", 128, lastBinSeconds(r), histogramDecay(r) });
        }
        {
            const EnergyResponse r = traceResponse(*uniformAbsorption(*mesh), 128, kReference);
            rows.push_back({ key, "ctl_uniform_alpha", 128, lastBinSeconds(r), histogramDecay(r) });
        }
        {
            const EnergyResponse r = traceResponse(*fullScattering(*mesh), 128, kReference);
            rows.push_back({ key, "ctl_scatter1", 128, lastBinSeconds(r), histogramDecay(r) });
        }
        {
            const EnergyResponse r = traceResponse(*uniformAbsorption(*fullScattering(*mesh)), 128, kReference);
            rows.push_back({ key, "ctl_uniform_scatter1", 128, lastBinSeconds(r), histogramDecay(r) });
        }
        std::printf("rt60diag: %s done\n", key);
    }

    const std::string table = rowsToCsv(rows);
    std::fputs(eyringText.c_str(), stdout);
    std::fputs(notes.c_str(), stdout);
    std::fputs(table.c_str(), stdout);
    if (!dir.empty())
    {
        std::ofstream(dir + "/rt60diag.csv") << table;
        std::ofstream(dir + "/eyring.csv") << eyringText;
        std::ofstream(dir + "/notes.txt") << notes;
    }

    // Engine T30 at default bounces against Eyring V1 (furnished presets; the garage is informative).
    for (const Verdict& v : verdicts)
    {
        if (v.preset == "parking_garage")
            continue;
        INFO(v.preset << ": T30 " << v.t500 << " / " << v.t1k << " s, Eyring " << v.e500 << " / " << v.e1k << " s");
        CHECK(std::abs(v.t500 / v.e500 - 1.0) <= 0.15);
        CHECK(std::abs(v.t1k / v.e1k - 1.0) <= 0.15);
    }
}

// ---------------------------------------------------------------------------------------------
// Registered (P5-07b, decision P5-Q11 A2): the engine continues the late decay with the Eyring
// rate of the scene, so the product path reaches Eyring at the default bounces.

namespace rt60diag
{
constexpr double kRt60Tolerance = 0.20; // prototype at most 12 %, synthesis spread (H7) up to 10 %

/** T30 of the engine IR at 500 Hz and 1 kHz (IIR octave filter as the diagnosis). */
std::pair<double, double> engineT30(const std::shared_ptr<const RoomMesh>& mesh, int bounces, double* seconds = nullptr)
{
    const std::vector<float> ir = engineIr(mesh, bounces);
    if (seconds != nullptr)
        *seconds = static_cast<double>(ir.size()) / kRate;
    return { decayOf(bandFilter(ir, 500.0, kRate), kRate).t30, decayOf(bandFilter(ir, 1000.0, kRate), kRate).t30 };
}

/** The continuation of the engine for a mesh (as SimulationLoop: Eyring of the room statistics). */
DecayContinuation sceneContinuation(const RoomMesh& mesh)
{
    const RoomStatistics room = roomStatistics(mesh);
    DecayContinuation c;
    c.t60Seconds = eyringReverbTimes(room, kDefaultSpeedOfSound);
    c.meanFreeTimeSeconds = meanFreePath(room) / kDefaultSpeedOfSound;
    return c;
}

/**
 * Level step where the continuation starts, path (0, 0): energy of the first tau of continued
 * bins against the last tau of traced bins of the fit window, corrected by the Eyring decay over
 * tau, in dB (0 = the continuation goes on at the level of the traced decay). The window end
 * follows continueDecay (IrLength.h).
 */
double continuationStepDb(const EnergyResponse& traced, const EnergyResponse& continued, int band,
                          const DecayContinuation& c)
{
    const double dt = traced.binSeconds;
    const double tau = c.meanFreeTimeSeconds;
    const double lastOrder = std::max(traced.bounces - 3.0, 0.5 * traced.bounces);
    const double firstOrder = std::max(lastOrder - 2.0, 0.0);
    const auto binAt = [&](double seconds) { return static_cast<int>(std::ceil(seconds / dt - 0.5)); };
    const float* before = traced.histogram(0, 0, band);
    int firstEnergy = 0;
    while (firstEnergy < traced.numBins && !(before[firstEnergy] > 0.0f))
        ++firstEnergy;
    const int span = std::max(binAt(lastOrder * tau) - binAt(firstOrder * tau), kMinFitBins);
    const int to = std::max(binAt(lastOrder * tau) - span, firstEnergy) + span;
    const int width = std::max(kMinFitBins, static_cast<int>(std::lround(tau / dt)));
    double tracedEnergy = 0.0, continuedEnergy = 0.0;
    for (int j = 0; j < width; ++j)
    {
        tracedEnergy += before[to - width + j];
        continuedEnergy += continued.energyAt(0, 0, band, to + j);
    }
    return 10.0 * std::log10(continuedEnergy / tracedEnergy)
           + 60.0 * width * dt / c.t60Seconds[static_cast<std::size_t>(band)];
}
} // namespace rt60diag

namespace rt60diag
{
/** Box (min .. min + size) of 12 triangles, wound so that the normals point inwards (a room
 *  shell) or outwards (a furniture hull, normals into the air). test::makeShoeboxMesh winds the
 *  opposite walls alike (the raytracer is two-sided), so the winding is set here per triangle. */
RoomMesh boxMesh(glm::vec3 min, const test::Shoebox& box, bool inwards, float absorption = 0.2f)
{
    RoomMesh mesh = test::makeShoeboxMesh(box, test::uniformMaterial(absorption, 0.1f));
    const glm::vec3 centre = 0.5f * glm::vec3(box.sizeX, box.sizeY, box.sizeZ);
    for (Triangle& t : mesh.triangles)
    {
        const glm::vec3& a = mesh.vertices[t.i0].position;
        const glm::vec3 n = glm::cross(mesh.vertices[t.i1].position - a, mesh.vertices[t.i2].position - a);
        if ((glm::dot(n, centre - a) > 0.0f) != inwards)
            std::swap(t.i1, t.i2);
    }
    for (Vertex& v : mesh.vertices)
        v.position += min;
    mesh.recomputeBounds();
    return mesh;
}

/** `part` appended to `mesh` (same material table), without the faces at y = min.y if asked. */
void append(RoomMesh& mesh, const RoomMesh& part, bool withBottom = true)
{
    const auto offset = static_cast<std::uint32_t>(mesh.vertices.size());
    mesh.vertices.insert(mesh.vertices.end(), part.vertices.begin(), part.vertices.end());
    for (const Triangle& t : part.triangles)
    {
        const float bottom = part.bounds.min.y;
        if (!withBottom && part.vertices[t.i0].position.y == bottom && part.vertices[t.i1].position.y == bottom
            && part.vertices[t.i2].position.y == bottom)
            continue;
        mesh.triangles.push_back({ t.i0 + offset, t.i1 + offset, t.i2 + offset, t.materialId });
    }
    mesh.recomputeBounds();
}
} // namespace rt60diag

TEST_CASE("RT60: room statistics of a closed shoebox, reversed, welded, open and mixed ones", "[engine][rt60]")
{
    using namespace rt60diag;
    const test::Shoebox box { 6.0f, 4.0f, 5.0f };
    const RoomMesh closed = boxMesh(glm::vec3(0.0f), box, true);
    const RoomStatistics room = roomStatistics(closed);
    CHECK(room.closed);
    CHECK(std::abs(room.volume - 120.0) < 1e-6);
    CHECK(std::abs(room.surface - 148.0) < 1e-6);
    for (const double alpha : room.meanAbsorption)
        CHECK(std::abs(alpha - 0.2) < 1e-6);
    CHECK(std::abs(meanFreePath(room) - 4.0 * 120.0 / 148.0) < 1e-9);
    for (const double t : eyringReverbTimes(room, 343.0))
        CHECK(std::abs(t / test::eyringRt60(120.0, 148.0, 0.2) - 1.0) < 1e-3);

    // Wound the other way (normals outwards): the same room.
    const RoomStatistics outwards = roomStatistics(boxMesh(glm::vec3(0.0f), box, false));
    CHECK(outwards.closed);
    CHECK(std::abs(outwards.volume - 120.0) < 1e-6);

    // Every triangle with its own vertices: welded by position, the same room.
    RoomMesh loose;
    loose.materials = closed.materials;
    for (const Triangle& t : closed.triangles)
    {
        const auto first = static_cast<std::uint32_t>(loose.vertices.size());
        for (const std::uint32_t i : { t.i0, t.i1, t.i2 })
            loose.vertices.push_back(closed.vertices[i]);
        loose.triangles.push_back({ first, first + 1, first + 2, 0 });
    }
    loose.recomputeBounds();
    const RoomStatistics welded = roomStatistics(loose);
    CHECK(welded.closed);
    CHECK(std::abs(welded.volume - 120.0) < 1e-6);

    // Mixed winding: one triangle flipped, or test::makeShoeboxMesh (opposite walls alike): not
    // closed, so the engine keeps the traced decay for such meshes.
    RoomMesh flipped = closed;
    std::swap(flipped.triangles[0].i1, flipped.triangles[0].i2);
    CHECK_FALSE(roomStatistics(flipped).closed);
    CHECK_FALSE(roomStatistics(test::makeShoeboxMesh(box, test::uniformMaterial(0.2f, 0.1f))).closed);

    // Ceiling removed: not closed, no volume, no statistical decay.
    RoomMesh open = closed;
    std::erase_if(open.triangles, [&](const Triangle& t) {
        return open.vertices[t.i0].position.y == box.sizeY && open.vertices[t.i1].position.y == box.sizeY
               && open.vertices[t.i2].position.y == box.sizeY;
    });
    REQUIRE(open.triangles.size() == 10);
    const RoomStatistics roof = roomStatistics(open);
    CHECK_FALSE(roof.closed);
    CHECK(roof.volume == 0.0);
    CHECK(meanFreePath(roof) == 0.0);
    for (const double t : eyringReverbTimes(roof, 343.0))
        CHECK(t == 0.0);

    // Furniture: a closed 1 m cube takes its volume off (either winding); a cube without its
    // bottom face (as the generator's furniture) is open and counts for the surface only; a closed
    // cube in an open room is no shell (it does not span the mesh).
    const test::Shoebox cube { 1.0f, 1.0f, 1.0f };
    for (const bool inwards : { false, true })
    {
        RoomMesh furnished = closed;
        append(furnished, boxMesh(glm::vec3(1.0f, 0.0f, 1.0f), cube, inwards));
        const RoomStatistics r = roomStatistics(furnished);
        CHECK(r.closed);
        CHECK(std::abs(r.volume - 119.0) < 1e-6);
        CHECK(std::abs(r.surface - 154.0) < 1e-6);
    }
    RoomMesh bottomless = closed;
    append(bottomless, boxMesh(glm::vec3(1.0f, 0.0f, 1.0f), cube, false), false);
    const RoomStatistics r = roomStatistics(bottomless);
    CHECK(r.closed);
    CHECK(std::abs(r.volume - 120.0) < 1e-6);
    CHECK(std::abs(r.surface - 153.0) < 1e-6);
    RoomMesh openWithCube = open;
    append(openWithCube, boxMesh(glm::vec3(1.0f, 0.0f, 1.0f), cube, false));
    CHECK_FALSE(roomStatistics(openWithCube).closed);

    // A triangle with a non-finite vertex or an index out of range is skipped.
    RoomMesh broken = closed;
    broken.vertices.push_back(Vertex { glm::vec3(std::numeric_limits<float>::quiet_NaN()), glm::vec3(0.0f, 1.0f, 0.0f) });
    broken.triangles.push_back({ 0, 1, static_cast<std::uint32_t>(broken.vertices.size() - 1), 0 });
    broken.triangles.push_back({ 0, 1, 999u, 0 });
    const RoomStatistics skipped = roomStatistics(broken);
    CHECK(skipped.closed);
    CHECK(std::abs(skipped.volume - 120.0) < 1e-6);

    // Absorption 0 or 1 has no Eyring decay; an empty mesh has nothing.
    CHECK(eyringReverbTimes(roomStatistics(boxMesh(glm::vec3(0.0f), box, true, 0.0f)), 343.0)[2] == 0.0);
    CHECK(eyringReverbTimes(roomStatistics(boxMesh(glm::vec3(0.0f), box, true, 1.0f)), 343.0)[2] == 0.0);
    const RoomStatistics empty = roomStatistics(RoomMesh {});
    CHECK_FALSE(empty.closed);
    CHECK(empty.surface == 0.0);
}

TEST_CASE("RT60: room statistics of the furnished presets match the Eyring inputs of the diagnosis", "[engine][rt60]")
{
    using namespace rt60diag;
    for (const RoomPresetId preset : { RoomPresetId::Studio, RoomPresetId::LivingRoom, RoomPresetId::Classroom,
                                       RoomPresetId::ConcertHall, RoomPresetId::GlassAtrium, RoomPresetId::ParkingGarage })
    {
        const BuiltScene built = buildPreset(preset, true);
        const RoomStatistics room = roomStatistics(*built.mesh);
        const Eyring v1 = eyringV1(*built.mesh);
        const Eyring v2 = eyringV2(built);
        const RoomBandValues t60 = eyringReverbTimes(room, kDefaultSpeedOfSound);
        std::printf("rt60 statistics %d: V %.1f (V1 %.1f, V2 %.1f) m3, S %.1f m2, Eyring %.3f / %.3f s (V1 %.3f / %.3f s)\n",
                    static_cast<int>(preset), room.volume, v1.volume, v2.volume, room.surface, t60[2], t60[3], v1.t500,
                    v1.t1k);
        INFO("preset " << static_cast<int>(preset));
        CHECK(room.closed);
        // Between the air volume (V2) and the shell volume (V1): the generator's furniture is open
        // (no bottom face) and stays in; closed parts come off.
        CHECK(room.volume >= v2.volume);
        CHECK(room.volume <= v1.volume * (1.0 + 1e-6));
        CHECK(std::abs(room.surface / v1.surface - 1.0) <= 1e-6);
        CHECK(std::abs(t60[2] / v1.t500 - 1.0) <= 0.03);
        CHECK(std::abs(t60[3] / v1.t1k - 1.0) <= 0.03);
    }
}

TEST_CASE("RT60: engine T30 of the furnished presets at the default bounces lies within +-20 % of Eyring",
          "[engine][rt60]")
{
    using namespace rt60diag;
    const std::array<std::pair<RoomPresetId, const char*>, 6> presets {
        std::pair { RoomPresetId::Studio, "studio" },
        std::pair { RoomPresetId::LivingRoom, "living_room" },
        std::pair { RoomPresetId::Classroom, "classroom" },
        std::pair { RoomPresetId::ConcertHall, "concert_hall" },
        std::pair { RoomPresetId::GlassAtrium, "glass_atrium" },
        std::pair { RoomPresetId::ParkingGarage, "parking_garage" }, // informative
    };
    for (const auto& [preset, key] : presets)
    {
        const BuiltScene built = buildPreset(preset, true);
        const Eyring v1 = eyringV1(*built.mesh);
        double seconds = 0.0;
        const auto [t500, t1k] = engineT30(built.mesh, kDefaultRayBounces, &seconds);
        std::printf("rt60 engine %-14s: T30 %.3f / %.3f s, Eyring V1 %.3f / %.3f s (%+.0f / %+.0f %%), IR %.2f s\n", key,
                    t500, t1k, v1.t500, v1.t1k, (t500 / v1.t500 - 1.0) * 100.0, (t1k / v1.t1k - 1.0) * 100.0, seconds);
        if (preset == RoomPresetId::ParkingGarage)
            continue;
        INFO(key << ": T30 " << t500 << " / " << t1k << " s, Eyring V1 " << v1.t500 << " / " << v1.t1k << " s");
        CHECK(std::abs(t500 / v1.t500 - 1.0) <= kRt60Tolerance);
        CHECK(std::abs(t1k / v1.t1k - 1.0) <= kRt60Tolerance);
    }
}

// Over the fit window (the last two mean free times) the continuation carries the traced energy by
// construction. Measured over one mean free time on each side, the product histograms (1024 rays,
// receiver 0.2 m) scatter by a few dB because single specular sphere hits carry much of the energy
// (H6); a fit over [2, K] tau (plan draft 5.3) put the studio +11 dB and the classroom -7 dB off.
TEST_CASE("RT60: the continuation of the furnished presets starts at the level of the traced decay", "[engine][rt60]")
{
    using namespace rt60diag;
    constexpr double kMaxStepDb = 6.0;
    for (const RoomPresetId preset : { RoomPresetId::Studio, RoomPresetId::LivingRoom, RoomPresetId::Classroom,
                                       RoomPresetId::ConcertHall, RoomPresetId::GlassAtrium })
    {
        const BuiltScene built = buildPreset(preset, true);
        const EnergyResponse traced = traceResponse(*built.mesh, kDefaultRayBounces);
        EnergyResponse continued = traced;
        const DecayContinuation c = sceneContinuation(*built.mesh);
        CHECK(continueDecay(continued, c, 60.0) == kBandCount);
        for (const int band : { 2, 3 })
        {
            const double step = continuationStepDb(traced, continued, band, c);
            std::printf("rt60 continuation %d band %d: step %+.2f dB (tau %.1f ms)\n", static_cast<int>(preset), band, step,
                        c.meanFreeTimeSeconds * 1000.0);
            INFO("preset " << static_cast<int>(preset) << " band " << band);
            CHECK(std::abs(step) <= kMaxStepDb);
        }
    }
}
