// C API nw_ for materials (phase-2 P2-08) against the static library NoWave::c: argument validation
// per rule (null pointers, struct_size, unterminated strings, enum ranges, buffer sizes, image
// limits), the library (add, find, count, get, reserved built-in ids), JSON round trip byte for
// byte against writeMaterialJson, the user folder (load, save, default folder with
// NOWAVE_USER_DATA_DIR) and the PBR estimate bit for bit against the C++ function. File system tests
// only run in temporary folders; the data variable always points into them, never at the real app
// data folder. Expected values come from the header contract and from the C++ core.

#include <nowave/nowave.h>

#include <nowave/material/MaterialJson.h>
#include <nowave/material/MaterialLibrary.h>
#include <nowave/material/PbrEstimator.h>

#include "core/material/SyntheticMaps.h"

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <random>
#include <string>
#include <string_view>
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

namespace
{
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

std::string lastError()
{
    return nw_last_error_message();
}

/** The result must equal `code`; the message of a failure must not be empty. */
#define CHECK_CODE(call, code)                                                  \
    do                                                                          \
    {                                                                           \
        const nw_result nwResult = (call);                                      \
        INFO(#call << " -> " << nwResult << ": " << lastError());               \
        CHECK(nwResult == (code));                                              \
    } while (0)

#define REQUIRE_OK(call)                                                        \
    do                                                                          \
    {                                                                           \
        const nw_result nwResult = (call);                                      \
        INFO(#call << " -> " << nwResult << ": " << lastError());               \
        REQUIRE(nwResult == NW_OK);                                             \
    } while (0)

/** Owns a library; destroys it at the end of the scope. */
struct LibraryHandle
{
    explicit LibraryHandle(bool withBuiltIns)
    {
        REQUIRE_OK(nw_material_library_create(withBuiltIns ? 1 : 0, &library));
        REQUIRE(library != nullptr);
    }
    ~LibraryHandle() { nw_material_library_destroy(library); }
    LibraryHandle(const LibraryHandle&) = delete;
    LibraryHandle& operator=(const LibraryHandle&) = delete;

    int32_t count() const
    {
        int32_t n = -1;
        REQUIRE_OK(nw_material_library_count(library, &n));
        return n;
    }

    nw_material_library* library = nullptr;
};

nw_material_definition goodDefinition(const char* id = "c_api_material")
{
    nw_material_definition definition {};
    REQUIRE_OK(nw_material_definition_init(&definition));
    std::snprintf(definition.id, sizeof(definition.id), "%s", id);
    std::snprintf(definition.name, sizeof(definition.name), "C API material");
    definition.material_class = 2; // plaster
    for (int band = 0; band < NW_BAND_COUNT; ++band)
    {
        definition.absorption[band] = 0.05f + 0.02f * static_cast<float>(band);
        definition.scattering[band] = 0.1f + 0.01f * static_cast<float>(band);
    }
    return definition;
}

const MaterialDefinition& someBuiltIn()
{
    return MaterialLibrary::builtIn().at(0);
}

/** Canonical JSON of a built-in material under another id (a valid user material document). */
std::string userDocument(const std::string& id)
{
    MaterialDefinition material = someBuiltIn();
    material.id = id;
    material.name = "Copy " + id;
    return writeMaterialJson(material);
}

std::string toJson(const nw_material_library* library, const char* id)
{
    size_t needed = 0;
    REQUIRE_OK(nw_material_library_to_json(library, id, nullptr, 0, &needed));
    REQUIRE(needed >= 2);
    std::string text(needed, 'x');
    size_t again = 0;
    REQUIRE_OK(nw_material_library_to_json(library, id, text.data(), text.size(), &again));
    REQUIRE(again == needed);
    REQUIRE(text.back() == '\0');
    text.pop_back();
    return text;
}

// ---------------------------------------------------------------------------------- file system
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
        std::u8string name = u8"nowave_p2_08_äöü_";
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

std::string utf8(const fs::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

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

// -------------------------------------------------------------------------------------------- PBR
nw_image toC(const test::SyntheticImage& image)
{
    nw_image result {};
    result.struct_size = sizeof(result);
    result.width = image.view.width;
    result.height = image.view.height;
    result.channels = image.view.channels;
    result.bits_per_channel = image.view.bitsPerChannel;
    result.data = image.view.data;
    result.row_stride_bytes = image.view.rowStrideBytes;
    return result;
}

nw_pbr_input pbrInput(const nw_image* height, const nw_image* normal)
{
    nw_pbr_input input {};
    REQUIRE_OK(nw_pbr_input_init(&input));
    input.height = height;
    input.normal = normal;
    return input;
}

/** Fills a definition with a pattern; a function that fails must leave it unchanged. */
void scribble(nw_material_definition& definition)
{
    std::memset(&definition, 0xAB, sizeof(definition));
}

bool untouched(const nw_material_definition& definition)
{
    nw_material_definition pattern;
    scribble(pattern);
    return std::memcmp(&definition, &pattern, sizeof(definition)) == 0;
}
} // namespace

// ------------------------------------------------------------------------------- classes, inits
TEST_CASE("nw_material_class_count and nw_material_class_key follow the core", "[capi][material]")
{
    int32_t count = 0;
    REQUIRE_OK(nw_material_class_count(&count));
    CHECK(count == NW_MATERIAL_CLASS_COUNT);
    CHECK(count == kMaterialClassCount);
    for (int32_t i = 0; i < count; ++i)
    {
        const char* key = nullptr;
        REQUIRE_OK(nw_material_class_key(i, &key));
        REQUIRE(key != nullptr);
        CHECK(std::string(key) == std::string(toKey(static_cast<MaterialClass>(i))));
        CHECK(materialClassFromKey(key) == static_cast<MaterialClass>(i));
    }
    const char* key = "untouched";
    CHECK_CODE(nw_material_class_key(-1, &key), NW_ERROR_INVALID_ARGUMENT);
    CHECK_CODE(nw_material_class_key(count, &key), NW_ERROR_INVALID_ARGUMENT);
    CHECK(std::string(key) == "untouched");
    CHECK_CODE(nw_material_class_key(0, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_CODE(nw_material_class_count(nullptr), NW_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("Defaults of nw_material_definition_init and nw_pbr_input_init", "[capi][material]")
{
    nw_material_definition definition;
    scribble(definition);
    REQUIRE_OK(nw_material_definition_init(&definition));
    CHECK(definition.struct_size == sizeof(nw_material_definition));
    CHECK(definition.id[0] == '\0');
    CHECK(definition.name[0] == '\0');
    CHECK(definition.material_class == static_cast<int32_t>(MaterialClass::Generic));
    CHECK(definition.viewport_style == 0);
    CHECK(definition.surfaces == NW_SURFACE_ALL);
    CHECK(definition.provenance == NW_PROVENANCE_USER);
    CHECK(definition.estimated_fields == 0);
    CHECK(definition.match_priority == 0);
    CHECK(definition.is_built_in == 0);
    for (int band = 0; band < NW_BAND_COUNT; ++band)
    {
        CHECK(definition.absorption[band] == 0.1f);
        CHECK(definition.scattering[band] == 0.1f);
    }

    nw_pbr_input input;
    std::memset(&input, 0xAB, sizeof(input));
    REQUIRE_OK(nw_pbr_input_init(&input));
    CHECK(input.struct_size == sizeof(nw_pbr_input));
    CHECK(input.material_class == static_cast<int32_t>(MaterialClass::Generic));
    CHECK(input.normal_convention == NW_NORMAL_OPENGL);
    CHECK(input.tile_size_m == 1.0f);
    CHECK(input.displacement_depth_m == 0.0f);
    CHECK(input.reserved == 0);
    CHECK(input.height == nullptr);
    CHECK(input.normal == nullptr);

    CHECK_CODE(nw_material_definition_init(nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_CODE(nw_pbr_input_init(nullptr), NW_ERROR_INVALID_ARGUMENT);

    // The default definition is not a valid material yet: id and name are empty.
    LibraryHandle library(false);
    CHECK_CODE(nw_material_library_add(library.library, &definition, 0, nullptr), NW_ERROR_INVALID_ARGUMENT);
}

// ---------------------------------------------------------------------------- library lifecycle
TEST_CASE("nw_material_library_create: built-in copy or empty, flags are 0 or 1", "[capi][material]")
{
    LibraryHandle full(true);
    LibraryHandle empty(false);
    const MaterialLibrary& core = MaterialLibrary::builtIn();
    REQUIRE(core.size() > 0);
    CHECK(static_cast<std::size_t>(full.count()) == core.size());
    CHECK(empty.count() == 0);

    // Order, ids and values are those of the core library; all of them are flagged as built-in.
    for (int32_t i = 0; i < full.count(); ++i)
    {
        nw_material_definition definition {};
        definition.struct_size = sizeof(definition);
        REQUIRE_OK(nw_material_library_get(full.library, i, &definition));
        const MaterialDefinition& expected = core.at(static_cast<std::size_t>(i));
        INFO("index " << i << " id " << expected.id);
        CHECK(std::string(definition.id) == expected.id);
        CHECK(std::string(definition.name) == expected.name);
        CHECK(definition.material_class == static_cast<int32_t>(expected.materialClass));
        CHECK(definition.viewport_style == static_cast<int32_t>(expected.viewportStyle));
        CHECK(definition.surfaces == expected.surfaces);
        CHECK(definition.provenance == static_cast<int32_t>(expected.provenance));
        CHECK(definition.estimated_fields == expected.estimatedFields);
        CHECK(definition.match_priority == expected.matchPriority);
        CHECK(definition.is_built_in == 1);
        for (int band = 0; band < NW_BAND_COUNT; ++band)
        {
            CHECK(definition.absorption[band] == expected.absorption[static_cast<std::size_t>(band)]);
            CHECK(definition.scattering[band] == expected.scattering[static_cast<std::size_t>(band)]);
        }
    }

    nw_material_library* library = reinterpret_cast<nw_material_library*>(0x1);
    CHECK_CODE(nw_material_library_create(2, &library), NW_ERROR_INVALID_ARGUMENT);
    CHECK(library == nullptr);
    library = reinterpret_cast<nw_material_library*>(0x1);
    CHECK_CODE(nw_material_library_create(-1, &library), NW_ERROR_INVALID_ARGUMENT);
    CHECK(library == nullptr);
    CHECK_CODE(nw_material_library_create(1, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_CODE(nw_material_library_destroy(nullptr), NW_OK);

    // Two libraries are independent copies.
    nw_material_definition definition = goodDefinition();
    REQUIRE_OK(nw_material_library_add(full.library, &definition, 0, nullptr));
    CHECK(static_cast<std::size_t>(full.count()) == core.size() + 1);
    LibraryHandle other(true);
    CHECK(static_cast<std::size_t>(other.count()) == core.size());
}

// ---------------------------------------------------------------------------------- validation
TEST_CASE("Material library functions validate their arguments", "[capi][material]")
{
    LibraryHandle handle(true);
    nw_material_library* library = handle.library;
    const int32_t before = handle.count();
    int32_t count = 0;
    int32_t index = 0;
    nw_material_definition definition = goodDefinition();
    char buffer[16] = {};
    size_t needed = 0;
    const std::string id = someBuiltIn().id;
    const std::string json = userDocument("json_user");

    SECTION("null pointers")
    {
        CHECK_CODE(nw_material_library_count(nullptr, &count), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_count(library, nullptr), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_get(nullptr, 0, &definition), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_get(library, 0, nullptr), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_find(nullptr, id.c_str(), &index), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_find(library, nullptr, &index), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_find(library, id.c_str(), nullptr), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_add(nullptr, &definition, 0, &index), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_add(library, nullptr, 0, &index), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_add_json(nullptr, json.data(), json.size(), 0, &index), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_add_json(library, nullptr, json.size(), 0, &index), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_to_json(nullptr, id.c_str(), buffer, sizeof(buffer), &needed), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_to_json(library, nullptr, buffer, sizeof(buffer), &needed), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_to_json(library, id.c_str(), buffer, sizeof(buffer), nullptr), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_load_directory(nullptr, "x", nullptr, nullptr), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_save(nullptr, id.c_str(), "x", 0), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_save(library, nullptr, "x", 0), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_default_user_directory(buffer, sizeof(buffer), nullptr), NW_ERROR_INVALID_ARGUMENT);
    }

    SECTION("struct_size")
    {
        nw_material_definition wrong = goodDefinition();
        wrong.struct_size = sizeof(wrong) - 1;
        CHECK_CODE(nw_material_library_add(library, &wrong, 0, &index), NW_ERROR_INVALID_ARGUMENT);
        wrong.struct_size = 0;
        CHECK_CODE(nw_material_library_add(library, &wrong, 0, &index), NW_ERROR_INVALID_ARGUMENT);
        scribble(wrong);
        wrong.struct_size = sizeof(wrong) + 4;
        CHECK_CODE(nw_material_library_get(library, 0, &wrong), NW_ERROR_INVALID_ARGUMENT);
        CHECK(wrong.struct_size == sizeof(wrong) + 4);
    }

    SECTION("flags are exactly 0 or 1")
    {
        CHECK_CODE(nw_material_library_add(library, &definition, 2, &index), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_add(library, &definition, -1, &index), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_add_json(library, json.data(), json.size(), 2, &index), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_save(library, id.c_str(), "x", 7), NW_ERROR_INVALID_ARGUMENT);
    }

    SECTION("index")
    {
        nw_material_definition out {};
        out.struct_size = sizeof(out);
        CHECK_CODE(nw_material_library_get(library, -1, &out), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_get(library, before, &out), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_get(library, std::numeric_limits<int32_t>::max(), &out), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_get(library, before - 1, &out), NW_OK);
    }

    SECTION("unterminated and over-long ids and names")
    {
        char unterminated[NW_MATERIAL_ID_SIZE + 8];
        std::memset(unterminated, 'a', sizeof(unterminated)); // no NUL anywhere in the first 64 bytes
        CHECK_CODE(nw_material_library_find(library, unterminated, &index), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_to_json(library, unterminated, nullptr, 0, &needed), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_save(library, unterminated, "x", 0), NW_ERROR_INVALID_ARGUMENT);

        nw_material_definition bad = goodDefinition();
        std::memset(bad.id, 'a', sizeof(bad.id)); // 64 characters, no NUL
        CHECK_CODE(nw_material_library_add(library, &bad, 0, &index), NW_ERROR_INVALID_ARGUMENT);
        bad = goodDefinition();
        std::memset(bad.name, 'n', sizeof(bad.name));
        CHECK_CODE(nw_material_library_add(library, &bad, 0, &index), NW_ERROR_INVALID_ARGUMENT);

        // 63 characters is the longest valid id; 63 bytes of name + more up to 127 are fine too.
        bad = goodDefinition();
        std::memset(bad.id, 'a', NW_MATERIAL_ID_SIZE - 1);
        bad.id[NW_MATERIAL_ID_SIZE - 1] = '\0';
        std::memset(bad.name, 'n', NW_MATERIAL_NAME_SIZE - 1);
        bad.name[NW_MATERIAL_NAME_SIZE - 1] = '\0';
        CHECK_CODE(nw_material_library_add(library, &bad, 0, &index), NW_OK);
        CHECK_CODE(nw_material_library_find(library, bad.id, &index), NW_OK);
        // A valid 63 character id that does not exist is "not found", not an argument error.
        std::string absent(NW_MATERIAL_ID_SIZE - 1, 'b');
        CHECK_CODE(nw_material_library_find(library, absent.c_str(), &index), NW_ERROR_NOT_FOUND);
    }

    SECTION("values of a definition")
    {
        const auto rejects = [&](const char* what, auto&& mutate)
        {
            nw_material_definition bad = goodDefinition();
            mutate(bad);
            INFO(what);
            index = -42;
            CHECK_CODE(nw_material_library_add(library, &bad, 0, &index), NW_ERROR_INVALID_ARGUMENT);
            CHECK(index == -42);
            CHECK(handle.count() == before);
        };
        rejects("class negative", [](nw_material_definition& d) { d.material_class = -1; });
        rejects("class too large", [](nw_material_definition& d) { d.material_class = NW_MATERIAL_CLASS_COUNT; });
        rejects("viewport style negative", [](nw_material_definition& d) { d.viewport_style = -1; });
        rejects("viewport style unknown", [](nw_material_definition& d) { d.viewport_style = 11; });
        rejects("no surface", [](nw_material_definition& d) { d.surfaces = 0; });
        rejects("unknown surface bit", [](nw_material_definition& d) { d.surfaces = 16 | NW_SURFACE_WALL; });
        rejects("negative surfaces", [](nw_material_definition& d) { d.surfaces = -1; });
        rejects("provenance unknown", [](nw_material_definition& d) { d.provenance = 3; });
        rejects("estimated bits unknown", [](nw_material_definition& d) { d.estimated_fields = 4; });
        rejects("priority negative", [](nw_material_definition& d) { d.match_priority = -1; });
        rejects("priority too large", [](nw_material_definition& d) { d.match_priority = 1001; });
        rejects("absorption NaN", [](nw_material_definition& d) { d.absorption[3] = kNaN; });
        rejects("absorption above 1", [](nw_material_definition& d) { d.absorption[0] = 1.5f; });
        rejects("absorption negative", [](nw_material_definition& d) { d.absorption[5] = -0.1f; });
        rejects("scattering NaN", [](nw_material_definition& d) { d.scattering[1] = kNaN; });
        rejects("scattering infinite", [](nw_material_definition& d) { d.scattering[2] = std::numeric_limits<float>::infinity(); });
        rejects("empty id", [](nw_material_definition& d) { d.id[0] = '\0'; });
        rejects("upper-case id", [](nw_material_definition& d) { std::snprintf(d.id, sizeof(d.id), "Upper"); });
        rejects("id with a space", [](nw_material_definition& d) { std::snprintf(d.id, sizeof(d.id), "a b"); });
        rejects("device name as id", [](nw_material_definition& d) { std::snprintf(d.id, sizeof(d.id), "con"); });
        rejects("empty name", [](nw_material_definition& d) { d.name[0] = '\0'; });
        rejects("name with a control character", [](nw_material_definition& d) { std::snprintf(d.name, sizeof(d.name), "a\x01" "b"); });
        rejects("name is not UTF-8", [](nw_material_definition& d) { std::snprintf(d.name, sizeof(d.name), "bad \xC3\x28"); });
        CHECK(lastError().find("nw_material_library_add") != std::string::npos);
    }

    SECTION("JSON input")
    {
        index = -42;
        CHECK_CODE(nw_material_library_add_json(library, json.data(), 0, 0, &index), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_add_json(library, json.data(), NW_MAX_JSON_SIZE + 1u, 0, &index), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_add_json(library, json.data(), static_cast<size_t>(-1), 0, &index), NW_ERROR_INVALID_ARGUMENT);
        const std::string broken = "{ \"format\": ";
        CHECK_CODE(nw_material_library_add_json(library, broken.data(), broken.size(), 0, &index), NW_ERROR_INVALID_ARGUMENT);
        // Over the 256 KiB of the material format (but within NW_MAX_JSON_SIZE): the core refuses it.
        const std::string large = json + std::string(kMaterialJsonMaxBytes, ' ');
        CHECK_CODE(nw_material_library_add_json(library, large.data(), large.size(), 0, &index), NW_ERROR_INVALID_ARGUMENT);
        CHECK(index == -42);
        CHECK(handle.count() == before);
        // The message names the first error of the document, with its code.
        const std::string wrongFormat = "{ \"format\": \"something-else\", \"version\": 1 }";
        CHECK_CODE(nw_material_library_add_json(library, wrongFormat.data(), wrongFormat.size(), 0, &index), NW_ERROR_INVALID_ARGUMENT);
        CHECK(lastError().find("nw_material_library_add_json") != std::string::npos);
        CHECK(lastError().size() > std::string("nw_material_library_add_json: ").size() + 5);
        // The text needs no NUL: the document ends exactly at json_size.
        const std::vector<char> exact(json.begin(), json.end());
        CHECK_CODE(nw_material_library_add_json(library, exact.data(), exact.size(), 0, &index), NW_OK);
        CHECK(handle.count() == before + 1);
    }

    SECTION("paths")
    {
        std::string unterminated(NW_MAX_PATH, 'p');
        CHECK_CODE(nw_material_library_load_directory(library, unterminated.c_str(), nullptr, nullptr), NW_ERROR_INVALID_ARGUMENT);
        std::vector<char> noNul(NW_MAX_PATH + 16, 'p');
        CHECK_CODE(nw_material_library_load_directory(library, noNul.data(), nullptr, nullptr), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_save(library, id.c_str(), noNul.data(), 0), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_load_directory(library, "", nullptr, nullptr), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_save(library, id.c_str(), "", 0), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_load_directory(library, "bad \xC3\x28 utf8", nullptr, nullptr), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_load_directory(library, "truncated \xE2\x82", nullptr, nullptr), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_load_directory(library, "surrogate \xED\xA0\x80", nullptr, nullptr), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_library_load_directory(library, "overlong \xC0\xAF", nullptr, nullptr), NW_ERROR_INVALID_ARGUMENT);
    }
}

// ------------------------------------------------------------------------------ add, find, E6
TEST_CASE("add, find, count and get; built-in ids are reserved (E6)", "[capi][material]")
{
    LibraryHandle handle(true);
    nw_material_library* library = handle.library;
    const int32_t builtInCount = handle.count();

    nw_material_definition definition = goodDefinition("user_plaster");
    definition.surfaces = NW_SURFACE_WALL | NW_SURFACE_CEILING;
    definition.match_priority = 7;
    definition.viewport_style = static_cast<int32_t>(SurfaceTexture::Plaster);
    int32_t index = -1;
    REQUIRE_OK(nw_material_library_add(library, &definition, 0, &index));
    CHECK(index == builtInCount);
    CHECK(handle.count() == builtInCount + 1);

    int32_t found = -1;
    REQUIRE_OK(nw_material_library_find(library, "user_plaster", &found));
    CHECK(found == index);
    nw_material_definition read {};
    read.struct_size = sizeof(read);
    REQUIRE_OK(nw_material_library_get(library, found, &read));
    CHECK(std::string(read.id) == "user_plaster");
    CHECK(std::string(read.name) == "C API material");
    CHECK(read.material_class == 2);
    CHECK(read.surfaces == (NW_SURFACE_WALL | NW_SURFACE_CEILING));
    CHECK(read.match_priority == 7);
    CHECK(read.viewport_style == definition.viewport_style);
    CHECK(read.provenance == NW_PROVENANCE_USER);
    CHECK(read.is_built_in == 0);
    for (int band = 0; band < NW_BAND_COUNT; ++band)
    {
        CHECK(read.absorption[band] == definition.absorption[band]);
        CHECK(read.scattering[band] == definition.scattering[band]);
    }

    // The placement is the one of the class (the struct does not carry it).
    const std::optional<MaterialDefinition> parsed = parseMaterialJson(toJson(library, "user_plaster")).value;
    REQUIRE(parsed.has_value());
    const PlacementSpec& expectedPlacement = MaterialLibrary::builtIn().classDefaults(MaterialClass::Plaster).placement;
    CHECK(parsed->placement.rule == expectedPlacement.rule);
    CHECK(parsed->placement.heightToM == expectedPlacement.heightToM);

    // An id that is taken: no overwrite without the flag, a user material can be overwritten.
    definition.match_priority = 8;
    index = -1;
    CHECK_CODE(nw_material_library_add(library, &definition, 0, &index), NW_ERROR_INVALID_STATE);
    CHECK(index == -1);
    CHECK(lastError().find("duplicate_id") != std::string::npos);
    REQUIRE_OK(nw_material_library_add(library, &definition, 1, &index));
    CHECK(index == builtInCount);
    CHECK(handle.count() == builtInCount + 1);
    REQUIRE_OK(nw_material_library_get(library, index, &read));
    CHECK(read.match_priority == 8);

    // E6: a built-in id can be neither added nor overwritten, in a full and in an empty library.
    const std::string reserved = someBuiltIn().id;
    nw_material_definition clash = goodDefinition(reserved.c_str());
    CHECK_CODE(nw_material_library_add(library, &clash, 0, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK_CODE(nw_material_library_add(library, &clash, 1, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK(lastError().find("builtin_id") != std::string::npos);
    LibraryHandle emptyLibrary(false);
    CHECK_CODE(nw_material_library_add(emptyLibrary.library, &clash, 0, nullptr), NW_ERROR_INVALID_ARGUMENT);
    CHECK(emptyLibrary.count() == 0);
    const std::string clashJson = userDocument(reserved);
    CHECK_CODE(nw_material_library_add_json(emptyLibrary.library, clashJson.data(), clashJson.size(), 0, nullptr),
               NW_ERROR_INVALID_ARGUMENT);
    CHECK(emptyLibrary.count() == 0);

    // The built-in material is untouched.
    REQUIRE_OK(nw_material_library_find(library, reserved.c_str(), &found));
    REQUIRE_OK(nw_material_library_get(library, found, &read));
    CHECK(read.is_built_in == 1);
    CHECK(std::string(read.name) == someBuiltIn().name);

    CHECK_CODE(nw_material_library_find(library, "no_such_material", &found), NW_ERROR_NOT_FOUND);
}

// ------------------------------------------------------------------------------------- JSON
TEST_CASE("JSON round trip: add_json then to_json is byte for byte writeMaterialJson", "[capi][material]")
{
    LibraryHandle handle(true);
    nw_material_library* library = handle.library;

    // Every built-in material exports the canonical text of the core.
    for (std::size_t i = 0; i < MaterialLibrary::builtIn().size(); ++i)
    {
        const MaterialDefinition& material = MaterialLibrary::builtIn().at(i);
        INFO(material.id);
        CHECK(toJson(library, material.id.c_str()) == writeMaterialJson(material));
    }

    const std::string document = userDocument("json_copy");
    int32_t index = -1;
    REQUIRE_OK(nw_material_library_add_json(library, document.data(), document.size(), 0, &index));
    CHECK(toJson(library, "json_copy") == document);

    // The same through the struct: get -> add -> to_json gives a material with the same numbers.
    nw_material_definition read {};
    read.struct_size = sizeof(read);
    REQUIRE_OK(nw_material_library_get(library, index, &read));
    std::snprintf(read.id, sizeof(read.id), "struct_copy");
    read.provenance = NW_PROVENANCE_USER;
    REQUIRE_OK(nw_material_library_add(library, &read, 0, nullptr));
    const std::optional<MaterialDefinition> viaStruct = parseMaterialJson(toJson(library, "struct_copy")).value;
    const std::optional<MaterialDefinition> viaJson = parseMaterialJson(document).value;
    REQUIRE(viaStruct.has_value());
    REQUIRE(viaJson.has_value());
    CHECK(viaStruct->absorption == viaJson->absorption);
    CHECK(viaStruct->scattering == viaJson->scattering);
    CHECK(viaStruct->materialClass == viaJson->materialClass);

    // A document with an unknown key is accepted (warning only).
    std::string withUnknown = userDocument("json_extra");
    withUnknown.insert(withUnknown.find('{') + 1, "\n  \"someFutureKey\": 1,");
    CHECK_CODE(nw_material_library_add_json(library, withUnknown.data(), withUnknown.size(), 0, nullptr), NW_OK);
}

TEST_CASE("nw_material_library_to_json: buffer rules (needed includes the NUL)", "[capi][material]")
{
    LibraryHandle handle(true);
    const std::string id = someBuiltIn().id;
    const std::string expected = writeMaterialJson(someBuiltIn());

    size_t needed = 0;
    CHECK_CODE(nw_material_library_to_json(handle.library, id.c_str(), nullptr, 0, &needed), NW_OK);
    CHECK(needed == expected.size() + 1);

    std::vector<char> buffer(needed + 8, '#');
    needed = 0;
    CHECK_CODE(nw_material_library_to_json(handle.library, id.c_str(), buffer.data(), expected.size(), &needed),
               NW_ERROR_BUFFER_TOO_SMALL);
    CHECK(needed == expected.size() + 1);
    CHECK(std::all_of(buffer.begin(), buffer.end(), [](char c) { return c == '#'; })); // nothing copied

    needed = 0;
    CHECK_CODE(nw_material_library_to_json(handle.library, id.c_str(), buffer.data(), 0, &needed), NW_ERROR_BUFFER_TOO_SMALL);
    CHECK(needed == expected.size() + 1);
    CHECK_CODE(nw_material_library_to_json(handle.library, id.c_str(), buffer.data(), 1, &needed), NW_ERROR_BUFFER_TOO_SMALL);

    CHECK_CODE(nw_material_library_to_json(handle.library, id.c_str(), buffer.data(), expected.size() + 1, &needed), NW_OK);
    CHECK(needed == expected.size() + 1);
    CHECK(std::string(buffer.data()) == expected);
    CHECK(buffer[expected.size()] == '\0');
    CHECK(buffer[expected.size() + 1] == '#'); // exactly *needed bytes were written

    CHECK_CODE(nw_material_library_to_json(handle.library, id.c_str(), nullptr, 5, &needed), NW_ERROR_INVALID_ARGUMENT);
    CHECK_CODE(nw_material_library_to_json(handle.library, "no_such_material", nullptr, 0, &needed), NW_ERROR_NOT_FOUND);
}

// ------------------------------------------------------------------------------------ user folder
TEST_CASE("nw_material_library_load_directory in a temporary folder", "[capi][material]")
{
    TempDir temp(u8"load");
    ScopedUserDataDir environment(temp.root);
    const fs::path folder = temp.root / u8"mäterials_in";
    fs::create_directories(folder);
    writeFile(folder / "alpha.json", userDocument("alpha"));
    writeFile(folder / "beta.json", userDocument("beta"));
    writeFile(folder / "broken.json", "{ not json");
    writeFile(folder / "reserved.json", userDocument(someBuiltIn().id));
    writeFile(folder / "notes.txt", "not a material");

    LibraryHandle handle(true);
    const int32_t before = handle.count();
    int32_t loaded = -1;
    int32_t rejected = -1;
    REQUIRE_OK(nw_material_library_load_directory(handle.library, utf8(folder).c_str(), &loaded, &rejected));
    CHECK(loaded == 2);
    CHECK(rejected == 2); // broken.json and the built-in id (E6); notes.txt is only ignored
    CHECK(handle.count() == before + 2);
    int32_t index = -1;
    CHECK_CODE(nw_material_library_find(handle.library, "alpha", &index), NW_OK);
    CHECK_CODE(nw_material_library_find(handle.library, "beta", &index), NW_OK);
    CHECK(toJson(handle.library, "alpha") == userDocument("alpha"));

    // Loading again: the ids are taken, everything is rejected, nothing changes.
    REQUIRE_OK(nw_material_library_load_directory(handle.library, utf8(folder).c_str(), &loaded, &rejected));
    CHECK(loaded == 0);
    CHECK(rejected == 4);
    CHECK(handle.count() == before + 2);

    // The counters are optional.
    LibraryHandle second(false);
    CHECK_CODE(nw_material_library_load_directory(second.library, utf8(folder).c_str(), nullptr, nullptr), NW_OK);
    CHECK(second.count() == 2);

    // A missing folder is not an error: nothing is loaded.
    loaded = rejected = -1;
    const std::string missing = utf8(temp.root / "does_not_exist");
    CHECK_CODE(nw_material_library_load_directory(handle.library, missing.c_str(), &loaded, &rejected), NW_OK);
    CHECK(loaded == 0);
    CHECK(rejected == 0);
    CHECK_FALSE(fs::exists(temp.root / "does_not_exist")); // loading never creates anything

    // A file where a folder is expected cannot be read: not found, counters untouched.
    loaded = rejected = -42;
    const std::string aFile = utf8(folder / "alpha.json");
    CHECK_CODE(nw_material_library_load_directory(handle.library, aFile.c_str(), &loaded, &rejected), NW_ERROR_NOT_FOUND);
    CHECK(loaded == -42);
    CHECK(rejected == -42);

    // NULL = the user folder <NOWAVE_USER_DATA_DIR>/materials.
    fs::create_directories(temp.root / "materials");
    writeFile(temp.root / "materials" / "gamma.json", userDocument("gamma"));
    LibraryHandle third(false);
    REQUIRE_OK(nw_material_library_load_directory(third.library, nullptr, &loaded, &rejected));
    CHECK(loaded == 1);
    CHECK(rejected == 0);
    CHECK_CODE(nw_material_library_find(third.library, "gamma", &index), NW_OK);
}

namespace
{
/** The messages of the diagnostic list of a library (the last folder load). */
std::vector<std::string> diagnosticMessages(const nw_material_library* library)
{
    int32_t count = -1;
    REQUIRE_OK(nw_material_library_diagnostic_count(library, &count));
    std::vector<std::string> messages;
    for (int32_t i = 0; i < count; ++i)
    {
        nw_diagnostic diagnostic {};
        diagnostic.struct_size = sizeof(diagnostic);
        REQUIRE_OK(nw_material_library_diagnostic_get(library, i, &diagnostic));
        messages.emplace_back(diagnostic.message);
    }
    return messages;
}
} // namespace

TEST_CASE("nw_material_library_load_directory: no message names the folder path (R3-M3)", "[capi][material]")
{
    TempDir temp(u8"paths");
    // A unique token in every path; neither the last error nor the diagnostic list may contain it.
    const std::string token = "p211token" + std::to_string(std::random_device {}());
    const fs::path base = temp.root / token;
    ScopedUserDataDir environment(base); // the default folder <base>/materials does not exist yet
    LibraryHandle handle(false);
    int32_t loaded = -1;
    int32_t rejected = -1;
    const auto checkNoPath = [&](const char* what)
    {
        INFO(what);
        for (const std::string& message : diagnosticMessages(handle.library))
        {
            INFO(message);
            CHECK(message.find(token) == std::string::npos);
            CHECK(message.find("nowave_p2_08_") == std::string::npos);
        }
    };

    // The default folder (NULL) is missing: NW_OK, nothing loaded, one warning.
    REQUIRE_OK(nw_material_library_load_directory(handle.library, nullptr, &loaded, &rejected));
    CHECK(loaded == 0);
    CHECK(diagnosticMessages(handle.library).size() == 1);
    checkNoPath("default folder missing");

    // A folder of the caller is missing.
    const std::string missing = utf8(base / "missing");
    REQUIRE_OK(nw_material_library_load_directory(handle.library, missing.c_str(), &loaded, &rejected));
    CHECK(diagnosticMessages(handle.library).size() == 1);
    checkNoPath("caller folder missing");

    // A file in place of the folder: NOT_FOUND.
    fs::create_directories(base);
    writeFile(base / "file.json", userDocument("file"));
    const std::string aFile = utf8(base / "file.json");
    CHECK_CODE(nw_material_library_load_directory(handle.library, aFile.c_str(), &loaded, &rejected), NW_ERROR_NOT_FOUND);
    CHECK(diagnosticMessages(handle.library).size() == 1);
    checkNoPath("file instead of a folder");
    const std::string last = lastError(); // only meaningful right after the failed call
    INFO("last error: " << last);
    CHECK_FALSE(last.empty());
    CHECK(last.find(token) == std::string::npos);
    CHECK(last.find("nowave_p2_08_") == std::string::npos);

    // A file above the size limit in the default folder: only its file name prefixes the text.
    fs::create_directories(base / "materials");
    writeFile(base / "materials" / "big.json", std::string(kMaterialJsonMaxBytes + 1, ' '));
    REQUIRE_OK(nw_material_library_load_directory(handle.library, nullptr, &loaded, &rejected));
    CHECK(rejected == 1);
    const std::vector<std::string> messages = diagnosticMessages(handle.library);
    REQUIRE(messages.size() == 1);
    CHECK(messages.front().rfind("big.json: ", 0) == 0);
    checkNoPath("file above the size limit");
}

#ifdef _WIN32
TEST_CASE("nw_material_library_load_directory: a file name with an unpaired UTF-16 surrogate (R3-M1)",
          "[capi][material]")
{
    // NTFS allows the name; it has no UTF-8 form. The load must still report its counts and list.
    TempDir temp(u8"surrogate");
    const fs::path folder = temp.root / "materials";
    fs::create_directories(folder);
    writeFile(folder / "ok.json", userDocument("ok"));
    std::wstring badName = L"bad";
    badName.push_back(static_cast<wchar_t>(0xD800));
    badName += L".json";
    writeFile(folder / fs::path(badName), "{ not json");
    REQUIRE(fs::exists(folder / fs::path(badName)));

    LibraryHandle handle(false);
    int32_t loaded = -1;
    int32_t rejected = -1;
    REQUIRE_OK(nw_material_library_load_directory(handle.library, utf8(folder).c_str(), &loaded, &rejected));
    CHECK(loaded == 1);
    CHECK(rejected == 1);
    CHECK(handle.count() == 1);
    const std::vector<std::string> messages = diagnosticMessages(handle.library);
    REQUIRE_FALSE(messages.empty());
    CHECK(std::any_of(messages.begin(), messages.end(),
                      [](const std::string& message) { return message.rfind("bad?.json: ", 0) == 0; }));
}
#endif

TEST_CASE("nw_material_library_save and the default user folder", "[capi][material]")
{
    TempDir temp(u8"save");
    ScopedUserDataDir environment(temp.root);

    // The default folder follows NOWAVE_USER_DATA_DIR and is only computed, never created.
    size_t needed = 0;
    REQUIRE_OK(nw_material_default_user_directory(nullptr, 0, &needed));
    const std::string expectedFolder = utf8(temp.root / "materials");
    CHECK(needed == expectedFolder.size() + 1);
    std::vector<char> buffer(needed, '#');
    CHECK_CODE(nw_material_default_user_directory(buffer.data(), needed - 1, &needed), NW_ERROR_BUFFER_TOO_SMALL);
    CHECK(needed == expectedFolder.size() + 1);
    CHECK(buffer[0] == '#');
    REQUIRE_OK(nw_material_default_user_directory(buffer.data(), needed, &needed));
    CHECK(fs::path(std::u8string(reinterpret_cast<const char8_t*>(buffer.data()))) == temp.root / "materials");
    CHECK_FALSE(fs::exists(temp.root / "materials"));
    CHECK_CODE(nw_material_default_user_directory(nullptr, 3, &needed), NW_ERROR_INVALID_ARGUMENT);

    LibraryHandle handle(true);
    nw_material_definition definition = goodDefinition("saved_one");
    REQUIRE_OK(nw_material_library_add(handle.library, &definition, 0, nullptr));
    const std::string text = toJson(handle.library, "saved_one");

    // Into an explicit folder (created on demand), canonical bytes.
    const fs::path folder = temp.root / u8"säve" / "deep";
    REQUIRE_OK(nw_material_library_save(handle.library, "saved_one", utf8(folder).c_str(), 0));
    REQUIRE(fs::exists(folder / "saved_one.json"));
    CHECK(readFile(folder / "saved_one.json") == text);

    // The file exists: not without overwrite, and then nothing is changed.
    writeFile(folder / "saved_one.json", "marker");
    CHECK_CODE(nw_material_library_save(handle.library, "saved_one", utf8(folder).c_str(), 0), NW_ERROR_INVALID_STATE);
    CHECK(readFile(folder / "saved_one.json") == "marker");
    REQUIRE_OK(nw_material_library_save(handle.library, "saved_one", utf8(folder).c_str(), 1));
    CHECK(readFile(folder / "saved_one.json") == text);

    // What is saved can be loaded again.
    LibraryHandle other(false);
    int32_t loaded = 0;
    REQUIRE_OK(nw_material_library_load_directory(other.library, utf8(folder).c_str(), &loaded, nullptr));
    CHECK(loaded == 1);
    CHECK(toJson(other.library, "saved_one") == text);

    // NULL = the user folder.
    REQUIRE_OK(nw_material_library_save(handle.library, "saved_one", nullptr, 0));
    CHECK(readFile(temp.root / "materials" / "saved_one.json") == text);

    // Built-in materials are never saved; unknown ids; a file in place of the folder.
    const std::string reserved = someBuiltIn().id;
    CHECK_CODE(nw_material_library_save(handle.library, reserved.c_str(), utf8(folder).c_str(), 0), NW_ERROR_INVALID_ARGUMENT);
    CHECK_FALSE(fs::exists(folder / (reserved + ".json")));
    CHECK_CODE(nw_material_library_save(handle.library, "no_such_material", utf8(folder).c_str(), 0), NW_ERROR_NOT_FOUND);
    const std::string aFile = utf8(folder / "saved_one.json");
    CHECK_CODE(nw_material_library_save(handle.library, "saved_one", aFile.c_str(), 1), NW_ERROR_INVALID_ARGUMENT);
    CHECK_CODE(nw_material_library_save(handle.library, "saved_one", utf8(folder).c_str(), 0), NW_ERROR_INVALID_STATE);
}

// ---------------------------------------------------------------------------------- PBR estimate
namespace
{
/** The C++ estimate for the same buffers, class and id. */
PbrEstimate cppEstimate(const PbrInput& input, const char* id, const char* name)
{
    Result<PbrEstimate> result = MaterialLibrary::builtIn().estimateFromPbr(input, id, name);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

void checkSameAsCpp(const nw_material_definition& c, const nw_pbr_report& report, const PbrEstimate& cpp)
{
    const MaterialDefinition& m = cpp.material;
    CHECK(std::string(c.id) == m.id);
    CHECK(std::string(c.name) == m.name);
    CHECK(c.material_class == static_cast<int32_t>(m.materialClass));
    CHECK(c.provenance == NW_PROVENANCE_ESTIMATED);
    CHECK(c.estimated_fields == (NW_ESTIMATED_ABSORPTION | NW_ESTIMATED_SCATTERING));
    CHECK(c.viewport_style == static_cast<int32_t>(m.viewportStyle));
    CHECK(c.is_built_in == 0);
    for (int band = 0; band < NW_BAND_COUNT; ++band)
    {
        CHECK(c.absorption[band] == m.absorption[static_cast<std::size_t>(band)]);
        CHECK(c.scattering[band] == m.scattering[static_cast<std::size_t>(band)]); // bit for bit
    }
    CHECK(report.source == static_cast<int32_t>(cpp.source));
    CHECK(report.sigma_height_m == cpp.sigmaHeightM);
    CHECK(report.integrability_residual == cpp.integrabilityResidual);
}
} // namespace

TEST_CASE("nw_material_estimate_pbr equals estimateFromPbr bit for bit", "[capi][material][pbr]")
{
    const test::SyntheticImage height8 = test::heightSine(64, 8, 0.2);
    const test::SyntheticImage height16 = test::heightSine(96, 16, 0.3, 5);
    const test::SyntheticImage normal = test::normalSine(128, 8, 0.004, 0.5, false);
    const test::SyntheticImage normalDx = test::normalSine(128, 16, 0.004, 0.5, true);

    nw_image cHeight8 = toC(height8);
    nw_image cHeight16 = toC(height16);
    nw_image cNormal = toC(normal);
    nw_image cNormalDx = toC(normalDx);

    SECTION("height map, 8 bit, with a displacement depth")
    {
        nw_pbr_input input = pbrInput(&cHeight8, nullptr);
        input.material_class = static_cast<int32_t>(MaterialClass::WoodSolid);
        input.displacement_depth_m = 0.01f;
        input.tile_size_m = 0.8f;
        PbrInput cpp;
        cpp.height = height8.view;
        cpp.materialClass = MaterialClass::WoodSolid;
        cpp.displacementDepthM = 0.01f;
        cpp.tileSizeM = 0.8f;
        nw_material_definition out {};
        nw_pbr_report report {};
        report.struct_size = sizeof(report);
        REQUIRE_OK(nw_material_estimate_pbr(nullptr, &input, "est_height", "Estimated height", &out, &report));
        const PbrEstimate expected = cppEstimate(cpp, "est_height", "Estimated height");
        CHECK(expected.sigmaHeightM > 0.0);
        CHECK(report.source == NW_PBR_SOURCE_HEIGHT);
        checkSameAsCpp(out, report, expected);
    }

    SECTION("height map, 16 bit, class default depth, built-in library given")
    {
        LibraryHandle library(true);
        nw_pbr_input input = pbrInput(&cHeight16, nullptr);
        input.material_class = static_cast<int32_t>(MaterialClass::Concrete);
        PbrInput cpp;
        cpp.height = height16.view;
        cpp.materialClass = MaterialClass::Concrete;
        nw_material_definition out {};
        nw_pbr_report report {};
        report.struct_size = sizeof(report);
        REQUIRE_OK(nw_material_estimate_pbr(library.library, &input, "est_height16", "Estimated 16 bit", &out, &report));
        checkSameAsCpp(out, report, cppEstimate(cpp, "est_height16", "Estimated 16 bit"));
    }

    SECTION("normal map, OpenGL and DirectX")
    {
        for (const bool directX : { false, true })
        {
            nw_pbr_input input = pbrInput(nullptr, directX ? &cNormalDx : &cNormal);
            input.material_class = static_cast<int32_t>(MaterialClass::Masonry);
            input.tile_size_m = 0.5f;
            input.normal_convention = directX ? NW_NORMAL_DIRECTX : NW_NORMAL_OPENGL;
            PbrInput cpp;
            cpp.normal = directX ? normalDx.view : normal.view;
            cpp.convention = directX ? NormalConvention::DirectX : NormalConvention::OpenGL;
            cpp.materialClass = MaterialClass::Masonry;
            cpp.tileSizeM = 0.5f;
            nw_material_definition out {};
            nw_pbr_report report {};
            report.struct_size = sizeof(report);
            INFO("DirectX " << directX);
            REQUIRE_OK(nw_material_estimate_pbr(nullptr, &input, "est_normal", "Estimated normal", &out, &report));
            CHECK(report.source == NW_PBR_SOURCE_NORMAL);
            CHECK(report.integrability_residual > 0.0);
            checkSameAsCpp(out, report, cppEstimate(cpp, "est_normal", "Estimated normal"));
        }
    }

    SECTION("a height map wins over a normal map; no map gives the class floor")
    {
        nw_pbr_input both = pbrInput(&cHeight8, &cNormal);
        nw_material_definition out {};
        nw_pbr_report report {};
        report.struct_size = sizeof(report);
        REQUIRE_OK(nw_material_estimate_pbr(nullptr, &both, "est_both", "Both", &out, &report));
        CHECK(report.source == NW_PBR_SOURCE_HEIGHT);

        nw_pbr_input none = pbrInput(nullptr, nullptr);
        none.material_class = static_cast<int32_t>(MaterialClass::Plaster);
        PbrInput cpp;
        cpp.materialClass = MaterialClass::Plaster;
        REQUIRE_OK(nw_material_estimate_pbr(nullptr, &none, "est_none", "None", &out, &report));
        CHECK(report.source == NW_PBR_SOURCE_NONE);
        CHECK(report.sigma_height_m == 0.0);
        checkSameAsCpp(out, report, cppEstimate(cpp, "est_none", "None"));
        // The report is optional.
        CHECK_CODE(nw_material_estimate_pbr(nullptr, &none, "est_none", "None", &out, nullptr), NW_OK);
    }

    SECTION("estimate, add, export: an ordinary editable user-folder material")
    {
        LibraryHandle library(true);
        nw_pbr_input input = pbrInput(&cHeight8, nullptr);
        input.material_class = static_cast<int32_t>(MaterialClass::Plaster);
        nw_material_definition out {};
        REQUIRE_OK(nw_material_estimate_pbr(library.library, &input, "est_added", "Estimated and added", &out, nullptr));
        out.name[0] = 'X'; // editable
        REQUIRE_OK(nw_material_library_add(library.library, &out, 0, nullptr));
        const std::optional<MaterialDefinition> parsed = parseMaterialJson(toJson(library.library, "est_added")).value;
        REQUIRE(parsed.has_value());
        CHECK(parsed->provenance == Provenance::Estimated);
        CHECK(parsed->estimatedFields == (kEstimatedAbsorption | kEstimatedScattering));
        CHECK(parsed->materialClass == MaterialClass::Plaster);
    }
}

TEST_CASE("nw_material_estimate_pbr validates input, images and outputs", "[capi][material][pbr]")
{
    const test::SyntheticImage height = test::heightSine(32, 8, 0.2);
    const nw_image good = toC(height);
    nw_material_definition out;
    nw_pbr_report report {};
    report.struct_size = sizeof(report);

    const auto rejectsInput = [&](const char* what, auto&& mutate)
    {
        nw_pbr_input input = pbrInput(&good, nullptr);
        mutate(input);
        scribble(out);
        INFO(what);
        CHECK_CODE(nw_material_estimate_pbr(nullptr, &input, "est_bad", "Bad", &out, &report), NW_ERROR_INVALID_ARGUMENT);
        CHECK(untouched(out));
    };
    const auto rejectsImage = [&](const char* what, auto&& mutate)
    {
        nw_image image = good;
        mutate(image);
        nw_pbr_input input = pbrInput(&image, nullptr);
        scribble(out);
        INFO(what);
        CHECK_CODE(nw_material_estimate_pbr(nullptr, &input, "est_bad", "Bad", &out, &report), NW_ERROR_INVALID_ARGUMENT);
        CHECK(untouched(out));
    };

    SECTION("arguments")
    {
        nw_pbr_input input = pbrInput(&good, nullptr);
        scribble(out);
        CHECK_CODE(nw_material_estimate_pbr(nullptr, nullptr, "est_bad", "Bad", &out, &report), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_estimate_pbr(nullptr, &input, nullptr, "Bad", &out, &report), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_estimate_pbr(nullptr, &input, "est_bad", nullptr, &out, &report), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_estimate_pbr(nullptr, &input, "est_bad", "Bad", nullptr, &report), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_estimate_pbr(nullptr, &input, "Not Valid", "Bad", &out, &report), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_estimate_pbr(nullptr, &input, "", "Bad", &out, &report), NW_ERROR_INVALID_ARGUMENT);
        CHECK_CODE(nw_material_estimate_pbr(nullptr, &input, "est_bad", "", &out, &report), NW_ERROR_INVALID_ARGUMENT);
        char unterminatedId[NW_MATERIAL_ID_SIZE + 4];
        std::memset(unterminatedId, 'a', sizeof(unterminatedId));
        CHECK_CODE(nw_material_estimate_pbr(nullptr, &input, unterminatedId, "Bad", &out, &report), NW_ERROR_INVALID_ARGUMENT);
        char unterminatedName[NW_MATERIAL_NAME_SIZE + 4];
        std::memset(unterminatedName, 'n', sizeof(unterminatedName));
        CHECK_CODE(nw_material_estimate_pbr(nullptr, &input, "est_bad", unterminatedName, &out, &report), NW_ERROR_INVALID_ARGUMENT);
        nw_pbr_report wrongReport {};
        wrongReport.struct_size = sizeof(wrongReport) + 1;
        CHECK_CODE(nw_material_estimate_pbr(nullptr, &input, "est_bad", "Bad", &out, &wrongReport), NW_ERROR_INVALID_ARGUMENT);
        CHECK(wrongReport.struct_size == sizeof(wrongReport) + 1);
        CHECK(untouched(out));
    }

    SECTION("input fields")
    {
        rejectsInput("struct_size", [](nw_pbr_input& i) { i.struct_size = sizeof(i) - 1; });
        rejectsInput("reserved", [](nw_pbr_input& i) { i.reserved = 1; });
        rejectsInput("class negative", [](nw_pbr_input& i) { i.material_class = -1; });
        rejectsInput("class too large", [](nw_pbr_input& i) { i.material_class = NW_MATERIAL_CLASS_COUNT; });
        rejectsInput("convention", [](nw_pbr_input& i) { i.normal_convention = 2; });
        rejectsInput("tile NaN", [](nw_pbr_input& i) { i.tile_size_m = kNaN; });
        rejectsInput("tile too small", [](nw_pbr_input& i) { i.tile_size_m = 0.01f; });
        rejectsInput("tile too large", [](nw_pbr_input& i) { i.tile_size_m = 21.0f; });
        rejectsInput("depth negative", [](nw_pbr_input& i) { i.displacement_depth_m = -0.1f; });
        rejectsInput("depth too large", [](nw_pbr_input& i) { i.displacement_depth_m = 0.6f; });
        rejectsInput("depth NaN", [](nw_pbr_input& i) { i.displacement_depth_m = kNaN; });
    }

    SECTION("image limits are checked before a pixel is read")
    {
        // The pixel data of all these images is 32 x 32 bytes: the limits must refuse them first.
        rejectsImage("struct_size", [](nw_image& i) { i.struct_size = sizeof(i) + 8; });
        rejectsImage("reserved", [](nw_image& i) { i.reserved = 1; });
        rejectsImage("no data", [](nw_image& i) { i.data = nullptr; });
        rejectsImage("width 0", [](nw_image& i) { i.width = 0; });
        rejectsImage("width below 4", [](nw_image& i) { i.width = 3; });
        rejectsImage("height below 4", [](nw_image& i) { i.height = 3; });
        rejectsImage("width above the limit", [](nw_image& i) { i.width = NW_MAX_IMAGE_DIMENSION + 1; });
        rejectsImage("height above the limit", [](nw_image& i) { i.height = NW_MAX_IMAGE_DIMENSION + 1; });
        rejectsImage("width 4 billion", [](nw_image& i) { i.width = 0xFFFFFFFFu; });
        rejectsImage("channels 0", [](nw_image& i) { i.channels = 0; });
        rejectsImage("channels 5", [](nw_image& i) { i.channels = 5; });
        rejectsImage("12 bits", [](nw_image& i) { i.bits_per_channel = 12; });
        rejectsImage("stride below one row", [](nw_image& i) { i.row_stride_bytes = i.width - 1; });
        rejectsImage("stride 0", [](nw_image& i) { i.row_stride_bytes = 0; });
        rejectsImage("stride overflows size_t", [](nw_image& i)
                     {
                         i.width = NW_MAX_IMAGE_DIMENSION;
                         i.height = NW_MAX_IMAGE_DIMENSION;
                         i.row_stride_bytes = std::numeric_limits<size_t>::max();
                     });
        rejectsImage("stride far above 1 GiB", [](nw_image& i)
                     {
                         i.height = NW_MAX_IMAGE_DIMENSION;
                         i.row_stride_bytes = static_cast<size_t>(0x4000000000000000ull);
                     });
        rejectsImage("more than 1 GiB", [](nw_image& i)
                     {
                         i.width = NW_MAX_IMAGE_DIMENSION;
                         i.height = NW_MAX_IMAGE_DIMENSION;
                         i.channels = 4;
                         i.bits_per_channel = 16;
                         i.row_stride_bytes = static_cast<size_t>(NW_MAX_IMAGE_DIMENSION) * 8u * 3u; // x 8192 rows = 1.5 GiB
                     });
    }

    SECTION("normal maps need three channels; the normal struct is checked too")
    {
        const test::SyntheticImage oneChannel = test::heightSine(32, 8, 0.2);
        nw_image image = toC(oneChannel);
        nw_pbr_input input = pbrInput(nullptr, &image);
        scribble(out);
        CHECK_CODE(nw_material_estimate_pbr(nullptr, &input, "est_bad", "Bad", &out, &report), NW_ERROR_INVALID_ARGUMENT);
        CHECK(untouched(out));
        image.struct_size = 1;
        CHECK_CODE(nw_material_estimate_pbr(nullptr, &input, "est_bad", "Bad", &out, &report), NW_ERROR_INVALID_ARGUMENT);
        CHECK(untouched(out));
        CHECK(lastError().find("nw_material_estimate_pbr") != std::string::npos);
    }
}
