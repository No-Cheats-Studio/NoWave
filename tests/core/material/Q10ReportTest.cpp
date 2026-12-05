// [material][.q10]: report for Q10 (phase-4 plan P4-08). Hidden: runs only on request
// (`nowave_tests_material "[.q10]"`) and only if NOWAVE_Q10_DIR names the folder written by
// tools/textures/export_height.py (<Asset>_height.pgm, <Asset>_normal.ppm). For every built-in
// material with a texture it estimates the scattering from the height map (class depth, because
// ambientCG states none) and from the normal map, and prints the table
// id, class, asset, tile, sigma, source, residual, old and new scattering per band.
// NOWAVE_Q10_OUT (optional) names a file that receives the same table.
#include <nowave/material/MaterialLibrary.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

using namespace nowave;

namespace
{
struct Pixmap
{
    uint32_t width { 0 };
    uint32_t height { 0 };
    uint32_t channels { 0 };
    uint32_t bits { 0 };
    std::vector<uint8_t> bytes; // 8 bit: as read; 16 bit: native byte order

    ImageView view() const
    {
        const std::size_t bytesPerSample = bits / 8;
        return { bytes.data(), width, height, channels, bits, static_cast<std::size_t>(width) * channels * bytesPerSample };
    }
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

// Plain P5 (grey) or P6 (RGB) as written by export_height.py; maxval 255 or 65535 (big endian).
std::optional<Pixmap> readPnm(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::nullopt;
    std::string magic;
    unsigned long width = 0, height = 0, maxval = 0;
    file >> magic >> width >> height >> maxval;
    if ((magic != "P5" && magic != "P6") || width == 0 || height == 0 || width > 8192 || height > 8192
        || (maxval != 255 && maxval != 65535))
        return std::nullopt;
    file.get(); // the single whitespace after maxval
    Pixmap map;
    map.width = static_cast<uint32_t>(width);
    map.height = static_cast<uint32_t>(height);
    map.channels = magic == "P5" ? 1u : 3u;
    map.bits = maxval == 255 ? 8u : 16u;
    const std::size_t samples = static_cast<std::size_t>(width) * height * map.channels;
    map.bytes.resize(samples * (map.bits / 8));
    file.read(reinterpret_cast<char*>(map.bytes.data()), static_cast<std::streamsize>(map.bytes.size()));
    if (static_cast<std::size_t>(file.gcount()) != map.bytes.size())
        return std::nullopt;
    if (map.bits == 16) // big endian in the file -> native
    {
        std::vector<uint16_t> native(samples);
        for (std::size_t i = 0; i < samples; ++i)
            native[i] = static_cast<uint16_t>((map.bytes[2 * i] << 8) | map.bytes[2 * i + 1]);
        std::memcpy(map.bytes.data(), native.data(), map.bytes.size());
    }
    return map;
}

std::string bandsText(const BandValues& values)
{
    std::string text;
    char buffer[16];
    for (const float value : values)
    {
        std::snprintf(buffer, sizeof(buffer), " %.3f", static_cast<double>(value));
        text += buffer;
    }
    return text;
}

bool withinClass(const BandValues& values, const MaterialClassDefaults& classDefaults)
{
    for (std::size_t band = 0; band < values.size(); ++band)
        if (values[band] < classDefaults.scatteringFloor[band] || values[band] > classDefaults.scatteringCeiling[band])
            return false;
    return true;
}
} // namespace

TEST_CASE("Q10 report: scattering from the height and normal maps of the built-in textures", "[material][.q10]")
{
    const std::string directory = environment("NOWAVE_Q10_DIR");
    REQUIRE_FALSE(directory.empty());
    std::string table;
    const auto line = [&table](const char* format, auto... args)
    {
        char buffer[512];
        std::snprintf(buffer, sizeof(buffer), format, args...);
        table += buffer;
        table += '\n';
    };

    const MaterialLibrary& library = MaterialLibrary::builtIn();
    std::size_t reported = 0;
    line("%s", "id | class | asset | tile m | depth m | sigma(height) mm | sigma(normal) mm | residual | old (125..4k) | height-new | normal-new");
    for (std::size_t i = 0; i < library.size(); ++i)
    {
        const MaterialDefinition& material = library.at(i);
        if (!material.texture)
        {
            line("%s | %s | no texture, scattering stays (class value)", material.id.c_str(),
                 std::string(toKey(material.materialClass)).c_str());
            continue;
        }
        const MaterialClassDefaults& classDefaults = library.classDefaults(material.materialClass);
        const std::string asset = material.texture->asset;
        const std::optional<Pixmap> height = readPnm(std::filesystem::path(directory) / (asset + "_height.pgm"));
        const std::optional<Pixmap> normal = readPnm(std::filesystem::path(directory) / (asset + "_normal.ppm"));
        INFO(material.id << " " << asset);
        REQUIRE(height.has_value());
        REQUIRE(normal.has_value());

        PbrInput heightInput;
        heightInput.height = height->view();
        heightInput.tileSizeM = material.texture->tileSizeM;
        heightInput.materialClass = material.materialClass; // depth 0 = class value
        const Result<PbrEstimate> fromHeight = library.estimateFromPbr(heightInput, "q10", "Q10");
        REQUIRE(fromHeight.ok());

        PbrInput normalInput;
        normalInput.normal = normal->view();
        normalInput.tileSizeM = material.texture->tileSizeM;
        normalInput.materialClass = material.materialClass;
        const Result<PbrEstimate> fromNormal = library.estimateFromPbr(normalInput, "q10", "Q10");
        REQUIRE(fromNormal.ok());

        // Abort criterion of the plan: an estimate outside the class limits is not taken over.
        CHECK(withinClass(fromHeight.value->material.scattering, classDefaults));
        CHECK(withinClass(fromNormal.value->material.scattering, classDefaults));

        line("%s | %s | %s | %.2f | %.4f | %.3f | %.3f | %.2f |%s |%s |%s", material.id.c_str(),
             std::string(toKey(material.materialClass)).c_str(), asset.c_str(),
             static_cast<double>(material.texture->tileSizeM), static_cast<double>(classDefaults.displacementDepthM),
             fromHeight.value->sigmaHeightM * 1000.0, fromNormal.value->sigmaHeightM * 1000.0,
             fromNormal.value->integrabilityResidual, bandsText(material.scattering).c_str(),
             bandsText(fromHeight.value->material.scattering).c_str(),
             bandsText(fromNormal.value->material.scattering).c_str());
        ++reported;
    }
    line("reported materials: %zu", reported);

    std::printf("%s", table.c_str());
    const std::string out = environment("NOWAVE_Q10_OUT");
    if (!out.empty())
        std::ofstream(out, std::ios::binary) << table;
    CHECK(reported == 20);
}
