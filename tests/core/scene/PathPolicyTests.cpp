// PathPolicy: which paths from foreign data may be opened (F10, P3-11b; in the core since P3-11c;
// labels scene and paths).
//
// The lexical rules of both styles run on every platform. The file system cases build their links
// in a scratch folder and only create them: a link to \\127.0.0.1\nowave_p311c_none is never
// opened, the policy has to judge it from its reparse data (Windows) or readlink (POSIX). Creating
// a junction or symlink that the system refuses (no developer mode, no privilege) is a SKIP.

#include "PathTestSupport.h"

#include <nowave/scene/PathPolicy.h>

#include <catch2/catch_test_macros.hpp>

#include <initializer_list>
#include <string>

#if !defined(_WIN32)
    #include <sys/stat.h>
    #include <unistd.h>
#endif

using namespace nowave;
using nowave::test::Scratch;
namespace fs = std::filesystem;

namespace
{
/** Readable in a failed CHECK (Catch2 cannot print the enum). */
std::string name(PathProblem problem)
{
    return describe(problem);
}

struct Case
{
    const char* path; // UTF-8
    PathProblem problem;
};

void checkLexical(std::initializer_list<Case> cases, PathStyle style)
{
    for (const auto& c : cases)
    {
        INFO(c.path);
        CHECK(name(lexicalPathProblem(c.path, style)) == name(c.problem));
    }
}

std::string problemOf(const fs::path& path)
{
    return name(checkForeignFilePath(path).problem);
}
} // namespace

// ---------------------------------------------------------------------------------------------
// Lexical rules (pure, both styles on every platform)
// ---------------------------------------------------------------------------------------------

TEST_CASE("Path policy: UNC paths are rejected, with any mix of separators", "[scene][paths]")
{
    checkLexical({ { R"(\\server\share\room.obj)", PathProblem::NetworkPath },
                   { "//server/share/room.obj", PathProblem::NetworkPath },
                   { R"(\/server\share\room.obj)", PathProblem::NetworkPath },
                   { R"(/\server/share/room.obj)", PathProblem::NetworkPath },
                   { R"(\\127.0.0.1\c$\room.obj)", PathProblem::NetworkPath },
                   { R"(\\server)", PathProblem::NetworkPath } },
                 PathStyle::Windows);
}

TEST_CASE("Path policy: device and object namespace prefixes are rejected", "[scene][paths]")
{
    checkLexical({ { R"(\\?\C:\rooms\room.obj)", PathProblem::DevicePath },
                   { R"(\\?\UNC\server\share\room.obj)", PathProblem::DevicePath },
                   { R"(\\.\C:\rooms\room.obj)", PathProblem::DevicePath },
                   { R"(\\.\pipe\nowave)", PathProblem::DevicePath },
                   { "//?/C:/rooms/room.obj", PathProblem::DevicePath },
                   { R"(\/.\C:\rooms\room.obj)", PathProblem::DevicePath },
                   { R"(\??\UNC\server\share\room.obj)", PathProblem::DevicePath },
                   { R"(\??\C:\rooms\room.obj)", PathProblem::DevicePath } },
                 PathStyle::Windows);
}

TEST_CASE("Path policy: reserved device names are rejected, also with an extension or as a folder", "[scene][paths]")
{
    checkLexical({ { R"(C:\rooms\CON)", PathProblem::ReservedName },
                   { R"(C:\rooms\con.obj)", PathProblem::ReservedName },
                   { R"(C:\rooms\Prn.obj)", PathProblem::ReservedName },
                   { R"(C:\AUX\room.obj)", PathProblem::ReservedName },
                   { R"(C:\rooms\NUL.txt\room.obj)", PathProblem::ReservedName },
                   { R"(C:\rooms\nul.tar.obj)", PathProblem::ReservedName },
                   { R"(C:\rooms\COM1.obj)", PathProblem::ReservedName },
                   { R"(C:\rooms\com9)", PathProblem::ReservedName },
                   { R"(C:\rooms\COM0.fbx)", PathProblem::ReservedName },
                   { R"(C:\rooms\LPT1.obj)", PathProblem::ReservedName },
                   { R"(C:\rooms\lpt9.fbx)", PathProblem::ReservedName },
                   { "C:\\rooms\\COM\xc2\xb9.obj", PathProblem::ReservedName }, // COM + superscript one
                   { "C:\\rooms\\LPT\xc2\xb3", PathProblem::ReservedName },     // LPT + superscript three
                   { R"(C:\rooms\CON .obj)", PathProblem::ReservedName },
                   { R"(C:\rooms\CONIN$)", PathProblem::ReservedName },
                   { R"(C:\rooms\conout$.obj)", PathProblem::ReservedName },
                   // Names that only start like a device are fine.
                   { R"(C:\rooms\console.obj)", PathProblem::None },
                   { R"(C:\rooms\COM10.obj)", PathProblem::None },
                   { R"(C:\rooms\LPT.obj)", PathProblem::None },
                   { R"(C:\auxiliary\room.obj)", PathProblem::None },
                   { R"(C:\rooms\nul_room.obj)", PathProblem::None },
                   { R"(C:\rooms\.CON)", PathProblem::None },
                   // Fullwidth CON is a plain name now that nothing goes through the ANSI code page.
                   { "C:\\rooms\\\xef\xbc\xa3\xef\xbc\xaf\xef\xbc\xae.obj", PathProblem::None } },
                 PathStyle::Windows);
}

