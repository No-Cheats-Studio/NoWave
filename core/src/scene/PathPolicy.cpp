#include <nowave/scene/PathPolicy.h>

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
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
    #include <cerrno>
    #include <fstream>
    #include <sstream>
    #include <sys/stat.h>
    #include <unistd.h>
    #if defined(__APPLE__)
        #include <sys/mount.h>
        #include <sys/param.h>
    #endif
#endif

namespace nowave
{
namespace
{
constexpr std::size_t kMaxWindowsPathUnits = 32767; // UTF-16 units of a \\?\ path (Win32 limit)
constexpr std::size_t kMaxPosixPathBytes = 4095;    // PATH_MAX without the NUL on Linux and macOS

template <typename Char>
std::uint32_t code(Char c) noexcept
{
    return static_cast<std::uint32_t>(static_cast<std::make_unsigned_t<Char>>(c));
}

bool isSeparator(std::uint32_t c, PathStyle style) noexcept
{
    return c == U'/' || (style == PathStyle::Windows && c == U'\\');
}

bool isAsciiLetter(std::uint32_t c) noexcept
{
    return (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z');
}

std::uint32_t asciiUpper(std::uint32_t c) noexcept
{
    return c >= U'a' && c <= U'z' ? c - U'a' + U'A' : c;
}

/** Device names Windows resolves in every folder, also as "CON.txt" or "con .obj". */
bool isReservedWindowsName(const std::u32string& component)
{
    // The part before the first dot without trailing spaces decides (RtlIsDosDeviceName_U).
    std::u32string base = component.substr(0, component.find(U'.'));
    while (!base.empty() && base.back() == U' ')
        base.pop_back();
    for (auto& c : base)
        c = static_cast<char32_t>(asciiUpper(c));
    for (const std::u32string_view name : { U"CON", U"PRN", U"AUX", U"NUL", U"CONIN$", U"CONOUT$" })
        if (base == name)
            return true;
    if (base.size() == 4 && (base.compare(0, 3, U"COM") == 0 || base.compare(0, 3, U"LPT") == 0))
    {
        const char32_t digit = base[3];
        return (digit >= U'0' && digit <= U'9') || digit == U'\u00B9' || digit == U'\u00B2' || digit == U'\u00B3';
    }
    return false;
}

/**
 * The lexical rules on code points (Windows, from UTF-16) or bytes (POSIX, UTF-8). All rules look
 * at ASCII characters only, so the POSIX check never depends on how invalid UTF-8 is decoded.
 */
template <typename Text>
PathProblem lexicalProblem(const Text& s, PathStyle style)
{
    if (s.empty())
        return PathProblem::Empty;
    const bool windows = style == PathStyle::Windows;
    std::size_t units = 0;
    for (const auto c : s)
    {
        if (code(c) < 0x20u)
            return PathProblem::InvalidCharacter;
        units += windows && code(c) > 0xFFFFu ? 2 : 1;
    }
    if (units > (windows ? kMaxWindowsPathUnits : kMaxPosixPathBytes))
        return PathProblem::TooLong;

    const auto separatorAt = [&](std::size_t i) { return i < s.size() && isSeparator(code(s[i]), style); };
    std::size_t start = 0;
    if (windows)
    {
        if (separatorAt(0) && separatorAt(1))
        {
            // \\?\ and \\.\ (also //?/ and mixed): device namespace; anything else is \\server.
            const bool device = s.size() > 2 && (code(s[2]) == U'?' || code(s[2]) == U'.')
                                && (s.size() == 3 || separatorAt(3));
            return device ? PathProblem::DevicePath : PathProblem::NetworkPath;
        }
        // \??\ reaches the NT object namespace unchanged (\??\UNC\server\share is a UNC path).
        if (separatorAt(0) && s.size() >= 4 && code(s[1]) == U'?' && code(s[2]) == U'?' && separatorAt(3))
            return PathProblem::DevicePath;
        if (!(s.size() >= 3 && isAsciiLetter(code(s[0])) && code(s[1]) == U':' && separatorAt(2)))
            return PathProblem::NotAbsolute; // relative, C:relative or \root-relative
        start = 3;
    }
    else
    {
        if (!separatorAt(0))
            return PathProblem::NotAbsolute;
        if (separatorAt(1))
            return PathProblem::NetworkPath; // POSIX leaves a leading // to the implementation
        start = 1;
    }

    for (;;)
    {
        std::size_t end = start;
        while (end < s.size() && !isSeparator(code(s[end]), style))
            ++end;
        const auto length = end - start;
        if (length == 0)
            return PathProblem::EmptyComponent;
        if ((length == 1 && code(s[start]) == U'.')
            || (length == 2 && code(s[start]) == U'.' && code(s[start + 1]) == U'.'))
            return PathProblem::DotComponent;
        if (windows)
        {
            std::u32string component;
            for (auto i = start; i < end; ++i)
                component.push_back(static_cast<char32_t>(code(s[i])));
            if (component.find(U':') != std::u32string::npos)
                return PathProblem::StreamOrColon;
            if (component.find_first_of(U"<>\"|?*") != std::u32string::npos)
                return PathProblem::InvalidCharacter;
            if (component.back() == U'.' || component.back() == U' ')
                return PathProblem::TrailingDotOrSpace;
            if (isReservedWindowsName(component))
                return PathProblem::ReservedName;
        }
        if (end == s.size())
            return PathProblem::None;
        start = end + 1;
    }
}

/** UTF-8 to code points; an invalid or truncated sequence gives U+FFFD per byte, never eats ASCII. */
std::u32string decodeUtf8(std::string_view text)
{
    std::u32string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();)
    {
        const auto lead = static_cast<unsigned char>(text[i]);
        if (lead < 0x80)
        {
            out.push_back(lead);
            ++i;
            continue;
        }
        std::size_t length = 0;
        char32_t value = 0;
        if (lead >= 0xC2 && lead <= 0xDF)
        {
            length = 2;
            value = lead & 0x1Fu;
        }
        else if (lead >= 0xE0 && lead <= 0xEF)
        {
            length = 3;
            value = lead & 0x0Fu;
        }
        else if (lead >= 0xF0 && lead <= 0xF4)
        {
            length = 4;
            value = lead & 0x07u;
        }
        bool valid = length != 0 && i + length <= text.size();
        for (std::size_t k = 1; valid && k < length; ++k)
        {
            const auto next = static_cast<unsigned char>(text[i + k]);
            valid = (next & 0xC0u) == 0x80u;
            value = (value << 6) | (next & 0x3Fu);
        }
        if (valid && ((length == 3 && value < 0x800) || (length == 4 && (value < 0x10000 || value > 0x10FFFF))
                      || (value >= 0xD800 && value <= 0xDFFF)))
            valid = false;
        out.push_back(valid ? value : static_cast<char32_t>(0xFFFD));
        i += valid ? length : 1;
    }
    return out;
}

#if defined(_WIN32)
/** UTF-16 to code points; a lone surrogate stays as it is (the rules only look at ASCII). */
std::u32string decodeUtf16(std::wstring_view text)
{
    std::u32string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        const char32_t unit = text[i];
        if (unit >= 0xD800 && unit <= 0xDBFF && i + 1 < text.size() && text[i + 1] >= 0xDC00 && text[i + 1] <= 0xDFFF)
        {
            out.push_back(0x10000 + ((unit - 0xD800) << 10) + (static_cast<char32_t>(text[i + 1]) - 0xDC00));
            ++i;
        }
        else
            out.push_back(unit);
    }
    return out;
}
#endif

#if defined(_WIN32)
class Handle
{
public:
    explicit Handle(HANDLE handle) noexcept : handle_(handle) {}
    ~Handle()
    {
        if (valid())
            CloseHandle(handle_);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;

    bool valid() const noexcept { return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr; }
    HANDLE get() const noexcept { return handle_; }

private:
    HANDLE handle_;
};

/**
 * SEM_FAILCRITICALERRORS for the file system check of the current thread (P3-16, N4): an empty
 * removable drive or a card reader without media then fails the call instead of showing the system
 * dialog "There is no disk in the drive" (and blocking a headless run on it). Thread-local, unlike
 * SetErrorMode: other threads of the host (a DAW) keep their error mode; the previous mode is
 * restored, also when the check throws.
 */
class FailCriticalErrorsScope
{
public:
    FailCriticalErrorsScope() noexcept : previous_(GetThreadErrorMode())
    {
        SetThreadErrorMode(previous_ | SEM_FAILCRITICALERRORS, nullptr);
    }
    ~FailCriticalErrorsScope() { SetThreadErrorMode(previous_, nullptr); }
    FailCriticalErrorsScope(const FailCriticalErrorsScope&) = delete;
    FailCriticalErrorsScope& operator=(const FailCriticalErrorsScope&) = delete;

private:
    DWORD previous_;
};

bool startsWithNoCase(std::wstring_view text, std::wstring_view prefix) noexcept
{
    if (text.size() < prefix.size())
        return false;
    for (std::size_t i = 0; i < prefix.size(); ++i)
        if (asciiUpper(text[i]) != asciiUpper(prefix[i]))
            return false;
    return true;
}

std::wstring withoutTrailingSeparators(std::wstring path)
{
    while (!path.empty() && (path.back() == L'\\' || path.back() == L'/'))
        path.pop_back();
    return path;
}

bool isLocalDriveType(UINT type) noexcept
{
    return type == DRIVE_FIXED || type == DRIVE_REMOVABLE || type == DRIVE_CDROM || type == DRIVE_RAMDISK;
}

/**
 * Classifies the drive of a path from its DOS device target, which is a lookup in the object
 * manager and never touches a file system: a SUBST/DefineDosDevice target is returned in
 * `substitute` (checked by the caller), a redirector is a network drive. Only a drive that is none
 * of these is asked GetDriveType (local volumes answer without network).
 */
PathProblem classifyDrive(wchar_t letter, std::wstring& substitute)
{
    const wchar_t device[3] = { letter, L':', L'\0' };
    std::vector<wchar_t> target(4096, L'\0');
    if (QueryDosDeviceW(device, target.data(), static_cast<DWORD>(target.size())) == 0)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? PathProblem::Missing : PathProblem::Inaccessible;
    const std::wstring name(target.data()); // the first (active) target
    if (startsWithNoCase(name, L"\\??\\"))
    {
        const auto rest = name.substr(4);
        if (startsWithNoCase(rest, L"UNC\\"))
            return PathProblem::NetworkDrive; // e.g. DefineDosDevice(X:, \\server\share)
        substitute = rest;
        return PathProblem::None;
    }
    // Redirector mappings look like \Device\LanmanRedirector\;Z:0000000000012345\server\share.
    if (name.find(L"\\;") != std::wstring::npos)
        return PathProblem::NetworkDrive;
    for (const std::wstring_view redirector :
         { L"\\Device\\LanmanRedirector", L"\\Device\\Mup", L"\\Device\\WebDavRedirector", L"\\Device\\RdpDr",
           L"\\Device\\P9Rdr", L"\\Device\\VBoxMiniRdr", L"\\Device\\WinDfs", L"\\Device\\NfsRdr" })
        if (startsWithNoCase(name, redirector) && (name.size() == redirector.size() || name[redirector.size()] == L'\\'))
            return PathProblem::NetworkDrive;
    const wchar_t root[4] = { letter, L':', L'\\', L'\0' };
    const UINT type = GetDriveTypeW(root);
    if (type == DRIVE_REMOTE)
        return PathProblem::NetworkDrive;
    if (type == DRIVE_NO_ROOT_DIR)
        return PathProblem::Missing;
    return isLocalDriveType(type) ? PathProblem::None : PathProblem::Inaccessible;
}

struct LinkTarget
{
    std::wstring path;        ///< the target as a DOS path, without trailing separators
    bool localVolume = false; ///< a local volume mounted in a folder (walk on through it)
};

/**
 * Reads the target of a junction or symlink from its reparse data (the handle was opened with
 * FILE_FLAG_OPEN_REPARSE_POINT, so nothing behind the link is touched).
 */
PathProblem readLinkTarget(HANDLE handle, DWORD tag, const std::wstring& linkPath, LinkTarget& out)
{
    if (tag != IO_REPARSE_TAG_MOUNT_POINT && tag != IO_REPARSE_TAG_SYMLINK)
        return PathProblem::UnknownLink;
    std::vector<unsigned char> buffer(16 * 1024, 0); // MAXIMUM_REPARSE_DATA_BUFFER_SIZE
    DWORD bytes = 0;
    if (DeviceIoControl(handle, FSCTL_GET_REPARSE_POINT, nullptr, 0, buffer.data(),
                        static_cast<DWORD>(buffer.size()), &bytes, nullptr)
        == 0)
        return PathProblem::Inaccessible;

    // REPARSE_DATA_BUFFER (ntifs.h, not in the user-mode SDK): tag (4), data length (2), reserved
    // (2), substitute name offset and length, print name offset and length (2 each), for symlinks
    // flags (4), then the path buffer. Offsets count bytes from the start of the path buffer.
    const bool symlink = tag == IO_REPARSE_TAG_SYMLINK;
    const std::size_t pathBuffer = symlink ? 20 : 16;
    if (bytes < pathBuffer)
        return PathProblem::Inaccessible;
    std::uint32_t readTag = 0;
    std::uint16_t substituteOffset = 0;
    std::uint16_t substituteLength = 0;
    std::uint32_t flags = 0;
    std::memcpy(&readTag, buffer.data(), sizeof(readTag));
    std::memcpy(&substituteOffset, buffer.data() + 8, sizeof(substituteOffset));
    std::memcpy(&substituteLength, buffer.data() + 10, sizeof(substituteLength));
    if (symlink)
        std::memcpy(&flags, buffer.data() + 16, sizeof(flags));
    if (readTag != tag || substituteLength % 2 != 0
        || pathBuffer + substituteOffset + substituteLength > static_cast<std::size_t>(bytes))
        return PathProblem::Inaccessible;
    std::wstring name(substituteLength / 2, L'\0');
    std::memcpy(name.data(), buffer.data() + pathBuffer + substituteOffset, substituteLength);
    if (name.empty() || name.find(L'\0') != std::wstring::npos)
        return PathProblem::LinkOutside;

    constexpr std::uint32_t kSymlinkRelative = 1; // SYMLINK_FLAG_RELATIVE
    if (symlink && (flags & kSymlinkRelative) != 0)
    {
        // Relative to the folder of the link, or to the root of its drive for "\x".
        std::wstring joined;
        if (name.front() == L'\\' || name.front() == L'/')
            joined = linkPath.substr(0, 2) + name;
        else
            joined = linkPath.substr(0, linkPath.find_last_of(L"\\/")) + L"\\" + name;
        out.path = withoutTrailingSeparators(std::filesystem::path(joined).lexically_normal().wstring());
        return PathProblem::None;
    }

    // Absolute targets are NT paths: \??\C:\x, \??\UNC\server\share, \??\Volume{guid}\.
    if (!startsWithNoCase(name, L"\\??\\") && !startsWithNoCase(name, L"\\\\?\\"))
        return PathProblem::LinkOutside; // \Device\... or anything else: not a local DOS path
    name.erase(0, 4);
    if (startsWithNoCase(name, L"UNC\\"))
        return PathProblem::LinkOutside;
    if (startsWithNoCase(name, L"Volume{"))
    {
        // A volume mount point: volume GUIDs exist only for volumes of the local mount manager. Only
        // the root of a volume (mounted in a folder) is accepted, and only if it is local.
        const auto close = name.find(L'}');
        if (tag != IO_REPARSE_TAG_MOUNT_POINT || close == std::wstring::npos || close + 2 != name.size()
            || name[close + 1] != L'\\')
            return PathProblem::LinkOutside;
        const std::wstring root = L"\\\\?\\" + name;
        if (!isLocalDriveType(GetDriveTypeW(root.c_str())))
            return PathProblem::LinkOutside;
        out.localVolume = true;
        return PathProblem::None;
    }
    out.path = withoutTrailingSeparators(name);
    return PathProblem::None;
}

PathProblem checkWindowsPath(const std::wstring& path, int& links);

/** Checks the target of a link (or SUBST drive) with all rules; it must be a local path again. */
PathProblem followLink(const std::wstring& target, int& links)
{
    if (++links > kMaxPathLinks)
        return PathProblem::TooManyLinks;
    if (lexicalProblem(decodeUtf16(target), PathStyle::Windows) != PathProblem::None)
        return PathProblem::LinkOutside;
    return checkWindowsPath(target, links);
}

/** The file system rules for a lexically valid Windows path "X:\...". */
PathProblem checkWindowsPath(const std::wstring& path, int& links)
{
    std::wstring substitute;
    if (const auto drive = classifyDrive(static_cast<wchar_t>(asciiUpper(path[0])), substitute);
        drive != PathProblem::None)
        return drive;
    if (!substitute.empty())
        return followLink(withoutTrailingSeparators(substitute) + path.substr(2), links);

    std::size_t from = 3;
    for (;;)
    {
        const auto next = path.find_first_of(L"\\/", from);
        const bool last = next == std::wstring::npos;
        const std::wstring prefix = path.substr(0, last ? path.size() : next);
        const std::wstring rest = last ? std::wstring() : path.substr(next); // starts with a separator

        // The component itself, never what a link points to.
        const Handle handle(CreateFileW(prefix.c_str(), FILE_READ_ATTRIBUTES,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        if (!handle.valid())
        {
            const DWORD error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? PathProblem::Missing
                                                                                  : PathProblem::Inaccessible;
        }
        if (GetFileType(handle.get()) != FILE_TYPE_DISK)
            return PathProblem::NotRegularFile;
        FILE_ATTRIBUTE_TAG_INFO info {};
        if (GetFileInformationByHandleEx(handle.get(), FileAttributeTagInfo, &info, sizeof(info)) == 0)
            return PathProblem::Inaccessible;

        // Name surrogates (junctions, symlinks, ...) lead elsewhere; other reparse points (cloud
        // placeholders, deduplication, WOF compression) are the file itself.
        if ((info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 && IsReparseTagNameSurrogate(info.ReparseTag))
        {
            LinkTarget target;
            if (const auto problem = readLinkTarget(handle.get(), info.ReparseTag, prefix, target);
                problem != PathProblem::None)
                return problem;
            if (!target.localVolume)
                return followLink(target.path + rest, links);
        }
        const bool folder = (info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (last)
            return folder ? PathProblem::NotRegularFile : PathProblem::None;
        if (!folder)
            return PathProblem::NotRegularFile;
        from = next + 1;
    }
}

#else // POSIX

struct Mount
{
    std::string point;
    bool local = false;
};

    #if defined(__APPLE__)
/** The cached mount table (MNT_NOWAIT never asks a file system, also not a network one). */
std::optional<std::vector<Mount>> readMounts()
{
    struct statfs* entries = nullptr;
    const int count = getmntinfo(&entries, MNT_NOWAIT);
    if (count <= 0 || entries == nullptr)
        return std::nullopt;
    std::vector<Mount> mounts;
    for (int i = 0; i < count; ++i)
        mounts.push_back({ std::string(entries[i].f_mntonname), (entries[i].f_flags & MNT_LOCAL) != 0 });
    return mounts;
}
    #elif defined(__linux__)
/** Undoes the octal escapes of /proc/self/mountinfo (\040 for a space, ...). */
std::string unescapeMountField(const std::string& field)
{
    std::string out;
    for (std::size_t i = 0; i < field.size(); ++i)
    {
        const auto octal = [&](std::size_t at) { return at < field.size() && field[at] >= '0' && field[at] <= '7'; };
        if (field[i] == '\\' && octal(i + 1) && octal(i + 2) && octal(i + 3))
        {
            out.push_back(static_cast<char>((field[i + 1] - '0') * 64 + (field[i + 2] - '0') * 8 + (field[i + 3] - '0')));
            i += 3;
        }
        else
            out.push_back(field[i]);
    }
    return out;
}

/** Network and cluster file systems, automounts and FUSE without a block device are not local. */
bool isNonLocalType(const std::string& type)
{
    for (const char* name : { "nfs", "nfs4", "cifs", "smb3", "smbfs", "ncpfs", "ncp", "afs", "coda", "9p", "ceph",
                              "glusterfs", "lustre", "davfs", "sshfs", "autofs", "gpfs", "beegfs", "orangefs", "pvfs2" })
        if (type == name)
            return true;
    return type == "fuse" || type.rfind("fuse.", 0) == 0; // "fuseblk" (e.g. ntfs-3g) is a local disk
}

/** The mount table of this process from /proc/self/mountinfo (no file system is asked). */
std::optional<std::vector<Mount>> readMounts()
{
    std::ifstream in("/proc/self/mountinfo");
    if (!in)
        return std::nullopt;
    std::vector<Mount> mounts;
    std::string line;
    while (std::getline(in, line))
    {
        // id parent major:minor root mount-point options [optional fields] - type source options
        std::istringstream fields(line);
        std::string id, parent, device, root, point, token, type;
        if (!(fields >> id >> parent >> device >> root >> point))
            continue;
        bool separator = false;
        while (fields >> token)
            if (token == "-")
            {
                separator = true;
                break;
            }
        if (!separator || !(fields >> type))
            continue;
        mounts.push_back({ unescapeMountField(point), !isNonLocalType(type) });
    }
    if (mounts.empty())
        return std::nullopt;
    return mounts;
}
    #else
std::optional<std::vector<Mount>> readMounts()
{
    return std::nullopt; // no known way to tell local mounts apart: nothing is allowed
}
    #endif

/** Whether the mount that holds `path` (longest matching mount point, the top one if stacked) is local. */
bool onLocalMount(const std::string& path, const std::vector<Mount>& mounts)
{
    const Mount* best = nullptr;
    for (const auto& mount : mounts)
    {
        const auto& point = mount.point;
        const bool holds = point == "/" || path == point
                           || (path.size() > point.size() && path.compare(0, point.size(), point) == 0
                               && path[point.size()] == '/');
        if (holds && (best == nullptr || point.size() >= best->point.size()))
            best = &mount;
    }
    return best != nullptr && best->local;
}

/** The file system rules for a lexically valid POSIX path "/...". */
PathProblem checkPosixPath(const std::string& path, const std::vector<Mount>& mounts, int& links)
{
    std::size_t from = 1;
    for (;;)
    {
        const auto next = path.find('/', from);
        const bool last = next == std::string::npos;
        const std::string prefix = path.substr(0, last ? path.size() : next);
        const std::string rest = last ? std::string() : path.substr(next); // starts with '/'

        // The mount first: lstat on a network file system would already ask its server.
        if (!onLocalMount(prefix, mounts))
            return PathProblem::NetworkFileSystem;
        struct stat info {};
        if (::lstat(prefix.c_str(), &info) != 0)
            return errno == ENOENT || errno == ENOTDIR ? PathProblem::Missing : PathProblem::Inaccessible;
        if (S_ISLNK(info.st_mode))
        {
            if (++links > kMaxPathLinks)
                return PathProblem::TooManyLinks;
            std::vector<char> buffer(kMaxPosixPathBytes + 2, '\0');
            const auto length = ::readlink(prefix.c_str(), buffer.data(), buffer.size());
            if (length < 0)
                return PathProblem::Inaccessible;
            if (length == 0 || static_cast<std::size_t>(length) >= buffer.size())
                return PathProblem::LinkOutside;
            const std::string target(buffer.data(), static_cast<std::size_t>(length));
            const std::string joined = target.front() == '/' ? target : prefix.substr(0, prefix.rfind('/')) + "/" + target;
            std::string normal = std::filesystem::path(joined).lexically_normal().string();
            while (normal.size() > 1 && normal.back() == '/')
                normal.pop_back();
            const std::string resolved = normal == "/" ? rest : normal + rest;
            if (lexicalProblem(resolved, PathStyle::Posix) != PathProblem::None)
                return PathProblem::LinkOutside;
            return checkPosixPath(resolved, mounts, links);
        }
        if (last)
            return S_ISREG(info.st_mode) ? PathProblem::None : PathProblem::NotRegularFile;
        if (!S_ISDIR(info.st_mode))
            return PathProblem::NotRegularFile;
        from = next + 1;
    }
}
#endif
} // namespace

PathStyle nativePathStyle() noexcept
{
#if defined(_WIN32)
    return PathStyle::Windows;
#else
    return PathStyle::Posix;
#endif
}

const char* describe(PathProblem problem) noexcept
{
    switch (problem)
    {
        case PathProblem::None: return "the path is allowed";
        case PathProblem::Empty: return "the path is empty";
        case PathProblem::TooLong: return "the path is too long";
        case PathProblem::InvalidCharacter: return "the path contains a character that is not allowed";
        case PathProblem::NotAbsolute: return "the path is not a local absolute path";
        case PathProblem::NetworkPath: return "the path is a network (UNC) path";
        case PathProblem::DevicePath: return "the path uses a device or object namespace prefix";
        case PathProblem::DotComponent: return "the path contains a '.' or '..' component";
        case PathProblem::EmptyComponent: return "the path contains an empty component";
        case PathProblem::StreamOrColon: return "the path names an alternate data stream";
        case PathProblem::ReservedName: return "the path contains a reserved device name";
        case PathProblem::TrailingDotOrSpace: return "a component of the path ends with a dot or a space";
        case PathProblem::Missing: return "the file or a folder of its path does not exist";
        case PathProblem::NetworkDrive: return "the path is on a network drive";
        case PathProblem::LinkOutside: return "the path contains a link that leads outside local paths";
        case PathProblem::TooManyLinks: return "the path contains too many links";
        case PathProblem::UnknownLink: return "the path contains an unsupported kind of link";
        case PathProblem::NotRegularFile: return "the path does not name a regular file";
        case PathProblem::NetworkFileSystem: return "the path is on a network or non-local file system";
        case PathProblem::Inaccessible: return "the file system cannot be inspected";
    }
    return "the path is not allowed";
}

std::filesystem::path pathFromUtf8(std::string_view utf8)
{
#if defined(_WIN32)
    std::wstring wide;
    wide.reserve(utf8.size());
    for (char32_t c : decodeUtf8(utf8))
    {
        if (c < 0x10000)
            wide.push_back(static_cast<wchar_t>(c));
        else
        {
            c -= 0x10000;
            wide.push_back(static_cast<wchar_t>(0xD800 + (c >> 10)));
            wide.push_back(static_cast<wchar_t>(0xDC00 + (c & 0x3FF)));
        }
    }
    return std::filesystem::path(std::move(wide));
#else
    return std::filesystem::path(std::string(utf8));
#endif
}

std::string utf8FromPath(const std::filesystem::path& path)
{
#if defined(_WIN32)
    std::string out;
    out.reserve(path.native().size());
    for (char32_t c : decodeUtf16(path.native()))
    {
        if (c >= 0xD800 && c <= 0xDFFF)
            c = 0xFFFD; // a lone surrogate has no UTF-8 form
        if (c < 0x80)
            out.push_back(static_cast<char>(c));
        else if (c < 0x800)
        {
            out.push_back(static_cast<char>(0xC0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
        else if (c < 0x10000)
        {
            out.push_back(static_cast<char>(0xE0 | (c >> 12)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
        else
        {
            out.push_back(static_cast<char>(0xF0 | (c >> 18)));
            out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    return out;
#else
    return path.native();
#endif
}

PathProblem lexicalPathProblem(std::string_view utf8, PathStyle style)
{
    if (style == PathStyle::Windows)
        return lexicalProblem(decodeUtf8(utf8), style);
    return lexicalProblem(std::string(utf8), style);
}

PathCheck checkForeignFilePath(const std::filesystem::path& path) noexcept
{
    PathCheck result;
    try
    {
        int links = 0;
#if defined(_WIN32)
        const std::wstring& wide = path.native();
        result.problem = lexicalProblem(decodeUtf16(wide), PathStyle::Windows);
        if (result.problem != PathProblem::None)
            return result;
        const FailCriticalErrorsScope noDiskDialogs;
        result.problem = checkWindowsPath(wide, links);
#else
        const std::string& bytes = path.native();
        result.problem = lexicalProblem(bytes, PathStyle::Posix);
        if (result.problem != PathProblem::None)
            return result;
        const auto mounts = readMounts();
        if (!mounts)
        {
            result.problem = PathProblem::Inaccessible;
            return result;
        }
        result.problem = checkPosixPath(bytes, *mounts, links);
#endif
        if (result.allowed())
            result.path = path;
    }
    catch (...)
    {
        result.problem = PathProblem::Inaccessible; // e.g. out of memory: never open
        result.path.clear();
    }
    return result;
}
} // namespace nowave
