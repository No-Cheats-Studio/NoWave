// C API nw_ for materials (phase-2 P2-08): the material library, JSON import and export, the user
// folder and the PBR estimate over nowave/material. Contract and threading rules: <nowave/nowave.h>.
//
// The boundary rules of nowave_c.cpp apply: every argument is checked before anything is read
// through it, counts and string lengths are bounded before memory is touched, every function runs
// inside guarded() so no C++ exception leaves this file, and outputs are written only on success.
// The checks of the core (nowave::validateMaterial, nowave::estimateFromPbr) are the single source
// of truth for values; this file only converts, checks what the core cannot see (struct sizes,
// string terminators, enum ranges) and maps diagnostics to result codes.

#include <nowave/nowave.h>

#include "CApiCommon.h"

#include <nowave/material/MaterialJson.h>
#include <nowave/material/MaterialLibrary.h>
#include <nowave/material/PbrEstimator.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
using namespace nowave;
using namespace nowave::capi;

// The C limits and enum values mirror the core.
static_assert(NW_BAND_COUNT == static_cast<int>(kBandCount));
static_assert(NW_MATERIAL_CLASS_COUNT == kMaterialClassCount);
static_assert(NW_MATERIAL_ID_SIZE == kMaterialIdMaxBytes + 1);
static_assert(NW_MATERIAL_NAME_SIZE == kMaterialNameMaxBytes + 1);
static_assert(NW_MAX_IMAGE_DIMENSION == kPbrMaxImageDimension);
static_assert(kMaterialJsonMaxBytes <= NW_MAX_JSON_SIZE);
static_assert(static_cast<int>(NW_SURFACE_WALL) == static_cast<int>(SurfaceMask::Wall)
              && static_cast<int>(NW_SURFACE_FLOOR) == static_cast<int>(SurfaceMask::Floor)
              && static_cast<int>(NW_SURFACE_CEILING) == static_cast<int>(SurfaceMask::Ceiling)
              && static_cast<int>(NW_SURFACE_FURNITURE) == static_cast<int>(SurfaceMask::Furniture)
              && static_cast<int>(NW_SURFACE_ALL) == static_cast<int>(kAllSurfaces));
static_assert(NW_PROVENANCE_LITERATURE == static_cast<int>(Provenance::Literature)
              && NW_PROVENANCE_ESTIMATED == static_cast<int>(Provenance::Estimated)
              && NW_PROVENANCE_USER == static_cast<int>(Provenance::User));
static_assert(static_cast<uint32_t>(NW_ESTIMATED_ABSORPTION) == kEstimatedAbsorption
              && static_cast<uint32_t>(NW_ESTIMATED_SCATTERING) == kEstimatedScattering);
static_assert(NW_NORMAL_OPENGL == static_cast<int>(NormalConvention::OpenGL)
              && NW_NORMAL_DIRECTX == static_cast<int>(NormalConvention::DirectX));
static_assert(NW_PBR_SOURCE_HEIGHT == static_cast<int>(PbrEstimate::Source::Height)
              && NW_PBR_SOURCE_NORMAL == static_cast<int>(PbrEstimate::Source::Normal)
              && NW_PBR_SOURCE_NONE == static_cast<int>(PbrEstimate::Source::None));

constexpr int32_t kMaxMatchPriority = 1000; // as in the material format

bool validFlag(int32_t value) noexcept
{
    return value == 0 || value == 1;
}

bool validClass(int32_t value) noexcept
{
    return value >= 0 && value < NW_MATERIAL_CLASS_COUNT;
}

// ------------------------------------------------------------------------------------ diagnostics
/** Library write failures: an id that is taken is a state problem, everything else a bad argument. */
nw_result addFailureCode(const std::vector<Diagnostic>& diagnostics) noexcept
{
    const Diagnostic* error = firstError(diagnostics);
    return error != nullptr && error->code == "duplicate_id" ? NW_ERROR_INVALID_STATE : NW_ERROR_INVALID_ARGUMENT;
}

