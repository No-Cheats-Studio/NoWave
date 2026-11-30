// Path policy for room files from foreign states (F10, P3-11b; labels state and paths).
//
// The lexical rules of both styles run on every platform. The file system cases build their links
// in a scratch folder and only create them: a link to \\127.0.0.1\nowave_p311b_none is never
// opened, the policy has to judge it from its reparse data (Windows) or readlink (POSIX). Creating
// a junction or symlink that the system refuses (no developer mode, no privilege) is a SKIP.

#include "PluginProcessor.h"
#include "PluginTestSupport.h"
#include "state/PathPolicy.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <string>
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
    #include <winioctl.h>
#else
    #include <sys/stat.h>
    #include <unistd.h>
#endif

namespace
{
using nowave::state::checkForeignFilePath;
using nowave::state::lexicalPathProblem;
using nowave::state::PathProblem;
using nowave::state::PathStyle;
using Catch::Approx;

// A 4 x 3 x 5 m box, faces inwards.
constexpr const char* kBoxObj = "v -2 0 -2.5\nv 2 0 -2.5\nv 2 0 2.5\nv -2 0 2.5\n"
                                "v -2 3 -2.5\nv 2 3 -2.5\nv 2 3 2.5\nv -2 3 2.5\n"
                                "f 1 2 3\nf 1 3 4\nf 5 7 6\nf 5 8 7\nf 1 5 6\nf 1 6 2\n"
                                "f 2 6 7\nf 2 7 3\nf 3 7 8\nf 3 8 4\nf 4 8 5\nf 4 5 1\n";

/** Readable in a failed CHECK (Catch2 cannot print the enum). */
std::string name(PathProblem problem)
{
    return nowave::state::describe(problem);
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
        CHECK(name(lexicalPathProblem(juce::String::fromUTF8(c.path), style)) == name(c.problem));
    }
}

/** A scratch folder; links made in it are removed as links before the folder is deleted. */
class Scratch
{
public:
    Scratch()
        : root(juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("nowave_p311b", "", false))
    {
        REQUIRE(root.createDirectory().wasOk());
    }
    ~Scratch()
    {
        for (auto it = links.rbegin(); it != links.rend(); ++it)
        {
#if defined(_WIN32)
            const auto path = it->first.getFullPathName();
            if (it->second)
                RemoveDirectoryW(path.toWideCharPointer()); // the junction or folder link, not its target
            else
                DeleteFileW(path.toWideCharPointer());
#else
            ::unlink(it->first.getFullPathName().toRawUTF8());
#endif
        }
        root.deleteRecursively(false);
    }
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;

    juce::File file(const juce::String& relative) const { return root.getChildFile(relative); }
    juce::String path(const juce::String& relative) const { return file(relative).getFullPathName(); }
    juce::File room(const juce::String& relative = "room.obj") const
    {
        const auto f = file(relative);
        REQUIRE(f.getParentDirectory().createDirectory().wasOk());
        REQUIRE(f.replaceWithText(kBoxObj));
        return f;
    }
    void remember(const juce::File& link, bool folder) { links.emplace_back(link, folder); }

    const juce::File root;

private:
    std::vector<std::pair<juce::File, bool>> links;
};

std::filesystem::path nativePath(const juce::String& path)
{
#if defined(_WIN32)
    return std::filesystem::path(path.toWideCharPointer());
#else
    return std::filesystem::path(path.toStdString());
#endif
}

/** Collects the log lines while it lives (declare it before the processor, so it outlives it). */
class LogCapture : public juce::Logger
{
public:
    LogCapture() : previous(juce::Logger::getCurrentLogger()) { juce::Logger::setCurrentLogger(this); }
    ~LogCapture() override { juce::Logger::setCurrentLogger(previous); }
    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;

    juce::String text() const
    {
        const juce::ScopedLock lock(section);
        return lines.joinIntoString("\n");
    }

protected:
    void logMessage(const juce::String& message) override
    {
        const juce::ScopedLock lock(section);
        lines.add(message);
    }

private:
    juce::Logger* previous;
    juce::CriticalSection section;
    juce::StringArray lines;
};