TEST_CASE("Path policy: alternate data streams (a colon after the drive) are rejected", "[scene][paths]")
{
    checkLexical({ { R"(C:\rooms\room.obj:evil)", PathProblem::StreamOrColon },
                   { R"(C:\rooms\room.obj::$DATA)", PathProblem::StreamOrColon },
                   { R"(C:\rooms\room.obj:evil:$DATA)", PathProblem::StreamOrColon },
                   { R"(C:\rooms:hidden\room.obj)", PathProblem::StreamOrColon },
                   { R"(C:\rooms\a:b.obj)", PathProblem::StreamOrColon },
                   // An absolute mtllib name glued to the OBJ folder (P3-11c).
                   { R"(C:\rooms\C:\other\room.mtl)", PathProblem::StreamOrColon } },
                 PathStyle::Windows);
}

TEST_CASE("Path policy: relative paths, '.'/'..' components and empty components are rejected", "[scene][paths]")
{
    checkLexical({ { "room.obj", PathProblem::NotAbsolute },
                   { R"(rooms\room.obj)", PathProblem::NotAbsolute },
                   { R"(.\room.obj)", PathProblem::NotAbsolute },
                   { "C:room.obj", PathProblem::NotAbsolute },
                   { R"(C:rooms\room.obj)", PathProblem::NotAbsolute },
                   { R"(\rooms\room.obj)", PathProblem::NotAbsolute },
                   { "/rooms/room.obj", PathProblem::NotAbsolute },
                   { R"(1:\rooms\room.obj)", PathProblem::NotAbsolute },
                   { R"(C:\rooms\..\room.obj)", PathProblem::DotComponent },
                   { R"(C:\rooms\.\room.obj)", PathProblem::DotComponent },
                   { R"(C:\..\Windows\room.obj)", PathProblem::DotComponent },
                   { "C:/rooms/../room.obj", PathProblem::DotComponent },
                   { R"(C:\rooms\..)", PathProblem::DotComponent },
                   { R"(C:\rooms\\room.obj)", PathProblem::EmptyComponent },
                   { R"(C:\rooms/\room.obj)", PathProblem::EmptyComponent },
                   { R"(C:\rooms\)", PathProblem::EmptyComponent },
                   { R"(C:\)", PathProblem::EmptyComponent },
                   // tinyobjloader split the MTL search folder at ';': "C:\a" and "\\server\share".
                   { R"(C:\a;\\server\share\room.obj)", PathProblem::EmptyComponent },
                   // A UNC mtllib name glued to the OBJ folder (P3-11c).
                   { R"(C:\rooms\\\server\share\room.mtl)", PathProblem::EmptyComponent } },
                 PathStyle::Windows);
}

