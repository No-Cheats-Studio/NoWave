#include "viewport/TextureAssignment.h"

namespace nowave::viewport
{
TextureAssignment::TextureAssignment(const MaterialLibrary& library) : library(&library) {}

SurfaceLook TextureAssignment::look(const AcousticMaterial& material)
{
    // Stub (P4-01): flat fallback colour for every material; P4-04 maps the library's texture refs.
    static_cast<void>(material);
    static_cast<void>(library);
    return {};
}

const std::vector<std::string>& TextureAssignment::layers() const noexcept
{
    return layerAssets;
}
} // namespace nowave::viewport
