// [material][pbr]: the PBR estimate (phase-2 plan 3.5) with synthetic maps. All class values are
// given explicitly here, independent of the built-in class table.
#include <nowave/material/PbrEstimator.h>

#include "SyntheticMaps.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <numbers>

using namespace nowave;
using namespace nowave::test;
using Catch::Approx;

namespace
{
MaterialClassDefaults testClass()
{
    MaterialClassDefaults defaults;
    defaults.absorption = { 0.10f, 0.12f, 0.14f, 0.16f, 0.18f, 0.20f };
    defaults.scatteringFloor = { 0.02f, 0.03f, 0.04f, 0.05f, 0.06f, 0.07f };
    defaults.scatteringCeiling = { 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.7f };
    defaults.displacementDepthM = 0.02f;
    return defaults;
}

PbrInput heightInput(const SyntheticImage& image, float depthM = 0.04f)
{
    PbrInput input;
    input.height = image.view;
    input.displacementDepthM = depthM;
    input.tileSizeM = 1.0f;
    return input;
}

PbrInput normalInput(const SyntheticImage& image, NormalConvention convention = NormalConvention::OpenGL)
{
    PbrInput input;
    input.normal = image.view;
    input.convention = convention;
    input.tileSizeM = 1.0f;
    return input;
}

Result<PbrEstimate> estimate(const PbrInput& input)
{
    return estimateFromPbr(input, testClass(), "test", "Test");
}

// Closed form of plan 3.5 step 5, clamped to the class limits of testClass().
double expectedScattering(double sigma, std::size_t band)
{
    const MaterialClassDefaults defaults = testClass();
    const double k = 2.0 * std::numbers::pi * kBandCenters[band] / 343.0;
    const double a = (2.0 * k * sigma) * (2.0 * k * sigma);
    const double s = 1.0 - (1.0 - std::exp(-a)) / a;
    return std::clamp(s, static_cast<double>(defaults.scatteringFloor[band]),
                      static_cast<double>(defaults.scatteringCeiling[band]));
}

// Normal map of the sine surface: RMS height amplitude / 2 = 0.005 m for amplitude 0.01 m.
constexpr double kNormalAmplitudeM = 0.01;
constexpr double kNormalSigmaM = kNormalAmplitudeM / 2.0;
} // namespace

TEST_CASE("PBR estimate: a flat height map gives sigma 0 and exactly the class floor", "[material][pbr]")
{
    const SyntheticImage flat = heightSine(256, 8, 0.0);
    const Result<PbrEstimate> result = estimate(heightInput(flat));
    REQUIRE(result.ok());
    CHECK(result.value->sigmaHeightM == 0.0);
    CHECK(result.value->source == PbrEstimate::Source::Height);
    CHECK(result.value->material.scattering == testClass().scatteringFloor);
}

TEST_CASE("PBR estimate: sine height map matches sigma = A D / sqrt 2 and the closed formula", "[material][pbr]")
{
    const SyntheticImage image = heightSine(256, 16, 0.5);
    const Result<PbrEstimate> result = estimate(heightInput(image, 0.04f));
    REQUIRE(result.ok());
    const double sigma = 0.5 * 0.04 / std::numbers::sqrt2;
    CHECK(result.value->sigmaHeightM == Approx(sigma).epsilon(0.01));
    const BandValues& scattering = result.value->material.scattering;
    for (std::size_t band = 0; band < scattering.size(); ++band)
        CHECK(scattering[band] == Approx(expectedScattering(result.value->sigmaHeightM, band)).margin(1e-3));
    CHECK(scattering[0] == testClass().scatteringFloor[0]);   // clamped at the floor
    CHECK(scattering[5] == testClass().scatteringCeiling[5]); // clamped at the ceiling

    // The material is an ordinary editable estimate.
    const MaterialDefinition& material = result.value->material;
    CHECK(material.provenance == Provenance::Estimated);
    CHECK(material.estimatedFields == (kEstimatedAbsorption | kEstimatedScattering));
    CHECK(material.absorption == testClass().absorption);
    CHECK(material.id == "test");
}

TEST_CASE("PBR estimate: the class depth is used when no depth is given", "[material][pbr]")
{
    const SyntheticImage image = heightSine(256, 16, 0.5);
    const Result<PbrEstimate> result = estimate(heightInput(image, 0.0f)); // class: 0.02 m
    REQUIRE(result.ok());
    CHECK(result.value->sigmaHeightM == Approx(0.5 * 0.02 / std::numbers::sqrt2).epsilon(0.01));
}