TEST_CASE("Path policy: trailing dots or spaces, forbidden characters, empty and over-long paths are rejected",
          "[scene][paths]")
{
    checkLexical({ { R"(C:\rooms\room.obj.)", PathProblem::TrailingDotOrSpace },
                   { R"(C:\rooms\room.obj )", PathProblem::TrailingDotOrSpace },
                   { R"(C:\rooms \room.obj)", PathProblem::TrailingDotOrSpace },
                   { R"(C:\rooms.\room.obj)", PathProblem::TrailingDotOrSpace },
                   { R"(C:\rooms\ro<om.obj)", PathProblem::InvalidCharacter },
                   { R"(C:\rooms\a>b.obj)", PathProblem::InvalidCharacter },
                   { R"(C:\rooms\a"b.obj)", PathProblem::InvalidCharacter },
                   { R"(C:\rooms\a|b.obj)", PathProblem::InvalidCharacter },
                   { R"(C:\rooms\room?.obj)", PathProblem::InvalidCharacter },
                   { R"(C:\rooms\*.obj)", PathProblem::InvalidCharacter },
                   { "C:\\rooms\\a\tb.obj", PathProblem::InvalidCharacter },
                   { "C:\\rooms\\a\x01" "b.obj", PathProblem::InvalidCharacter },
                   { "", PathProblem::Empty } },
                 PathStyle::Windows);
    const auto longWindows = "C:\\" + std::string(32765, 'a'); // 32768 UTF-16 units
    CHECK(name(lexicalPathProblem(longWindows, PathStyle::Windows)) == name(PathProblem::TooLong));
    CHECK(name(lexicalPathProblem(longWindows.substr(0, longWindows.size() - 1), PathStyle::Windows))
          == name(PathProblem::None));
    const auto longPosix = "/" + std::string(4095, 'a'); // 4096 bytes
    CHECK(name(lexicalPathProblem(longPosix, PathStyle::Posix)) == name(PathProblem::TooLong));
    CHECK(name(lexicalPathProblem(longPosix.substr(0, longPosix.size() - 1), PathStyle::Posix))
          == name(PathProblem::None));
}

TEST_CASE("Path policy: local absolute Windows paths with a drive letter pass the lexical rules", "[scene][paths]")
{
    checkLexical({ { R"(C:\rooms\room.obj)", PathProblem::None },
                   { "D:/rooms/room.fbx", PathProblem::None },
                   { R"(z:\a\b\c\room.obj)", PathProblem::None },
                   { "c:\\R\xc3\xa4ume\\raum.obj", PathProblem::None }, // umlaut in a folder name
                   { R"(C:\rooms\my room (1).obj)", PathProblem::None },
                   { R"(C:\rooms\.hidden\room.obj)", PathProblem::None },
                   { R"(C:\PROGRA~1\room.obj)", PathProblem::None },
                   { R"(C:\a;b\room.mtl)", PathProblem::None } }, // ';' is a plain character
                 PathStyle::Windows);
}

TEST_CASE("Path policy: POSIX paths must be absolute without '//', '.', '..' or empty components", "[scene][paths]")
{
    checkLexical({ { "/home/user/rooms/room.obj", PathProblem::None },
                   { "/Users/a b/R\xc3\xa4ume/raum.obj", PathProblem::None },
                   { "/tmp/room:1.obj", PathProblem::None }, // a colon is a plain character here
                   { R"(/tmp/a\b.obj)", PathProblem::None }, // so is a backslash
                   { "/tmp/CON.obj", PathProblem::None },    // and device names only exist on Windows
                   { "room.obj", PathProblem::NotAbsolute },
                   { "./room.obj", PathProblem::NotAbsolute },
                   { "~/room.obj", PathProblem::NotAbsolute },
                   { R"(\\server\share\room.obj)", PathProblem::NotAbsolute },
                   { "C:/rooms/room.obj", PathProblem::NotAbsolute },
                   { "//server/share/room.obj", PathProblem::NetworkPath },
                   { "///room.obj", PathProblem::NetworkPath },
                   { "/home/../etc/room.obj", PathProblem::DotComponent },
                   { "/home/./room.obj", PathProblem::DotComponent },
                   { "/home//room.obj", PathProblem::EmptyComponent },
                   { "/home/", PathProblem::EmptyComponent },
                   { "/tmp/a\nb.obj", PathProblem::InvalidCharacter },
                   { "", PathProblem::Empty } },
                 PathStyle::Posix);
}

TEST_CASE("Path policy: UTF-8 and native paths convert without the ANSI code page", "[scene][paths]")
{
    // Cyrillic, CJK and an emoji: none of them is in code page 1252.
    const std::string utf8 = "/\xd0\x9a\xd0\xbe\xd0\xbc/\xe9\x83\xa8\xe5\xb1\x8b/\xf0\x9f\x8e\xb5.obj";
    const auto path = pathFromUtf8(utf8);
    CHECK(utf8FromPath(path) == utf8);
#if defined(_WIN32)
    CHECK(path.native() == std::wstring(L"/\u041a\u043e\u043c/\u90e8\u5c4b/\U0001F3B5.obj"));
    // An invalid byte becomes U+FFFD (never an ASCII separator); a lone surrogate the same way back.
    CHECK(pathFromUtf8("C:\\a\xff" "b").native() == std::wstring(L"C:\\a\uFFFDb"));
    CHECK(pathFromUtf8("C:\\a\xc0\xaf" "b").native() == std::wstring(L"C:\\a\uFFFD\uFFFDb")); // overlong '/'
    const std::wstring lone { L'C', L':', L'\\', static_cast<wchar_t>(0xD800), L'x' };
    CHECK(utf8FromPath(fs::path(lone)) == "C:\\\xef\xbf\xbdx");
#endif
}