/** A state written by another processor: gain -20 dB, dry/wet 35 %, a file room with `identifier`. */
juce::MemoryBlock foreignState(const juce::String& identifier)
{
    NoWaveAudioProcessor other;
    nowave::plugintest::setParameter(other, nowave::ParamIDs::gain, -20.0f);
    nowave::plugintest::setParameter(other, nowave::ParamIDs::dryWet, 35.0f);
    other.setRoomMesh(nullptr, "file", identifier); // the writer stores any identifier
    juce::MemoryBlock block;
    other.getStateInformation(block);
    return block;
}

float valueOf(NoWaveAudioProcessor& processor, const char* id)
{
    return processor.getAPVTS().getRawParameterValue(id)->load();
}

juce::String stateProperty(NoWaveAudioProcessor& processor, const char* property)
{
    return processor.getAPVTS().state.getProperty(property).toString();
}

#if defined(_WIN32)
std::wstring wide(const juce::String& text)
{
    return text.toWideCharPointer();
}

/** Makes `link` (a new folder) a junction to the NT path `target`; false if the system refuses. */
bool makeJunction(Scratch& scratch, const juce::File& link, const std::wstring& target, const std::wstring& print)
{
    const auto path = wide(link.getFullPathName());
    if (CreateDirectoryW(path.c_str(), nullptr) == 0)
        return false;
    scratch.remember(link, true);
    const HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    // REPARSE_DATA_BUFFER, mount point: tag, data length, reserved, substitute offset/length,
    // print offset/length, then substitute name, NUL, print name, NUL.
    const auto substituteBytes = static_cast<std::uint16_t>(target.size() * sizeof(wchar_t));
    const auto printBytes = static_cast<std::uint16_t>(print.size() * sizeof(wchar_t));
    const auto dataLength = static_cast<std::uint16_t>(8 + substituteBytes + 2 + printBytes + 2);
    std::vector<unsigned char> buffer(8 + dataLength, 0);
    const std::uint32_t tag = IO_REPARSE_TAG_MOUNT_POINT;
    const std::uint16_t fields[4] = { 0, substituteBytes, static_cast<std::uint16_t>(substituteBytes + 2), printBytes };
    std::memcpy(buffer.data(), &tag, 4);
    std::memcpy(buffer.data() + 4, &dataLength, 2);
    std::memcpy(buffer.data() + 8, fields, sizeof(fields));
    std::memcpy(buffer.data() + 16, target.data(), substituteBytes);
    std::memcpy(buffer.data() + 16 + substituteBytes + 2, print.data(), printBytes);
    DWORD bytes = 0;
    const BOOL ok = DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, buffer.data(), static_cast<DWORD>(buffer.size()),
                                    nullptr, 0, &bytes, nullptr);
    CloseHandle(handle);
    return ok != 0;
}

/** A symlink (without opening the target); false if the system refuses (no developer mode). */
bool makeSymlink(Scratch& scratch, const juce::File& link, const std::wstring& target, bool folder)
{
    const DWORD flags = SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE | (folder ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0);
    if (CreateSymbolicLinkW(wide(link.getFullPathName()).c_str(), target.c_str(), flags) == 0)
        return false;
    scratch.remember(link, folder);
    return true;
}

/** A drive letter without any DOS device (from Z: down). */
wchar_t freeDriveLetter()
{
    const DWORD used = GetLogicalDrives();
    for (wchar_t letter = L'Z'; letter >= L'H'; --letter)
    {
        const wchar_t device[3] = { letter, L':', L'\0' };
        wchar_t target[512] {};
        if ((used & (1u << (letter - L'A'))) == 0 && QueryDosDeviceW(device, target, 512) == 0)
            return letter;
    }
    return 0;
}

/** A DOS device (drive letter) of this logon session for the lifetime of the object. */
class DosDevice
{
public:
    DosDevice(wchar_t letter, DWORD flags, const std::wstring& target) : device { letter, L':', L'\0' }
    {
        defined = letter != 0 && DefineDosDeviceW(flags, device, target.c_str()) != 0;
    }
    ~DosDevice()
    {
        if (defined)
            DefineDosDeviceW(DDD_REMOVE_DEFINITION, device, nullptr); // the newest definition: this one
    }
    DosDevice(const DosDevice&) = delete;
    DosDevice& operator=(const DosDevice&) = delete;

