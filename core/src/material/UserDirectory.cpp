// File system helpers of the material library (P2-02): default user folder (decision E4),
// bounded listing and reading without following links, atomic writing. See UserDirectory.h.
#include "material/UserDirectory.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <new>
#include <random>
#include <system_error>
#include <utility>

#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #include <knownfolders.h>
    #include <shlobj.h>
#else
    #include <cerrno>
    #include <cstring>
    #include <fcntl.h>
    #include <sys/stat.h>
    #include <unistd.h>
#endif

namespace nowave::user_directory
{
namespace fs = std::filesystem;

namespace
{
constexpr std::size_t kReadChunkBytes = 64 * 1024;
constexpr int kTempNameAttempts = 8;

Diagnostic ioError(std::string message)
{
    return Diagnostic::error("io_error", "", std::move(message));
}

/** A random 16-digit hex suffix for temp files. */
std::string randomSuffix()
{
    static constexpr std::string_view kHex = "0123456789abcdef";
    std::random_device device;
    const uint64_t value = (static_cast<uint64_t>(device()) << 32) ^ static_cast<uint64_t>(device());
    std::string suffix(16, '0');
    for (std::size_t i = 0; i < suffix.size(); ++i)
        suffix[i] = kHex[(value >> (4 * i)) & 0xFu];
    return suffix;
}

fs::path tempPathFor(const fs::path& file)
{
    fs::path temp = file;
    temp += ".tmp-" + randomSuffix();
    return temp;
}

EntryKind kindOf(fs::file_type type) noexcept
{
    switch (type)
    {
        case fs::file_type::regular: return EntryKind::RegularFile;
        case fs::file_type::directory: return EntryKind::Directory;
        case fs::file_type::symlink: return EntryKind::Symlink;
        default: break;
    }
#ifdef _MSC_VER
    if (type == fs::file_type::junction) // MSVC extension: NTFS mount points / junctions
        return EntryKind::Symlink;
#endif
    return EntryKind::Other;
}

#ifdef _WIN32
std::string lastErrorText(DWORD error)
{
    return std::system_category().message(static_cast<int>(error));
}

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
    /** Closes now; false if CloseHandle failed. */
    bool close() noexcept
    {
        const bool closed = !valid() || CloseHandle(handle_) != 0;
        handle_ = INVALID_HANDLE_VALUE;
        return closed;
    }

private:
    HANDLE handle_;
};

std::optional<fs::path> environmentPath(const wchar_t* name)
{
    // GetEnvironmentVariableW, not _wgetenv: the CRT copy misses SetEnvironmentVariableW changes.
    const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed <= 1)
        return std::nullopt; // not set or empty
    std::wstring value(needed, L'\0');
    const DWORD written = GetEnvironmentVariableW(name, value.data(), needed);
    if (written == 0 || written >= needed)
        return std::nullopt;
    value.resize(written);
    return fs::path(value);
}
#else
std::optional<fs::path> environmentPath(const char* name)
{
    const char* value = std::getenv(name);
    if (value == nullptr || *value == '\0')
        return std::nullopt;
    return fs::path(value);
}

std::string errnoText(int error)
{
    return std::generic_category().message(error);
}

class FileDescriptor
{
public:
    explicit FileDescriptor(int fd) noexcept : fd_(fd) {}
    ~FileDescriptor()
    {
        if (fd_ >= 0)
            ::close(fd_);
    }
    FileDescriptor(const FileDescriptor&) = delete;
    FileDescriptor& operator=(const FileDescriptor&) = delete;

    int get() const noexcept { return fd_; }
    bool close() noexcept
    {
        const bool closed = fd_ < 0 || ::close(fd_) == 0;
        fd_ = -1;
        return closed;
    }

private:
    int fd_;
};
#endif
} // namespace

// ---------------------------------------------------------------------------------- folders
std::optional<fs::path> defaultMaterialDirectory()
{
#ifdef _WIN32
    if (std::optional<fs::path> base = environmentPath(L"NOWAVE_USER_DATA_DIR"))
        return *base / "materials";
    PWSTR folder = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DEFAULT, nullptr, &folder);
    if (FAILED(result) || folder == nullptr)
    {
        CoTaskMemFree(folder);
        return std::nullopt;
    }
    fs::path base;
    try
    {
        base = fs::path(folder);
    }
    catch (...)
    {
        CoTaskMemFree(folder);
        throw;
    }
    CoTaskMemFree(folder);
    return base / "NoWave" / "materials";
