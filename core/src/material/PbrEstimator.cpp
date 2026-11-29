// PBR estimate (phase-2 plan 3.5): scattering from the RMS height of a height or normal map,
// absorption from the material class.
#include <nowave/material/PbrEstimator.h>

#include "material/ImageSampling.h"
#include "material/NormalIntegration.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <span>
#include <utility>
#include <vector>

namespace nowave
{
namespace
{
constexpr double kMinNormalZ = 0.05; // clamp of n_z: steeper normals are treated as this steep

// 1 - (1 - e^-a) / a. The series a/2 - a^2/6 + ... is used for small a, where the closed form
// loses all digits.
double kirchhoffScattering(double a) noexcept
{
    if (!(a > 0.0))
        return 0.0;
    if (a < 1e-2)
        return a * (1.0 / 2.0 - a * (1.0 / 6.0 - a * (1.0 / 24.0 - a * (1.0 / 120.0 - a / 720.0))));
    return 1.0 + std::expm1(-a) / a;
}

bool inRange(double value, double low, double high) noexcept { return value >= low && value <= high; }

// RMS of the height of a height map: h = (v - mean) * depth.
double sigmaOfHeightMap(const std::vector<double>& values, double depthM)
{
    double mean = 0.0;
    for (const double v : values)
        mean += v;
    mean /= static_cast<double>(values.size());
    double sum = 0.0;
    for (const double v : values)
        sum += (v - mean) * (v - mean);
    const double variance = sum / static_cast<double>(values.size());
    // Rounding of the weighted averages leaves ~1e-14 on a constant map; one 8-bit step is 4e-3.
    return variance < 1e-18 ? 0.0 : std::sqrt(variance) * depthM;
}
} // namespace

BandValues scatteringFromRoughness(double sigmaHeightM, const MaterialClassDefaults& classDefaults) noexcept
{
    BandValues result {};
    const double sigma = sigmaHeightM > 0.0 ? sigmaHeightM : 0.0; // NaN and negative values: flat
    for (std::size_t band = 0; band < result.size(); ++band)
    {
        const double k = 2.0 * std::numbers::pi * static_cast<double>(kBandCenters[band]) / kPbrSpeedOfSound;
        const double kSigma = 2.0 * k * sigma;
        double s = kirchhoffScattering(kSigma * kSigma); // NaN only for sigma = NaN, handled above
        const double floorValue = classDefaults.scatteringFloor[band];
        const double ceiling = classDefaults.scatteringCeiling[band];
        s = std::min(s, ceiling);
        s = std::max(s, floorValue);
        result[band] = static_cast<float>(s);
    }
    return result;
}

Result<PbrEstimate> estimateFromPbr(const PbrInput& input, const MaterialClassDefaults& classDefaults,
                                    std::string id, std::string name)
{
    Result<PbrEstimate> result;
    if (!inRange(input.tileSizeM, static_cast<double>(kTextureTileSizeMinM), static_cast<double>(kTextureTileSizeMaxM)))
        result.diagnostics.push_back(
            Diagnostic::error("out_of_range", "/tileSizeM", "The tile size must be 0.05 to 20 metres."));
    if (!inRange(input.displacementDepthM, 0.0, static_cast<double>(kPbrMaxDisplacementDepthM)))
        result.diagnostics.push_back(Diagnostic::error(
            "out_of_range", "/displacementDepthM", "The displacement depth must be 0 to 0.5 metres."));

    PbrEstimate estimate;
    if (input.height.has_value())
    {
        estimate.source = PbrEstimate::Source::Height;
        pbr::validateImage(*input.height, "/height", result.diagnostics);
    }
    else if (input.normal.has_value())
    {
        estimate.source = PbrEstimate::Source::Normal;
        if (pbr::validateImage(*input.normal, "/normal", result.diagnostics) && input.normal->channels < 3)
            result.diagnostics.push_back(
                Diagnostic::error("out_of_range", "/normal", "A normal map needs at least 3 channels."));
    }
    if (hasErrors(result.diagnostics))
        return result;

    double sigma = 0.0;
    if (estimate.source == PbrEstimate::Source::Height)
    {
        const double depth = input.displacementDepthM > 0.0f ? static_cast<double>(input.displacementDepthM)
                                                              : static_cast<double>(classDefaults.displacementDepthM);
        sigma = sigmaOfHeightMap(pbr::resampleChannel(*input.height, 0, kPbrWorkingSize), depth);
    }
    else if (estimate.source == PbrEstimate::Source::Normal)
    {
        const std::vector<double> nx = pbr::resampleChannel(*input.normal, 0, kPbrWorkingSize);
        const std::vector<double> ny = pbr::resampleChannel(*input.normal, 1, kPbrWorkingSize);
        const std::vector<double> nzMap = pbr::resampleChannel(*input.normal, 2, kPbrWorkingSize);
        // n = 2 rgb - 1. OpenGL: green points up in the image; DirectX: down, so it is negated.
        // Image rows run downwards, hence dh/drow = -dh/dy(up) = +ny/nz for OpenGL (dh/dx = -nx/nz).
        const double greenSign = input.convention == NormalConvention::DirectX ? -1.0 : 1.0;
        std::vector<double> p(nx.size());
        std::vector<double> q(nx.size());
        for (std::size_t i = 0; i < nx.size(); ++i)
        {
            const double z = std::max(2.0 * nzMap[i] - 1.0, kMinNormalZ);
            p[i] = -(2.0 * nx[i] - 1.0) / z;
            q[i] = greenSign * (2.0 * ny[i] - 1.0) / z;
        }
        const double spacing = static_cast<double>(input.tileSizeM) / kPbrWorkingSize;
        Result<pbr::HeightField> integrated = pbr::integrateSlopes(p, q, kPbrWorkingSize, spacing);
        if (!integrated.ok())
            return Result<PbrEstimate> { std::nullopt, std::move(integrated.diagnostics) };
        sigma = integrated.value->sigmaM;
        estimate.integrabilityResidual = integrated.value->integrabilityResidual;
    }
    estimate.sigmaHeightM = sigma;

    MaterialDefinition& material = estimate.material;
    material.id = std::move(id);
    material.name = std::move(name);
    material.materialClass = input.materialClass;
    material.absorption = classDefaults.absorption;
    material.scattering = scatteringFromRoughness(sigma, classDefaults);
    material.texture = input.texture;
    material.viewportStyle = classDefaults.viewportStyle;
    material.placement = classDefaults.placement;
    material.provenance = Provenance::Estimated;
    material.estimatedFields = kEstimatedAbsorption | kEstimatedScattering;

    char note[160];
    const char* source = estimate.source == PbrEstimate::Source::Height   ? "height map"
                         : estimate.source == PbrEstimate::Source::Normal ? "normal map"
                                                                          : "no map";
    std::snprintf(note, sizeof(note), "sigma_h = %.3f mm from %s (Kirchhoff, clamped to the class limits); absorption = class default",
                  sigma * 1000.0, source);
    material.references.push_back({ "nowave-estimate", "pbr", note });

    result.value = std::move(estimate);
    return result;
}
} // namespace nowave