    bool defined = false;
    wchar_t device[3];
};

const wchar_t* const kUncShare = L"\\\\127.0.0.1\\nowave_p311b_none";
const wchar_t* const kNtUncShare = L"\\??\\UNC\\127.0.0.1\\nowave_p311b_none";
#endif
} // namespace

// ---------------------------------------------------------------------------------------------
// Lexical rules (pure, both styles on every platform)
// ---------------------------------------------------------------------------------------------

TEST_CASE("Path policy: UNC paths are rejected, with any mix of separators", "[plugin][state][paths]")
{
    checkLexical({ { R"(\\server\share\room.obj)", PathProblem::NetworkPath },
                   { "//server/share/room.obj", PathProblem::NetworkPath },
                   { R"(\/server\share\room.obj)", PathProblem::NetworkPath },
                   { R"(/\server/share/room.obj)", PathProblem::NetworkPath },
                   { R"(\\127.0.0.1\c$\room.obj)", PathProblem::NetworkPath },
                   { R"(\\server)", PathProblem::NetworkPath } },
                 PathStyle::Windows);
}

TEST_CASE("Path policy: device and object namespace prefixes are rejected", "[plugin][state][paths]")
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

TEST_CASE("Path policy: reserved device names are rejected, also with an extension or as a folder",
          "[plugin][state][paths]")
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
                   { R"(C:\rooms\.CON)", PathProblem::None } },
                 PathStyle::Windows);
}

TEST_CASE("Path policy: alternate data streams (a colon after the drive) are rejected", "[plugin][state][paths]")
{
    checkLexical({ { R"(C:\rooms\room.obj:evil)", PathProblem::StreamOrColon },
                   { R"(C:\rooms\room.obj::$DATA)", PathProblem::StreamOrColon },
                   { R"(C:\rooms\room.obj:evil:$DATA)", PathProblem::StreamOrColon },
                   { R"(C:\rooms:hidden\room.obj)", PathProblem::StreamOrColon },
                   { R"(C:\rooms\a:b.obj)", PathProblem::StreamOrColon } },
                 PathStyle::Windows);
}

TEST_CASE("Path policy: relative paths, '.'/'..' components and empty components are rejected",
          "[plugin][state][paths]")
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
                   // tinyobjloader splits the MTL search folder at ';': "C:\a" and "\\server\share".
                   { R"(C:\a;\\server\share\room.obj)", PathProblem::EmptyComponent } },
                 PathStyle::Windows);
}

TEST_CASE("Path policy: trailing dots or spaces, forbidden characters, empty and over-long paths are rejected",
          "[plugin][state][paths]")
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
    const auto longWindows = "C:\\" + juce::String::repeatedString("a", 32765); // 32768 UTF-16 units
    CHECK(name(lexicalPathProblem(longWindows, PathStyle::Windows)) == name(PathProblem::TooLong));
    CHECK(name(lexicalPathProblem(longWindows.dropLastCharacters(1), PathStyle::Windows)) == name(PathProblem::None));
    const auto longPosix = "/" + juce::String::repeatedString("a", 4095); // 4096 bytes
    CHECK(name(lexicalPathProblem(longPosix, PathStyle::Posix)) == name(PathProblem::TooLong));
    CHECK(name(lexicalPathProblem(longPosix.dropLastCharacters(1), PathStyle::Posix)) == name(PathProblem::None));
}

TEST_CASE("Path policy: local absolute Windows paths with a drive letter pass the lexical rules",
          "[plugin][state][paths]")
{
    checkLexical({ { R"(C:\rooms\room.obj)", PathProblem::None },
                   { "D:/rooms/room.fbx", PathProblem::None },
                   { R"(z:\a\b\c\room.obj)", PathProblem::None },
                   { "c:\\R\xc3\xa4ume\\raum.obj", PathProblem::None }, // umlaut in a folder name
                   { R"(C:\rooms\my room (1).obj)", PathProblem::None },
                   { R"(C:\rooms\.hidden\room.obj)", PathProblem::None },
                   { R"(C:\PROGRA~1\room.obj)", PathProblem::None } },
                 PathStyle::Windows);
}

