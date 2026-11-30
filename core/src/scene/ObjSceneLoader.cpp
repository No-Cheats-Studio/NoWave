#include "scene/ObjSceneLoader.h"

#include "scene/ImportedMaterial.h"

#include <nowave/scene/PathPolicy.h>

#include <glm/geometric.hpp>
#include <tiny_obj_loader.h>

#include <algorithm>
#include <fstream>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#endif

namespace nowave
{
namespace
{
// An mtllib name longer than any allowed path is refused before it is decoded.
constexpr std::size_t kMaxMaterialLibraryName = 32767;

#if defined(_WIN32)
/** The OBJ text of a name: UTF-8 when it is valid UTF-8 (Blender and most exporters write it),
    otherwise the ANSI code page like tinyobjloader's own reader. */
std::wstring wideFromObjText(const std::string& text)
{
    if (text.empty())
        return {};
    const auto size = static_cast<int>(text.size()); // bounded by kMaxMaterialLibraryName
    UINT codePage = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    int length = MultiByteToWideChar(codePage, flags, text.data(), size, nullptr, 0);
    if (length <= 0)
    {
        codePage = CP_ACP;
        flags = 0;
        length = MultiByteToWideChar(codePage, flags, text.data(), size, nullptr, 0);
    }
    if (length <= 0)
        return std::wstring(1, static_cast<wchar_t>(0xFFFD)); // names no file
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(codePage, flags, text.data(), size, wide.data(), length);
    return wide;
}
#endif

/**
 * `name` from an mtllib line, relative to the OBJ's folder. Only a plain concatenation: an absolute,
 * UNC or drive name is not "joined" (tinyobjloader's JoinPath turned \\server\x.mtl into a local
 * path and split the folder at ';'), so such a name stays visible to PathPolicy and is refused.
 */
std::filesystem::path materialLibraryPath(const std::filesystem::path& folder, const std::string& name)
{
#if defined(_WIN32)
    std::wstring path = folder.native();
    if (!path.empty() && path.back() != L'\\' && path.back() != L'/')
        path.push_back(L'\\');
    path += wideFromObjText(name);
#else
    std::string path = folder.native();
    if (!path.empty() && path.back() != '/')
        path.push_back('/');
    path += name;
#endif
    return std::filesystem::path(std::move(path));
}

/**
 * Opens an OBJ's material libraries only through PathPolicy (F10/F11a, P3-11c): each mtllib name is
 * checked with checkForeignFilePath before it is opened, as it is (wide APIs). A refused or missing
 * library gives a warning without the path and `false`; tinyobjloader then tries the next name of the
 * line or keeps the default material, the room still loads. Texture names in the MTL (map_Kd, ...)
 * are only parsed as text by tinyobjloader and never opened; NoWave reads the material names only.
 * A later feature that opens a texture has to send its path through checkForeignFilePath as well.
 */
class PolicyMaterialReader final : public tinyobj::MaterialReader
{
public:
    PolicyMaterialReader(std::filesystem::path objFolder, std::vector<std::string>& warningsOut)
        : folder(std::move(objFolder)), warnings(warningsOut)
    {
    }

    bool operator()(const std::string& matId,
                    std::vector<tinyobj::material_t>* materials,
                    std::map<std::string, int>* matMap,
                    std::string* warn,
                    std::string* err) override
    {
        PathProblem problem = PathProblem::None;
        if (matId.empty())
            problem = PathProblem::Empty;
        else if (matId.size() > kMaxMaterialLibraryName)
            problem = PathProblem::TooLong;

        PathCheck checked;
        if (problem == PathProblem::None)
        {
            checked = checkForeignFilePath(materialLibraryPath(folder, matId));
            problem = checked.problem;
        }
        if (problem != PathProblem::None)
        {
            addWarning(std::string("The material library of the OBJ file is not used: ") + describe(problem) + ".");
            return false;
        }

        std::ifstream stream(checked.path, std::ios::binary);
        if (!stream)
        {
            addWarning("The material library of the OBJ file cannot be opened.");
            return false;
        }
        tinyobj::LoadMtl(matMap, materials, &stream, warn, err);
        return true;
    }

private:
    void addWarning(std::string text)
    {
        // A hostile OBJ may repeat mtllib lines; each distinct reason is reported once.
        if (std::find(warnings.begin(), warnings.end(), text) == warnings.end())
            warnings.push_back(std::move(text));
    }