// ---------------------------------------------------------------------------------------------
// File system rules (native)
// ---------------------------------------------------------------------------------------------

TEST_CASE("Path policy: an existing local file is allowed as is; a missing one, a folder or a relative path is not",
          "[scene][paths]")
{
    Scratch scratch;
    const auto room = scratch.room();
    const auto checked = checkForeignFilePath(room);
    CHECK(name(checked.problem) == name(PathProblem::None));
    CHECK(checked.path == room);

    CHECK(problemOf(scratch.path("missing.obj")) == name(PathProblem::Missing));
    CHECK(problemOf(scratch.path("no_folder/room.obj")) == name(PathProblem::Missing));
    CHECK(problemOf(scratch.root) == name(PathProblem::NotRegularFile));
    CHECK(problemOf(room / "x.obj") == name(PathProblem::NotRegularFile)); // a file used as a folder
    CHECK(problemOf(fs::path("room.obj")) == name(PathProblem::NotAbsolute));
    CHECK_FALSE(checkForeignFilePath(scratch.path("missing.obj")).allowed());
    CHECK(checkForeignFilePath(scratch.path("missing.obj")).path.empty());
}

TEST_CASE("Path policy: a name outside the ANSI code page is allowed and returned unchanged", "[scene][paths]")
{
    Scratch scratch;
    // Fullwidth CON (best fit would make it the console device) and Cyrillic/CJK folder names.
    for (const char* relative : { "\xef\xbc\xa3\xef\xbc\xaf\xef\xbc\xae.obj",
                                  "\xd0\x9a\xd0\xbe\xd0\xbc\xd0\xbd\xd0\xb0\xd1\x82\xd0\xb0/\xe9\x83\xa8\xe5\xb1\x8b.obj",
                                  "R\xc3\xa4ume/raum.obj" })
    {
        INFO(relative);
        const auto room = scratch.room(relative);
        const auto checked = checkForeignFilePath(room);
        CHECK(name(checked.problem) == name(PathProblem::None));
        CHECK(checked.path == room);
    }
}

#if defined(_WIN32)
TEST_CASE("Path policy: the file system check leaves the error mode of the thread as it was (no disk dialogs, P3-16)",
          "[scene][paths]")
{
    // The check runs with SEM_FAILCRITICALERRORS (no "insert a disk" dialog for an empty drive); that
    // cannot be provoked without such a drive, but the mode of the calling thread must be restored.
    Scratch scratch;
    const auto room = scratch.room();
    for (const DWORD before : { DWORD { 0 }, DWORD { SEM_NOOPENFILEERRORBOX }, DWORD { SEM_FAILCRITICALERRORS } })
    {
        DWORD saved = 0;
        REQUIRE(SetThreadErrorMode(before, &saved) != 0);
        const bool allowed = checkForeignFilePath(room).allowed();
        const bool refused = !checkForeignFilePath(scratch.path("missing.obj")).allowed();
        const DWORD after = GetThreadErrorMode();
        SetThreadErrorMode(saved, nullptr);
        CHECK(allowed);
        CHECK(refused);
        CHECK(after == before);
    }
}

TEST_CASE("Path policy: a junction to a local folder is followed and allowed", "[scene][paths]")
{
    Scratch scratch;
    scratch.room("real/room.obj");
    const auto real = scratch.path("real").native();
    if (!test::makeJunction(scratch, scratch.path("local"), L"\\??\\" + real, real))
        SKIP("the file system refuses to create a junction");
    const auto path = scratch.path("local/room.obj");
    const auto checked = checkForeignFilePath(path);
    CHECK(name(checked.problem) == name(PathProblem::None));
    CHECK(checked.path == path); // the path as stored, not the target
}

TEST_CASE("Path policy: a junction to a UNC target is rejected without being followed", "[scene][paths]")
{
    Scratch scratch;
    if (!test::makeJunction(scratch, scratch.path("unc"), std::wstring(test::kNtUncShare) + L"\\rooms",
                            std::wstring(test::kUncShare) + L"\\rooms"))
        SKIP("the file system refuses a junction with a UNC target");
    CHECK(problemOf(scratch.path("unc/room.obj")) == name(PathProblem::LinkOutside));
    CHECK(problemOf(scratch.path("unc")) == name(PathProblem::LinkOutside));
}