// ------------------------------------------------------------------------------------ conversion
void fillDefinition(const MaterialDefinition& in, bool builtIn, nw_material_definition& out) noexcept
{
    std::memset(&out, 0, sizeof(out));
    out.struct_size = sizeof(nw_material_definition);
    out.material_class = static_cast<int32_t>(in.materialClass);
    out.viewport_style = static_cast<int32_t>(in.viewportStyle);
    out.surfaces = in.surfaces;
    out.provenance = static_cast<int32_t>(in.provenance);
    out.estimated_fields = in.estimatedFields;
    out.match_priority = in.matchPriority;
    out.is_built_in = builtIn ? 1 : 0;
    std::copy(in.absorption.begin(), in.absorption.end(), out.absorption);
    std::copy(in.scattering.begin(), in.scattering.end(), out.scattering);
    copyText(out.id, sizeof(out.id), in.id);
    copyText(out.name, sizeof(out.name), in.name);
}

/** Converts *in to a material; returns nullptr or the reason it cannot be one (core checks follow). */
const char* readDefinition(const nw_material_definition& in, const MaterialLibrary& library, MaterialDefinition& out)
{
    const std::size_t idLength = boundedLength(in.id, sizeof(in.id));
    if (idLength == kNoTerminator)
        return "definition->id is not NUL-terminated";
    const std::size_t nameLength = boundedLength(in.name, sizeof(in.name));
    if (nameLength == kNoTerminator)
        return "definition->name is not NUL-terminated";
    if (!validClass(in.material_class))
        return "definition->material_class must be 0 .. NW_MATERIAL_CLASS_COUNT - 1";
    if (toKey(static_cast<SurfaceTexture>(in.viewport_style)).empty())
        return "definition->viewport_style is not a viewport style";
    if (in.surfaces < 1 || (in.surfaces & ~NW_SURFACE_ALL) != 0)
        return "definition->surfaces must be NW_SURFACE_* bits, at least one";
    if (in.provenance < NW_PROVENANCE_LITERATURE || in.provenance > NW_PROVENANCE_USER)
        return "definition->provenance is not an nw_provenance value";
    if ((in.estimated_fields & ~static_cast<uint32_t>(NW_ESTIMATED_ABSORPTION | NW_ESTIMATED_SCATTERING)) != 0)
        return "definition->estimated_fields has bits other than NW_ESTIMATED_*";
    if (in.match_priority < 0 || in.match_priority > kMaxMatchPriority)
        return "definition->match_priority must be 0 .. 1000";

    out = MaterialDefinition {};
    out.id.assign(in.id, idLength);
    out.name.assign(in.name, nameLength);
    out.materialClass = static_cast<MaterialClass>(in.material_class);
    std::copy(in.absorption, in.absorption + NW_BAND_COUNT, out.absorption.begin());
    std::copy(in.scattering, in.scattering + NW_BAND_COUNT, out.scattering.begin());
    out.viewportStyle = static_cast<SurfaceTexture>(in.viewport_style);
    out.placement = library.classDefaults(out.materialClass).placement;
    out.surfaces = static_cast<uint8_t>(in.surfaces);
    out.matchPriority = in.match_priority;
    out.provenance = static_cast<Provenance>(in.provenance);
    out.estimatedFields = in.estimated_fields;
    return nullptr;
}

