// [material][library] (phase-2 P2-02, plan 3.4 and 3.11, decisions E4 and E6): the material library
// (add, find, name matching, reserved built-in ids), the class defaults and their table, the user
// folder (bounded, non-recursive loading without following symlinks), saving with temp file and
// rename, and the default user folder. File system tests only run in temporary folders; the user
// data variable NOWAVE_USER_DATA_DIR always points into them, never at the real app data folder.
#include <nowave/material/MaterialJson.h>
#include <nowave/material/MaterialLibrary.h>

#include "material/MaterialFormat.h"
#include "material/UserDirectory.h"

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#endif

using namespace nowave;
namespace fs = std::filesystem;
namespace format = nowave::material_format;

namespace
{
// ------------------------------------------------------------------------------ helpers
/** Sets (or with nullopt removes) NOWAVE_USER_DATA_DIR for the scope, then restores it. */
class ScopedUserDataDir
{
public:
    explicit ScopedUserDataDir(const std::optional<fs::path>& value)
    {
#ifdef _WIN32
        const DWORD needed = GetEnvironmentVariableW(kName, nullptr, 0);
        if (needed > 0)
        {
            std::wstring previous(needed, L'\0');
            const DWORD written = GetEnvironmentVariableW(kName, previous.data(), needed);
            previous.resize(written);
            previous_ = previous;
        }
        SetEnvironmentVariableW(kName, value ? value->c_str() : nullptr);
#else
        if (const char* previous = std::getenv(kUserDataDirEnvironmentVariable))
            previous_ = std::string(previous);
        if (value)
            setenv(kUserDataDirEnvironmentVariable, value->c_str(), 1);
        else
            unsetenv(kUserDataDirEnvironmentVariable);
#endif
    }

    ~ScopedUserDataDir()
    {
#ifdef _WIN32
        SetEnvironmentVariableW(kName, previous_ ? previous_->c_str() : nullptr);
#else
        if (previous_)
            setenv(kUserDataDirEnvironmentVariable, previous_->c_str(), 1);
        else
            unsetenv(kUserDataDirEnvironmentVariable);
#endif
    }

    ScopedUserDataDir(const ScopedUserDataDir&) = delete;
    ScopedUserDataDir& operator=(const ScopedUserDataDir&) = delete;

private:
#ifdef _WIN32
    static constexpr const wchar_t* kName = L"NOWAVE_USER_DATA_DIR";
    std::optional<std::wstring> previous_;
#else
    std::optional<std::string> previous_;
#endif
};

/** A fresh folder under the system temp folder (with non-ASCII characters), removed at the end. */
class TempDir
{
public:
    explicit TempDir(std::u8string_view tag)
    {
        std::random_device device;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::string suffix = std::to_string(device()) + "_" + std::to_string(stamp);
        std::u8string name = u8"nowave_p2_02_\u00e4\u00f6\u00fc_";
        name += tag;
        name += u8"_";
        name.append(suffix.begin(), suffix.end());
        root = fs::temp_directory_path() / name;
        fs::create_directories(root);
    }

