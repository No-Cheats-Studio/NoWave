// Limits of the room loaders (P4-Q5, P4-02; labels scene, limits).
//
// Room files count as hostile: every load path uses SceneLoadLimits (64 MiB OBJ/FBX, 4 MiB MTL,
// 1,000,000 triangles, 1 GiB per ufbx allocator). The overload with limits is the test seam: small
// limits reach every limit with small files, and each limit is checked at the value (loads) and one
// below it (refused). Messages are English and never contain the path.
//
// The fixed guards against tinyobjloader's blow-ups (lines, points, tags, group names and skin weights skipped,
// polygon corners, material libraries and materials capped) are checked by their effect: the
// refusal, the warning, or the peak memory of the process (each test case runs as its own process
// under ctest, so the peak starts near zero).
//
// [.limits-bench] (hidden): load time and peak memory at the limits (an OBJ of 64 MiB with 1,000,000
// triangles, an FBX with 1,000,000 triangles, the largest polygons).

#include "PathTestSupport.h"

#include <nowave/scene/SceneFileLoader.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
    #include <psapi.h>
#else
    #include <sys/resource.h>
#endif

using namespace nowave;
using nowave::test::Scratch;
namespace fs = std::filesystem;

namespace
{
constexpr std::uintmax_t kMiB = 1024 * 1024;

/** Peak memory of this process so far: Windows the peak working set, POSIX the peak resident set. */
std::optional<std::uint64_t> peakMemoryBytes()
{
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counters {};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) == 0)
        return std::nullopt;
    return static_cast<std::uint64_t>(counters.PeakWorkingSetSize);
#else
    rusage usage {};
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        return std::nullopt;
    #if defined(__APPLE__)
    return static_cast<std::uint64_t>(usage.ru_maxrss); // bytes
    #else
    return static_cast<std::uint64_t>(usage.ru_maxrss) * 1024; // KiB
    #endif
#endif
}

std::string joined(const std::vector<std::string>& lines)
{
    std::string text;
    for (const auto& line : lines)
        text += line + "\n";
    return text;
}

bool contains(const std::string& text, std::string_view part)
{
    return text.find(part) != std::string::npos;
}

bool hasMaterial(const SceneLoadResult& result, std::string_view name)
{
    if (result.mesh == nullptr)
        return false;
    for (const auto& material : result.mesh->materials)
        if (material.name == name)
            return true;
    return false;
}

/** Refused with `message` (exact), without the path, the scratch folder or a file name. */
void checkRefused(const SceneLoadResult& result, const std::string& message)
{
    INFO(result.errorMessage);
    CHECK_FALSE(result.success);
    CHECK(result.mesh == nullptr);
    CHECK(result.errorMessage == message);
    CHECK_FALSE(contains(result.errorMessage, "nowave_p311c"));
    CHECK_FALSE(contains(result.errorMessage, ".obj"));
    CHECK_FALSE(contains(result.errorMessage, ".fbx"));
    CHECK_FALSE(contains(result.errorMessage, ".mtl"));
}

void checkLoaded(const SceneLoadResult& result, std::size_t triangles)
{
    INFO(result.errorMessage << "\n" << joined(result.warnings));
    REQUIRE(result.success);
    REQUIRE(result.mesh != nullptr);
    CHECK(result.mesh->triangles.size() == triangles);
}

SceneLoadLimits withFileBytes(std::uintmax_t bytes)
{
    SceneLoadLimits limits;
    limits.maxFileBytes = bytes;
    return limits;
}

SceneLoadLimits withTriangles(std::size_t triangles)
{
    SceneLoadLimits limits;
    limits.maxTriangles = triangles;
    return limits;
}