std::filesystem::path pathFromUtf8(std::string_view text)
{
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

std::string utf8FromPath(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

/** A file name for a message, never throwing for an unconvertible name (an unpaired UTF-16
 *  surrogate is allowed in Windows file names, R3-M1): characters outside printable ASCII become
 *  '?'. Mirrors user_directory::pathText of the core (private there, capi sees only public headers). */
std::string fileNameText(const std::filesystem::path& name)
{
    try
    {
        return utf8FromPath(name);
    }
    catch (const std::bad_alloc&)
    {
        throw;
    }
    catch (const std::exception&)
    {
        std::string text;
        for (const auto c : name.native())
            text += (c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '?';
        return text;
    }
}

/** The diagnostic list of a folder load: the folder's own problems, then per file (sorted by file name)
 *  its reasons and warnings; the message gets the file name (not the full path) as prefix. */
std::vector<Diagnostic> loadDiagnostics(const LoadReport& report)
{
    std::vector<Diagnostic> list = report.diagnostics;
    for (const LoadReport::Entry& entry : report.entries)
    {
        if (entry.outcome == LoadReport::Outcome::Ignored)
            continue;
        const std::string name = fileNameText(entry.file.filename());
        for (const Diagnostic& diagnostic : entry.diagnostics)
            list.push_back(Diagnostic { diagnostic.severity, diagnostic.code, diagnostic.path,
                                        name + ": " + diagnostic.message });
    }
    return list;
}

/** An input path: a NUL within NW_MAX_PATH bytes, not empty, valid UTF-8. Returns nullptr or the reason. */
const char* readPath(const char* text, std::filesystem::path& out)
{
    const std::size_t length = boundedLength(text, NW_MAX_PATH);
    if (length == kNoTerminator)
        return "the path is not terminated within NW_MAX_PATH bytes";
    if (length == 0)
        return "the path is empty";
    if (!isValidUtf8(std::string_view(text, length)))
        return "the path is not valid UTF-8";
    out = pathFromUtf8(std::string_view(text, length));
    return nullptr;
}

/** An input id: NUL-terminated within NW_MATERIAL_ID_SIZE bytes. */
std::optional<std::string_view> readId(const char* text) noexcept
{
    const std::size_t length = boundedLength(text, NW_MATERIAL_ID_SIZE);
    if (length == kNoTerminator)
        return std::nullopt;
    return std::string_view(text, length);
}

} // namespace

extern "C" {

// -------------------------------------------------------------------------------------- classes
nw_result nw_material_class_count(int32_t* count) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_class_count";
    return guarded(fn, [&]() -> nw_result
    {
        if (count == nullptr)
            return invalid(fn, "count is NULL");
        *count = kMaterialClassCount;
        return NW_OK;
    });
}

nw_result nw_material_class_key(int32_t index, const char** key) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_class_key";
    return guarded(fn, [&]() -> nw_result
    {
        if (key == nullptr)
            return invalid(fn, "key is NULL");
        if (!validClass(index))
            return invalid(fn, "index is not below the class count");
        // The keys are string literals of the core: NUL-terminated, valid for the process lifetime.
        *key = toKey(static_cast<MaterialClass>(index)).data();
        return NW_OK;
    });
}

// ----------------------------------------------------------------------------------------- init
nw_result nw_material_definition_init(nw_material_definition* definition) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_definition_init";
    return guarded(fn, [&]() -> nw_result
    {
        if (definition == nullptr)
            return invalid(fn, "definition is NULL");
        std::memset(definition, 0, sizeof(*definition));
        definition->struct_size = sizeof(nw_material_definition);
        definition->material_class = static_cast<int32_t>(MaterialClass::Generic);
        definition->viewport_style = static_cast<int32_t>(SurfaceTexture::Neutral);
        definition->surfaces = NW_SURFACE_ALL;
        definition->provenance = NW_PROVENANCE_USER;
        for (int band = 0; band < NW_BAND_COUNT; ++band)
        {
            definition->absorption[band] = 0.1f;
            definition->scattering[band] = 0.1f;
        }
        return NW_OK;
    });
}