#else
    if (std::optional<fs::path> base = environmentPath(kUserDataDirEnvironmentVariable))
        return *base / "materials";
    const std::optional<fs::path> home = environmentPath("HOME");
    #ifdef __APPLE__
    if (!home)
        return std::nullopt;
    return *home / "Library" / "Application Support" / "NoWave" / "materials";
    #else
    if (const std::optional<fs::path> xdg = environmentPath("XDG_DATA_HOME"); xdg && xdg->is_absolute())
        return *xdg / "nowave" / "materials";
    if (!home)
        return std::nullopt;
    return *home / ".local" / "share" / "nowave" / "materials";
    #endif
#endif
}

Result<DirectoryListing> listDirectory(const fs::path& directory, std::size_t maxEntries)
{
    Result<DirectoryListing> result;
    std::error_code error;
    const fs::file_status status = fs::status(directory, error); // the folder itself may be a link
    if (status.type() == fs::file_type::not_found)
    {
        result.value = DirectoryListing {};
        result.diagnostics.push_back(
            Diagnostic::warning("directory_missing", "", pathText(directory) + " does not exist (nothing loaded)"));
        return result;
    }
    if (error)
        return Result<DirectoryListing>::failure(
            ioError("cannot inspect " + pathText(directory) + ": " + error.message()));
    if (status.type() != fs::file_type::directory)
        return Result<DirectoryListing>::failure(
            Diagnostic::error("not_a_directory", "", pathText(directory) + " is not a folder"));

    DirectoryListing listing;
    fs::directory_iterator it(directory, fs::directory_options::none, error);
    const fs::directory_iterator end;
    while (!error && it != end)
    {
        if (listing.entries.size() >= maxEntries)
        {
            listing.truncated = true;
            break;
        }
        // symlink_status: a link is reported as a link, never as its target.
        const fs::file_status entryStatus = it->symlink_status(error);
        if (error)
            break;
        listing.entries.push_back({ it->path(), kindOf(entryStatus.type()) });
        it.increment(error);
    }
    if (error)
        return Result<DirectoryListing>::failure(
            ioError("cannot list " + pathText(directory) + ": " + error.message()));

    std::sort(listing.entries.begin(), listing.entries.end(),
              [](const DirectoryEntry& a, const DirectoryEntry& b) { return a.path.filename() < b.path.filename(); });
    result.value = std::move(listing);
    return result;
}

bool hasJsonExtension(const fs::path& file)
{
    const fs::path::string_type name = file.filename().native();
    constexpr std::size_t kExtensionLength = 5; // ".json"
    if (name.size() <= kExtensionLength)
        return false; // no stem
    const auto* extension = name.data() + (name.size() - kExtensionLength);
    constexpr std::array<char, kExtensionLength> kLower { '.', 'j', 's', 'o', 'n' };
    for (std::size_t i = 0; i < kExtensionLength; ++i)
    {
        auto c = extension[i];
        if (c >= 'A' && c <= 'Z')
            c = static_cast<decltype(c)>(c - 'A' + 'a');
        if (c != static_cast<decltype(c)>(kLower[i]))
            return false;
    }
    return true;
}