// One quad per cell of a row (2 triangles each) as an ASCII FBX 7.4: geometry, model, connections.
std::string rowFbx(int quads)
{
    std::string vertices;
    for (int i = 0; i <= quads; ++i)
    {
        const auto x = std::to_string(i * 100);
        vertices += (i > 0 ? "," : "") + x + ",0,0," + x + ",0,100";
    }
    std::string indices;
    for (int i = 0; i < quads; ++i)
    {
        const int a = 2 * i;
        indices += (i > 0 ? "," : "") + std::to_string(a) + "," + std::to_string(a + 2) + ","
                   + std::to_string(a + 3) + "," + std::to_string(-(a + 1) - 1);
    }
    return "; FBX 7.4.0 project file\n"
           "FBXHeaderExtension:  {\n\tFBXHeaderVersion: 1003\n\tFBXVersion: 7400\n}\n"
           "Objects:  {\n"
           "\tGeometry: 1000, \"Geometry::Row\", \"Mesh\" {\n"
           "\t\tVertices: *" + std::to_string(6 * (quads + 1)) + " {\n\t\t\ta: " + vertices + "\n\t\t}\n"
           "\t\tPolygonVertexIndex: *" + std::to_string(4 * quads) + " {\n\t\t\ta: " + indices + "\n\t\t}\n"
           "\t}\n"
           "\tModel: 2000, \"Model::Row\", \"Mesh\" {\n\t\tVersion: 232\n\t}\n"
           "}\n"
           "Connections:  {\n\tC: \"OO\",2000,0\n\tC: \"OO\",1000,2000\n}\n";
}

/** `corners` points on a circle (radius 20 m, y = 0) as 'v' lines; faces refer to them as 1..corners. */
std::string ringVertices(int corners)
{
    std::string text;
    for (int i = 0; i < corners; ++i)
    {
        const double angle = 6.283185307179586 * i / corners;
        text += "v " + std::to_string(20.0 * std::cos(angle)) + " 0 " + std::to_string(20.0 * std::sin(angle)) + "\n";
    }
    return text;
}

std::string ringFace(int corners)
{
    std::string text = "f";
    for (int i = corners; i >= 1; --i) // clockwise seen from above: faces downwards like the box floor
        text += " " + std::to_string(i);
    return text + "\n";
}

/** Writes `head`, then `filler` lines until the file has exactly `bytes` bytes (the last line padded). */
fs::path writePadded(const fs::path& path, std::string_view head, std::uintmax_t bytes)
{
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.good());
    out << head;
    std::uintmax_t written = head.size();
    const std::string line = "#" + std::string(1022, 'x') + "\n";
    while (written + line.size() <= bytes)
    {
        out << line;
        written += line.size();
    }
    if (written < bytes)
    {
        const auto rest = static_cast<std::size_t>(bytes - written);
        out << (rest == 1 ? std::string("\n") : "#" + std::string(rest - 2, 'x') + "\n");
        written = bytes;
    }
    out.close();
    REQUIRE(fs::file_size(path) == bytes);
    return path;
}

/** Writes `head` and then `repeat` copies of `part`, streamed (the test itself stays small). */
fs::path writeRepeated(const fs::path& path, std::string_view head, std::string_view part, std::size_t repeat,
                       std::string_view tail)
{
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.good());
    out << head;
    std::string block;
    for (int i = 0; i < 4096; ++i)
        block += part;
    std::size_t left = repeat;
    while (left >= 4096)
    {
        out << block;
        left -= 4096;
    }
    for (; left > 0; --left)
        out << part;
    out << tail;
    out.close();
    REQUIRE(out.good());
    return path;
}

/** The room loads like the box and the peak memory of the process grows by less than `budget`. */
void checkLoadsWithin(const fs::path& obj, std::uint64_t budget)
{
    const auto before = peakMemoryBytes();
    const auto result = SceneFileLoader::loadFromFile(obj);
    const auto after = peakMemoryBytes();
    checkLoaded(result, 12);
    if (!before || !after)
    {
        WARN("peak memory not reported on this system");
        return;
    }
    const auto grown = *after - *before;
    INFO("peak memory grew by " << grown / kMiB << " MiB");
    CHECK(grown < budget);
}
} // namespace

// ---------------------------------------------------------------------------------------------
// Product limits (P4-Q5)
// ---------------------------------------------------------------------------------------------

TEST_CASE("Room limits: the default limits are the P4-Q5 values", "[scene][limits]")
{
    const SceneLoadLimits limits;
    CHECK(limits.maxFileBytes == 64 * kMiB);
    CHECK(limits.maxMaterialFileBytes == 4 * kMiB);
    CHECK(limits.maxTriangles == 1'000'000);
    CHECK(limits.maxParserMemoryBytes == 1024 * kMiB);
}

