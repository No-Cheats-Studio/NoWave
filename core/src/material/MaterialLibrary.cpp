// Stub from P2-01; P2-02 implements the library, P2-03 adds the built-in data. The special
// members are real (pimpl) so that copies and moves behave from the start.
#include <nowave/material/MaterialLibrary.h>

#include <stdexcept>
#include <string>
#include <utility>

namespace nowave
{
namespace
{
Diagnostic notImplemented(const char* function)
{
    return Diagnostic::error("not_implemented", "", std::string(function) + " is not implemented yet (P2-02)");
}
} // namespace

struct MaterialLibrary::Impl
{
    std::vector<MaterialDefinition> materials;
};

const MaterialLibrary& MaterialLibrary::builtIn()
{
    static const MaterialLibrary library;
    return library;
}

const std::vector<Diagnostic>& MaterialLibrary::builtInDiagnostics()
{
    static const std::vector<Diagnostic> diagnostics;
    return diagnostics;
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

const MaterialDefinition* MaterialLibrary::find(std::string_view) const noexcept
{
    return nullptr;
}

const MaterialDefinition* MaterialLibrary::match(std::string_view) const noexcept
{
    return nullptr;
}

bool MaterialLibrary::isBuiltIn(std::string_view) const noexcept
{
    return false;
}

Result<std::size_t> MaterialLibrary::add(MaterialDefinition, bool)
{
    return Result<std::size_t>::failure(notImplemented("MaterialLibrary::add"));
}

LoadReport MaterialLibrary::loadDirectory(const std::filesystem::path&)
{
    LoadReport report;
    report.diagnostics.push_back(notImplemented("MaterialLibrary::loadDirectory"));
    return report;
}

Result<std::filesystem::path> MaterialLibrary::save(std::string_view, const std::filesystem::path&, bool) const
{
    return Result<std::filesystem::path>::failure(notImplemented("MaterialLibrary::save"));
}

const MaterialClassDefaults& MaterialLibrary::classDefaults(MaterialClass) const noexcept
{
    static const MaterialClassDefaults defaults;
    return defaults;
}

Result<PbrEstimate> MaterialLibrary::estimateFromPbr(const PbrInput&, std::string, std::string) const
{
    return Result<PbrEstimate>::failure(notImplemented("MaterialLibrary::estimateFromPbr"));
}

std::optional<std::filesystem::path> defaultUserMaterialDirectory()
{
    return std::nullopt;
}
} // namespace nowave
