#include "scene/ObjSceneLoader.h"

#include "scene/ImportedMaterial.h"
#include "scene/SceneLoadSupport.h"

#include <nowave/scene/PathPolicy.h>

#include <glm/geometric.hpp>
#include <tiny_obj_loader.h>

#include <algorithm>
#include <cstdint>
#include <istream>
#include <map>
#include <set>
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

// Fixed guards against hostile OBJ text (P4-02, documented at SceneLoadLimits). tinyobjloader's ear
// clipping of a polygon with n corners takes up to ~n^3/3 steps (each of the n - 3 cuts may try every
// corner, each try may test every corner); the corners cubed of all polygons with 5 or more corners
// may sum to 1024^3, so that work stays bounded. Measured (P4-02 bench, Release): one convex
// 1024-gon 11 ms, eight 512-gons 14 ms.
constexpr std::uint64_t kMaxPolygonWork = std::uint64_t { 1024 } * 1024 * 1024;
// Different mtllib names one OBJ may try (each one is a PathPolicy check on the file system).
constexpr std::size_t kMaxMaterialLibraries = 256;
// Materials of all material libraries of one OBJ; tinyobjloader keeps ~1.8 KB per material, so a
// 4 MiB MTL of "newmtl a" lines alone would take ~1.2 GB.
constexpr std::size_t kMaxMaterials = 16384;

bool isBlank(char character) noexcept
{
    return character == ' ' || character == '\t';
}

struct ObjTextScan
{
    std::uintmax_t triangles = 0;       // n - 2 per polygon of n corners, 1 below 3 corners
    std::uint64_t polygonWork = 0;      // sum of n^3 over polygons with 5+ corners, saturating
    bool materialLibrariesCut = false;  // an mtllib line named more than kMaxMaterialLibraries
};

/** Corners of an 'f' statement as tinyobjloader reads them: blank-separated tokens up to the end of
    the line or a NUL (each token is one corner; a token it cannot read fails the whole file). */
std::uint64_t countCorners(const std::string& text, std::size_t from, std::size_t end) noexcept
{
    std::uint64_t corners = 0;
    bool inToken = false;
    for (std::size_t i = from; i < end; ++i)
    {
        const bool blank = isBlank(text[i]);
        if (!blank && !inToken)
            ++corners;
        inToken = !blank;
    }
    return corners;
}

/**
 * Cuts an mtllib line after kMaxMaterialLibraries names (a NUL ends the line for the parser), so a
 * hostile line of millions of names is never split into millions of strings. Names are counted like
 * tinyobjloader's SplitString: separated by ' ', a backslash escapes the next character.
 */
bool cutMaterialLibraryNames(std::string& text, std::size_t from, std::size_t end) noexcept
{
    std::size_t names = 0;
    bool inName = false;
    bool escaping = false;
    for (std::size_t i = from; i < end; ++i)
    {
        const char character = text[i];
        if (escaping)
        {
            escaping = false;
            inName = true;
        }
        else if (character == '\\')
        {
            escaping = true;
        }
        else if (character == ' ')
        {
            if (inName && ++names == kMaxMaterialLibraries)
            {
                text[i] = '\0';
                for (std::size_t rest = i + 1; rest < end; ++rest)
                    if (text[rest] != ' ')
                        return true;
                return false;
            }
            inName = false;
        }
        else
        {
            inName = true;
        }
    }
    return false;
}

/**
 * One pass over the OBJ text before tinyobjloader sees it (P4-02). It splits lines and statements
 * exactly like tinyobjloader (lines end at '\n', '\r' or "\r\n"; the parser reads a line as a C string,
 * so a NUL ends it; leading blanks are skipped) and
 * - counts the triangles the polygons ('f') can give and the ear-clipping work, stopping as soon as
 *   either is over its limit;
 * - turns lines ('l'), points ('p'), tags ('t'), group names ('g') and skin weights ('vw', a
 *   tinyobjloader extension) into comments: NoWave uses none of them, and tinyobjloader would store
 *   them at many times their size (a tag line of 19 bytes allocates ~320 KB; each 9-byte line
 *   "vw 0 0 0" a weight record with its own heap block, R5-N2: a 63 MiB file peaked at 514 MiB).
 *   Without 'g' all faces land in one shape; the triangles, their order and their materials stay
 *   the same ('g' does not reset the material);
 * - cuts mtllib lines after kMaxMaterialLibraries names.
 */