TEST_CASE("Room limits: an OBJ or FBX file over the size limit is refused, one at the limit loads",
          "[scene][limits]")
{
    Scratch scratch;
    SECTION("OBJ")
    {
        const auto obj = scratch.write("rooms/room.obj", test::kBoxObj);
        const auto size = fs::file_size(obj);
        checkLoaded(SceneFileLoader::loadFromFile(obj, withFileBytes(size)), 12);
        checkRefused(SceneFileLoader::loadFromFile(obj, withFileBytes(size - 1)),
                     "The room file is larger than " + std::to_string(size - 1) + " bytes.");
    }
    SECTION("FBX")
    {
        const auto fbx = scratch.write("rooms/room.fbx", rowFbx(1));
        const auto size = fs::file_size(fbx);
        checkLoaded(SceneFileLoader::loadFromFile(fbx, withFileBytes(size)), 2);
        checkRefused(SceneFileLoader::loadFromFile(fbx, withFileBytes(size - 1)),
                     "The room file is larger than " + std::to_string(size - 1) + " bytes.");
    }
}

TEST_CASE("Room limits: with the default limits an OBJ of 64 MiB loads and one byte more is refused",
          "[scene][limits]")
{
    Scratch scratch;
    const auto atLimit = writePadded(scratch.path("rooms/at.obj"), test::kBoxObj, 64 * kMiB);
    checkLoaded(SceneFileLoader::loadFromFile(atLimit), 12);
    fs::remove(atLimit);
    const auto over = writePadded(scratch.path("rooms/over.obj"), test::kBoxObj, 64 * kMiB + 1);
    checkRefused(SceneFileLoader::loadFromFile(over), "The room file is larger than 64 MiB.");
}

TEST_CASE("Room limits: the triangles of an OBJ are counted before it is parsed", "[scene][limits]")
{
    Scratch scratch;
    SECTION("the box: 12 triangles load with a limit of 12, not with 11")
    {
        const auto obj = scratch.write("rooms/box.obj", test::kBoxObj);
        checkLoaded(SceneFileLoader::loadFromFile(obj, withTriangles(12)), 12);
        checkRefused(SceneFileLoader::loadFromFile(obj, withTriangles(11)),
                     "The room file has more than 11 triangles.");
    }
    SECTION("a polygon of n corners counts n - 2, one with fewer than 3 corners counts 1")
    {
        // A hexagon (4 triangles), a quad (2) and two degenerate faces (1 each) = 8.
        const std::string text = ringVertices(6) + ringFace(6) + "f 1 2 3 4\nf 1 2\nf 3\n";
        const auto obj = scratch.write("rooms/mixed.obj", text);
        checkLoaded(SceneFileLoader::loadFromFile(obj, withTriangles(8)), 6);
        checkRefused(SceneFileLoader::loadFromFile(obj, withTriangles(7)), "The room file has more than 7 triangles.");
    }
    SECTION("the count comes before the parser: a broken face later in the file is not reached")
    {
        const auto obj = scratch.write("rooms/broken.obj", std::string(test::kBoxObj) + "f 0 0 0\n");
        CHECK_FALSE(SceneFileLoader::loadFromFile(obj).success); // the parser refuses index 0
        checkRefused(SceneFileLoader::loadFromFile(obj, withTriangles(12)), "The room file has more than 12 triangles.");
    }
    SECTION("blanks, tabs, CR line ends and a NUL are read like the parser reads them")
    {
        // "\tf 1 2 3 4" = 2 triangles; "f 1 2 3\r" ends at CR; "f 1 2 3 \0 4 5" ends at the NUL.
        const std::string text = std::string("v 0 0 0\nv 1 0 0\nv 1 0 1\nv 0 0 1\nv 0 1 0\n") + "\tf 1 2 3 4\r\n"
                                 + "f 1 2 3\r" + std::string("f 1 2 3 \0 4 5\n", 14);
        const auto obj = scratch.write("rooms/blanks.obj", text);
        checkLoaded(SceneFileLoader::loadFromFile(obj, withTriangles(4)), 4);
        checkRefused(SceneFileLoader::loadFromFile(obj, withTriangles(3)), "The room file has more than 3 triangles.");
    }
}