nw_result nw_pbr_input_init(nw_pbr_input* input) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_pbr_input_init";
    return guarded(fn, [&]() -> nw_result
    {
        if (input == nullptr)
            return invalid(fn, "input is NULL");
        const PbrInput defaults;
        std::memset(input, 0, sizeof(*input));
        input->struct_size = sizeof(nw_pbr_input);
        input->material_class = static_cast<int32_t>(defaults.materialClass);
        input->normal_convention = static_cast<int32_t>(defaults.convention);
        input->tile_size_m = defaults.tileSizeM;
        input->displacement_depth_m = defaults.displacementDepthM;
        return NW_OK;
    });
}

// -------------------------------------------------------------------------------------- library
nw_result nw_material_library_create(int32_t with_built_ins, nw_material_library** library) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_library_create";
    if (library != nullptr)
        *library = nullptr;
    return guarded(fn, [&]() -> nw_result
    {
        if (library == nullptr)
            return invalid(fn, "library is NULL");
        if (!validFlag(with_built_ins))
            return invalid(fn, "with_built_ins must be 0 or 1");
        auto handle = std::make_unique<nw_material_library>();
        if (with_built_ins == 1)
            handle->library = MaterialLibrary::withBuiltIns();
        *library = handle.release();
        return NW_OK;
    });
}

nw_result nw_material_library_destroy(nw_material_library* library) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_library_destroy";
    return guarded(fn, [&]() -> nw_result
    {
        delete library;
        return NW_OK;
    });
}

nw_result nw_material_library_count(const nw_material_library* library, int32_t* count) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_library_count";
    return guarded(fn, [&]() -> nw_result
    {
        if (library == nullptr)
            return invalid(fn, "library is NULL");
        if (count == nullptr)
            return invalid(fn, "count is NULL");
        *count = static_cast<int32_t>(library->library.size());
        return NW_OK;
    });
}

nw_result nw_material_library_get(const nw_material_library* library, int32_t index,
                                  nw_material_definition* definition) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_library_get";
    return guarded(fn, [&]() -> nw_result
    {
        if (library == nullptr)
            return invalid(fn, "library is NULL");
        if (definition == nullptr)
            return invalid(fn, "definition is NULL");
        if (definition->struct_size != sizeof(nw_material_definition))
            return invalid(fn, "definition->struct_size is not sizeof(nw_material_definition)");
        if (index < 0 || static_cast<std::size_t>(index) >= library->library.size())
            return invalid(fn, "index is not below the material count");
        const MaterialDefinition& material = library->library.at(static_cast<std::size_t>(index));
        fillDefinition(material, library->library.isBuiltIn(material.id), *definition);
        return NW_OK;
    });
}

nw_result nw_material_library_find(const nw_material_library* library, const char* id, int32_t* index) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_library_find";
    return guarded(fn, [&]() -> nw_result
    {
        if (library == nullptr)
            return invalid(fn, "library is NULL");
        if (id == nullptr)
            return invalid(fn, "id is NULL");
        if (index == nullptr)
            return invalid(fn, "index is NULL");
        const std::optional<std::string_view> text = readId(id);
        if (!text)
            return invalid(fn, "id is not terminated within NW_MATERIAL_ID_SIZE bytes");
        if (library->library.find(*text) == nullptr)
            return fail(NW_ERROR_NOT_FOUND, { fn, ": no material with this id" });
        for (std::size_t i = 0; i < library->library.size(); ++i)
            if (library->library.at(i).id == *text)
            {
                *index = static_cast<int32_t>(i);
                return NW_OK;
            }
        return fail(NW_ERROR_INTERNAL, { fn, ": internal error: the id is found but has no index" });
    });
}

nw_result nw_material_library_add(nw_material_library* library, const nw_material_definition* definition,
                                  int32_t overwrite_user, int32_t* index) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_library_add";
    return guarded(fn, [&]() -> nw_result
    {
        if (library == nullptr)
            return invalid(fn, "library is NULL");
        if (definition == nullptr)
            return invalid(fn, "definition is NULL");
        if (definition->struct_size != sizeof(nw_material_definition))
            return invalid(fn, "definition->struct_size is not sizeof(nw_material_definition)");
        if (!validFlag(overwrite_user))
            return invalid(fn, "overwrite_user must be 0 or 1");
        MaterialDefinition material;
        if (const char* reason = readDefinition(*definition, library->library, material))
            return invalid(fn, reason);
        Result<std::size_t> added = library->library.add(std::move(material), overwrite_user == 1);
        if (!added.ok())
            return failWith(addFailureCode(added.diagnostics), fn, added.diagnostics);
        if (index != nullptr)
            *index = static_cast<int32_t>(*added.value);
        return NW_OK;
    });
}

