// OBJ material libraries and Unicode paths of the scene loaders (F11a, P3-11c; labels scene, mtl,
// unicode).
//
// Every mtllib name of an OBJ goes through PathPolicy before it is opened: a UNC name, a '..'
// name, an absolute name or a link in a subfolder that leads outside loads no MTL; the room still
// loads with the default material and the warning names the reason, never the path. The decoy
// files show what tinyobjloader's own reader opened instead (it glued \\server\x.mtl to the OBJ
// folder as a local path and split the folder at ';'). The loaders open the room by its path as it
// is, so names outside the ANSI code page work (MSVC path::string() threw for them).

#include "PathTestSupport.h"

#include <nowave/scene/PathPolicy.h>
#include <nowave/scene/SceneFileLoader.h>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>
#include <vector>

#if !defined(_WIN32)
    #include <sys/stat.h>
    #include <unistd.h>
#endif

using namespace nowave;
using nowave::test::Scratch;
namespace fs = std::filesystem;

namespace
{
constexpr std::string_view kRealMtl = "newmtl NoWaveReal\nKd 0.8 0.8 0.8\n";
constexpr std::string_view kDecoyMtl = "newmtl NoWaveDecoy\nKd 0.1 0.1 0.1\n";

/** An OBJ with the given mtllib lines; all faces use NoWaveReal. */
std::string objWith(std::string_view mtllibLines)
{
    return std::string(mtllibLines) + "usemtl NoWaveReal\n" + test::kBoxObj;
}

bool hasMaterial(const SceneLoadResult& result, std::string_view materialName)
{
    if (result.mesh == nullptr)
        return false;
    for (const auto& material : result.mesh->materials)
        if (material.name == materialName)
            return true;
    return false;
}

std::string joined(const std::vector<std::string>& lines)
{
    std::string text;
    for (const auto& line : lines)
        text += line + "\n";
    return text;
}

/** The room loaded, but without any MTL: only the default material, one warning with `reason`. */
void checkRefused(const SceneLoadResult& result, PathProblem reason)
{
    const auto warnings = joined(result.warnings);
    INFO(warnings);
    REQUIRE(result.success);
    REQUIRE(result.mesh != nullptr);
    CHECK(result.mesh->triangles.size() == 12);
    CHECK_FALSE(hasMaterial(result, "NoWaveDecoy"));
    CHECK_FALSE(hasMaterial(result, "NoWaveReal"));
    REQUIRE(result.mesh->materials.size() == 1);
    CHECK(result.mesh->materials[0].name == "Default");
    CHECK(warnings.find("The material library of the OBJ file is not used: " + std::string(describe(reason)))
          != std::string::npos);
    // Never the path: neither the share, the scratch folder nor the file name.
    CHECK(warnings.find("nowave_p311c") == std::string::npos);
    CHECK(warnings.find(".mtl") == std::string::npos);
    CHECK(warnings.find("127.0.0.1") == std::string::npos);
}

/** The room loaded with NoWaveReal from its MTL and without warnings. */
void checkLoadedReal(const SceneLoadResult& result)
{
    INFO(result.errorMessage << "\n" << joined(result.warnings));
    REQUIRE(result.success);
    CHECK(hasMaterial(result, "NoWaveReal"));
    CHECK_FALSE(hasMaterial(result, "NoWaveDecoy"));
    CHECK(result.warnings.empty());
    REQUIRE(result.mesh->materials.size() == 2); // NoWaveReal and the fallback slot
    for (const auto& triangle : result.mesh->triangles)
        CHECK(result.mesh->materials.at(triangle.materialId).name == "NoWaveReal");
}

// One quad (two triangles) as an ASCII FBX 7.4: geometry, model, connections.
constexpr std::string_view kQuadFbx = "; FBX 7.4.0 project file\n"
                                      "FBXHeaderExtension:  {\n"
                                      "\tFBXHeaderVersion: 1003\n"
                                      "\tFBXVersion: 7400\n"
                                      "}\n"
                                      "Objects:  {\n"
                                      "\tGeometry: 1000, \"Geometry::Quad\", \"Mesh\" {\n"
                                      "\t\tVertices: *12 {\n"
                                      "\t\t\ta: 0,0,0,100,0,0,100,0,100,0,0,100\n"
                                      "\t\t}\n"
                                      "\t\tPolygonVertexIndex: *4 {\n"
                                      "\t\t\ta: 0,1,2,-4\n"
                                      "\t\t}\n"
                                      "\t}\n"
                                      "\tModel: 2000, \"Model::Quad\", \"Mesh\" {\n"
                                      "\t\tVersion: 232\n"
                                      "\t}\n"
                                      "}\n"
                                      "Connections:  {\n"
                                      "\tC: \"OO\",2000,0\n"
                                      "\tC: \"OO\",1000,2000\n"
                                      "}\n";

// Cyrillic "Komnata" and CJK "heya" (room): neither is in code page 1252.
constexpr std::string_view kCyrillic = "\xd0\x9a\xd0\xbe\xd0\xbc\xd0\xbd\xd0\xb0\xd1\x82\xd0\xb0";
constexpr std::string_view kCjk = "\xe9\x83\xa8\xe5\xb1\x8b";
} // namespace