TEST_CASE("Room limits: with the default limits an OBJ with 1,000,001 triangles is refused", "[scene][limits]")
{
    Scratch scratch;
    const auto obj = writeRepeated(scratch.path("rooms/many.obj"), "v 0 0 0\nv 1 0 0\nv 0 0 1\n", "f 1 2 3\n",
                                   1'000'001, "");
    const auto start = std::chrono::steady_clock::now();
    checkRefused(SceneFileLoader::loadFromFile(obj), "The room file has more than 1,000,000 triangles.");
    // Refused by the count: far faster than parsing a million faces.
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
}

TEST_CASE("Room limits: the triangles of an FBX are counted after ufbx and before NoWave converts them",
          "[scene][limits]")
{
    Scratch scratch;
    const auto fbx = scratch.write("rooms/row.fbx", rowFbx(3)); // 6 triangles
    checkLoaded(SceneFileLoader::loadFromFile(fbx, withTriangles(6)), 6);
    checkRefused(SceneFileLoader::loadFromFile(fbx, withTriangles(5)), "The room file has more than 5 triangles.");
}

TEST_CASE("Room limits: ufbx stops at its memory limit (UFBX_ERROR_MEMORY_LIMIT)", "[scene][limits]")
{
    Scratch scratch;
    const auto fbx = scratch.write("rooms/row.fbx", rowFbx(2));
    checkLoaded(SceneFileLoader::loadFromFile(fbx), 4);
    SceneLoadLimits small;
    small.maxParserMemoryBytes = 4096;
    checkRefused(SceneFileLoader::loadFromFile(fbx, small), "The room file needs more than 4 KiB of memory to load.");
}

TEST_CASE("Room limits: an MTL over its size limit is not used, the room loads with the default material",
          "[scene][limits][mtl]")
{
    Scratch scratch;
    const std::string mtl = "newmtl NoWaveReal\nKd 0.8 0.8 0.8\n";
    const auto mtlPath = writePadded(scratch.path("rooms/room.mtl"), mtl, 3000);
    const auto obj = scratch.write("rooms/room.obj", "mtllib room.mtl\nusemtl NoWaveReal\n" + std::string(test::kBoxObj));

    SceneLoadLimits limits;
    limits.maxMaterialFileBytes = fs::file_size(mtlPath);
    const auto atLimit = SceneFileLoader::loadFromFile(obj, limits);
    checkLoaded(atLimit, 12);
    CHECK(hasMaterial(atLimit, "NoWaveReal"));
    CHECK(atLimit.warnings.empty());

    limits.maxMaterialFileBytes = fs::file_size(mtlPath) - 1;
    const auto over = SceneFileLoader::loadFromFile(obj, limits);
    checkLoaded(over, 12);
    CHECK_FALSE(hasMaterial(over, "NoWaveReal"));
    REQUIRE(over.mesh->materials.size() == 1);
    REQUIRE(over.warnings.size() == 1);
    CHECK(over.warnings[0] == "The material library of the OBJ file is not used: it is larger than 2999 bytes.");
}