TEST_CASE("Path policy: a loop of junctions ends as too many links", "[scene][paths]")
{
    Scratch scratch;
    const auto a = scratch.path("a").native();
    const auto b = scratch.path("b").native();
    if (!test::makeJunction(scratch, scratch.path("a"), L"\\??\\" + b, b)
        || !test::makeJunction(scratch, scratch.path("b"), L"\\??\\" + a, a))
        SKIP("the file system refuses to create a junction");
    CHECK(problemOf(scratch.path("a/room.obj")) == name(PathProblem::TooManyLinks));
}

TEST_CASE("Path policy: a file symlink to a UNC path is rejected without being followed", "[scene][paths]")
{
    Scratch scratch;
    if (!test::makeSymlink(scratch, scratch.path("evil.obj"), std::wstring(test::kUncShare) + L"\\room.obj", false))
        SKIP("symlinks need developer mode or the symlink privilege");
    CHECK(problemOf(scratch.path("evil.obj")) == name(PathProblem::LinkOutside));
}

TEST_CASE("Path policy: a folder symlink to a UNC share is rejected without being followed", "[scene][paths]")
{
    Scratch scratch;
    if (!test::makeSymlink(scratch, scratch.path("share"), test::kUncShare, true))
        SKIP("symlinks need developer mode or the symlink privilege");
    CHECK(problemOf(scratch.path("share/room.obj")) == name(PathProblem::LinkOutside));
}

TEST_CASE("Path policy: a relative symlink to a local file is followed and allowed", "[scene][paths]")
{
    Scratch scratch;
    scratch.room("real/room.obj");
    if (!test::makeSymlink(scratch, scratch.path("near.obj"), L"real\\room.obj", false))
        SKIP("symlinks need developer mode or the symlink privilege");
    CHECK(problemOf(scratch.path("near.obj")) == name(PathProblem::None));
}

TEST_CASE("Path policy: a drive letter mapped to the SMB redirector is a network drive, judged without opening it",
          "[scene][paths]")
{
    const auto letter = test::freeDriveLetter();
    // The form of "net use" mappings; nothing is connected, the policy only reads the DOS device.
    const test::DosDevice drive(letter, DDD_RAW_TARGET_PATH,
                                std::wstring(L"\\Device\\LanmanRedirector\\;") + letter
                                    + L":0000000000000000\\127.0.0.1\\nowave_p311c_none");
    if (!drive.defined)
        SKIP("no free drive letter or DefineDosDevice refused");
    CHECK(problemOf(drive.root(L"\\rooms\\room.obj")) == name(PathProblem::NetworkDrive));
}

TEST_CASE("Path policy: a SUBST drive is followed: to a UNC path it is a network drive, to a local folder it is allowed",
          "[scene][paths]")
{
    Scratch scratch;
    scratch.room();
    {
        const test::DosDevice drive(test::freeDriveLetter(), 0, test::kUncShare);
        if (!drive.defined)
            SKIP("no free drive letter or DefineDosDevice refused");
        CHECK(problemOf(drive.root(L"\\room.obj")) == name(PathProblem::NetworkDrive));
    }
    {
        const test::DosDevice drive(test::freeDriveLetter(), 0, scratch.root.native());
        if (!drive.defined)
            SKIP("no free drive letter or DefineDosDevice refused");
        CHECK(problemOf(drive.root(L"\\room.obj")) == name(PathProblem::None));
    }
}
#else
TEST_CASE("Path policy: POSIX symlinks are followed and checked; loops, FIFOs and devices are rejected",
          "[scene][paths]")
{
    Scratch scratch;
    scratch.room("real/room.obj");
    const auto link = [&scratch](const char* target, const char* at)
    {
        const auto file = scratch.path(at);
        REQUIRE(::symlink(target, file.c_str()) == 0);
        scratch.remember(file, false);
    };
    link("real/room.obj", "near.obj");
    CHECK(problemOf(scratch.path("near.obj")) == name(PathProblem::None));
    link("b", "a");
    link("a", "b");
    CHECK(problemOf(scratch.path("a/room.obj")) == name(PathProblem::TooManyLinks));
    link("/dev/null", "null.obj");
    CHECK(problemOf(scratch.path("null.obj")) == name(PathProblem::NotRegularFile));
    const auto fifo = scratch.path("fifo.obj");
    REQUIRE(::mkfifo(fifo.c_str(), 0600) == 0);
    CHECK(problemOf(fifo) == name(PathProblem::NotRegularFile));
}
#endif