// ---------------------------------------------------------------------------------------------
// mtllib through PathPolicy
// ---------------------------------------------------------------------------------------------

TEST_CASE("OBJ material library: a local MTL next to the OBJ or in a subfolder loads", "[scene][mtl]")
{
    Scratch scratch;
    scratch.write("rooms/room.mtl", kRealMtl);
    checkLoadedReal(SceneFileLoader::loadFromFile(scratch.write("rooms/room.obj", objWith("mtllib room.mtl\n"))));

    scratch.write("rooms/materials/sub.mtl", kRealMtl);
    checkLoadedReal(SceneFileLoader::loadFromFile(
        scratch.write("rooms/sub.obj", objWith("mtllib materials/sub.mtl\n"))));

    // A missing first name falls through to the next one of the line (tinyobjloader's order); the
    // missing one is reported.
    const auto next = SceneFileLoader::loadFromFile(scratch.write("rooms/next.obj", objWith("mtllib gone.mtl room.mtl\n")));
    REQUIRE(next.success);
    CHECK(hasMaterial(next, "NoWaveReal"));
    REQUIRE(next.warnings.size() == 1);
    CHECK(next.warnings[0]
          == "The material library of the OBJ file is not used: " + std::string(describe(PathProblem::Missing)) + ".");

    // A relative OBJ path of the caller (CLI, library) still finds its MTL next to the OBJ.
    std::error_code error;
    const auto previous = fs::current_path(error);
    fs::current_path(scratch.root, error);
    REQUIRE_FALSE(error);
    const auto relative = SceneFileLoader::loadFromFile(fs::path("rooms") / "room.obj");
    fs::current_path(previous, error);
    checkLoadedReal(relative);
}

TEST_CASE("OBJ material library: a UNC mtllib name is refused, the room loads with the default material",
          "[scene][mtl][paths]")
{
    Scratch scratch;
    // The decoy is where tinyobjloader's JoinPath sent "\\127.0.0.1\share\evil.mtl": the OBJ
    // folder + "/" + the name, which Windows reads as a local subfolder 127.0.0.1\share.
    scratch.write("rooms/127.0.0.1/nowave_p311c_none/evil.mtl", kDecoyMtl);
    scratch.write("rooms/x.mtl;/127.0.0.1/nowave_p311c_none/evil.mtl", kDecoyMtl);
    // tinyobjloader unescapes "\\" to "\" in mtllib names.
    for (const char* line : { "mtllib \\\\\\\\127.0.0.1\\\\nowave_p311c_none\\\\evil.mtl\n",
                              "mtllib //127.0.0.1/nowave_p311c_none/evil.mtl\n",
                              "mtllib x.mtl;\\\\\\\\127.0.0.1\\\\nowave_p311c_none\\\\evil.mtl\n" })
    {
        INFO(line);
        const auto result = SceneFileLoader::loadFromFile(scratch.write("rooms/room.obj", objWith(line)));
        checkRefused(result, nativePathStyle() == PathStyle::Windows || line[7] == '/' ? PathProblem::EmptyComponent
                                                                                      : PathProblem::Missing);
    }
}

