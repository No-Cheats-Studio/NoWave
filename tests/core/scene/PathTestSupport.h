// Helpers of the path tests (PathPolicyTests.cpp, ObjMaterialLibraryTests.cpp): a scratch folder
// that removes its links as links, and the Windows links and DOS devices the tests create. Nothing
// here opens a link target: a link to \\127.0.0.1\nowave_p311c_none is only written, never followed.
#pragma once

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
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
    #include <winioctl.h>
#else
    #include <unistd.h>
#endif

namespace nowave::test
{
namespace fs = std::filesystem;

// A 4 x 3 x 5 m box, faces inwards.
inline constexpr const char* kBoxObj = "v -2 0 -2.5\nv 2 0 -2.5\nv 2 0 2.5\nv -2 0 2.5\n"
                                       "v -2 3 -2.5\nv 2 3 -2.5\nv 2 3 2.5\nv -2 3 2.5\n"
                                       "f 1 2 3\nf 1 3 4\nf 5 7 6\nf 5 8 7\nf 1 5 6\nf 1 6 2\n"
                                       "f 2 6 7\nf 2 7 3\nf 3 7 8\nf 3 8 4\nf 4 8 5\nf 4 5 1\n";

/** A native path from UTF-8 (the tests write non-ASCII names as UTF-8 escapes). */
inline fs::path u8path(std::string_view utf8)
{
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

inline void writeFile(const fs::path& path, std::string_view text)
{
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.good());
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    REQUIRE(out.good());
}

/** A scratch folder; links made in it are removed as links before the folder is deleted. */
class Scratch
{
public:
    Scratch()
    {
        static std::atomic<unsigned> counter { 0 };
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root = fs::temp_directory_path() / ("nowave_p311c_" + std::to_string(stamp) + "_" + std::to_string(counter++));
        REQUIRE(fs::create_directories(root));
    }
    ~Scratch()
    {
        for (auto it = links.rbegin(); it != links.rend(); ++it)
        {
#if defined(_WIN32)
            if (it->second)
                RemoveDirectoryW(it->first.c_str()); // the junction or folder link, not its target
            else
                DeleteFileW(it->first.c_str());
#else
            ::unlink(it->first.c_str());
#endif
        }
        std::error_code error;
        fs::remove_all(root, error);
    }
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;

    /** `relative` is UTF-8 with '/' separators. */
    fs::path path(std::string_view relative) const { return (root / u8path(relative)).make_preferred(); }
    fs::path write(std::string_view relative, std::string_view text) const
    {
        const auto file = path(relative);
        writeFile(file, text);
        return file;
    }
    fs::path room(std::string_view relative = "room.obj") const { return write(relative, kBoxObj); }
    void remember(const fs::path& link, bool folder) { links.emplace_back(link, folder); }

    fs::path root;

private:
    std::vector<std::pair<fs::path, bool>> links;
};

#if defined(_WIN32)
/** Makes `link` (a new folder) a junction to the NT path `target`; false if the system refuses. */
inline bool makeJunction(Scratch& scratch, const fs::path& link, const std::wstring& target, const std::wstring& print)
{
    if (CreateDirectoryW(link.c_str(), nullptr) == 0)
        return false;
    scratch.remember(link, true);
    const HANDLE handle = CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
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
inline bool makeSymlink(Scratch& scratch, const fs::path& link, const std::wstring& target, bool folder)
{
    const DWORD flags = SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE | (folder ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0);
    if (CreateSymbolicLinkW(link.c_str(), target.c_str(), flags) == 0)
        return false;
    scratch.remember(link, folder);
    return true;
}

/** A drive letter without any DOS device (from Z: down). */
inline wchar_t freeDriveLetter()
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

    fs::path root(const wchar_t* rest) const { return fs::path(std::wstring(device) + rest); }

    bool defined = false;
    wchar_t device[3];
};

inline const wchar_t* const kUncShare = L"\\\\127.0.0.1\\nowave_p311c_none";
inline const wchar_t* const kNtUncShare = L"\\??\\UNC\\127.0.0.1\\nowave_p311c_none";
#endif
} // namespace nowave::test
