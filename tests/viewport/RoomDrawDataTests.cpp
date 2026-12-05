// Tests of src/viewport/RoomDrawData.h (P4-04): room mesh -> viewport triangles with the look of
// every material (phase-4 plan 3.2); since P4-07 the facing of a room (which side its triangles
// turn their front to), from which the viewport chooses the faces to cull.

#include "viewport/RoomDrawData.h"

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <nowave/generator/RoomPresets.h>
#include <nowave/material/MaterialLibrary.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace
{
using nowave::FurnitureInstance;
using nowave::RoomMesh;
using nowave::viewport::DrawBatch;
using nowave::viewport::RoomFacing;
using nowave::viewport::TextureAssignment;

nowave::AcousticMaterial libraryMaterial(const char* id)
{
    const auto* definition = nowave::MaterialLibrary::builtIn().find(id);
    REQUIRE(definition != nullptr);
    return definition->toAcoustic();
}

/** n quads side by side (2 triangles each); quad q uses material q % 2 (plaster, glass_window). */
RoomMesh quads(int n)
{
    RoomMesh mesh;
    mesh.name = "quads";
    mesh.materials = { libraryMaterial("plaster"), libraryMaterial("glass_window") };
    for (int q = 0; q < n; ++q)
    {
        const auto x = static_cast<float>(q);
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        const glm::vec3 normal(0.0f, 0.0f, static_cast<float>(q + 1)); // distinct per quad
        mesh.vertices.push_back({ glm::vec3(x, 0.0f, 0.0f), normal });
        mesh.vertices.push_back({ glm::vec3(x + 1.0f, 0.0f, 0.0f), normal });
        mesh.vertices.push_back({ glm::vec3(x + 1.0f, 1.0f, 0.0f), normal });
        mesh.vertices.push_back({ glm::vec3(x, 1.0f, 0.0f), normal });
        const auto material = static_cast<std::uint32_t>(q % 2);
        mesh.triangles.push_back({ base, base + 1, base + 2, material });
        mesh.triangles.push_back({ base, base + 2, base + 3, material });
    }
    mesh.recomputeBounds();
    return mesh;
}

/**
 * Unit cube 0..1, two triangles per face. Faces in the order -x, +x, -y, +y, -z, +z; a face in
 * `inward` turns its front (counter-clockwise side) into the cube, the others out of it.
 */
RoomMesh cube(std::array<bool, 6> inward)
{
    // Corners of every face, counter-clockwise seen from outside the cube.
    constexpr std::array<std::array<glm::vec3, 4>, 6> kFaces { {
        { { { 0, 0, 0 }, { 0, 0, 1 }, { 0, 1, 1 }, { 0, 1, 0 } } },
        { { { 1, 0, 0 }, { 1, 1, 0 }, { 1, 1, 1 }, { 1, 0, 1 } } },
        { { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 0, 1 }, { 0, 0, 1 } } },
        { { { 0, 1, 0 }, { 0, 1, 1 }, { 1, 1, 1 }, { 1, 1, 0 } } },
        { { { 0, 0, 0 }, { 0, 1, 0 }, { 1, 1, 0 }, { 1, 0, 0 } } },
        { { { 0, 0, 1 }, { 1, 0, 1 }, { 1, 1, 1 }, { 0, 1, 1 } } },
    } };
    RoomMesh mesh;
    mesh.name = "cube";
    mesh.materials = { libraryMaterial("plaster") };
    for (std::size_t f = 0; f < kFaces.size(); ++f)
    {
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        for (const glm::vec3& corner : kFaces[f])
            mesh.vertices.push_back({ corner, glm::vec3(0.0f, 1.0f, 0.0f) });
        if (inward[f])
        {
            mesh.triangles.push_back({ base, base + 2, base + 1, 0 });
            mesh.triangles.push_back({ base, base + 3, base + 2, 0 });
        }
        else
        {
            mesh.triangles.push_back({ base, base + 1, base + 2, 0 });
            mesh.triangles.push_back({ base, base + 2, base + 3, 0 });
        }
    }
    mesh.recomputeBounds();
    return mesh;
}

FurnitureInstance hiddenRange(std::uint32_t first, std::uint32_t count)
{
    FurnitureInstance piece;
    piece.id = "chair-1";
    piece.item = "chair";
    piece.firstTriangle = first;
    piece.triangleCount = count;
    return piece;
}
} // namespace