// ---------------------------------------------------------------------------------- reading
Result<std::string> readRegularFile(const fs::path& file, std::size_t maxBytes)
{
    using TextResult = Result<std::string>;
    const auto notRegular = [&file]
    {
        return TextResult::failure(
            Diagnostic::error("not_regular_file", "", pathText(file) + " is not a regular file (links are not followed)"));
    };
    const auto tooLarge = [&file, maxBytes]
    {
        return TextResult::failure(Diagnostic::error(
            "too_large", "", pathText(file) + " is larger than " + std::to_string(maxBytes) + " bytes"));
    };

    std::string content;
#ifdef _WIN32
    // FILE_FLAG_OPEN_REPARSE_POINT opens a link itself instead of its target; BACKUP_SEMANTICS
    // allows opening a folder so that it is reported as "not_regular_file".
    Handle handle(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
                              nullptr));
    if (!handle.valid())
        return TextResult::failure(ioError("cannot open " + pathText(file) + ": " + lastErrorText(GetLastError())));
    FILE_ATTRIBUTE_TAG_INFO tagInfo {};
    if (GetFileInformationByHandleEx(handle.get(), FileAttributeTagInfo, &tagInfo, sizeof(tagInfo)) == 0)
        return TextResult::failure(ioError("cannot inspect " + pathText(file) + ": " + lastErrorText(GetLastError())));
    // Any reparse point (symlink, junction, cloud placeholder) and any folder is refused.
    if ((tagInfo.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0 ||
        GetFileType(handle.get()) != FILE_TYPE_DISK)
        return notRegular();
    LARGE_INTEGER size {};
    if (GetFileSizeEx(handle.get(), &size) == 0)
        return TextResult::failure(ioError("cannot inspect " + pathText(file) + ": " + lastErrorText(GetLastError())));
    if (size.QuadPart < 0 || static_cast<unsigned long long>(size.QuadPart) > maxBytes)
        return tooLarge();
    content.reserve(static_cast<std::size_t>(size.QuadPart));
    std::array<char, kReadChunkBytes> buffer {};
    for (;;)
    {
        DWORD read = 0;
        if (ReadFile(handle.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr) == 0)
            return TextResult::failure(ioError("cannot read " + pathText(file) + ": " + lastErrorText(GetLastError())));
        if (read == 0)
            break;
        if (content.size() + read > maxBytes)
            return tooLarge(); // grew while being read
        content.append(buffer.data(), read);
    }
#else
    // O_NOFOLLOW: a link as the last path component fails (ELOOP); O_NONBLOCK: a FIFO cannot block.
    FileDescriptor fd(::open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    if (fd.get() < 0)
    {
        const int error = errno;
        if (error == ELOOP)
            return notRegular();
        return TextResult::failure(ioError("cannot open " + pathText(file) + ": " + errnoText(error)));
    }
    struct stat info {};
    if (::fstat(fd.get(), &info) != 0)
        return TextResult::failure(ioError("cannot inspect " + pathText(file) + ": " + errnoText(errno)));
    if (!S_ISREG(info.st_mode))
        return notRegular();
    if (info.st_size < 0 || static_cast<unsigned long long>(info.st_size) > maxBytes)
        return tooLarge();
    content.reserve(static_cast<std::size_t>(info.st_size));
    std::array<char, kReadChunkBytes> buffer {};
    for (;;)
    {
        const ssize_t read = ::read(fd.get(), buffer.data(), buffer.size());
        if (read < 0)
        {
            if (errno == EINTR)
                continue;
            return TextResult::failure(ioError("cannot read " + pathText(file) + ": " + errnoText(errno)));
        }
        if (read == 0)
            break;
        if (content.size() + static_cast<std::size_t>(read) > maxBytes)
            return tooLarge();
        content.append(buffer.data(), static_cast<std::size_t>(read));
    }
#endif
    TextResult result;
    result.value = std::move(content);
    return result;
}

// ---------------------------------------------------------------------------------- writing
Result<fs::path> writeFileAtomic(const fs::path& file, std::string_view content, bool overwrite)
{
    using PathResult = Result<fs::path>;
    const auto fileExists = [&file]
    {
        return PathResult::failure(Diagnostic::error("file_exists", "", pathText(file) + " already exists"));
    };

    std::error_code error;
    if (!overwrite)
    {
        const fs::file_status existing = fs::symlink_status(file, error);
        if (existing.type() != fs::file_type::not_found && !error)
            return fileExists(); // early answer; the rename below decides atomically
    }

#ifdef _WIN32
    fs::path temp;
    HANDLE created = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < kTempNameAttempts && created == INVALID_HANDLE_VALUE; ++attempt)
    {
        temp = tempPathFor(file);
        created = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (created == INVALID_HANDLE_VALUE)
        {
            const DWORD failure = GetLastError();
            if (failure == ERROR_FILE_EXISTS || failure == ERROR_ALREADY_EXISTS)
                continue;
            return PathResult::failure(ioError("cannot create a temp file next to " + pathText(file) + ": " +
                                               lastErrorText(failure)));
        }
    }
    Handle handle(created);
    if (!handle.valid())
        return PathResult::failure(ioError("cannot create a unique temp file next to " + pathText(file)));

    const auto failAndRemove = [&temp, &handle](std::string message)
    {
        handle.close();
        DeleteFileW(temp.c_str());
        return PathResult::failure(ioError(std::move(message)));
    };
    std::size_t written = 0;
    while (written < content.size())
    {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(content.size() - written, 1u << 20));
        DWORD done = 0;
        if (WriteFile(handle.get(), content.data() + written, chunk, &done, nullptr) == 0 || done == 0)
            return failAndRemove("cannot write " + pathText(temp) + ": " + lastErrorText(GetLastError()));
        written += done;
    }
    if (FlushFileBuffers(handle.get()) == 0)
        return failAndRemove("cannot flush " + pathText(temp) + ": " + lastErrorText(GetLastError()));
    if (!handle.close())
        return failAndRemove("cannot close " + pathText(temp) + ": " + lastErrorText(GetLastError()));

    // Without MOVEFILE_REPLACE_EXISTING the rename fails if the target exists (also if it appeared
    // meanwhile); a link at the target is replaced itself, never followed.
    const DWORD flags = MOVEFILE_WRITE_THROUGH | (overwrite ? MOVEFILE_REPLACE_EXISTING : 0u);
    if (MoveFileExW(temp.c_str(), file.c_str(), flags) == 0)
    {
        const DWORD failure = GetLastError();
        DeleteFileW(temp.c_str());
        if (!overwrite && (failure == ERROR_ALREADY_EXISTS || failure == ERROR_FILE_EXISTS))
            return fileExists();
        return PathResult::failure(ioError("cannot rename the temp file to " + pathText(file) + ": " +
                                           lastErrorText(failure)));
    }