TEST_CASE("Room limits: the material libraries of an OBJ hold at most 16,384 materials together",
          "[scene][limits][mtl]")
{
    Scratch scratch;
    const auto writeMtl = [&](const std::string& name, int count, int first)
    {
        std::string text;
        for (int i = first; i < first + count; ++i)
            text += "newmtl m" + std::to_string(i) + "\n";
        scratch.write("rooms/" + name, text);
    };
    const std::string tooMany = "The material library of the OBJ file is not used: the OBJ file would have more than "
                                "16,384 materials.";
    SECTION("one library with 16,384 materials loads, one with 16,385 is not used")
    {
        writeMtl("at.mtl", 16384, 0);
        writeMtl("over.mtl", 16385, 0);
        const auto at = SceneFileLoader::loadFromFile(
            scratch.write("rooms/at.obj", "mtllib at.mtl\nusemtl m16383\n" + std::string(test::kBoxObj)));
        checkLoaded(at, 12);
        CHECK(at.mesh->materials.size() == 16385); // and the fallback slot
        CHECK(at.warnings.empty());
        const auto over = SceneFileLoader::loadFromFile(
            scratch.write("rooms/over.obj", "mtllib over.mtl\nusemtl m16384\n" + std::string(test::kBoxObj)));
        checkLoaded(over, 12);
        CHECK(over.mesh->materials.size() == 1);
        CHECK(over.warnings == std::vector<std::string> { tooMany });
    }
    SECTION("the count is over all libraries of the OBJ")
    {
        writeMtl("first.mtl", 10000, 0);
        writeMtl("second.mtl", 10000, 10000);
        const auto result = SceneFileLoader::loadFromFile(scratch.write(
            "rooms/two.obj", "mtllib first.mtl\nmtllib second.mtl\nusemtl m15000\n" + std::string(test::kBoxObj)));
        checkLoaded(result, 12);
        CHECK(hasMaterial(result, "m0"));
        CHECK_FALSE(hasMaterial(result, "m10000"));
        CHECK(result.warnings == std::vector<std::string> { tooMany });
    }
}

TEST_CASE("Room limits: an OBJ tries at most 256 different material library names", "[scene][limits][mtl]")
{
    Scratch scratch;
    scratch.write("rooms/real.mtl", "newmtl NoWaveReal\nKd 0.8 0.8 0.8\n");
    const auto missingNames = [](int first, int count)
    {
        std::string names;
        for (int i = first; i < first + count; ++i)
            names += " gone" + std::to_string(i) + ".mtl";
        return names;
    };
    const auto load = [&](const std::string& mtllibLines)
    {
        return SceneFileLoader::loadFromFile(
            scratch.write("rooms/room.obj", mtllibLines + "usemtl NoWaveReal\n" + std::string(test::kBoxObj)));
    };
    const std::string tooMany = "The OBJ file names more than 256 material libraries; the others are not used.";

    SECTION("the 256th name of a line is still tried")
    {
        const auto result = load("mtllib" + missingNames(0, 255) + " real.mtl\n");
        checkLoaded(result, 12);
        CHECK(hasMaterial(result, "NoWaveReal"));
    }
    SECTION("a line is cut after 256 names")
    {
        const auto result = load("mtllib" + missingNames(0, 256) + " real.mtl\n");
        checkLoaded(result, 12);
        CHECK_FALSE(hasMaterial(result, "NoWaveReal"));
        CHECK(contains(joined(result.warnings), tooMany));
    }
    SECTION("over several lines, the 257th different name is not tried")
    {
        const auto result = load("mtllib" + missingNames(0, 200) + "\nmtllib" + missingNames(200, 200)
                                 + "\nmtllib real.mtl\n");
        checkLoaded(result, 12);
        CHECK_FALSE(hasMaterial(result, "NoWaveReal"));
        CHECK(contains(joined(result.warnings), tooMany));
    }
}

TEST_CASE("Room limits: an OBJ polygon may have up to 1,024 corners, the work of all large polygons is capped",
          "[scene][limits]")
{
    Scratch scratch;
    const std::string tooComplex = "The polygons of the room file have too many corners (more than 1,024 in one "
                                   "polygon, or many large polygons).";
    SECTION("one polygon")
    {
        checkLoaded(SceneFileLoader::loadFromFile(scratch.write("rooms/at.obj", ringVertices(1024) + ringFace(1024))),
                    1022);
        checkRefused(SceneFileLoader::loadFromFile(scratch.write("rooms/over.obj", ringVertices(1025) + ringFace(1025))),
                     tooComplex);
    }
    SECTION("eight polygons of 512 corners load (8 x 512^3 = 1024^3), nine do not")
    {
        std::string eight = ringVertices(512);
        for (int i = 0; i < 8; ++i)
            eight += ringFace(512);
        checkLoaded(SceneFileLoader::loadFromFile(scratch.write("rooms/eight.obj", eight)), 8 * 510);
        checkRefused(SceneFileLoader::loadFromFile(scratch.write("rooms/nine.obj", eight + ringFace(512))), tooComplex);
    }
}