TEST_CASE("Room draw data: three vertices per triangle with the mesh's positions and normals", "[viewport]")
{
    const RoomMesh mesh = quads(3);
    TextureAssignment textures;
    const DrawBatch batch = nowave::viewport::buildRoomDrawData(mesh, {}, textures);

    REQUIRE(batch.vertices.size() == 3 * mesh.triangles.size());
    for (std::size_t t = 0; t < mesh.triangles.size(); ++t)
    {
        CAPTURE(t);
        const auto& triangle = mesh.triangles[t];
        const std::uint32_t corners[3] { triangle.i0, triangle.i1, triangle.i2 };
        for (std::size_t c = 0; c < 3; ++c)
        {
            const auto& vertex = batch.vertices[3 * t + c];
            CHECK(vertex.position == mesh.vertices[corners[c]].position);
            CHECK(vertex.normal == mesh.vertices[corners[c]].normal); // taken over, not recomputed
        }
    }

    // The look of the triangle's material on all three corners.
    const auto plaster = batch.vertices.front();
    CHECK(plaster.layer == 0.0f);
    CHECK(plaster.tileSizeM == nowave::MaterialLibrary::builtIn().find("plaster")->texture->tileSizeM);
    CHECK(plaster.tint == glm::vec4(1.0f));
    const auto glass = batch.vertices[6]; // quad 1, material glass_window
    CHECK(glass.layer < 0.0f);
    CHECK(glass.tint.a == TextureAssignment::kGlassAlpha);
    CHECK(batch.layers == textures.layers());
    CHECK(batch.layers == std::vector<std::string> { nowave::MaterialLibrary::builtIn().find("plaster")->texture->asset + "_color.jpg" });
}

TEST_CASE("Room draw data: the triangle ranges of hidden furniture are left out", "[viewport]")
{
    const RoomMesh mesh = quads(5); // 10 triangles
    TextureAssignment textures;

    SECTION("vertex count = 3 x (triangles - hidden)")
    {
        const std::vector<FurnitureInstance> hidden { hiddenRange(2, 2), hiddenRange(6, 1) };
        const DrawBatch batch = nowave::viewport::buildRoomDrawData(mesh, hidden, textures);
        REQUIRE(batch.vertices.size() == 3 * (10 - 3));
        // Triangles 0, 1 stay, 2, 3 are hidden, 4 is next.
        CHECK(batch.vertices[6].position == mesh.vertices[mesh.triangles[4].i0].position);
        CHECK(batch.vertices[6].normal == mesh.vertices[mesh.triangles[4].i0].normal);
    }
    SECTION("overlapping, empty and out-of-range ranges are clipped, no overflow")
    {
        const std::vector<FurnitureInstance> hidden {
            hiddenRange(1, 3), hiddenRange(2, 2), hiddenRange(5, 0), hiddenRange(8, 100),
            hiddenRange(50, 5), hiddenRange(std::numeric_limits<std::uint32_t>::max(), std::numeric_limits<std::uint32_t>::max()),
            hiddenRange(9, std::numeric_limits<std::uint32_t>::max())
        };
        const DrawBatch batch = nowave::viewport::buildRoomDrawData(mesh, hidden, textures);
        CHECK(batch.vertices.size() == 3 * (10 - 3 - 2)); // 1..3 and 8..9 hidden
    }
    SECTION("all hidden: no vertices and no layers")
    {
        const std::vector<FurnitureInstance> hidden { hiddenRange(0, 10) };
        const DrawBatch batch = nowave::viewport::buildRoomDrawData(mesh, hidden, textures);
        CHECK(batch.vertices.empty());
        CHECK(batch.layers.empty());
    }
}

TEST_CASE("Room draw data: broken indices, unknown materials and invalid meshes", "[viewport]")
{
    TextureAssignment textures;

    SECTION("a triangle with a vertex index outside the mesh is skipped")
    {
        RoomMesh mesh = quads(1);
        mesh.triangles.push_back({ 0, 1, 99, 0 });
        mesh.triangles.push_back({ std::numeric_limits<std::uint32_t>::max(), 0, 1, 0 });
        CHECK(nowave::viewport::buildRoomDrawData(mesh, {}, textures).vertices.size() == 6);
    }
    SECTION("a material index outside the mesh draws the default material")
    {
        RoomMesh mesh = quads(1);
        mesh.triangles[0].materialId = 7;
        const DrawBatch batch = nowave::viewport::buildRoomDrawData(mesh, {}, textures);
        REQUIRE(batch.vertices.size() == 6);
        CHECK(batch.vertices[0].layer < 0.0f);
        CHECK(batch.vertices[0].tint == TextureAssignment::styleColour(nowave::SurfaceTexture::Neutral));
        CHECK(batch.vertices[3].layer == 0.0f); // the second triangle keeps plaster
    }
    SECTION("an invalid mesh gives an empty batch")
    {
        CHECK(nowave::viewport::buildRoomDrawData(RoomMesh {}, {}, textures).vertices.empty());
        RoomMesh noTriangles = quads(1);
        noTriangles.triangles.clear();
        CHECK(nowave::viewport::buildRoomDrawData(noTriangles, {}, textures).vertices.empty());
    }
}