ObjTextScan scanObjText(std::string& text, std::uintmax_t maxTriangles)
{
    ObjTextScan scan;
    const std::size_t size = text.size();
    std::size_t lineStart = 0;
    while (lineStart < size)
    {
        std::size_t lineEnd = lineStart;
        while (lineEnd < size && text[lineEnd] != '\n' && text[lineEnd] != '\r')
            ++lineEnd;
        std::size_t next = lineEnd;
        if (next < size)
            next += (text[next] == '\r' && next + 1 < size && text[next + 1] == '\n') ? 2 : 1;

        std::size_t end = lineStart;
        while (end < lineEnd && text[end] != '\0')
            ++end;
        std::size_t token = lineStart;
        while (token < end && isBlank(text[token]))
            ++token;

        if (token + 1 < end && isBlank(text[token + 1]))
        {
            const char statement = text[token];
            if (statement == 'f')
            {
                const auto corners = countCorners(text, token + 2, end);
                scan.triangles += corners >= 3 ? corners - 2 : 1;
                if (corners >= 5)
                {
                    // Saturates just above the limit; 2048^3 = 2^33 cannot overflow the sum.
                    const std::uint64_t cube = corners > 2048 ? kMaxPolygonWork + 1 : corners * corners * corners;
                    scan.polygonWork = std::min(scan.polygonWork + cube, kMaxPolygonWork + 1);
                }
                if (scan.triangles > maxTriangles || scan.polygonWork > kMaxPolygonWork)
                    return scan;
            }
            else if (statement == 'l' || statement == 'p' || statement == 't' || statement == 'g')
            {
                text[token] = '#';
            }
        }
        else if (token + 2 < end && text[token] == 'v' && text[token + 1] == 'w' && isBlank(text[token + 2]))
        {
            text[token] = '#'; // 'vw' as tinyobjloader reads it: a blank after the keyword
        }
        else if (end - token >= 7 && text.compare(token, 6, "mtllib") == 0 && isBlank(text[token + 6]))
        {
            if (cutMaterialLibraryNames(text, token + 7, end))
                scan.materialLibrariesCut = true;
        }
        lineStart = next;
    }
    return scan;
}

/** Upper bound of the materials tinyobjloader's LoadMtl makes from MTL text: one per "newmtl" line
    (leading blanks skipped, a blank after the keyword), at least one. */
std::size_t countMaterials(const std::string& text) noexcept
{
    std::size_t materials = 0;
    std::size_t lineStart = 0;
    const std::size_t size = text.size();
    while (lineStart < size)
    {
        std::size_t lineEnd = lineStart;
        while (lineEnd < size && text[lineEnd] != '\n' && text[lineEnd] != '\r')
            ++lineEnd;
        std::size_t token = lineStart;
        while (token < lineEnd && isBlank(text[token]))
            ++token;
        if (lineEnd - token >= 7 && text.compare(token, 6, "newmtl") == 0 && isBlank(text[token + 6]))
            ++materials;
        lineStart = lineEnd + 1;
    }
    return std::max<std::size_t>(materials, 1);
}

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
 *
 * Limits (P4-Q5, P4-02): an MTL over maxMaterialFileBytes or one that would bring the materials of
 * the OBJ over kMaxMaterials is not used (warning); at most kMaxMaterialLibraries different names are
 * tried, a name tried before is not checked again (tinyobjloader retries a failed name on every
 * mtllib line).
 */
class PolicyMaterialReader final : public tinyobj::MaterialReader
{
public:
    PolicyMaterialReader(std::filesystem::path objFolder, const SceneLoadLimits& loadLimits,
                         std::vector<std::string>& warningsOut)
        : folder(std::move(objFolder)), limits(loadLimits), warnings(warningsOut)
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

        if (problem == PathProblem::None)
        {
            if (tried.count(matId) > 0)
                return false; // refused before, the warning is there already
            if (tried.size() >= kMaxMaterialLibraries)
            {
                addWarning(tooManyLibrariesWarning());
                return false;
            }
            tried.insert(matId);
        }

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