// ---------------------------------------------------------------------------------------------
// Statements NoWave does not use are not stored (peak memory; each case its own process)
// ---------------------------------------------------------------------------------------------

TEST_CASE("Room limits: tag lines of an OBJ are not stored (a 20-byte tag line would allocate ~320 KB)",
          "[scene][limits]")
{
    Scratch scratch;
    const auto obj = writeRepeated(scratch.path("rooms/tags.obj"), test::kBoxObj, "t a 8192/8192/8192\n", 1000, "");
    checkLoadsWithin(obj, 128 * kMiB);
}

TEST_CASE("Room limits: a line statement with millions of indices is not stored", "[scene][limits]")
{
    Scratch scratch;
    const auto obj = writeRepeated(scratch.path("rooms/lines.obj"), std::string(test::kBoxObj) + "l", " 1", 6'000'000, "\n");
    checkLoadsWithin(obj, 128 * kMiB);
}

TEST_CASE("Room limits: a point statement with millions of indices is not stored", "[scene][limits]")
{
    Scratch scratch;
    const auto obj = writeRepeated(scratch.path("rooms/points.obj"), std::string(test::kBoxObj) + "p", " 1", 6'000'000, "\n");
    checkLoadsWithin(obj, 128 * kMiB);
}

TEST_CASE("Room limits: a group statement with millions of names is not stored", "[scene][limits]")
{
    Scratch scratch;
    const auto obj = writeRepeated(scratch.path("rooms/groups.obj"), std::string(test::kBoxObj) + "g", " a", 6'000'000, "\n");
    checkLoadsWithin(obj, 128 * kMiB);
}

TEST_CASE("Room limits: skin weight lines ('vw') of an OBJ are not stored (R5-N2: 8 times the file size)",
          "[scene][limits]")
{
    Scratch scratch;
    SECTION("4,000,000 lines 'vw 0 0 0' (36 MB) stay below 128 MiB of peak memory")
    {
        // tinyobjloader keeps one weight record with its own heap block per line (~70 bytes for 9).
        const auto obj = writeRepeated(scratch.path("rooms/weights.obj"), test::kBoxObj, "vw 0 0 0\n", 4'000'000, "");
        checkLoadsWithin(obj, 128 * kMiB);
    }
    SECTION("a skin weight line is not read at all: one with a negative joint (refused by tinyobjloader) loads")
    {
        const auto result = SceneFileLoader::loadFromFile(
            scratch.write("rooms/weight.obj", std::string(test::kBoxObj) + "vw 0 -1 0.5\n \tvw 1 0 1\n"));
        checkLoaded(result, 12);
    }
}

TEST_CASE("Room limits: groups, lines, points, tags and skin weights leave the triangles and their materials as they were",
          "[scene][limits]")
{
    Scratch scratch;
    scratch.write("rooms/two.mtl", "newmtl A\nKd 1 0 0\nnewmtl B\nKd 0 1 0\n");
    // Material B continues across the group line ('g' does not reset the material).
    const std::string text = "mtllib two.mtl\nv 0 0 0\nv 1 0 0\nv 1 0 1\nv 0 0 1\nvw 0 0 1\n"
                             "g first\nusemtl A\nf 1 2 3\nl 1 2\np 3\nt crease 2/1/0 1 2 0.5\n"
                             "usemtl B\nf 1 3 4\ng second wall\nf 1 2 4\no object\nf 2 3 4\n";
    const auto result = SceneFileLoader::loadFromFile(scratch.write("rooms/grouped.obj", text));
    checkLoaded(result, 4);
    std::vector<std::string> names;
    for (const auto& triangle : result.mesh->triangles)
        names.push_back(result.mesh->materials.at(triangle.materialId).name);
    CHECK(names == std::vector<std::string> { "A", "B", "B", "B" });
}

// ---------------------------------------------------------------------------------------------
// [.limits-bench]: load time and peak memory at the limits (hidden, run on request)
// ---------------------------------------------------------------------------------------------