    const std::filesystem::path folder;
    std::vector<std::string>& warnings;
};
} // namespace

SceneLoadResult ObjSceneLoader::loadFromFile(const std::filesystem::path& filePath)
{
    SceneLoadResult result;

    std::error_code status;
    if (!std::filesystem::exists(filePath, status))
    {
        result.errorMessage = "File not found: " + utf8FromPath(filePath);
        return result;
    }

    // The OBJ is opened by its path as it is (MSVC: wide API), never through the ANSI code page.
    std::ifstream stream(filePath, std::ios::binary);
    if (!stream)
    {
        result.errorMessage = "Cannot open OBJ file: " + utf8FromPath(filePath);
        return result;
    }

    // Material libraries are looked up next to the OBJ. absolute() only completes a relative path
    // of the caller (CLI, library); a foreign path has passed PathPolicy and is absolute already.
    std::error_code absoluteError;
    auto absolutePath = std::filesystem::absolute(filePath, absoluteError);
    if (absoluteError)
        absolutePath = filePath;
    PolicyMaterialReader materialReader(absolutePath.lexically_normal().parent_path(), result.warnings);

    tinyobj::attrib_t attrib;
    std::vector<tinyobj::shape_t> shapes;
    std::vector<tinyobj::material_t> objMaterials;
    std::string warning;
    std::string error;
    if (!tinyobj::LoadObj(&attrib, &shapes, &objMaterials, &warning, &error, &stream, &materialReader,
                          /*triangulate*/ true, /*default_vcols_fallback*/ true))
    {
        result.errorMessage = error.empty() ? "Failed to parse OBJ file." : error;
        return result;
    }

    auto mesh = std::make_shared<RoomMesh>();
    mesh->name = utf8FromPath(filePath.stem());

    if (objMaterials.empty())
    {
        mesh->materials.push_back(AcousticMaterial{ "Default" });
    }
    else
    {
        mesh->materials.reserve(objMaterials.size() + 1);
        for (const auto& mat : objMaterials)
        {
            AcousticMaterial material { mat.name.empty() ? "Material" : mat.name };
            applyBuiltInMatch(mat.name, material);
            mesh->materials.push_back(std::move(material));
        }
        // Fallback slot at the end for faces without an assigned material (-1).
        mesh->materials.push_back(AcousticMaterial{ "Default" });
    }

    const uint32_t fallbackMaterialId = static_cast<uint32_t>(mesh->materials.size() - 1);
    bool hasAnyNormal = false;

    for (const auto& shape : shapes)
    {
        size_t indexOffset = 0;
        const auto& numFaceVerts = shape.mesh.num_face_vertices;

        for (size_t f = 0; f < numFaceVerts.size(); ++f)
        {
            const size_t fv = static_cast<size_t>(numFaceVerts[f]);
            if (fv != 3)
            {
                indexOffset += fv;
                continue;
            }

            Triangle tri {};
            uint32_t baseVertex = static_cast<uint32_t>(mesh->vertices.size());

            for (size_t v = 0; v < 3; ++v)
            {
                const tinyobj::index_t idx = shape.mesh.indices[indexOffset + v];
                Vertex vert {};

                if (idx.vertex_index >= 0)
                {
                    const size_t vi = static_cast<size_t>(idx.vertex_index) * 3;
                    if (vi + 2 < attrib.vertices.size())
                    {
                        vert.position = glm::vec3(attrib.vertices[vi],
                                                  attrib.vertices[vi + 1],
                                                  attrib.vertices[vi + 2]);
                    }
                }

                if (idx.normal_index >= 0)
                {
                    const size_t ni = static_cast<size_t>(idx.normal_index) * 3;
                    if (ni + 2 < attrib.normals.size())
                    {
                        vert.normal = glm::vec3(attrib.normals[ni],
                                                attrib.normals[ni + 1],
                                                attrib.normals[ni + 2]);
                        hasAnyNormal = true;
                    }
                }

                mesh->vertices.push_back(vert);
            }

            tri.i0 = baseVertex;
            tri.i1 = baseVertex + 1;
            tri.i2 = baseVertex + 2;

            if (f < shape.mesh.material_ids.size() && shape.mesh.material_ids[f] >= 0)
            {
                const auto matId = static_cast<uint32_t>(shape.mesh.material_ids[f]);
                tri.materialId = matId < mesh->materials.size() ? matId : fallbackMaterialId;
            }
            else
            {
                tri.materialId = fallbackMaterialId;
            }

            mesh->triangles.push_back(tri);
            indexOffset += fv;
        }
    }

    if (!mesh->isValid())
    {
        result.errorMessage = "OBJ file contains no valid triangles.";
        return result;
    }

    if (!hasAnyNormal)
        mesh->recomputeNormals();

    mesh->recomputeBounds();

    result.success = true;
    result.mesh = std::move(mesh);
    return result;
}
} // namespace nowave