        std::string text;
        switch (detail::readFileLimited(checked.path, limits.maxMaterialFileBytes, text))
        {
            case detail::FileRead::Ok:
                break;
            case detail::FileRead::TooLarge:
                addWarning("The material library of the OBJ file is not used: it is larger than "
                           + detail::describeBytes(limits.maxMaterialFileBytes) + ".");
                return false;
            case detail::FileRead::Missing:
            case detail::FileRead::CannotOpen:
                addWarning("The material library of the OBJ file cannot be opened.");
                return false;
        }
        if (countMaterials(text) > kMaxMaterials - std::min(materials->size(), kMaxMaterials))
        {
            addWarning("The material library of the OBJ file is not used: the OBJ file would have more than "
                       + detail::describeCount(kMaxMaterials) + " materials.");
            return false;
        }

        detail::MemoryStreamBuffer buffer(text);
        std::istream stream(&buffer);
        tinyobj::LoadMtl(matMap, materials, &stream, warn, err);
        return true;
    }

    static std::string tooManyLibrariesWarning()
    {
        return "The OBJ file names more than " + detail::describeCount(kMaxMaterialLibraries)
               + " material libraries; the others are not used.";
    }

private:
    void addWarning(std::string text)
    {
        // A hostile OBJ may repeat mtllib lines; each distinct reason is reported once.
        if (std::find(warnings.begin(), warnings.end(), text) == warnings.end())
            warnings.push_back(std::move(text));
    }

    const std::filesystem::path folder;
    const SceneLoadLimits limits;
    std::vector<std::string>& warnings;
    std::set<std::string> tried; // at most kMaxMaterialLibraries names of at most kMaxMaterialLibraryName bytes
};
} // namespace

SceneLoadResult ObjSceneLoader::loadFromText(std::string text, const std::filesystem::path& filePath,
                                             const SceneLoadLimits& limits)
{
    SceneLoadResult result;

    // P4-Q5/P4-02: count before parsing, so tinyobjloader never builds a room over the limits.
    const auto scan = scanObjText(text, limits.maxTriangles);
    if (scan.triangles > limits.maxTriangles)
    {
        result.errorMessage = "The room file has more than " + detail::describeCount(limits.maxTriangles)
                              + " triangles.";
        return result;
    }
    if (scan.polygonWork > kMaxPolygonWork)
    {
        result.errorMessage = "The polygons of the room file have too many corners (more than 1,024 in one "
                              "polygon, or many large polygons).";
        return result;
    }
    if (scan.materialLibrariesCut)
        result.warnings.push_back(PolicyMaterialReader::tooManyLibrariesWarning());

    // Material libraries are looked up next to the OBJ. absolute() only completes a relative path
    // of the caller (CLI, library); a foreign path has passed PathPolicy and is absolute already.
    std::error_code absoluteError;
    auto absolutePath = std::filesystem::absolute(filePath, absoluteError);
    if (absoluteError)
        absolutePath = filePath;
    PolicyMaterialReader materialReader(absolutePath.lexically_normal().parent_path(), limits, result.warnings);

    tinyobj::attrib_t attrib;
    std::vector<tinyobj::shape_t> shapes;
    std::vector<tinyobj::material_t> objMaterials;
    std::string error;
    {
        detail::MemoryStreamBuffer buffer(text);
        std::istream stream(&buffer);
        // No warning text (nullptr): NoWave does not use it, and tinyobjloader appends ~40 bytes per
        // unknown usemtl or failed mtllib line to it, several times the size of a hostile file.
        if (!tinyobj::LoadObj(&attrib, &shapes, &objMaterials, nullptr, &error, &stream, &materialReader,
                              /*triangulate*/ true, /*default_vcols_fallback*/ true))
        {
            result.errorMessage = error.empty() ? "Failed to parse OBJ file." : error;
            return result;
        }
    }
    std::string().swap(text); // parsed; the room is built from attrib and shapes

    // Defense in depth: ear clipping never gives more triangles than the count above.
    std::uintmax_t parsedTriangles = 0;
    for (const auto& shape : shapes)
        parsedTriangles += shape.mesh.num_face_vertices.size();
    if (parsedTriangles > limits.maxTriangles)
    {
        result.errorMessage = "The room file has more than " + detail::describeCount(limits.maxTriangles)
                              + " triangles.";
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
