#include "scene/FbxSceneLoader.h"

#include "scene/ImportedMaterial.h"

#include <nowave/scene/PathPolicy.h>

#include <ufbx.h>

#include <glm/geometric.hpp>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace nowave
{
namespace
{
glm::vec3 toGlm(const ufbx_vec3& value) noexcept
{
    return { static_cast<float>(value.x),
             static_cast<float>(value.y),
             static_cast<float>(value.z) };
}

struct FileCloser
{
    void operator()(std::FILE* file) const noexcept { std::fclose(file); }
};

/** Opens the file by its path as it is: _wfopen with the UTF-16 path under Windows (no ANSI code
    page, no second UTF-8 decoder, lone surrogates included), fopen with the native bytes elsewhere. */
std::unique_ptr<std::FILE, FileCloser> openForReading(const std::filesystem::path& filePath)
{
    std::FILE* file = nullptr;
#if defined(_WIN32)
    if (_wfopen_s(&file, filePath.c_str(), L"rb") != 0)
        file = nullptr;
#else
    file = std::fopen(filePath.c_str(), "rb");
#endif
    return std::unique_ptr<std::FILE, FileCloser>(file);
}
} // namespace

SceneLoadResult FbxSceneLoader::loadFromFile(const std::filesystem::path& filePath)
{
    SceneLoadResult result;
    std::error_code status;
    if (!std::filesystem::exists(filePath, status))
    {
        result.errorMessage = "File not found: " + utf8FromPath(filePath);
        return result;
    }

    const auto file = openForReading(filePath);
    if (!file)
    {
        result.errorMessage = "Cannot open FBX file: " + utf8FromPath(filePath);
        return result;
    }

    ufbx_load_opts options {};
    options.target_axes = ufbx_axes_right_handed_y_up;
    options.target_unit_meters = 1.0;
    // Always FBX (no detection from the content, so a .fbx never runs the OBJ parser), and nothing
    // referenced by the file is opened: load_external_files stays false (ufbx's default), so the
    // file's own paths never reach the file system and need no PathPolicy check.
    options.file_format = UFBX_FILE_FORMAT_FBX;
    options.load_external_files = false;

    ufbx_error error {};
    std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)> scene(
        ufbx_load_stdio(file.get(), &options, &error),
        &ufbx_free_scene);
    if (!scene)
    {
        result.errorMessage = error.description.data != nullptr
                                  ? std::string(error.description.data,
                                                error.description.length)
                                  : "Failed to parse FBX file.";
        return result;
    }

    auto mesh = std::make_shared<RoomMesh>();
    mesh->name = utf8FromPath(filePath.stem());
    mesh->materials.push_back(AcousticMaterial { "Default" });

    std::unordered_map<const ufbx_material*, uint32_t> materialIds;
    const uint32_t fallbackMaterialId = 0;
    const auto getMaterialId = [&](const ufbx_material* material) -> uint32_t
    {
        if (material == nullptr)
            return fallbackMaterialId;

        const auto existing = materialIds.find(material);
        if (existing != materialIds.end())
            return existing->second;

        std::string name;
        if (material->name.data != nullptr)
            name.assign(material->name.data, material->name.length);
        if (name.empty())
            name = "Material";

        const auto id = static_cast<uint32_t>(mesh->materials.size());
        AcousticMaterial acoustic { name };
        applyBuiltInMatch(name, acoustic);
        mesh->materials.push_back(std::move(acoustic));
        materialIds.emplace(material, id);
        return id;
    };

    for (size_t nodeIndex = 0; nodeIndex < scene->nodes.count; ++nodeIndex)
    {
        const ufbx_node* node = scene->nodes.data[nodeIndex];
        if (node == nullptr || node->mesh == nullptr)
            continue;

        const ufbx_mesh& source = *node->mesh;
        const ufbx_material_list& assignedMaterials =
            node->materials.count > 0 ? node->materials : source.materials;
        std::vector<uint32_t> triangulatedIndices(source.max_face_triangles * 3);

        for (size_t faceIndex = 0; faceIndex < source.faces.count; ++faceIndex)
        {
            const ufbx_face face = source.faces.data[faceIndex];
            const uint32_t numTriangles = ufbx_triangulate_face(
                triangulatedIndices.data(),
                triangulatedIndices.size(),
                &source,
                face);
            if (numTriangles == 0)
                continue;

            uint32_t materialId = fallbackMaterialId;
            if (faceIndex < source.face_material.count)
            {
                const uint32_t materialSlot = source.face_material.data[faceIndex];
                if (materialSlot < assignedMaterials.count)
                    materialId = getMaterialId(assignedMaterials.data[materialSlot]);
            }

            for (uint32_t triangleIndex = 0; triangleIndex < numTriangles; ++triangleIndex)
            {
                if (mesh->vertices.size() >
                    static_cast<size_t>(std::numeric_limits<uint32_t>::max()) - 3)
                {
                    result.errorMessage = "FBX file contains too many vertices.";
                    return result;
                }

                const uint32_t baseVertex = static_cast<uint32_t>(mesh->vertices.size());
                bool validTriangle = true;
                for (uint32_t corner = 0; corner < 3; ++corner)
                {
                    const uint32_t index = triangulatedIndices[triangleIndex * 3 + corner];
                    if (index >= source.num_indices)
                    {
                        validTriangle = false;
                        break;
                    }

                    const auto position = ufbx_get_vertex_vec3(&source.vertex_position, index);
                    Vertex vertex {};
                    vertex.position = toGlm(ufbx_transform_position(&node->geometry_to_world,
                                                                    position));
                    mesh->vertices.push_back(vertex);
                }

                if (!validTriangle)
                {
                    mesh->vertices.resize(baseVertex);
                    continue;
                }

                mesh->triangles.push_back(Triangle {
                    baseVertex,
                    baseVertex + 1,
                    baseVertex + 2,
                    materialId
                });
            }
        }
    }

    if (!mesh->isValid())
    {
        result.errorMessage = "FBX file contains no valid triangles.";
        return result;
    }

    mesh->recomputeNormals();
    mesh->recomputeBounds();
    result.success = true;
    result.mesh = std::move(mesh);
    return result;
}
} // namespace nowave