TEST_CASE("PBR estimate: normal map integrates to the analytic sigma with a small residual", "[material][pbr]")
{
    const SyntheticImage image = normalSine(256, 16, kNormalAmplitudeM, 1.0, false);
    const Result<PbrEstimate> result = estimate(normalInput(image));
    REQUIRE(result.ok());
    CHECK(result.value->source == PbrEstimate::Source::Normal);
    CHECK(result.value->sigmaHeightM == Approx(kNormalSigmaM).epsilon(0.02));
    CHECK(result.value->integrabilityResidual < 0.05);
    std::printf("[pbr] normal 16 bit: sigma %.6f m (expected %.6f), residual %.5f\n", result.value->sigmaHeightM,
                kNormalSigmaM, result.value->integrabilityResidual);
}

TEST_CASE("PBR estimate: reading the same map as DirectX is detected by the residual", "[material][pbr]")
{
    const SyntheticImage openGl = normalSine(256, 16, kNormalAmplitudeM, 1.0, false);
    const Result<PbrEstimate> right = estimate(normalInput(openGl, NormalConvention::OpenGL));
    const Result<PbrEstimate> wrong = estimate(normalInput(openGl, NormalConvention::DirectX));
    REQUIRE(right.ok());
    REQUIRE(wrong.ok());
    std::printf("[pbr] residual OpenGL %.5f, misread as DirectX %.5f; sigma %.6f vs %.6f\n",
                right.value->integrabilityResidual, wrong.value->integrabilityResidual, right.value->sigmaHeightM,
                wrong.value->sigmaHeightM);
    CHECK(wrong.value->integrabilityResidual > 0.3);
    CHECK(wrong.value->integrabilityResidual > 10.0 * right.value->integrabilityResidual);
    CHECK(wrong.value->sigmaHeightM < 0.9 * right.value->sigmaHeightM);

    // A DirectX map read as DirectX gives the same result as the OpenGL map read as OpenGL.
    const SyntheticImage directX = normalSine(256, 16, kNormalAmplitudeM, 1.0, true);
    const Result<PbrEstimate> converted = estimate(normalInput(directX, NormalConvention::DirectX));
    REQUIRE(converted.ok());
    CHECK(converted.value->sigmaHeightM == Approx(right.value->sigmaHeightM).epsilon(1e-4));
    CHECK(converted.value->integrabilityResidual < 0.05);
}

TEST_CASE("PBR estimate: 8 bit and 16 bit agree within the quantization limit", "[material][pbr]")
{
    const SyntheticImage h8 = heightSine(256, 8, 0.5);
    const SyntheticImage h16 = heightSine(256, 16, 0.5);
    const Result<PbrEstimate> r8 = estimate(heightInput(h8));
    const Result<PbrEstimate> r16 = estimate(heightInput(h16));
    REQUIRE(r8.ok());
    REQUIRE(r16.ok());
    CHECK(std::fabs(r8.value->sigmaHeightM - r16.value->sigmaHeightM) <= 0.04 / 255.0);

    const SyntheticImage n8 = normalSine(256, 8, kNormalAmplitudeM, 1.0, false);
    const Result<PbrEstimate> rn8 = estimate(normalInput(n8));
    REQUIRE(rn8.ok());
    std::printf("[pbr] normal 8 bit: sigma %.6f m, residual %.5f\n", rn8.value->sigmaHeightM,
                rn8.value->integrabilityResidual);
    CHECK(rn8.value->sigmaHeightM == Approx(kNormalSigmaM).epsilon(0.05));
}

TEST_CASE("PBR estimate: 1024 and 256 pixels of the same function give the same sigma", "[material][pbr]")
{
    const Result<PbrEstimate> h256 = estimate(heightInput(heightSine(256, 16, 0.5)));
    const Result<PbrEstimate> h1024 = estimate(heightInput(heightSine(1024, 16, 0.5)));
    REQUIRE(h256.ok());
    REQUIRE(h1024.ok());
    CHECK(h1024.value->sigmaHeightM == Approx(h256.value->sigmaHeightM).epsilon(0.01));

    const Result<PbrEstimate> n256 = estimate(normalInput(normalSine(256, 16, kNormalAmplitudeM, 1.0, false)));
    const Result<PbrEstimate> n1024 = estimate(normalInput(normalSine(1024, 16, kNormalAmplitudeM, 1.0, false)));
    REQUIRE(n256.ok());
    REQUIRE(n1024.ok());
    CHECK(n1024.value->sigmaHeightM == Approx(n256.value->sigmaHeightM).epsilon(0.01));
}

TEST_CASE("PBR estimate: a size that is not a multiple of 256 is resampled", "[material][pbr]")
{
    const Result<PbrEstimate> result = estimate(heightInput(heightSine(300, 16, 0.5)));
    REQUIRE(result.ok());
    CHECK(result.value->sigmaHeightM == Approx(0.5 * 0.04 / std::numbers::sqrt2).epsilon(0.01));
}