    ~TempDir()
    {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    fs::path root;
};

/** Makes ids reserved like built-in ids for the scope (E6 tests while the data set is empty). */
class ReservedIds
{
public:
    explicit ReservedIds(std::vector<std::string> ids) { format::testing::setAdditionalReservedIds(std::move(ids)); }
    ~ReservedIds() { format::testing::setAdditionalReservedIds({}); }
    ReservedIds(const ReservedIds&) = delete;
    ReservedIds& operator=(const ReservedIds&) = delete;
};

void writeFile(const fs::path& path, std::string_view content)
{
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    REQUIRE(stream.good());
    stream.write(content.data(), static_cast<std::streamsize>(content.size()));
    REQUIRE(stream.good());
}

std::string readFile(const fs::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    REQUIRE(stream.good());
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

std::vector<fs::path> listNames(const fs::path& directory)
{
    std::vector<fs::path> names;
    for (const fs::directory_entry& entry : fs::directory_iterator(directory))
        names.push_back(entry.path().filename());
    std::sort(names.begin(), names.end());
    return names;
}

MaterialDefinition userMaterial(std::string id, std::vector<std::string> keywords = {}, int32_t priority = 0)
{
    MaterialDefinition material;
    material.id = std::move(id);
    material.name = "User material " + material.id;
    material.materialClass = MaterialClass::Plaster;
    material.absorption = { 0.1f, 0.12f, 0.14f, 0.16f, 0.18f, 0.2f };
    material.scattering = { 0.05f, 0.05f, 0.1f, 0.1f, 0.15f, 0.15f };
    material.viewportStyle = SurfaceTexture::Plaster;
    material.keywords = std::move(keywords);
    material.matchPriority = priority;
    return material;
}

std::string materialText(std::string id)
{
    return writeMaterialJson(userMaterial(std::move(id)));
}

const Diagnostic* findCode(const std::vector<Diagnostic>& diagnostics, std::string_view code)
{
    for (const Diagnostic& diagnostic : diagnostics)
        if (diagnostic.code == code)
            return &diagnostic;
    return nullptr;
}

std::size_t countCode(const std::vector<Diagnostic>& diagnostics, std::string_view code)
{
    std::size_t count = 0;
    for (const Diagnostic& diagnostic : diagnostics)
        count += diagnostic.code == code ? 1u : 0u;
    return count;
}

/** The single error code of a failed result ("" otherwise). */
template <class T>
std::string failureCode(const Result<T>& result)
{
    if (result.ok())
        return {};
    for (const Diagnostic& diagnostic : result.diagnostics)
        if (diagnostic.severity == Diagnostic::Severity::Error)
            return diagnostic.code;
    return {};
}

bool hasTempLeftovers(const fs::path& directory)
{
    for (const fs::directory_entry& entry : fs::directory_iterator(directory))
        if (entry.path().filename().string().find(".tmp") != std::string::npos)
            return true;
    return false;
}

void checkValidClassDefaults(const MaterialClassDefaults& defaults)
{
    for (int band = 0; band < kBandCount; ++band)
    {
        const auto b = static_cast<std::size_t>(band);
        CHECK(defaults.absorption[b] >= 0.0f);
        CHECK(defaults.absorption[b] <= 1.0f);
        CHECK(defaults.scatteringFloor[b] >= 0.0f);
        CHECK(defaults.scatteringFloor[b] <= defaults.scatteringCeiling[b]);
        CHECK(defaults.scatteringCeiling[b] <= 1.0f);
    }
    CHECK(defaults.displacementDepthM >= 0.0f);
    CHECK(defaults.displacementDepthM <= kPbrMaxDisplacementDepthM);
    CHECK(defaults.tileSizeM >= kTextureTileSizeMinM);
    CHECK(defaults.tileSizeM <= kTextureTileSizeMaxM);
    CHECK_FALSE(toKey(defaults.viewportStyle).empty());
    CHECK_FALSE(toKey(defaults.placement.rule).empty());
    std::vector<Diagnostic> placementDiagnostics;
    format::validatePlacement(defaults.placement, "/placement", placementDiagnostics);
    CHECK(placementDiagnostics.empty());
}

/** R3-M3: a diagnostic of the folder loader names neither the folder nor the file path (it may hold
 *  the user name); every TempDir path contains "nowave_p2_02_". */
void checkNoPath(const std::string& message, const fs::path& path)
{
    INFO(message);
    CHECK(message.find("nowave_p2_02_") == std::string::npos);
    const std::u8string leaf = path.filename().u8string();
    CHECK(message.find(std::string(leaf.begin(), leaf.end())) == std::string::npos);
}

const LoadReport::Entry* findEntry(const LoadReport& report, const fs::path& fileName)
{
    for (const LoadReport::Entry& entry : report.entries)
        if (entry.file.filename() == fileName)
            return &entry;
    return nullptr;
}

/** A class table entry with every required field. */
nlohmann::json classEntry(const char* key)
{
    return {
        { "class", key },
        { "absorption", { 0.01, 0.02, 0.03, 0.04, 0.05, 0.06 } },
        { "scatteringFloor", { 0.05, 0.05, 0.06, 0.07, 0.08, 0.1 } },
        { "scatteringCeiling", 0.9 },
        { "displacementDepthM", 0.004 },
        { "tileSizeM", 2.5 },
        { "viewportStyle", "concrete" },
        { "placement", { { "rule", "scatter" }, { "clusterCells", 6 } } },
        { "references", { { { "source", "nowave-estimate" }, { "note", "sigma_h = 1 mm" } } } },
        { "note", "test class" },
    };
}

nlohmann::json classTable(nlohmann::json classes)
{
    return { { "format", "nowave-material-classes" }, { "version", 1 }, { "classes", std::move(classes) } };
}
} // namespace

// ---------------------------------------------------------------------------------- library

TEST_CASE("Material library: an empty library", "[material][library]")
{
    MaterialLibrary library;
    CHECK(library.size() == 0u);
    CHECK(library.find("my_wall") == nullptr);
    CHECK(library.match("Oak_Floor.001") == nullptr);
    CHECK_THROWS_AS(library.at(0), std::out_of_range);
    CHECK_FALSE(library.isBuiltIn("zz_never_built_in"));
}

TEST_CASE("Material library: add, find and copies", "[material][library]")
{
    MaterialLibrary library;
    const Result<std::size_t> first = library.add(userMaterial("my_wall"));
    REQUIRE(first.ok());
    CHECK(*first.value == 0u);
    const Result<std::size_t> second = library.add(userMaterial("my_floor"));
    REQUIRE(second.ok());
    CHECK(*second.value == 1u);
    CHECK(library.size() == 2u);
    REQUIRE(library.find("my_wall") != nullptr);
    CHECK(library.find("my_wall")->name == "User material my_wall");
    CHECK(&library.at(1) == library.find("my_floor"));
    CHECK(library.find("MY_WALL") == nullptr); // find is exact
    CHECK_FALSE(library.isBuiltIn("my_wall"));

    MaterialLibrary copy(library);
    REQUIRE(copy.add(userMaterial("my_ceiling")).ok());
    CHECK(copy.size() == 3u);
    CHECK(library.size() == 2u);
    CHECK(library.find("my_ceiling") == nullptr);

    MaterialLibrary moved(std::move(copy));
    CHECK(moved.size() == 3u);
    MaterialLibrary assigned;
    assigned = moved;
    CHECK(assigned.find("my_ceiling") != nullptr);
    assigned = MaterialLibrary {};
    CHECK(assigned.size() == 0u);
}

TEST_CASE("Material library: add validates the material", "[material][library]")
{
    MaterialLibrary library;
    MaterialDefinition material = userMaterial("Bad Id");
    material.name.clear();
    material.absorption[2] = 1.5f;
    material.scattering[4] = std::numeric_limits<float>::quiet_NaN();
    material.keywords = { "Upper" };
    material.surfaces = 0;
    const Result<std::size_t> result = library.add(material);
    CHECK_FALSE(result.ok());
    CHECK(library.size() == 0u);
    REQUIRE(findCode(result.diagnostics, "bad_id") != nullptr);
    CHECK(findCode(result.diagnostics, "bad_id")->path == "/id");
    REQUIRE(findCode(result.diagnostics, "too_short") != nullptr);
    CHECK(findCode(result.diagnostics, "too_short")->path == "/name");
    REQUIRE(findCode(result.diagnostics, "bad_keyword") != nullptr);
    CHECK(findCode(result.diagnostics, "bad_keyword")->path == "/keywords/0");
    REQUIRE(findCode(result.diagnostics, "empty_list") != nullptr);
    CHECK(findCode(result.diagnostics, "empty_list")->path == "/surfaces");
    CHECK(countCode(result.diagnostics, "out_of_range") == 2); // /absorption/2, /scattering/4

    SECTION("device names, enum values and texture rules")
    {
        MaterialDefinition device = userMaterial("nul");
        CHECK(failureCode(library.add(device)) == "bad_id");

        MaterialDefinition badEnum = userMaterial("bad_enum");
        badEnum.materialClass = static_cast<MaterialClass>(42);
        CHECK(failureCode(library.add(badEnum)) == "unknown_value");

        MaterialDefinition badTexture = userMaterial("bad_texture");
        badTexture.texture = TextureReference { "ambientCG", "Bricks076", "CC-BY-4.0", "https://ambientcg.com/", 1.0f };
        CHECK(failureCode(library.add(badTexture)) == "bad_license");

        MaterialDefinition badUtf8 = userMaterial("bad_utf8");
        badUtf8.name = "caf\xC3";
        CHECK(failureCode(library.add(badUtf8)) == "invalid_utf8");

        MaterialDefinition badEstimate = userMaterial("bad_estimate");
        badEstimate.estimatedFields = 1u << 5;
        CHECK(failureCode(library.add(badEstimate)) == "out_of_range");
        CHECK(library.size() == 0u);
    }
}

TEST_CASE("Material library: duplicate ids and overwriting user materials", "[material][library]")
{
    MaterialLibrary library;
    REQUIRE(library.add(userMaterial("my_wall")).ok());
    REQUIRE(library.add(userMaterial("my_floor")).ok());

    MaterialDefinition changed = userMaterial("my_wall");
    changed.name = "Changed wall";
    const Result<std::size_t> duplicate = library.add(changed);
    CHECK(failureCode(duplicate) == "duplicate_id");
    CHECK(library.find("my_wall")->name == "User material my_wall");

    const Result<std::size_t> overwritten = library.add(changed, /*overwriteUser=*/true);
    REQUIRE(overwritten.ok());
    CHECK(*overwritten.value == 0u); // replaced in place
    CHECK(library.size() == 2u);
    CHECK(library.find("my_wall")->name == "Changed wall");
}

TEST_CASE("Material library: built-in ids are reserved in every library (E6)", "[material][library]")
{
    const ReservedIds reserved({ "builtin_probe" });
    MaterialLibrary library;
    CHECK(library.isBuiltIn("builtin_probe"));
    CHECK(MaterialLibrary::withBuiltIns().isBuiltIn("builtin_probe"));
    CHECK_FALSE(library.isBuiltIn("builtin_probe_2"));

    const Result<std::size_t> added = library.add(userMaterial("builtin_probe"));
    CHECK(failureCode(added) == "builtin_id");
    REQUIRE(findCode(added.diagnostics, "builtin_id") != nullptr);
    CHECK(findCode(added.diagnostics, "builtin_id")->path == "/id");
    CHECK(failureCode(library.add(userMaterial("builtin_probe"), /*overwriteUser=*/true)) == "builtin_id");
    CHECK(library.size() == 0u);

    // The real built-in materials (P2-03) are protected the same way.
    for (std::size_t i = 0; i < MaterialLibrary::builtIn().size(); ++i)
    {
        const MaterialDefinition& builtIn = MaterialLibrary::builtIn().at(i);
        INFO(builtIn.id);
        CHECK(library.isBuiltIn(builtIn.id));
        CHECK(failureCode(MaterialLibrary {}.add(builtIn)) == "builtin_id");
        MaterialLibrary withBuiltIns = MaterialLibrary::withBuiltIns();
        CHECK(failureCode(withBuiltIns.add(builtIn, /*overwriteUser=*/true)) == "builtin_id");
    }
}

TEST_CASE("Material library: built-in set, copies of it and thread-safe first use", "[material][library]")
{
    std::vector<const MaterialLibrary*> seen(4, nullptr);
    std::vector<std::thread> threads;
    for (std::size_t i = 0; i < seen.size(); ++i)
        threads.emplace_back([&seen, i] { seen[i] = &MaterialLibrary::builtIn(); });
    for (std::thread& thread : threads)
        thread.join();
    for (const MaterialLibrary* library : seen)
        CHECK(library == &MaterialLibrary::builtIn());

    const MaterialLibrary& builtIn = MaterialLibrary::builtIn();
    CHECK(MaterialLibrary::builtInDiagnostics().empty());
    for (std::size_t i = 1; i < builtIn.size(); ++i)
        CHECK(builtIn.at(i - 1).id < builtIn.at(i).id);

    MaterialLibrary extended = MaterialLibrary::withBuiltIns();
    CHECK(extended.size() == builtIn.size());
    REQUIRE(extended.add(userMaterial("my_wall")).ok());
    CHECK(extended.size() == builtIn.size() + 1);
    CHECK(builtIn.find("my_wall") == nullptr);
}

TEST_CASE("Material library: name matching by id, keyword and priority", "[material][library]")
{
    MaterialLibrary library;
    REQUIRE(library.add(userMaterial("pine_custom", { "wood" }, 50)).ok());
    REQUIRE(library.add(userMaterial("oak_custom", { "oak", "wood" }, 50)).ok());
    REQUIRE(library.add(userMaterial("wool_custom", { "wool" }, 100)).ok());
    REQUIRE(library.add(userMaterial("plaster_custom", { "wall" }, 10)).ok());
    REQUIRE(library.add(userMaterial("wall_paint", { "zzz" }, 0)).ok());

    const auto matchId = [&library](std::string_view name) -> std::string
    {
        const MaterialDefinition* match = library.match(name);
        return match != nullptr ? match->id : std::string("<none>");
    };
    CHECK(matchId("Oak_Floor.001") == "oak_custom");
    CHECK(matchId("Mineral Wool Wall") == "wool_custom");  // priority 100 beats 10
    CHECK(matchId("Painted_Wall") == "plaster_custom");
    CHECK(matchId("Wood_Beam") == "oak_custom");           // tie at 50: the smaller id
    CHECK(matchId("WALL_PAINT") == "wall_paint");          // exact id (any case) before keywords
    CHECK(matchId("W\xC3\x84ND wool") == "wool_custom");    // non-ASCII bytes are kept as they are
    CHECK(matchId("Mysterious_Surface") == "<none>");
    CHECK(matchId("") == "<none>");

    REQUIRE(library.add(userMaterial("zebra_wood", { "wood" }, 60)).ok());
    CHECK(matchId("Wood_Beam") == "zebra_wood");           // higher priority beats the smaller id
}

// ---------------------------------------------------------------------------------- classes

TEST_CASE("Material library: class defaults are complete and consistent", "[material][library]")
{
    const MaterialLibrary empty;
    for (int i = 0; i < kMaterialClassCount; ++i)
    {
        const auto materialClass = static_cast<MaterialClass>(i);
        INFO(toKey(materialClass));
        checkValidClassDefaults(MaterialLibrary::builtIn().classDefaults(materialClass));
        checkValidClassDefaults(format::fallbackClassDefaults(materialClass));
        CHECK(&empty.classDefaults(materialClass) == &MaterialLibrary::builtIn().classDefaults(materialClass));
    }
    CHECK(&empty.classDefaults(static_cast<MaterialClass>(99)) == &empty.classDefaults(MaterialClass::Generic));
    CHECK(format::builtInClassTable().diagnostics.empty());
}

TEST_CASE("Material library: class table format", "[material][library]")
{
    SECTION("listed classes come from the table, the others keep their fallback")
    {
        nlohmann::json concrete = classEntry("concrete");
        nlohmann::json glass = classEntry("glass");
        glass["viewportStyle"] = "glass";
        glass["placement"] = { { "rule", "openings" }, { "opening", "window" }, { "panelWidthM", 1.2 } };
        const format::ClassTable table = format::parseClassTable(classTable({ concrete, glass }).dump());
        CHECK(table.fromData[static_cast<std::size_t>(MaterialClass::Concrete)]);
        CHECK(table.fromData[static_cast<std::size_t>(MaterialClass::Glass)]);
        CHECK_FALSE(table.fromData[static_cast<std::size_t>(MaterialClass::Plaster)]);

        const MaterialClassDefaults& c = table[MaterialClass::Concrete];
        CHECK(c.absorption == BandAbsorption { 0.01f, 0.02f, 0.03f, 0.04f, 0.05f, 0.06f });
        CHECK(c.scatteringFloor == BandValues { 0.05f, 0.05f, 0.06f, 0.07f, 0.08f, 0.1f });
        CHECK(c.scatteringCeiling == BandValues { 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f });
        CHECK(c.displacementDepthM == 0.004f);
        CHECK(c.tileSizeM == 2.5f);
        CHECK(c.viewportStyle == SurfaceTexture::Concrete);
        CHECK(c.placement.rule == PlacementRule::Scatter);
        CHECK(c.placement.clusterCells == 6);
        CHECK(table[MaterialClass::Glass].placement.rule == PlacementRule::Openings);
        CHECK(table[MaterialClass::Glass].placement.panelWidthM == 1.2f);

        const MaterialClassDefaults& plaster = table[MaterialClass::Plaster];
        const MaterialClassDefaults& fallback = format::fallbackClassDefaults(MaterialClass::Plaster);
        CHECK(plaster.absorption == fallback.absorption);
        CHECK(plaster.scatteringFloor == fallback.scatteringFloor);
        CHECK(plaster.viewportStyle == fallback.viewportStyle);

        CHECK(countCode(table.diagnostics, "missing_class") == 16);
        CHECK_FALSE(hasErrors(table.diagnostics));
    }
    SECTION("an empty list is the valid placeholder")
    {
        const format::ClassTable table = format::parseClassTable(classTable(nlohmann::json::array()).dump());
        CHECK(table.diagnostics.empty());
        for (int i = 0; i < kMaterialClassCount; ++i)
            CHECK_FALSE(table.fromData[static_cast<std::size_t>(i)]);
    }
    SECTION("all 18 classes give no diagnostics")
    {
        nlohmann::json classes = nlohmann::json::array();
        for (int i = 0; i < kMaterialClassCount; ++i)
            classes.push_back(classEntry(std::string(toKey(static_cast<MaterialClass>(i))).c_str()));
        const format::ClassTable table = format::parseClassTable(classTable(classes).dump());
        CHECK(table.diagnostics.empty());
        for (int i = 0; i < kMaterialClassCount; ++i)
            CHECK(table.fromData[static_cast<std::size_t>(i)]);
    }
    SECTION("errors keep the fallback of the class and carry pointers")
    {
        nlohmann::json inverted = classEntry("concrete");
        inverted["scatteringCeiling"] = { 0.9, 0.9, 0.01, 0.9, 0.9, 0.9 };
        nlohmann::json incomplete = classEntry("glass");
        incomplete.erase("tileSizeM");
        nlohmann::json duplicate = classEntry("concrete");
        nlohmann::json unknownClass = classEntry("lava");
        nlohmann::json extra = classEntry("metal");
        extra["sigma"] = 0.001;
        const format::ClassTable table =
            format::parseClassTable(classTable({ inverted, incomplete, duplicate, unknownClass, extra }).dump());

        REQUIRE(findCode(table.diagnostics, "out_of_range") != nullptr);
        CHECK(findCode(table.diagnostics, "out_of_range")->path == "/classes/0/scatteringCeiling/2");
        REQUIRE(findCode(table.diagnostics, "missing_field") != nullptr);
        CHECK(findCode(table.diagnostics, "missing_field")->path == "/classes/1/tileSizeM");
        REQUIRE(findCode(table.diagnostics, "duplicate_value") != nullptr);
        CHECK(findCode(table.diagnostics, "duplicate_value")->path == "/classes/2/class");
        REQUIRE(findCode(table.diagnostics, "unknown_value") != nullptr);
        CHECK(findCode(table.diagnostics, "unknown_value")->path == "/classes/3/class");
        REQUIRE(findCode(table.diagnostics, "unknown_key") != nullptr);
        CHECK(findCode(table.diagnostics, "unknown_key")->path == "/classes/4/sigma");

        // The first concrete entry was invalid and the duplicate does not replace it.
        CHECK_FALSE(table.fromData[static_cast<std::size_t>(MaterialClass::Concrete)]);
        CHECK(table[MaterialClass::Concrete].absorption ==
              format::fallbackClassDefaults(MaterialClass::Concrete).absorption);
        CHECK_FALSE(table.fromData[static_cast<std::size_t>(MaterialClass::Glass)]);
        CHECK(table.fromData[static_cast<std::size_t>(MaterialClass::Metal)]);
    }
    SECTION("a wrong format, a newer version or broken text fall back completely")
    {
        nlohmann::json wrongFormat = classTable({ classEntry("concrete") });
        wrongFormat["format"] = "nowave-material";
        nlohmann::json newer = classTable({ classEntry("concrete") });
        newer["version"] = 2;
        const std::vector<std::pair<std::string, std::string>> cases {
            { wrongFormat.dump(), "wrong_format" },
            { newer.dump(), "newer_version" },
            { "{\"format\": ", "parse_error" },
            { "[]", "wrong_type" },
        };
        for (const auto& [text, code] : cases)
        {
            INFO(code);
            const format::ClassTable table = format::parseClassTable(text);
            CHECK(findCode(table.diagnostics, code) != nullptr);
            CHECK_FALSE(table.fromData[static_cast<std::size_t>(MaterialClass::Concrete)]);
        }
    }
}

TEST_CASE("Material library: the PBR estimate is forwarded with the class defaults", "[material][library]")
{
    PbrInput input; // no maps: the estimate is the class floor once P2-04 is in
    input.materialClass = MaterialClass::Carpet;
    const MaterialLibrary library;
    const Result<PbrEstimate> viaLibrary = library.estimateFromPbr(input, "my_estimate", "My estimate");
    const Result<PbrEstimate> direct =
        estimateFromPbr(input, library.classDefaults(MaterialClass::Carpet), "my_estimate", "My estimate");
    CHECK(viaLibrary.ok() == direct.ok());
    CHECK(viaLibrary.diagnostics.size() == direct.diagnostics.size());
    if (direct.ok() && viaLibrary.ok())
    {
        CHECK(viaLibrary.value->material.id == "my_estimate");
        CHECK(viaLibrary.value->material.absorption == direct.value->material.absorption);
        CHECK(viaLibrary.value->material.scattering == direct.value->material.scattering);
    }
    else if (!direct.diagnostics.empty() && !viaLibrary.diagnostics.empty())
    {
        CHECK(viaLibrary.diagnostics.front().code == direct.diagnostics.front().code);
    }
}

// ---------------------------------------------------------------------------------- user folder

TEST_CASE("Material library: default user folder (E4)", "[material][library]")
{
    const TempDir temp(u8"default");
    const fs::path base = temp.root / u8"App \u00c4";
    {
        const ScopedUserDataDir variable(base);
        const std::optional<fs::path> directory = defaultUserMaterialDirectory();
        REQUIRE(directory.has_value());
        CHECK(*directory == base / "materials");
        CHECK_FALSE(fs::exists(*directory)); // only computed, never created
        CHECK_FALSE(fs::exists(base));
    }

    const ScopedUserDataDir unset(std::nullopt);
    const std::optional<fs::path> standard = defaultUserMaterialDirectory();
#if defined(_WIN32) || defined(__APPLE__)
    const fs::path appFolder = "NoWave";
#else
    const fs::path appFolder = "nowave";
#endif
    REQUIRE(standard.has_value());
    CHECK(standard->is_absolute());
    CHECK(standard->filename() == "materials");
    CHECK(standard->parent_path().filename() == appFolder);
    const bool existedBefore = fs::exists(*standard);
    CHECK(defaultUserMaterialDirectory() == standard);
    CHECK(fs::exists(*standard) == existedBefore);

    // An empty variable counts as not set.
    const ScopedUserDataDir empty(fs::path {});
    CHECK(defaultUserMaterialDirectory() == standard);
}

TEST_CASE("Material library: user folder with valid, broken, oversized, reserved and foreign entries",
          "[material][library]")
{
    const ReservedIds reserved({ "builtin_probe" });
    const TempDir temp(u8"folder");
    const fs::path dataDir = temp.root / u8"Daten \u00e4\u00f6\u00fc\u00df";
    const ScopedUserDataDir variable(dataDir);
    const std::optional<fs::path> directory = defaultUserMaterialDirectory();
    REQUIRE(directory.has_value());
    REQUIRE(*directory == dataDir / "materials");
    REQUIRE(fs::create_directories(*directory));

    std::string large = materialText("e_large");
    large.insert(large.size() - 2, ",\n  \"pad\": \"" + std::string(kMaterialJsonMaxBytes, 'p') + "\"");
    writeFile(*directory / "a_valid.json", materialText("a_valid"));
    writeFile(*directory / u8"b_v\u00e4lid.json", materialText("b_valid")); // name differs: warning
    writeFile(*directory / "c_valid.JSON", materialText("c_valid"));         // extension in capitals
    writeFile(*directory / "d_broken.json", "{\"format\": \"nowave-material\", ");
    writeFile(*directory / "e_large.json", large);
    writeFile(*directory / "f_reserved.json", materialText("builtin_probe"));
    fs::create_directory(*directory / "g_folder.json");
    writeFile(*directory / "h_notes.txt", materialText("h_notes"));
    const std::vector<fs::path> before = listNames(*directory);

    MaterialLibrary library;
    const LoadReport report = library.loadDirectory(*directory);
    CHECK(report.diagnostics.empty());
    CHECK(report.loaded() == 3u);
    CHECK(report.rejected() == 3u);
    CHECK(report.ignored() == 2u);
    REQUIRE(report.entries.size() == 8u);
    for (std::size_t i = 1; i < report.entries.size(); ++i)
        CHECK(report.entries[i - 1].file.filename() < report.entries[i].file.filename());

    const auto outcomeOf = [&report](const fs::path& name)
    {
        const LoadReport::Entry* entry = findEntry(report, name);
        REQUIRE(entry != nullptr);
        return entry;
    };
    CHECK(outcomeOf("a_valid.json")->outcome == LoadReport::Outcome::Loaded);
    CHECK(outcomeOf("a_valid.json")->materialId == "a_valid");
    CHECK(outcomeOf("a_valid.json")->diagnostics.empty());
    CHECK(outcomeOf(u8"b_v\u00e4lid.json")->outcome == LoadReport::Outcome::Loaded);
    CHECK(findCode(outcomeOf(u8"b_v\u00e4lid.json")->diagnostics, "file_name_mismatch") != nullptr);
    CHECK(outcomeOf("c_valid.JSON")->outcome == LoadReport::Outcome::Loaded);
    CHECK(outcomeOf("d_broken.json")->outcome == LoadReport::Outcome::Rejected);
    CHECK(findCode(outcomeOf("d_broken.json")->diagnostics, "parse_error") != nullptr);
    CHECK(outcomeOf("e_large.json")->outcome == LoadReport::Outcome::Rejected);
    CHECK(findCode(outcomeOf("e_large.json")->diagnostics, "too_large") != nullptr);
    CHECK(outcomeOf("f_reserved.json")->outcome == LoadReport::Outcome::Rejected);
    CHECK(outcomeOf("f_reserved.json")->materialId == "builtin_probe");
    CHECK(findCode(outcomeOf("f_reserved.json")->diagnostics, "builtin_id") != nullptr);
    CHECK(outcomeOf("g_folder.json")->outcome == LoadReport::Outcome::Ignored);
    CHECK(findCode(outcomeOf("g_folder.json")->diagnostics, "not_regular_file") != nullptr);
    CHECK(outcomeOf("h_notes.txt")->outcome == LoadReport::Outcome::Ignored);
    CHECK(findCode(outcomeOf("h_notes.txt")->diagnostics, "not_json") != nullptr);

    CHECK(library.size() == 3u);
    CHECK(library.find("a_valid") != nullptr);
    CHECK(library.find("b_valid") != nullptr);
    CHECK(library.find("c_valid") != nullptr);
    CHECK(library.find("builtin_probe") == nullptr);
    CHECK(listNames(*directory) == before); // loading never writes
    for (const LoadReport::Entry& entry : report.entries) // R3-M3: no path in any message
        for (const Diagnostic& diagnostic : entry.diagnostics)
            checkNoPath(diagnostic.message, dataDir);

    SECTION("loading the folder again: the materials already there win")
    {
        const LoadReport again = library.loadDirectory(*directory);
        CHECK(again.loaded() == 0u);
        CHECK(again.rejected() == 6u);
        CHECK(findCode(outcomeOf("a_valid.json")->diagnostics, "duplicate_id") == nullptr);
        CHECK(findCode(findEntry(again, "a_valid.json")->diagnostics, "duplicate_id") != nullptr);
        CHECK(library.size() == 3u);
    }
}

TEST_CASE("Material library: duplicate user ids in one folder, the first file wins", "[material][library]")
{
    const TempDir temp(u8"duplicates");
    writeFile(temp.root / "x1.json", materialText("dup_id"));
    writeFile(temp.root / "x2.json", materialText("dup_id"));
    MaterialLibrary library;
    const LoadReport report = library.loadDirectory(temp.root);
    REQUIRE(report.entries.size() == 2u);
    CHECK(report.entries[0].outcome == LoadReport::Outcome::Loaded);
    CHECK(report.entries[1].outcome == LoadReport::Outcome::Rejected);
    CHECK(report.entries[1].materialId == "dup_id");
    CHECK(findCode(report.entries[1].diagnostics, "duplicate_id") != nullptr);
    CHECK(library.size() == 1u);
}

TEST_CASE("Material library: missing folders and files instead of folders", "[material][library]")
{
    const TempDir temp(u8"missing");
    MaterialLibrary library;
    const fs::path missing = temp.root / "materials";
    const LoadReport report = library.loadDirectory(missing);
    CHECK(report.entries.empty());
    REQUIRE(report.diagnostics.size() == 1u);
    CHECK(report.diagnostics.front().code == "directory_missing");
    CHECK(report.diagnostics.front().severity == Diagnostic::Severity::Warning);
    checkNoPath(report.diagnostics.front().message, missing);
    CHECK_FALSE(fs::exists(missing)); // never created by loading

    writeFile(temp.root / "file.json", materialText("file"));
    const LoadReport notAFolder = library.loadDirectory(temp.root / "file.json");
    CHECK(notAFolder.entries.empty());
    REQUIRE(notAFolder.diagnostics.size() == 1u);
    CHECK(notAFolder.diagnostics.front().code == "not_a_directory");
    CHECK(notAFolder.diagnostics.front().severity == Diagnostic::Severity::Error);
    checkNoPath(notAFolder.diagnostics.front().message, temp.root / "file.json");
    CHECK(library.size() == 0u);
}

TEST_CASE("Material library: at most 1024 material files are read", "[material][library]")
{
    const TempDir temp(u8"limit");
    for (std::size_t i = 0; i <= kMaxUserMaterialFiles; ++i) // 1025 candidates
    {
        char name[32];
        std::snprintf(name, sizeof(name), "f%04zu.json", i);
        writeFile(temp.root / name, "{}");
    }
    writeFile(temp.root / "readme.txt", "not a candidate");
    MaterialLibrary library;
    const LoadReport report = library.loadDirectory(temp.root);
    REQUIRE(report.entries.size() == kMaxUserMaterialFiles + 2);
    CHECK(report.rejected() == kMaxUserMaterialFiles); // "{}" lacks every required field
    CHECK(report.ignored() == 2u);
    const LoadReport::Entry* last = findEntry(report, "f1024.json");
    REQUIRE(last != nullptr);
    CHECK(last->outcome == LoadReport::Outcome::Ignored);
    CHECK(findCode(last->diagnostics, "too_many_files") != nullptr);
}

TEST_CASE("Material library: symlinks in the user folder are not followed", "[material][library]")
{
    const TempDir temp(u8"symlink");
    const fs::path outside = temp.root / "outside";
    const fs::path directory = temp.root / "materials";
    fs::create_directories(outside);
    fs::create_directories(directory);
    writeFile(outside / "secret.json", materialText("secret_material"));

    std::error_code error;
    fs::create_symlink(outside / "secret.json", directory / "link.json", error);
    if (error)
        SKIP("file symlinks cannot be created here (" + error.message() +
             "); on Windows this needs developer mode or administrator rights");
    fs::create_directory_symlink(outside, directory / "linked_folder.json", error);
    const bool folderLink = !error;

    MaterialLibrary library;
    const LoadReport report = library.loadDirectory(directory);
    CHECK(report.loaded() == 0u);
    CHECK(library.find("secret_material") == nullptr);
    const LoadReport::Entry* link = findEntry(report, "link.json");
    REQUIRE(link != nullptr);
    CHECK(link->outcome == LoadReport::Outcome::Ignored);
    CHECK(findCode(link->diagnostics, "symlink") != nullptr);
    if (folderLink)
    {
        const LoadReport::Entry* folder = findEntry(report, "linked_folder.json");
        REQUIRE(folder != nullptr);
        CHECK(folder->outcome == LoadReport::Outcome::Ignored);
    }

    // The reader itself refuses a symlink on the opened handle (a file swapped for a link after
    // the folder was listed).
    const Result<std::string> direct = user_directory::readRegularFile(directory / "link.json", kMaterialJsonMaxBytes);
    CHECK(failureCode(direct) == "not_regular_file");
}

TEST_CASE("Material library: the bounded reader", "[material][library]")
{
    const TempDir temp(u8"reader");
    writeFile(temp.root / "exact.json", std::string(100, 'x'));
    Result<std::string> read = user_directory::readRegularFile(temp.root / "exact.json", 100);
    REQUIRE(read.ok());
    CHECK(read.value->size() == 100u);
    CHECK(failureCode(user_directory::readRegularFile(temp.root / "exact.json", 99)) == "too_large");
    CHECK(failureCode(user_directory::readRegularFile(temp.root / "missing.json", 100)) == "io_error");
    CHECK(failureCode(user_directory::readRegularFile(temp.root, 100)) == "not_regular_file");
    // R3-M3: the messages name no path (the folder loader prefixes the file name itself).
    for (const fs::path& file : { temp.root / "exact.json", temp.root / "missing.json", temp.root })
    {
        const Result<std::string> failed = user_directory::readRegularFile(file, 99);
        REQUIRE_FALSE(failed.ok());
        checkNoPath(failed.diagnostics.front().message, file);
    }
    writeFile(temp.root / "empty.json", "");
    read = user_directory::readRegularFile(temp.root / "empty.json", 100);
    REQUIRE(read.ok());
    CHECK(read.value->empty());
}

// ---------------------------------------------------------------------------------- save

TEST_CASE("Material library: save writes canonical files via temp file and rename", "[material][library]")
{
    const TempDir temp(u8"save");
    const ScopedUserDataDir variable(temp.root / "appdata");
    MaterialLibrary library;
    MaterialDefinition material = userMaterial("my_wall", { "wall" }, 5);
    REQUIRE(library.add(material).ok());

    const fs::path directory = temp.root / u8"neu \u00f6" / "materials";
    REQUIRE_FALSE(fs::exists(directory));
    const Result<fs::path> saved = library.save("my_wall", directory, /*overwrite=*/false);
    REQUIRE(saved.ok());
    CHECK(*saved.value == directory / "my_wall.json");
    const std::string firstText = writeMaterialJson(*library.find("my_wall"));
    CHECK(readFile(*saved.value) == firstText);

    material.name = "Changed wall";
    REQUIRE(library.add(material, /*overwriteUser=*/true).ok());
    const Result<fs::path> refused = library.save("my_wall", directory, /*overwrite=*/false);
    CHECK(failureCode(refused) == "file_exists");
    CHECK(readFile(directory / "my_wall.json") == firstText);

    const Result<fs::path> replaced = library.save("my_wall", directory, /*overwrite=*/true);
    REQUIRE(replaced.ok());
    CHECK(readFile(directory / "my_wall.json") == writeMaterialJson(*library.find("my_wall")));
    CHECK(listNames(directory) == std::vector<fs::path> { "my_wall.json" });

    MaterialLibrary reloaded;
    const LoadReport report = reloaded.loadDirectory(directory);
    CHECK(report.loaded() == 1u);
    REQUIRE(reloaded.find("my_wall") != nullptr);
    CHECK(reloaded.find("my_wall")->name == "Changed wall");
    CHECK(writeMaterialJson(*reloaded.find("my_wall")) == writeMaterialJson(*library.find("my_wall")));

    CHECK(failureCode(library.save("nobody", directory, true)) == "unknown_id");
    CHECK(failureCode(library.save("../evil", directory, true)) == "bad_id");
    CHECK(failureCode(library.save("con", directory, true)) == "bad_id");
    CHECK(listNames(directory) == std::vector<fs::path> { "my_wall.json" });
    CHECK_FALSE(fs::exists(temp.root / "evil.json"));
    CHECK_FALSE(fs::exists(temp.root / "appdata")); // the default folder was never touched

    for (std::size_t i = 0; i < MaterialLibrary::builtIn().size(); ++i)
    {
        const std::string& id = MaterialLibrary::builtIn().at(i).id;
        CHECK(failureCode(MaterialLibrary::withBuiltIns().save(id, directory, true)) == "builtin_id");
    }
}

TEST_CASE("Material library: save fails cleanly and leaves no temp files", "[material][library]")
{
    const TempDir temp(u8"save_fail");
    MaterialLibrary library;
    REQUIRE(library.add(userMaterial("my_wall")).ok());

    SECTION("the folder is a file")
    {
        writeFile(temp.root / "materials", "a file");
        const Result<fs::path> result = library.save("my_wall", temp.root / "materials", true);
        CHECK_FALSE(result.ok());
        CHECK(failureCode(result) == "not_a_directory");
        CHECK(listNames(temp.root) == std::vector<fs::path> { "materials" });
    }
    SECTION("the target is a folder")
    {
        fs::create_directories(temp.root / "my_wall.json");
        CHECK(failureCode(library.save("my_wall", temp.root, /*overwrite=*/false)) == "file_exists");
        CHECK(failureCode(library.save("my_wall", temp.root, /*overwrite=*/true)) == "io_error");
        CHECK_FALSE(hasTempLeftovers(temp.root));
        CHECK(listNames(temp.root) == std::vector<fs::path> { "my_wall.json" });
        CHECK(fs::is_directory(temp.root / "my_wall.json"));
    }
}