namespace
{
void report(const char* what, const SceneLoadResult& result, std::chrono::steady_clock::duration took)
{
    const auto peak = peakMemoryBytes();
    std::printf("LIMITS-BENCH %s: success=%d triangles=%zu load=%.0f ms peak=%.0f MiB\n", what, result.success ? 1 : 0,
                result.mesh != nullptr ? result.mesh->triangles.size() : std::size_t { 0 },
                std::chrono::duration<double, std::milli>(took).count(),
                peak ? static_cast<double>(*peak) / static_cast<double>(kMiB) : -1.0);
}

/** A grid of side x side cells in 'v' and 'f' lines, `triangles` of its triangles (two per cell). */
void writeGridObj(std::ofstream& out, int side, std::size_t triangles, std::uintmax_t& written)
{
    std::string block;
    const auto flush = [&]
    {
        out << block;
        written += block.size();
        block.clear();
    };
    for (int z = 0; z <= side; ++z)
    {
        for (int x = 0; x <= side; ++x)
            block += "v " + std::to_string(x * 0.01) + " 0 " + std::to_string(z * 0.01) + "\n";
        flush();
    }
    std::size_t count = 0;
    for (int z = 0; z < side && count < triangles; ++z)
    {
        for (int x = 0; x < side && count < triangles; ++x)
        {
            const auto a = std::to_string(z * (side + 1) + x + 1);
            const auto b = std::to_string(z * (side + 1) + x + 2);
            const auto c = std::to_string((z + 1) * (side + 1) + x + 1);
            const auto d = std::to_string((z + 1) * (side + 1) + x + 2);
            block += "f " + a + " " + b + " " + d + "\n";
            if (++count < triangles)
            {
                block += "f " + a + " " + d + " " + c + "\n";
                ++count;
            }
        }
        flush();
    }
}
} // namespace

TEST_CASE("Limits bench: an OBJ of 64 MiB with 1,000,000 triangles", "[.limits-bench]")
{
    Scratch scratch;
    const auto path = scratch.path("bench/grid.obj");
    {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        std::uintmax_t written = 0;
        writeGridObj(out, 708, 1'000'000, written);
        // The rest up to 64 MiB as the cheapest vertices (8 bytes each): the most parser memory per byte.
        const std::string vertex = "v 1 1 1\n";
        std::string block;
        for (int i = 0; i < 8192; ++i)
            block += vertex;
        while (written + block.size() <= 64 * kMiB)
        {
            out << block;
            written += block.size();
        }
        while (written + vertex.size() <= 64 * kMiB)
        {
            out << vertex;
            written += vertex.size();
        }
    }
    std::printf("LIMITS-BENCH obj file %ju bytes\n", static_cast<std::uintmax_t>(fs::file_size(path)));
    const auto start = std::chrono::steady_clock::now();
    const auto result = SceneFileLoader::loadFromFile(path);
    report("obj-64MiB-1M-triangles", result, std::chrono::steady_clock::now() - start);
    checkLoaded(result, 1'000'000);
    const auto peak = peakMemoryBytes();
    if (peak)
        CHECK(*peak <= 1536 * kMiB);
}

TEST_CASE("Limits bench: an OBJ of 63 MiB of skin weight lines (R5-N2)", "[.limits-bench]")
{
    // The review's probe: the box and then 'vw 0 0 0' lines up to 63 MiB (R5: 514 MiB peak, 8x).
    Scratch scratch;
    const std::string line = "vw 0 0 0\n";
    const auto lines = static_cast<std::size_t>((63 * kMiB - std::string_view(test::kBoxObj).size()) / line.size());
    const auto path = writeRepeated(scratch.path("bench/weights.obj"), test::kBoxObj, line, lines, "");
    std::printf("LIMITS-BENCH obj file %ju bytes\n", static_cast<std::uintmax_t>(fs::file_size(path)));
    const auto start = std::chrono::steady_clock::now();
    const auto result = SceneFileLoader::loadFromFile(path);
    report("obj-63MiB-vw", result, std::chrono::steady_clock::now() - start);
    checkLoaded(result, 12);
}