TEST_CASE("PBR estimate: height wins over a normal map", "[material][pbr]")
{
    const SyntheticImage height = heightSine(256, 16, 0.5);
    const SyntheticImage normal = normalSine(256, 16, kNormalAmplitudeM, 1.0, false);
    PbrInput input = heightInput(height);
    input.normal = normal.view;
    const Result<PbrEstimate> result = estimate(input);
    REQUIRE(result.ok());
    CHECK(result.value->source == PbrEstimate::Source::Height);
    CHECK(result.value->integrabilityResidual == 0.0);
}

TEST_CASE("PBR estimate: without a map the scattering is the class floor", "[material][pbr]")
{
    const Result<PbrEstimate> result = estimate(PbrInput {});
    REQUIRE(result.ok());
    CHECK(result.value->source == PbrEstimate::Source::None);
    CHECK(result.value->material.scattering == testClass().scatteringFloor);
}

TEST_CASE("PBR estimate: the texture reference is copied into the material", "[material][pbr]")
{
    const SyntheticImage flat = heightSine(256, 8, 0.0);
    PbrInput input = heightInput(flat);
    input.texture = TextureReference { "ambientCG", "Bricks001", "CC0-1.0", "https://ambientcg.com/view?id=Bricks001", 2.0f };
    const Result<PbrEstimate> result = estimate(input);
    REQUIRE(result.ok());
    REQUIRE(result.value->material.texture.has_value());
    CHECK(result.value->material.texture->asset == "Bricks001");
}

TEST_CASE("PBR estimate: invalid buffers and parameters are rejected", "[material][pbr]")
{
    const SyntheticImage good = heightSine(256, 8, 0.5);
    auto rejected = [&](const PbrInput& input, const char* path) {
        const Result<PbrEstimate> result = estimate(input);
        INFO("path " << path);
        CHECK_FALSE(result.ok());
        CHECK_FALSE(result.value.has_value());
        REQUIRE_FALSE(result.diagnostics.empty());
        CHECK(result.diagnostics.front().severity == Diagnostic::Severity::Error);
        CHECK(result.diagnostics.front().path == path);
    };
    auto withView = [&](auto&& change) {
        PbrInput input = heightInput(good);
        change(*input.height);
        return input;
    };

    for (const uint32_t width : { 0u, 3u, 8193u })
        rejected(withView([&](ImageView& v) { v.width = width; }), "/height");
    rejected(withView([](ImageView& v) { v.height = 3; }), "/height");
    rejected(withView([](ImageView& v) { v.rowStrideBytes = v.width - 1; }), "/height"); // stride too small
    rejected(withView([](ImageView& v) { v.channels = 0; }), "/height");
    rejected(withView([](ImageView& v) { v.channels = 5; }), "/height");
    rejected(withView([](ImageView& v) { v.bitsPerChannel = 12; }), "/height");
    rejected(withView([](ImageView& v) { v.data = nullptr; }), "/height");

    // Stride * height > 1 GiB: the buffer is only declared, never read (the data pointer leads to
    // a single byte; a read would crash or be caught by a sanitizer).
    const unsigned char oneByte = 0;
    PbrInput huge = heightInput(good);
    huge.height->data = &oneByte;
    huge.height->width = 8192;
    huge.height->height = 8192;
    huge.height->channels = 4;
    huge.height->bitsPerChannel = 16;
    huge.height->rowStrideBytes = 140000; // * 8192 = 1.15e9 > 2^30
    rejected(huge, "/height");

    // A normal map with fewer than three channels.
    const SyntheticImage grey = makeImage(64, 1, 8);
    rejected(normalInput(grey), "/normal");

    // R3-N7: 16-bit rows must start on a sample, an odd stride is rejected (height and normal).
    SyntheticImage odd16 = makeImage(64, 1, 16);
    std::vector<unsigned char> oddBytes(static_cast<std::size_t>(64) * 129, 0);
    odd16.view.data = oddBytes.data();
    odd16.view.rowStrideBytes = 129;
    rejected(heightInput(odd16), "/height");
    SyntheticImage oddNormal = makeImage(64, 3, 16);
    std::vector<unsigned char> oddNormalBytes(static_cast<std::size_t>(64) * 385, 0);
    oddNormal.view.data = oddNormalBytes.data();
    oddNormal.view.rowStrideBytes = 385;
    rejected(normalInput(oddNormal), "/normal");

    for (const float tile : { 0.0f, std::numeric_limits<float>::quiet_NaN(), 0.01f, 25.0f })
    {
        PbrInput input = heightInput(good);
        input.tileSizeM = tile;
        rejected(input, "/tileSizeM");
    }
    for (const float depth : { -0.1f, 0.6f, std::numeric_limits<float>::quiet_NaN() })
        rejected(heightInput(good, depth), "/displacementDepthM");
}

