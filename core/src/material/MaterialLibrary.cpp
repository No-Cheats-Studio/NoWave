// Material library (P2-02, phase-2 plan 3.4): built-in materials from the embedded data, user
// materials (add, user folder, save), name matching, class defaults and reserved built-in ids
// (decision E6). The file system work lives in UserDirectory.cpp.
#include <nowave/material/MaterialJson.h>
#include <nowave/material/MaterialLibrary.h>

#include "builtin_materials.h"
#include "material/MaterialFormat.h"
#include "material/UserDirectory.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

namespace nowave
{
namespace
{
constexpr std::string_view kJsonSuffix = ".json";

char asciiLower(char c) noexcept
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equalsIgnoringAsciiCase(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (asciiLower(a[i]) != asciiLower(b[i]))
            return false;
    return true;
}

/** True if the lower-case `needle` occurs in `haystack` ignoring ASCII case (no allocation). */
bool containsIgnoringAsciiCase(std::string_view haystack, std::string_view needle) noexcept
{
    if (needle.empty() || needle.size() > haystack.size())
        return false;
    for (std::size_t start = 0; start + needle.size() <= haystack.size(); ++start)
    {
        std::size_t i = 0;
        while (i < needle.size() && asciiLower(haystack[start + i]) == needle[i])
            ++i;
        if (i == needle.size())
            return true;
    }
    return false;
}

/** True if an embedded built-in file is called "<id>.json". */
bool isBuiltInFileId(std::string_view id) noexcept
{
    for (const embedded::EmbeddedFile& file : embedded::builtin_materials::files())
    {
        const std::string_view name = file.name;
        if (name.size() == id.size() + kJsonSuffix.size() && name.starts_with(id) && name.ends_with(kJsonSuffix))
            return true;
    }
    return false;
}

std::vector<std::string>& additionalReservedIds()
{
    static std::vector<std::string> ids;
    return ids;
}

std::vector<Diagnostic>& builtInDiagnosticStore()
{
    static std::vector<Diagnostic> diagnostics;
    return diagnostics;
}

/** Copies `diagnostics` into `target`, the message prefixed with the data file name. */
void appendWithFile(std::vector<Diagnostic>& target, std::string_view fileName, const std::vector<Diagnostic>& diagnostics)
{
    for (const Diagnostic& diagnostic : diagnostics)
    {
        Diagnostic copy = diagnostic;
        copy.message = std::string(fileName) + ": " + copy.message;
        target.push_back(std::move(copy));
    }
}

Diagnostic warningAt(const char* code, std::string message)
{
    return Diagnostic::warning(code, "", std::move(message));
}
} // namespace

namespace material_format
{
bool isReservedId(std::string_view id) noexcept
{
    if (isBuiltInFileId(id))
        return true;
    for (const std::string& reserved : additionalReservedIds())
        if (reserved == id)
            return true;
    return false;
}

namespace testing
{
void setAdditionalReservedIds(std::vector<std::string> ids)
{
    additionalReservedIds() = std::move(ids);
}
} // namespace testing
} // namespace material_format

struct MaterialLibrary::Impl
{
    std::vector<MaterialDefinition> materials;
    std::map<std::string, std::size_t, std::less<>> index; // id -> position in materials

    void append(MaterialDefinition material)
    {
        const std::string id = material.id;
        materials.push_back(std::move(material));
        index.emplace(id, materials.size() - 1);
    }