nw_result nw_material_library_add_json(nw_material_library* library, const char* json, size_t json_size,
                                       int32_t overwrite_user, int32_t* index) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_library_add_json";
    return guarded(fn, [&]() -> nw_result
    {
        if (library == nullptr)
            return invalid(fn, "library is NULL");
        if (json == nullptr)
            return invalid(fn, "json is NULL");
        if (json_size == 0 || json_size > NW_MAX_JSON_SIZE)
            return invalid(fn, "json_size must be 1 .. NW_MAX_JSON_SIZE");
        if (!validFlag(overwrite_user))
            return invalid(fn, "overwrite_user must be 0 or 1");
        Result<MaterialDefinition> parsed = parseMaterialJson(std::string_view(json, json_size));
        library->diagnostics = parsed.diagnostics; // retrievable also when the document is rejected
        if (!parsed.ok())
            return failWith(NW_ERROR_INVALID_ARGUMENT, fn, parsed.diagnostics);
        Result<std::size_t> added = library->library.add(std::move(*parsed.value), overwrite_user == 1);
        if (!added.ok())
            return failWith(addFailureCode(added.diagnostics), fn, added.diagnostics);
        if (index != nullptr)
            *index = static_cast<int32_t>(*added.value);
        return NW_OK;
    });
}

nw_result nw_material_library_to_json(const nw_material_library* library, const char* id, char* buffer,
                                      size_t buffer_size, size_t* needed) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_library_to_json";
    return guarded(fn, [&]() -> nw_result
    {
        if (library == nullptr)
            return invalid(fn, "library is NULL");
        if (id == nullptr)
            return invalid(fn, "id is NULL");
        if (needed == nullptr)
            return invalid(fn, "needed is NULL");
        if (buffer == nullptr && buffer_size != 0)
            return invalid(fn, "buffer is NULL but buffer_size is not 0");
        const std::optional<std::string_view> text = readId(id);
        if (!text)
            return invalid(fn, "id is not terminated within NW_MATERIAL_ID_SIZE bytes");
        const MaterialDefinition* material = library->library.find(*text);
        if (material == nullptr)
            return fail(NW_ERROR_NOT_FOUND, { fn, ": no material with this id" });
        return copyOut(fn, writeMaterialJson(*material), buffer, buffer_size, needed);
    });
}

nw_result nw_material_library_load_directory(nw_material_library* library, const char* path, int32_t* loaded,
                                             int32_t* rejected) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_library_load_directory";
    return guarded(fn, [&]() -> nw_result
    {
        if (library == nullptr)
            return invalid(fn, "library is NULL");
        std::filesystem::path directory;
        if (path != nullptr)
        {
            if (const char* reason = readPath(path, directory))
                return invalid(fn, reason);
        }
        else
        {
            const std::optional<std::filesystem::path> standard = defaultUserMaterialDirectory();
            if (!standard)
                return fail(NW_ERROR_NOT_FOUND, { fn, ": the user folder cannot be determined" });
            directory = *standard;
        }
        const LoadReport report = library->library.loadDirectory(directory);
        library->diagnostics = loadDiagnostics(report);
        if (hasErrors(report.diagnostics))
            return failWith(NW_ERROR_NOT_FOUND, fn, report.diagnostics);
        if (loaded != nullptr)
            *loaded = static_cast<int32_t>(report.loaded());
        if (rejected != nullptr)
            *rejected = static_cast<int32_t>(report.rejected());
        return NW_OK;
    });
}