TEST_CASE("PBR estimate: limits of the buffer check are accepted", "[material][pbr]")
{
    const SyntheticImage tiny = heightSine(4, 8, 0.5);
    CHECK(estimate(heightInput(tiny)).ok());
    PbrInput input = heightInput(tiny);
    input.tileSizeM = 0.05f;
    CHECK(estimate(input).ok());
    input.tileSizeM = 20.0f;
    CHECK(estimate(input).ok());

    // Rows with padding at the end (stride larger than the pixels).
    SyntheticImage padded = makeImage(64, 1, 8);
    std::vector<unsigned char> bytes(static_cast<std::size_t>(64) * 100, 0);
    padded.view.data = bytes.data();
    padded.view.rowStrideBytes = 100;
    CHECK(estimate(heightInput(padded)).ok());

    // 16 bit with an even padded stride (R3-N7), and an odd stride for 8 bit stays fine.
    SyntheticImage padded16 = makeImage(64, 1, 16);
    std::vector<unsigned char> bytes16(static_cast<std::size_t>(64) * 130, 0);
    padded16.view.data = bytes16.data();
    padded16.view.rowStrideBytes = 130;
    CHECK(estimate(heightInput(padded16)).ok());
    padded.view.rowStrideBytes = 99;
    CHECK(estimate(heightInput(padded)).ok());
}

TEST_CASE("PBR estimate: scatteringFromRoughness follows the closed form and the class limits", "[material][pbr]")
{
    const MaterialClassDefaults defaults = testClass();
    CHECK(scatteringFromRoughness(0.0, defaults) == defaults.scatteringFloor);
    CHECK(scatteringFromRoughness(-1.0, defaults) == defaults.scatteringFloor);
    CHECK(scatteringFromRoughness(std::numeric_limits<double>::quiet_NaN(), defaults) == defaults.scatteringFloor);
    CHECK(scatteringFromRoughness(100.0, defaults) == defaults.scatteringCeiling);

    for (const double sigma : { 1e-4, 1e-3, 5e-3, 2e-2 })
    {
        const BandValues values = scatteringFromRoughness(sigma, defaults);
        for (std::size_t band = 0; band < values.size(); ++band)
            CHECK(values[band] == Approx(expectedScattering(sigma, band)).margin(1e-6));
    }

    // Monotonic across the switch to the series for small a (no jump), unclamped class.
    MaterialClassDefaults open;
    open.scatteringFloor = {};
    BandValues previous = scatteringFromRoughness(0.0, open);
    for (double sigma = 1e-5; sigma < 1e-2; sigma *= 1.005)
    {
        const BandValues values = scatteringFromRoughness(sigma, open);
        for (std::size_t band = 0; band < values.size(); ++band)
        {
            CHECK(values[band] >= previous[band]);
            CHECK(values[band] - previous[band] < 0.01f);
        }
        previous = values;
    }
}

TEST_CASE("PBR estimate: deterministic, bit for bit", "[material][pbr]")
{
    const SyntheticImage image = normalSine(512, 8, kNormalAmplitudeM, 1.0, false);
    const Result<PbrEstimate> a = estimate(normalInput(image));
    const Result<PbrEstimate> b = estimate(normalInput(image));
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    CHECK(std::memcmp(&a.value->sigmaHeightM, &b.value->sigmaHeightM, sizeof(double)) == 0);
    CHECK(std::memcmp(&a.value->integrabilityResidual, &b.value->integrabilityResidual, sizeof(double)) == 0);
    CHECK(std::memcmp(a.value->material.scattering.data(), b.value->material.scattering.data(),
                      sizeof(float) * kBandCount) == 0);
}

TEST_CASE("PBR estimate: run time of a 1024 x 1024 normal map is reported", "[material][pbr]")
{
    const SyntheticImage image = normalSine(1024, 8, kNormalAmplitudeM, 1.0, false);
    const PbrInput input = normalInput(image);
    double best = 1e9;
    for (int run = 0; run < 3; ++run)
    {
        const auto start = std::chrono::steady_clock::now();
        const Result<PbrEstimate> result = estimate(input);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        REQUIRE(result.ok());
        best = std::min(best, ms);
    }
    std::printf("[pbr] 1024x1024 normal map: %.1f ms (best of 3; target <= 200 ms in Release)\n", best);
    CHECK(best < 5000.0); // sanity only; the target is a printed measurement, not a gate
}