TEST_CASE("Room draw data: every preset draws all its triangles with colour maps that exist", "[viewport][textures]")
{
    // resources/textures of this checkout (the files P4-03a commits and the plugin embeds).
    const auto textureDir = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "resources" / "textures";
    REQUIRE(std::filesystem::is_directory(textureDir));

    for (const auto& info : nowave::RoomPresets::getAll())
    {
        CAPTURE(info.key);
        const std::shared_ptr<RoomMesh> mesh = nowave::RoomPresets::createMesh(info.id);
        REQUIRE(mesh != nullptr);
        TextureAssignment textures;
        const DrawBatch batch = nowave::viewport::buildRoomDrawData(*mesh, {}, textures);
        CHECK(batch.vertices.size() == 3 * mesh->triangles.size());
        CHECK_FALSE(batch.layers.empty());
        CHECK(batch.layers.size() <= TextureAssignment::kMaxLayers);
        for (const auto& file : batch.layers)
        {
            CAPTURE(file);
            CHECK(std::filesystem::is_regular_file(textureDir / file));
        }
    }
}

TEST_CASE("Room facing: inward and outward rooms, the majority decides, undecidable meshes are unknown", "[viewport]")
{
    using nowave::viewport::roomFacing;
    CHECK(roomFacing(cube({ true, true, true, true, true, true })) == RoomFacing::Inward);
    CHECK(roomFacing(cube({ false, false, false, false, false, false })) == RoomFacing::Outward);
    // One face the other way (a door, an imported part): the other five decide.
    CHECK(roomFacing(cube({ false, true, true, true, true, true })) == RoomFacing::Inward);
    CHECK(roomFacing(cube({ true, false, false, false, false, false })) == RoomFacing::Outward);
    // Half and half: no side to cull.
    CHECK(roomFacing(cube({ true, false, true, false, true, false })) == RoomFacing::Unknown);
    // A flat mesh (every triangle in the plane of the centre) and an empty mesh.
    CHECK(roomFacing(quads(3)) == RoomFacing::Unknown);
    CHECK(roomFacing(RoomMesh {}) == RoomFacing::Unknown);
}

TEST_CASE("Room facing: every preset faces inward, turned around outward", "[viewport]")
{
    using nowave::viewport::roomFacing;
    for (const auto& info : nowave::RoomPresets::getAll())
    {
        CAPTURE(info.key);
        const std::shared_ptr<RoomMesh> mesh = nowave::RoomPresets::createMesh(info.id);
        REQUIRE(mesh != nullptr);
        CHECK(roomFacing(*mesh) == RoomFacing::Inward); // furniture included
        RoomMesh flipped = *mesh;
        for (auto& triangle : flipped.triangles)
            std::swap(triangle.i1, triangle.i2);
        CHECK(roomFacing(flipped) == RoomFacing::Outward);
    }
}

// ---- Wireframe: polygon edges without the diagonals of the triangulation (P4-09, P4-07-E3) ----

namespace
{
using nowave::viewport::DrawVertex;
using nowave::viewport::WireVertex;

DrawVertex vertexAt(float x, float y, float z, float layer = 0.0f)
{
    DrawVertex vertex;
    vertex.position = { x, y, z };
    vertex.layer = layer;
    return vertex;
}

/** A w x h grid of unit cells in the plane z = 0 (counter-clockwise seen from +z), two triangles each. */
std::vector<DrawVertex> gridWall(int w, int h, float layer = 0.0f)
{
    std::vector<DrawVertex> triangles;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const auto fx = static_cast<float>(x);
            const auto fy = static_cast<float>(y);
            const DrawVertex a = vertexAt(fx, fy, 0, layer), b = vertexAt(fx + 1, fy, 0, layer),
                             c = vertexAt(fx + 1, fy + 1, 0, layer), d = vertexAt(fx, fy + 1, 0, layer);
            for (const DrawVertex& v : { a, b, c, a, c, d })
                triangles.push_back(v);
        }
    return triangles;
}