nw_result nw_material_library_save(const nw_material_library* library, const char* id, const char* directory,
                                   int32_t overwrite) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_library_save";
    return guarded(fn, [&]() -> nw_result
    {
        if (library == nullptr)
            return invalid(fn, "library is NULL");
        if (id == nullptr)
            return invalid(fn, "id is NULL");
        if (!validFlag(overwrite))
            return invalid(fn, "overwrite must be 0 or 1");
        const std::optional<std::string_view> text = readId(id);
        if (!text)
            return invalid(fn, "id is not terminated within NW_MATERIAL_ID_SIZE bytes");
        std::filesystem::path target;
        if (directory != nullptr)
        {
            if (const char* reason = readPath(directory, target))
                return invalid(fn, reason);
        }
        else
        {
            const std::optional<std::filesystem::path> standard = defaultUserMaterialDirectory();
            if (!standard)
                return fail(NW_ERROR_NOT_FOUND, { fn, ": the user folder cannot be determined" });
            target = *standard;
        }
        const Result<std::filesystem::path> saved = library->library.save(*text, target, overwrite == 1);
        if (saved.ok())
            return NW_OK;
        const Diagnostic* error = firstError(saved.diagnostics);
        nw_result code = NW_ERROR_INVALID_STATE; // file exists, file system errors
        if (error != nullptr && error->code == "unknown_id")
            code = NW_ERROR_NOT_FOUND;
        else if (error != nullptr
                 && (error->code == "bad_id" || error->code == "builtin_id" || error->code == "not_a_directory"))
            code = NW_ERROR_INVALID_ARGUMENT;
        return failWith(code, fn, saved.diagnostics);
    });
}

nw_result nw_material_library_diagnostic_count(const nw_material_library* library, int32_t* count) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_library_diagnostic_count";
    return guarded(fn, [&]() -> nw_result
    {
        if (library == nullptr)
            return invalid(fn, "library is NULL");
        if (count == nullptr)
            return invalid(fn, "count is NULL");
        *count = static_cast<int32_t>(library->diagnostics.size());
        return NW_OK;
    });
}

nw_result nw_material_library_diagnostic_get(const nw_material_library* library, int32_t index,
                                             nw_diagnostic* diagnostic) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_library_diagnostic_get";
    return guarded(fn, [&]() -> nw_result
    {
        if (library == nullptr)
            return invalid(fn, "library is NULL");
        if (diagnostic == nullptr)
            return invalid(fn, "diagnostic is NULL");
        if (diagnostic->struct_size != sizeof(nw_diagnostic))
            return invalid(fn, "diagnostic->struct_size is not sizeof(nw_diagnostic)");
        if (index < 0 || static_cast<std::size_t>(index) >= library->diagnostics.size())
            return invalid(fn, "index is not below the diagnostic count");
        fillDiagnostic(library->diagnostics[static_cast<std::size_t>(index)], *diagnostic);
        return NW_OK;
    });
}

nw_result nw_material_default_user_directory(char* buffer, size_t buffer_size, size_t* needed) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_default_user_directory";
    return guarded(fn, [&]() -> nw_result
    {
        if (needed == nullptr)
            return invalid(fn, "needed is NULL");
        if (buffer == nullptr && buffer_size != 0)
            return invalid(fn, "buffer is NULL but buffer_size is not 0");
        const std::optional<std::filesystem::path> standard = defaultUserMaterialDirectory();
        if (!standard)
            return fail(NW_ERROR_NOT_FOUND, { fn, ": the user folder cannot be determined" });
        const std::string text = utf8FromPath(*standard);
        if (text.size() >= NW_MAX_PATH)
            return fail(NW_ERROR_NOT_FOUND, { fn, ": the user folder path is longer than NW_MAX_PATH" });
        return copyOut(fn, text, buffer, buffer_size, needed);
    });
}