TEST_CASE("Path policy: POSIX paths must be absolute without '//', '.', '..' or empty components",
          "[plugin][state][paths]")
{
    checkLexical({ { "/home/user/rooms/room.obj", PathProblem::None },
                   { "/Users/a b/R\xc3\xa4ume/raum.obj", PathProblem::None },
                   { "/tmp/room:1.obj", PathProblem::None },  // a colon is a plain character here
                   { R"(/tmp/a\b.obj)", PathProblem::None },  // so is a backslash
                   { "/tmp/CON.obj", PathProblem::None },     // and device names only exist on Windows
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

// ---------------------------------------------------------------------------------------------
// File system rules (native)
// ---------------------------------------------------------------------------------------------

TEST_CASE("Path policy: an existing local file is allowed as is; a missing one, a folder or a relative path is not",
          "[plugin][state][paths]")
{
    Scratch scratch;
    const auto room = scratch.room();
    const auto checked = checkForeignFilePath(room.getFullPathName());
    CHECK(name(checked.problem) == name(PathProblem::None));
    CHECK(checked.path == nativePath(room.getFullPathName()));

    CHECK(name(checkForeignFilePath(scratch.path("missing.obj")).problem) == name(PathProblem::Missing));
    CHECK(name(checkForeignFilePath(scratch.path("no_folder/room.obj")).problem) == name(PathProblem::Missing));
    CHECK(name(checkForeignFilePath(scratch.root.getFullPathName()).problem) == name(PathProblem::NotRegularFile));
    CHECK(name(checkForeignFilePath(room.getFullPathName() + juce::File::getSeparatorString() + "x.obj").problem)
          == name(PathProblem::NotRegularFile)); // a file used as a folder
    CHECK(name(checkForeignFilePath("room.obj").problem) == name(PathProblem::NotAbsolute));
    CHECK_FALSE(checkForeignFilePath(scratch.path("missing.obj")).allowed());
    CHECK(checkForeignFilePath(scratch.path("missing.obj")).path.empty());
}

#if defined(_WIN32)
TEST_CASE("Path policy: a name that the narrow code page would change is rejected (no best-fit CON)",
          "[plugin][state][paths]")
{
    Scratch scratch;
    // Fullwidth "CON": with best-fit mapping the loaders' narrow path would open the console device.
    const auto fullwidth = scratch.path(juce::String::fromUTF8("\xef\xbc\xa3\xef\xbc\xaf\xef\xbc\xae.obj"));
    const bool utf8 = GetACP() == CP_UTF8;
    const auto problem = checkForeignFilePath(fullwidth).problem;
    INFO("ANSI code page " << GetACP());
    CHECK((utf8 ? problem == PathProblem::Missing : problem == PathProblem::NarrowEncoding));

    // An umlaut folder is fine wherever the code page has the letter (1252 or UTF-8).
    if (GetACP() == 1252 || utf8)
    {
        const auto room = scratch.room(juce::String::fromUTF8("R\xc3\xa4ume/raum.obj"));
        CHECK(name(checkForeignFilePath(room.getFullPathName()).problem) == name(PathProblem::None));
    }
}

TEST_CASE("Path policy: a junction to a local folder is followed and allowed", "[plugin][state][paths]")
{
    Scratch scratch;
    scratch.room("real/room.obj");
    const auto real = wide(scratch.path("real"));
    if (!makeJunction(scratch, scratch.file("local"), L"\\??\\" + real, real))
        SKIP("the file system refuses to create a junction");
    const auto path = scratch.path("local/room.obj");
    const auto checked = checkForeignFilePath(path);
    CHECK(name(checked.problem) == name(PathProblem::None));
    CHECK(checked.path == nativePath(path)); // the path as stored, not the target
}

TEST_CASE("Path policy: a junction to a UNC target is rejected without being followed", "[plugin][state][paths]")
{
    Scratch scratch;
    if (!makeJunction(scratch, scratch.file("unc"), std::wstring(kNtUncShare) + L"\\rooms",
                      std::wstring(kUncShare) + L"\\rooms"))
        SKIP("the file system refuses a junction with a UNC target");
    CHECK(name(checkForeignFilePath(scratch.path("unc/room.obj")).problem) == name(PathProblem::LinkOutside));
    CHECK(name(checkForeignFilePath(scratch.path("unc")).problem) == name(PathProblem::LinkOutside));
}

TEST_CASE("Path policy: a loop of junctions ends as too many links", "[plugin][state][paths]")
{
    Scratch scratch;
    const auto a = wide(scratch.path("a"));
    const auto b = wide(scratch.path("b"));
    if (!makeJunction(scratch, scratch.file("a"), L"\\??\\" + b, b)
        || !makeJunction(scratch, scratch.file("b"), L"\\??\\" + a, a))
        SKIP("the file system refuses to create a junction");
    CHECK(name(checkForeignFilePath(scratch.path("a/room.obj")).problem) == name(PathProblem::TooManyLinks));
}

TEST_CASE("Path policy: a file symlink to a UNC path is rejected without being followed", "[plugin][state][paths]")
{
    Scratch scratch;
    if (!makeSymlink(scratch, scratch.file("evil.obj"), std::wstring(kUncShare) + L"\\room.obj", false))
        SKIP("symlinks need developer mode or the symlink privilege");
    CHECK(name(checkForeignFilePath(scratch.path("evil.obj")).problem) == name(PathProblem::LinkOutside));
}

TEST_CASE("Path policy: a folder symlink to a UNC share is rejected without being followed", "[plugin][state][paths]")
{
    Scratch scratch;
    if (!makeSymlink(scratch, scratch.file("share"), kUncShare, true))
        SKIP("symlinks need developer mode or the symlink privilege");
    CHECK(name(checkForeignFilePath(scratch.path("share/room.obj")).problem) == name(PathProblem::LinkOutside));
}

TEST_CASE("Path policy: a relative symlink to a local file is followed and allowed", "[plugin][state][paths]")
{
    Scratch scratch;
    scratch.room("real/room.obj");
    if (!makeSymlink(scratch, scratch.file("near.obj"), L"real\\room.obj", false))
        SKIP("symlinks need developer mode or the symlink privilege");
    CHECK(name(checkForeignFilePath(scratch.path("near.obj")).problem) == name(PathProblem::None));
}

TEST_CASE("Path policy: a drive letter mapped to the SMB redirector is a network drive, judged without opening it",
          "[plugin][state][paths]")
{
    const auto letter = freeDriveLetter();
    // The form of "net use" mappings; nothing is connected, the policy only reads the DOS device.
    const DosDevice drive(letter, DDD_RAW_TARGET_PATH,
                          std::wstring(L"\\Device\\LanmanRedirector\\;") + letter + L":0000000000000000\\127.0.0.1\\nowave_p311b_none");
    if (!drive.defined)
        SKIP("no free drive letter or DefineDosDevice refused");
    const auto path = juce::String::charToString(static_cast<juce::juce_wchar>(letter)) + ":\\rooms\\room.obj";
    CHECK(name(checkForeignFilePath(path).problem) == name(PathProblem::NetworkDrive));
}

TEST_CASE("Path policy: a SUBST drive is followed: to a UNC path it is a network drive, to a local folder it is allowed",
          "[plugin][state][paths]")
{
    Scratch scratch;
    scratch.room();
    {
        const auto letter = freeDriveLetter();
        const DosDevice drive(letter, 0, kUncShare);
        if (!drive.defined)
            SKIP("no free drive letter or DefineDosDevice refused");
        const auto path = juce::String::charToString(static_cast<juce::juce_wchar>(letter)) + ":\\room.obj";
        CHECK(name(checkForeignFilePath(path).problem) == name(PathProblem::NetworkDrive));
    }
    {
        const auto letter = freeDriveLetter();
        const DosDevice drive(letter, 0, wide(scratch.root.getFullPathName()));
        if (!drive.defined)
            SKIP("no free drive letter or DefineDosDevice refused");
        const auto path = juce::String::charToString(static_cast<juce::juce_wchar>(letter)) + ":\\room.obj";
        CHECK(name(checkForeignFilePath(path).problem) == name(PathProblem::None));
    }
}
#else
TEST_CASE("Path policy: POSIX symlinks are followed and checked; loops, FIFOs and devices are rejected",
          "[plugin][state][paths]")
{
    Scratch scratch;
    scratch.room("real/room.obj");
    const auto link = [&scratch](const char* target, const char* at)
    {
        const auto file = scratch.file(at);
        REQUIRE(::symlink(target, file.getFullPathName().toRawUTF8()) == 0);
        scratch.remember(file, false);
    };
    link("real/room.obj", "near.obj");
    CHECK(name(checkForeignFilePath(scratch.path("near.obj")).problem) == name(PathProblem::None));
    link("b", "a");
    link("a", "b");
    CHECK(name(checkForeignFilePath(scratch.path("a/room.obj")).problem) == name(PathProblem::TooManyLinks));
    link("/dev/null", "null.obj");
    CHECK(name(checkForeignFilePath(scratch.path("null.obj")).problem) == name(PathProblem::NotRegularFile));
    const auto fifo = scratch.file("fifo.obj");
    REQUIRE(::mkfifo(fifo.getFullPathName().toRawUTF8(), 0600) == 0);
    CHECK(name(checkForeignFilePath(fifo.getFullPathName()).problem) == name(PathProblem::NotRegularFile));
}
#endif

// ---------------------------------------------------------------------------------------------
// End to end: the processor with a foreign state
// ---------------------------------------------------------------------------------------------

TEST_CASE("Path policy: a foreign state with a UNC, device or traversal room path loads its parameters, no room "
          "and logs no path",
          "[plugin][state][paths]")
{
    Scratch scratch;
    const auto room = scratch.room();
    REQUIRE(scratch.file("sub").createDirectory().wasOk());
    const auto separator = juce::File::getSeparatorString();
    std::vector<juce::String> hostile { juce::String(R"(\\127.0.0.1\nowave_p311b_none\room.obj)"),
                                        scratch.root.getFullPathName() + separator + "sub" + separator + ".."
                                            + separator + "room.obj" };
#if defined(_WIN32)
    // Both resolve to the real file, so a processor without the policy would load the room.
    hostile.push_back("\\\\?\\" + room.getFullPathName());
    hostile.push_back("\\\\.\\" + room.getFullPathName());
    hostile.push_back(juce::String(R"(\\?\UNC\127.0.0.1\nowave_p311b_none\room.obj)"));
#endif
    for (const auto& identifier : hostile)
    {
        INFO(identifier);
        const auto blob = foreignState(identifier);
        const LogCapture log;
        NoWaveAudioProcessor restored;
        restored.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
        CHECK(restored.getRoomMesh() == nullptr);
        CHECK(valueOf(restored, nowave::ParamIDs::gain) == Approx(-20.0f));
        CHECK(valueOf(restored, nowave::ParamIDs::dryWet) == Approx(35.0f));
        // The state is otherwise taken over as it is (like a missing file).
        CHECK(stateProperty(restored, nowave::StateProps::roomSourceType) == "file");
        CHECK(stateProperty(restored, nowave::StateProps::roomIdentifier) == identifier);
        const auto text = log.text();
        INFO(text);
        CHECK(text.contains("The room file of the state is not loaded"));
        CHECK_FALSE(text.contains("nowave_p311b")); // neither the share nor the scratch folder
        CHECK_FALSE(text.contains("room.obj"));
    }

    // The same file by its plain local path still loads.
    NoWaveAudioProcessor restored;
    const auto blob = foreignState(room.getFullPathName());
    restored.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
    REQUIRE(restored.getRoomMesh() != nullptr);
    CHECK(valueOf(restored, nowave::ParamIDs::gain) == Approx(-20.0f));
}