/** Number of segments between the points p and q (either direction). */
int segmentsBetween(const std::vector<WireVertex>& lines, glm::vec3 p, glm::vec3 q)
{
    int n = 0;
    for (std::size_t i = 0; i + 1 < lines.size(); i += 2)
        n += (lines[i].position == p && lines[i + 1].position == q) || (lines[i].position == q && lines[i + 1].position == p);
    return n;
}
} // namespace

TEST_CASE("Wireframe: a flat wall of many triangles keeps only its outline", "[viewport][wireframe]")
{
    using nowave::viewport::buildRoomWireframe;
    // 3 x 3 cells = 18 triangles: 12 boundary edges, the 21 inner edges (grid lines and diagonals) go.
    const auto lines = buildRoomWireframe(gridWall(3, 3));
    CHECK(lines.size() == 2 * 12);
    CHECK(segmentsBetween(lines, { 0, 0, 0 }, { 1, 1, 0 }) == 0); // a diagonal
    CHECK(segmentsBetween(lines, { 1, 0, 0 }, { 1, 1, 0 }) == 0); // an inner grid line (the unit cell edge)
    CHECK(segmentsBetween(lines, { 0, 0, 0 }, { 1, 0, 0 }) == 1); // boundary edges stay, once
    CHECK(segmentsBetween(lines, { 3, 2, 0 }, { 3, 3, 0 }) == 1);
    for (const WireVertex& v : lines)
        CHECK(v.faceNormal == glm::vec3(0.0f, 0.0f, 1.0f));
}

TEST_CASE("Wireframe: edges between different planes stay once per face, coplanar ones with another look once", "[viewport][wireframe]")
{
    using nowave::viewport::buildRoomWireframe;
    SECTION("a cube: 12 edges for each of the two faces, no face diagonal, every segment with the normal of its face")
    {
        const RoomMesh mesh = cube({ true, true, true, true, true, true });
        TextureAssignment textures;
        const DrawBatch batch = nowave::viewport::buildRoomDrawData(mesh, {}, textures);
        const auto lines = buildRoomWireframe(batch.vertices);
        CHECK(lines.size() == 2 * 24);
        CHECK(segmentsBetween(lines, { 0, 0, 0 }, { 0, 1, 1 }) == 0);
        CHECK(segmentsBetween(lines, { 0, 0, 0 }, { 1, 1, 0 }) == 0);
        CHECK(segmentsBetween(lines, { 0, 0, 0 }, { 0, 0, 1 }) == 2); // the edge of the -x and the -y face
        for (std::size_t i = 0; i < lines.size(); i += 2)
        {
            CHECK(glm::length(lines[i].faceNormal) == Catch::Approx(1.0f));
            CHECK(lines[i].faceNormal == lines[i + 1].faceNormal);
            // Inward faces: the normal looks at the centre of the cube from the middle of the segment.
            const glm::vec3 middle = 0.5f * (lines[i].position + lines[i + 1].position);
            CHECK(glm::dot(lines[i].faceNormal, glm::vec3(0.5f) - middle) > 0.0f);
        }
    }
    SECTION("two coplanar cells of different materials: the seam between them is drawn once")
    {
        const RoomMesh mesh = quads(2); // plaster, glass_window
        TextureAssignment textures;
        const DrawBatch batch = nowave::viewport::buildRoomDrawData(mesh, {}, textures);
        const auto lines = buildRoomWireframe(batch.vertices);
        CHECK(lines.size() == 2 * 7); // 6 outline edges + the seam
        CHECK(segmentsBetween(lines, { 1, 0, 0 }, { 1, 1, 0 }) == 1);
        CHECK(segmentsBetween(lines, { 0, 0, 0 }, { 1, 1, 0 }) == 0);
    }
    SECTION("two coplanar cells of one material: no seam")
    {
        RoomMesh mesh = quads(2);
        for (auto& triangle : mesh.triangles)
            triangle.materialId = 0;
        TextureAssignment textures;
        const DrawBatch batch = nowave::viewport::buildRoomDrawData(mesh, {}, textures);
        CHECK(buildRoomWireframe(batch.vertices).size() == 2 * 6);
    }
    SECTION("a fold of 5 degrees keeps the shared edge for both faces, a fold of 0.1 degrees does not")
    {
        const auto fold = [](float degrees)
        {
            const float rise = std::tan(glm::radians(degrees));
            // Two unit triangles sharing the edge (0,0,0)-(0,1,0); the right one tilts by `degrees` about it.
            return std::vector<DrawVertex> { vertexAt(-1, 0, 0), vertexAt(0, 0, 0), vertexAt(0, 1, 0),
                                             vertexAt(0, 0, 0), vertexAt(1, 0, rise), vertexAt(0, 1, 0) };
        };
        CHECK(segmentsBetween(buildRoomWireframe(fold(5.0f)), { 0, 0, 0 }, { 0, 1, 0 }) == 2);
        CHECK(segmentsBetween(buildRoomWireframe(fold(0.1f)), { 0, 0, 0 }, { 0, 1, 0 }) == 0);
    }
    SECTION("neighbours with opposite windings (a double-sided wall) keep the shared edge")
    {
        const std::vector<DrawVertex> twin { vertexAt(0, 0, 0), vertexAt(1, 0, 0), vertexAt(0, 1, 0),
                                             vertexAt(0, 0, 0), vertexAt(-1, 1, 0), vertexAt(0, 1, 0) };
        // The triangles share (0,0,0)-(0,1,0) and turn their fronts to opposite sides.
        CHECK(segmentsBetween(buildRoomWireframe(twin), { 0, 0, 0 }, { 0, 1, 0 }) == 2);
    }
}