#else
    fs::path temp;
    int created = -1;
    for (int attempt = 0; attempt < kTempNameAttempts && created < 0; ++attempt)
    {
        temp = tempPathFor(file);
        created = ::open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
        if (created < 0)
        {
            const int failure = errno;
            if (failure == EEXIST)
                continue;
            return PathResult::failure(ioError("cannot create a temp file next to " + pathText(file) + ": " +
                                               errnoText(failure)));
        }
    }
    FileDescriptor fd(created);
    if (fd.get() < 0)
        return PathResult::failure(ioError("cannot create a unique temp file next to " + pathText(file)));

    const auto failAndRemove = [&temp, &fd](std::string message)
    {
        fd.close();
        ::unlink(temp.c_str());
        return PathResult::failure(ioError(std::move(message)));
    };
    std::size_t written = 0;
    while (written < content.size())
    {
        const ssize_t done = ::write(fd.get(), content.data() + written, content.size() - written);
        if (done < 0 && errno == EINTR)
            continue;
        if (done <= 0)
            return failAndRemove("cannot write " + pathText(temp) + ": " + errnoText(errno));
        written += static_cast<std::size_t>(done);
    }
    if (::fsync(fd.get()) != 0)
        return failAndRemove("cannot flush " + pathText(temp) + ": " + errnoText(errno));
    if (!fd.close())
        return failAndRemove("cannot close " + pathText(temp) + ": " + errnoText(errno));

    if (overwrite)
    {
        if (::rename(temp.c_str(), file.c_str()) != 0)
        {
            const int failure = errno;
            ::unlink(temp.c_str());
            return PathResult::failure(ioError("cannot rename the temp file to " + pathText(file) + ": " +
                                               errnoText(failure)));
        }
    }
    else
    {
        // link() fails with EEXIST if the target exists: an atomic "rename without replacing".
        if (::link(temp.c_str(), file.c_str()) != 0)
        {
            const int failure = errno;
            ::unlink(temp.c_str());
            if (failure == EEXIST)
                return fileExists();
            return PathResult::failure(ioError("cannot move the temp file to " + pathText(file) + ": " +
                                               errnoText(failure)));
        }
        ::unlink(temp.c_str());
    }
#endif
    PathResult result;
    result.value = file;
    return result;
}

std::string pathText(const fs::path& path)
{
    try
    {
        const std::u8string text = path.u8string();
        return std::string(text.begin(), text.end());
    }
    catch (const std::bad_alloc&)
    {
        throw;
    }
    catch (const std::exception&)
    {
        // Not convertible (e.g. an unpaired UTF-16 surrogate in a Windows file name).
        std::string text;
        for (const auto c : path.native())
            text += (c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '?';
        return text;
    }
}
} // namespace nowave::user_directory