    const MaterialDefinition* find(std::string_view id) const noexcept
    {
        const auto it = index.find(id);
        return it == index.end() ? nullptr : &materials[it->second];
    }
};

const MaterialLibrary& MaterialLibrary::builtIn()
{
    static const MaterialLibrary library = []
    {
        std::vector<Diagnostic>& diagnostics = builtInDiagnosticStore();
        appendWithFile(diagnostics, "material-classes.json", material_format::builtInClassTable().diagnostics);

        std::vector<MaterialDefinition> materials;
        for (const embedded::EmbeddedFile& file : embedded::builtin_materials::files())
        {
            Result<MaterialDefinition> parsed = parseMaterialJson(embedded::asText(file));
            appendWithFile(diagnostics, file.name, parsed.diagnostics);
            if (!parsed.ok())
                continue;
            if (parsed.value->id + std::string(kJsonSuffix) != file.name)
            {
                diagnostics.push_back(Diagnostic::error("file_name_mismatch", "/id",
                                                        std::string(file.name) + ": the id \"" + parsed.value->id +
                                                            "\" does not match the file name"));
                continue;
            }
            materials.push_back(std::move(*parsed.value));
        }
        std::sort(materials.begin(), materials.end(),
                  [](const MaterialDefinition& a, const MaterialDefinition& b) { return a.id < b.id; });

        MaterialLibrary result;
        for (MaterialDefinition& material : materials)
            result.impl_->append(std::move(material));
        return result;
    }();
    return library;
}

const std::vector<Diagnostic>& MaterialLibrary::builtInDiagnostics()
{
    (void)builtIn(); // fills the store once, inside the thread-safe initialisation of builtIn()
    return builtInDiagnosticStore();
}

MaterialLibrary MaterialLibrary::withBuiltIns()
{
    return builtIn();
}

MaterialLibrary::MaterialLibrary() : impl_(std::make_unique<Impl>()) {}

MaterialLibrary::~MaterialLibrary() = default;

MaterialLibrary::MaterialLibrary(const MaterialLibrary& other)
    : impl_(other.impl_ ? std::make_unique<Impl>(*other.impl_) : std::make_unique<Impl>())
{
}

MaterialLibrary::MaterialLibrary(MaterialLibrary&& other) noexcept = default;

MaterialLibrary& MaterialLibrary::operator=(const MaterialLibrary& other)
{
    if (this != &other)
    {
        MaterialLibrary copy(other);
        impl_ = std::move(copy.impl_);
    }
    return *this;
}

MaterialLibrary& MaterialLibrary::operator=(MaterialLibrary&& other) noexcept = default;

std::size_t MaterialLibrary::size() const noexcept
{
    return impl_ ? impl_->materials.size() : 0;
}

const MaterialDefinition& MaterialLibrary::at(std::size_t index) const
{
    if (!impl_ || index >= impl_->materials.size())
        throw std::out_of_range("MaterialLibrary::at: index out of range");
    return impl_->materials[index];
}

const MaterialDefinition* MaterialLibrary::find(std::string_view id) const noexcept
{
    return impl_ ? impl_->find(id) : nullptr;
}

const MaterialDefinition* MaterialLibrary::match(std::string_view importedName) const noexcept
{
    if (!impl_ || importedName.empty())
        return nullptr;
    for (const MaterialDefinition& material : impl_->materials)
        if (equalsIgnoringAsciiCase(material.id, importedName))
            return &material;

    const MaterialDefinition* best = nullptr;
    for (const MaterialDefinition& material : impl_->materials)
    {
        if (best != nullptr && (material.matchPriority < best->matchPriority ||
                                (material.matchPriority == best->matchPriority && material.id > best->id)))
            continue; // cannot win
        const bool matches = std::any_of(material.keywords.begin(), material.keywords.end(),
                                         [importedName](const std::string& keyword)
                                         { return containsIgnoringAsciiCase(importedName, keyword); });
        if (matches)
            best = &material;
    }
    return best;
}

bool MaterialLibrary::isBuiltIn(std::string_view id) const noexcept
{
    return material_format::isReservedId(id);
}

Result<std::size_t> MaterialLibrary::add(MaterialDefinition material, bool overwriteUser)
{
    Result<std::size_t> result;
    result.diagnostics = material_format::validateMaterial(material);
    if (hasErrors(result.diagnostics))
        return result;
    if (material_format::isReservedId(material.id))
        return Result<std::size_t>::failure(Diagnostic::error(
            "builtin_id", "/id", "\"" + material.id + "\" is the id of a built-in material (reserved)"));

    if (const auto it = impl_->index.find(material.id); it != impl_->index.end())
    {
        if (!overwriteUser)
            return Result<std::size_t>::failure(Diagnostic::error(
                "duplicate_id", "/id", "a material with the id \"" + material.id + "\" is already in the library"));
        impl_->materials[it->second] = std::move(material); // built-in ids never get here (E6)
        result.value = it->second;
        return result;
    }
    impl_->append(std::move(material));
    result.value = impl_->materials.size() - 1;
    return result;
}

LoadReport MaterialLibrary::loadDirectory(const std::filesystem::path& directory)
{
    namespace ud = user_directory;
    LoadReport report;
    Result<ud::DirectoryListing> listing = ud::listDirectory(directory, ud::kMaxScannedEntries);
    report.diagnostics = std::move(listing.diagnostics);
    if (!listing.ok())
        return report;
    if (listing.value->truncated)
        report.diagnostics.push_back(warningAt(
            "too_many_entries", "the folder has more than " + std::to_string(ud::kMaxScannedEntries) +
                                    " entries; only the first ones by name were looked at"));

    std::size_t candidates = 0;
    for (const ud::DirectoryEntry& listed : listing.value->entries)
    {
        LoadReport::Entry entry;
        entry.file = listed.path;
        entry.outcome = LoadReport::Outcome::Ignored;
        if (listed.kind == ud::EntryKind::Symlink)
        {
            entry.diagnostics.push_back(warningAt("symlink", "symlinks and junctions are not followed"));
        }
        else if (listed.kind != ud::EntryKind::RegularFile)
        {
            entry.diagnostics.push_back(warningAt("not_regular_file", "not a regular file"));
        }
        else if (!ud::hasJsonExtension(listed.path))
        {
            entry.diagnostics.push_back(warningAt("not_json", "not a .json file"));
        }
        else if (candidates >= kMaxUserMaterialFiles)
        {
            entry.diagnostics.push_back(warningAt(
                "too_many_files", "at most " + std::to_string(kMaxUserMaterialFiles) + " material files are read"));
        }
        else
        {
            ++candidates;
            entry.outcome = LoadReport::Outcome::Rejected;
            Result<std::string> text = ud::readRegularFile(listed.path, kMaterialJsonMaxBytes);
            if (!text.ok())
            {
                entry.diagnostics = std::move(text.diagnostics);
                report.entries.push_back(std::move(entry));
                continue;
            }
            Result<MaterialDefinition> parsed = parseMaterialJson(*text.value);
            entry.diagnostics = std::move(parsed.diagnostics);
            if (parsed.ok())
            {
                MaterialDefinition& material = *parsed.value;
                entry.materialId = material.id;
                const std::string stem = ud::pathText(listed.path.stem());
                if (!equalsIgnoringAsciiCase(stem, material.id))
                    entry.diagnostics.push_back(Diagnostic::warning(
                        "file_name_mismatch", "/id",
                        "the id \"" + material.id + "\" differs from the file name; save() would write " +
                            material.id + ".json"));
                Result<std::size_t> added = add(std::move(material), /*overwriteUser=*/false);
                entry.diagnostics.insert(entry.diagnostics.end(), added.diagnostics.begin(), added.diagnostics.end());
                if (added.ok())
                    entry.outcome = LoadReport::Outcome::Loaded;
            }
        }
        report.entries.push_back(std::move(entry));
    }
    return report;
}

Result<std::filesystem::path> MaterialLibrary::save(std::string_view id, const std::filesystem::path& directory,
                                                    bool overwrite) const
{
    using PathResult = Result<std::filesystem::path>;
    if (!isValidMaterialId(id))
        return PathResult::failure(Diagnostic::error("bad_id", "/id", "not a valid material id"));
    if (material_format::isReservedId(id))
        return PathResult::failure(
            Diagnostic::error("builtin_id", "/id", "built-in materials are part of NoWave and are not saved"));
    const MaterialDefinition* material = find(id);
    if (material == nullptr)
        return PathResult::failure(Diagnostic::error("unknown_id", "/id", "no material with this id in the library"));

    // The folder itself may be a link (followed); it is created only here.
    std::error_code error;
    const std::filesystem::file_status status = std::filesystem::status(directory, error);
    if (status.type() == std::filesystem::file_type::not_found)
    {
        error.clear();
        std::filesystem::create_directories(directory, error);
        if (error)
            return PathResult::failure(Diagnostic::error(
                "io_error", "", "cannot create " + user_directory::pathText(directory) + ": " + error.message()));
    }
    else if (error)
    {
        return PathResult::failure(Diagnostic::error(
            "io_error", "", "cannot inspect " + user_directory::pathText(directory) + ": " + error.message()));
    }
    else if (status.type() != std::filesystem::file_type::directory)
    {
        return PathResult::failure(Diagnostic::error(
            "not_a_directory", "", user_directory::pathText(directory) + " exists and is not a folder"));
    }

    const std::filesystem::path file = directory / std::filesystem::path(std::string(id) + std::string(kJsonSuffix));
    return user_directory::writeFileAtomic(file, writeMaterialJson(*material), overwrite);
}

const MaterialClassDefaults& MaterialLibrary::classDefaults(MaterialClass materialClass) const noexcept
{
    return material_format::builtInClassDefaults(materialClass);
}

Result<PbrEstimate> MaterialLibrary::estimateFromPbr(const PbrInput& input, std::string id, std::string name) const
{
    return nowave::estimateFromPbr(input, classDefaults(input.materialClass), std::move(id), std::move(name));
}

std::optional<std::filesystem::path> defaultUserMaterialDirectory()
{
    return user_directory::defaultMaterialDirectory();
}
} // namespace nowave