TEST_CASE("Limits bench: an FBX with 1,000,000 triangles", "[.limits-bench]")
{
    Scratch scratch;
    const auto path = scratch.path("bench/grid.fbx");
    {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        constexpr int side = 708; // 708 x 708 cells, the first 500,000 of them as quads
        const int quads = 500'000;
        out << "; FBX 7.4.0 project file\nFBXHeaderExtension:  {\n\tFBXHeaderVersion: 1003\n\tFBXVersion: 7400\n}\n"
               "Objects:  {\n\tGeometry: 1000, \"Geometry::Grid\", \"Mesh\" {\n";
        out << "\t\tVertices: *" << 3 * (side + 1) * (side + 1) << " {\n\t\t\ta: ";
        for (int z = 0; z <= side; ++z)
            for (int x = 0; x <= side; ++x)
                out << (z + x > 0 ? "," : "") << x << ",0," << z;
        out << "\n\t\t}\n\t\tPolygonVertexIndex: *" << 4 * quads << " {\n\t\t\ta: ";
        for (int q = 0; q < quads; ++q)
        {
            const int z = q / side;
            const int x = q % side;
            const int a = z * (side + 1) + x;
            out << (q > 0 ? "," : "") << a << "," << a + 1 << "," << a + side + 2 << "," << -(a + side + 1) - 1;
        }
        out << "\n\t\t}\n\t}\n\tModel: 2000, \"Model::Grid\", \"Mesh\" {\n\t\tVersion: 232\n\t}\n}\n"
               "Connections:  {\n\tC: \"OO\",2000,0\n\tC: \"OO\",1000,2000\n}\n";
    }
    std::printf("LIMITS-BENCH fbx file %ju bytes\n", static_cast<std::uintmax_t>(fs::file_size(path)));
    const auto start = std::chrono::steady_clock::now();
    const auto result = SceneFileLoader::loadFromFile(path);
    report("fbx-1M-triangles", result, std::chrono::steady_clock::now() - start);
    checkLoaded(result, 1'000'000);
}

TEST_CASE("Limits bench: the largest OBJ polygons and an FBX polygon with 100,000 corners", "[.limits-bench]")
{
    Scratch scratch;
    {
        const auto path = scratch.write("bench/ngon.obj", ringVertices(1024) + ringFace(1024));
        const auto start = std::chrono::steady_clock::now();
        const auto result = SceneFileLoader::loadFromFile(path);
        report("obj-one-1024-gon", result, std::chrono::steady_clock::now() - start);
    }
    {
        std::string text = ringVertices(512);
        for (int i = 0; i < 8; ++i)
            text += ringFace(512);
        const auto path = scratch.write("bench/ngons.obj", text);
        const auto start = std::chrono::steady_clock::now();
        const auto result = SceneFileLoader::loadFromFile(path);
        report("obj-eight-512-gons", result, std::chrono::steady_clock::now() - start);
    }
    {
        constexpr int corners = 100'000;
        std::string vertices;
        std::string indices;
        for (int i = 0; i < corners; ++i)
        {
            const double angle = 6.283185307179586 * i / corners;
            vertices += (i > 0 ? "," : "") + std::to_string(200.0 * std::cos(angle)) + ",0,"
                        + std::to_string(200.0 * std::sin(angle));
            indices += (i > 0 ? "," : "") + std::to_string(i == corners - 1 ? -i - 1 : i);
        }
        const auto path = scratch.write(
            "bench/ngon.fbx",
            "; FBX 7.4.0 project file\nFBXHeaderExtension:  {\n\tFBXHeaderVersion: 1003\n\tFBXVersion: 7400\n}\n"
            "Objects:  {\n\tGeometry: 1000, \"Geometry::Ngon\", \"Mesh\" {\n\t\tVertices: *"
                + std::to_string(3 * corners) + " {\n\t\t\ta: " + vertices + "\n\t\t}\n\t\tPolygonVertexIndex: *"
                + std::to_string(corners) + " {\n\t\t\ta: " + indices
                + "\n\t\t}\n\t}\n\tModel: 2000, \"Model::Ngon\", \"Mesh\" {\n\t\tVersion: 232\n\t}\n}\n"
                  "Connections:  {\n\tC: \"OO\",2000,0\n\tC: \"OO\",1000,2000\n}\n");
        const auto start = std::chrono::steady_clock::now();
        const auto result = SceneFileLoader::loadFromFile(path);
        report("fbx-one-100000-gon", result, std::chrono::steady_clock::now() - start);
    }
}