TEST_CASE("Wireframe: degenerate input, shared corners within 0.1 mm, very large rooms", "[viewport][wireframe]")
{
    using nowave::viewport::buildRoomWireframe;
    CHECK(buildRoomWireframe({}).empty());
    const std::vector<DrawVertex> line { vertexAt(0, 0, 0), vertexAt(1, 0, 0), vertexAt(2, 0, 0) }; // zero area
    CHECK(buildRoomWireframe(line).empty());
    const std::vector<DrawVertex> twoVertices { vertexAt(0, 0, 0), vertexAt(1, 0, 0) }; // incomplete triangle
    CHECK(buildRoomWireframe(twoVertices).empty());

    // The same wall with the seam vertices 0.04 mm apart (an imported file with unwelded vertices).
    std::vector<DrawVertex> wall = gridWall(2, 1);
    wall[6].position.x += 0.00004f; // the corner (1, 0) of the second cell
    wall[9].position.x += 0.00004f;
    wall[11].position.x -= 0.00004f; // the corner (1, 1) of the second cell
    CHECK(buildRoomWireframe(wall).size() == 2 * 6);

    // Above kMaxWireframeFilterTriangles the matching is skipped: every edge of every triangle.
    std::vector<DrawVertex> many;
    const std::size_t count = nowave::viewport::kMaxWireframeFilterTriangles + 1;
    many.reserve(3 * count);
    for (std::size_t t = 0; t < count; ++t)
    {
        const auto x = static_cast<float>(t);
        many.push_back(vertexAt(x, 0, 0));
        many.push_back(vertexAt(x + 0.5f, 0, 0));
        many.push_back(vertexAt(x, 0.5f, 0));
    }
    CHECK(buildRoomWireframe(many).size() == 6 * count);
}

TEST_CASE("Wireframe: every preset loses the triangulation diagonals and keeps unit normals", "[viewport][wireframe]")
{
    for (const auto& info : nowave::RoomPresets::getAll())
    {
        CAPTURE(info.key);
        const std::shared_ptr<RoomMesh> mesh = nowave::RoomPresets::createMesh(info.id);
        REQUIRE(mesh != nullptr);
        TextureAssignment textures;
        const DrawBatch batch = nowave::viewport::buildRoomDrawData(*mesh, {}, textures);
        const auto lines = nowave::viewport::buildRoomWireframe(batch.vertices);
        INFO("triangles " << mesh->triangles.size() << ", segments " << lines.size() / 2);
        CHECK(lines.size() % 2 == 0);
        CHECK_FALSE(lines.empty());
        // Unfiltered: three edges per triangle. The rooms are boxes of rectangles, so less than 2/3 remain.
        CHECK(lines.size() / 2 < 2 * mesh->triangles.size());
        for (const WireVertex& v : lines)
            CHECK(glm::length(v.faceNormal) == Catch::Approx(1.0f).margin(1e-4));
    }
}