TEST_CASE("OBJ material library: a '..' or absolute mtllib name is refused", "[scene][mtl][paths]")
{
    Scratch scratch;
    const auto outside = scratch.write("outside.mtl", kDecoyMtl);
    checkRefused(SceneFileLoader::loadFromFile(scratch.write("rooms/up.obj", objWith("mtllib ../outside.mtl\n"))),
                 PathProblem::DotComponent);
    checkRefused(SceneFileLoader::loadFromFile(scratch.write("rooms/dot.obj", objWith("mtllib ./../outside.mtl\n"))),
                 PathProblem::DotComponent);

    // The absolute path of a real local file: never glued to the OBJ folder, never opened.
    const auto absolute = utf8FromPath(outside);
    std::string escaped;
    for (char c : absolute)
    {
        if (c == '\\' || c == ' ')
            escaped += '\\'; // tinyobjloader's escape character (names are split at spaces)
        escaped += c;
    }
    const auto result = SceneFileLoader::loadFromFile(scratch.write("rooms/abs.obj", objWith("mtllib " + escaped + "\n")));
    checkRefused(result, nativePathStyle() == PathStyle::Windows ? PathProblem::StreamOrColon
                                                                 : PathProblem::EmptyComponent);
}

TEST_CASE("OBJ material library: a folder with ';' (Windows) or ':' (POSIX) is not split into search paths",
          "[scene][mtl][paths]")
{
    Scratch scratch;
    // tinyobjloader split its search path at ';' (Windows) or ':' (POSIX) and looked in "<scratch>/a"
    // first, so the decoy there won over the real MTL next to the OBJ.
    const std::string folder = nativePathStyle() == PathStyle::Windows ? "a;b" : "a:b";
    scratch.write("a/m.mtl", kDecoyMtl);
    scratch.write(folder + "/m.mtl", kRealMtl);
    checkLoadedReal(SceneFileLoader::loadFromFile(scratch.write(folder + "/room.obj", objWith("mtllib m.mtl\n"))));
}

TEST_CASE("OBJ material library: repeated refused names give one warning per reason", "[scene][mtl][paths]")
{
    Scratch scratch;
    std::string lines;
    for (int i = 0; i < 200; ++i)
        lines += "mtllib ../outside" + std::to_string(i) + ".mtl\n";
    lines += "mtllib //127.0.0.1/nowave_p311c_none/evil.mtl\n";
    const auto result = SceneFileLoader::loadFromFile(scratch.write("rooms/many.obj", objWith(lines)));
    REQUIRE(result.success);
    CHECK(result.warnings.size() == 2); // '..' and the empty component
}

#if defined(_WIN32)
TEST_CASE("OBJ material library: a junction in a subfolder that leads to a UNC share is refused without being followed",
          "[scene][mtl][paths]")
{
    Scratch scratch;
    scratch.write("rooms/room.mtl", kRealMtl);
    if (!test::makeJunction(scratch, scratch.path("rooms/lib"), std::wstring(test::kNtUncShare) + L"\\lib",
                            std::wstring(test::kUncShare) + L"\\lib"))
        SKIP("the file system refuses a junction with a UNC target");
    checkRefused(SceneFileLoader::loadFromFile(scratch.write("rooms/room.obj", objWith("mtllib lib/room.mtl\n"))),
                 PathProblem::LinkOutside);
}

TEST_CASE("OBJ material library: a symlinked MTL that points to a UNC path is refused", "[scene][mtl][paths]")
{
    Scratch scratch;
    const auto obj = scratch.write("rooms/room.obj", objWith("mtllib link.mtl\n")); // creates the folder first
    if (!test::makeSymlink(scratch, scratch.path("rooms/link.mtl"), std::wstring(test::kUncShare) + L"\\evil.mtl",
                           false))
        SKIP("symlinks need developer mode or the symlink privilege");
    checkRefused(SceneFileLoader::loadFromFile(obj), PathProblem::LinkOutside);
}

TEST_CASE("OBJ material library: an OBJ at a drive root finds its MTL (no doubled separator)", "[scene][mtl]")
{
    Scratch scratch;
    scratch.write("room.mtl", kRealMtl);
    scratch.write("room.obj", objWith("mtllib room.mtl\n"));
    const test::DosDevice drive(test::freeDriveLetter(), 0, scratch.root.native()); // SUBST X: <scratch>
    if (!drive.defined)
        SKIP("no free drive letter or DefineDosDevice refused");
    checkLoadedReal(SceneFileLoader::loadFromFile(drive.root(L"\\room.obj")));
}