// ------------------------------------------------------------------------------------------ PBR
nw_result nw_material_estimate_pbr(const nw_material_library* library, const nw_pbr_input* input, const char* id,
                                   const char* name, nw_material_definition* definition,
                                   nw_pbr_report* report) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_material_estimate_pbr";
    return guarded(fn, [&]() -> nw_result
    {
        if (input == nullptr)
            return invalid(fn, "input is NULL");
        if (id == nullptr)
            return invalid(fn, "id is NULL");
        if (name == nullptr)
            return invalid(fn, "name is NULL");
        if (definition == nullptr)
            return invalid(fn, "definition is NULL");
        if (input->struct_size != sizeof(nw_pbr_input))
            return invalid(fn, "input->struct_size is not sizeof(nw_pbr_input)");
        if (report != nullptr && report->struct_size != sizeof(nw_pbr_report))
            return invalid(fn, "report->struct_size is not sizeof(nw_pbr_report)");
        if (input->reserved != 0)
            return invalid(fn, "input->reserved must be 0");
        if (!validClass(input->material_class))
            return invalid(fn, "input->material_class must be 0 .. NW_MATERIAL_CLASS_COUNT - 1");
        if (input->normal_convention != NW_NORMAL_OPENGL && input->normal_convention != NW_NORMAL_DIRECTX)
            return invalid(fn, "input->normal_convention is not an nw_normal_convention value");

        const std::optional<std::string_view> idText = readId(id);
        if (!idText)
            return invalid(fn, "id is not terminated within NW_MATERIAL_ID_SIZE bytes");
        if (!isValidMaterialId(*idText))
            return invalid(fn, "id is not a valid material id");
        const std::size_t nameLength = boundedLength(name, NW_MATERIAL_NAME_SIZE);
        if (nameLength == kNoTerminator)
            return invalid(fn, "name is not terminated within NW_MATERIAL_NAME_SIZE bytes");
        if (nameLength == 0)
            return invalid(fn, "name is empty");

        PbrInput pbr;
        pbr.convention = static_cast<NormalConvention>(input->normal_convention);
        pbr.tileSizeM = input->tile_size_m;
        pbr.displacementDepthM = input->displacement_depth_m;
        pbr.materialClass = static_cast<MaterialClass>(input->material_class);
        // The core checks dimensions, channels, bit depth, stride and total size (64-bit) before it
        // reads a pixel, so only the struct itself is checked here.
        const auto toView = [](const nw_image* image, std::optional<ImageView>& view) -> bool
        {
            if (image == nullptr)
                return true;
            if (image->struct_size != sizeof(nw_image) || image->reserved != 0)
                return false;
            view = ImageView { image->data, image->width, image->height, image->channels, image->bits_per_channel,
                               image->row_stride_bytes };
            return true;
        };
        if (!toView(input->height, pbr.height))
            return invalid(fn, "input->height has a wrong struct_size or reserved is not 0");
        if (!toView(input->normal, pbr.normal))
            return invalid(fn, "input->normal has a wrong struct_size or reserved is not 0");

        const MaterialLibrary& source = library != nullptr ? library->library : MaterialLibrary::builtIn();
        Result<PbrEstimate> estimate = source.estimateFromPbr(pbr, std::string(*idText), std::string(name, nameLength));
        if (!estimate.ok())
            return failWith(NW_ERROR_INVALID_ARGUMENT, fn, estimate.diagnostics);

        fillDefinition(estimate.value->material, false, *definition);
        if (report != nullptr)
        {
            std::memset(report, 0, sizeof(*report));
            report->struct_size = sizeof(nw_pbr_report);
            report->source = static_cast<int32_t>(estimate.value->source);
            report->sigma_height_m = estimate.value->sigmaHeightM;
            report->integrability_residual = estimate.value->integrabilityResidual;
        }
        return NW_OK;
    });
}
} // extern "C"