TEST_CASE("OBJ material library: an mtllib name in the ANSI code page still finds its file", "[scene][mtl][unicode]")
{
    if (GetACP() != 1252)
        SKIP("needs the ANSI code page 1252 (this system: " << GetACP() << ")");
    Scratch scratch;
    scratch.write("rooms/R\xc3\xa4ume.mtl", kRealMtl); // file name in UTF-8: Raeume with a-umlaut
    // The OBJ text in code page 1252 (0xE4), as older exporters wrote it.
    checkLoadedReal(SceneFileLoader::loadFromFile(scratch.write("rooms/room.obj", objWith("mtllib R\xe4ume.mtl\n"))));
}
#else
TEST_CASE("OBJ material library: a symlinked MTL that points to a FIFO is refused (would block the loader)",
          "[scene][mtl][paths]")
{
    Scratch scratch;
    scratch.write("rooms/placeholder.txt", "");
    const auto fifo = scratch.path("fifo");
    REQUIRE(::mkfifo(fifo.c_str(), 0600) == 0);
    const auto link = scratch.path("rooms/link.mtl");
    REQUIRE(::symlink(fifo.c_str(), link.c_str()) == 0);
    scratch.remember(link, false);
    checkRefused(SceneFileLoader::loadFromFile(scratch.write("rooms/room.obj", objWith("mtllib link.mtl\n"))),
                 PathProblem::NotRegularFile);
}
#endif

// ---------------------------------------------------------------------------------------------
// Unicode paths of the loaders
// ---------------------------------------------------------------------------------------------

TEST_CASE("Scene loaders: an OBJ and its MTL in folders outside the ANSI code page load", "[scene][mtl][unicode]")
{
    Scratch scratch;
    const std::string folder = std::string(kCyrillic) + "/" + std::string(kCjk);
    scratch.write(folder + "/" + std::string(kCjk) + ".mtl", kRealMtl);
    const auto obj = scratch.write(folder + "/" + std::string(kCyrillic) + ".obj",
                                   objWith("mtllib " + std::string(kCjk) + ".mtl\n"));
    const auto result = SceneFileLoader::loadFromFile(obj);
    checkLoadedReal(result);
    CHECK(result.mesh->name == kCyrillic); // UTF-8, not the ANSI code page

    // Fullwidth CON: a plain file, not the console device.
    const auto fullwidth = scratch.room("\xef\xbc\xa3\xef\xbc\xaf\xef\xbc\xae.obj");
    const auto loaded = SceneFileLoader::loadFromFile(fullwidth);
    INFO(loaded.errorMessage);
    REQUIRE(loaded.success);
    CHECK(loaded.mesh->triangles.size() == 12);
    CHECK(loaded.mesh->name == "\xef\xbc\xa3\xef\xbc\xaf\xef\xbc\xae");
}

TEST_CASE("Scene loaders: an FBX in a folder outside the ANSI code page loads", "[scene][unicode]")
{
    Scratch scratch;
    const auto fbx = scratch.write(std::string(kCyrillic) + "/" + std::string(kCjk) + ".FBX", kQuadFbx);
    const auto result = SceneFileLoader::loadFromFile(fbx);
    INFO(result.errorMessage);
    REQUIRE(result.success);
    CHECK(result.mesh->triangles.size() == 2);
    CHECK(result.mesh->name == kCjk);
    CHECK(result.warnings.empty());

    // A missing file is reported with its UTF-8 name (no exception from the code page).
    const auto missing = SceneFileLoader::loadFromFile(scratch.path(std::string(kCjk) + "/gone.fbx"));
    CHECK_FALSE(missing.success);
    CHECK(missing.errorMessage.find(std::string(kCjk)) != std::string::npos);
}

TEST_CASE("Scene loaders: an FBX file with OBJ text is not parsed as OBJ", "[scene][paths]")
{
    Scratch scratch;
    scratch.write("rooms/room.mtl", kRealMtl);
    const auto result = SceneFileLoader::loadFromFile(scratch.write("rooms/room.fbx", objWith("mtllib room.mtl\n")));
    CHECK_FALSE(result.success);
}
