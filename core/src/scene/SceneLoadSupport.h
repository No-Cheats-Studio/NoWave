// Internal helpers of the scene loaders (P4-02): reading a file with a byte limit, an istream over a
// buffer read that way, and the numbers in the limit messages.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <streambuf>
#include <string>
#include <system_error>

namespace nowave::detail
{
enum class FileRead
{
    Ok,
    Missing,
    CannotOpen,
    TooLarge,
};

/**
 * Reads the whole file into `bytes` if it has at most `maxBytes` bytes. A larger file is refused by
 * its size before anything is read and, should it grow meanwhile, as soon as more than `maxBytes`
 * bytes have been read; `bytes` is empty then. The path is opened as it is (MSVC: the wide API).
 */
inline FileRead readFileLimited(const std::filesystem::path& path, std::uintmax_t maxBytes, std::string& bytes)
{
    std::string().swap(bytes);
    std::error_code error;
    if (!std::filesystem::exists(path, error))
        return FileRead::Missing;

    const auto size = std::filesystem::file_size(path, error); // fails for a folder or a device
    const bool sizeKnown = !error;
    if (sizeKnown && size > maxBytes)
        return FileRead::TooLarge;

    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        return FileRead::CannotOpen;
    if (sizeKnown && size <= bytes.max_size())
        bytes.reserve(static_cast<std::size_t>(size)); // exact for an unchanged file: no regrowth copy

    std::string chunk(64 * 1024, '\0'); // on the heap: hosts may call with a small thread stack
    for (;;)
    {
        stream.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const auto got = static_cast<std::size_t>(stream.gcount());
        if (got > maxBytes - bytes.size()) // bytes.size() <= maxBytes holds here
        {
            std::string().swap(bytes);
            return FileRead::TooLarge;
        }
        bytes.append(chunk.data(), got);
        if (got < chunk.size())
            break;
    }
    if (stream.bad())
    {
        std::string().swap(bytes);
        return FileRead::CannotOpen;
    }
    return FileRead::Ok;
}

/** An input stream buffer over bytes that outlive it (no copy). */
class MemoryStreamBuffer final : public std::streambuf
{
public:
    explicit MemoryStreamBuffer(std::string& bytes)
    {
        char* const begin = bytes.data();
        setg(begin, begin, begin + bytes.size());
    }
};

/** "64 MiB", "4 KiB", "1 GiB" or "100 bytes": the largest binary unit that divides `bytes`. */
inline std::string describeBytes(std::uintmax_t bytes)
{
    constexpr std::uintmax_t kKiB = 1024;
    if (bytes >= kKiB * kKiB * kKiB && bytes % (kKiB * kKiB * kKiB) == 0)
        return std::to_string(bytes / (kKiB * kKiB * kKiB)) + " GiB";
    if (bytes >= kKiB * kKiB && bytes % (kKiB * kKiB) == 0)
        return std::to_string(bytes / (kKiB * kKiB)) + " MiB";
    if (bytes >= kKiB && bytes % kKiB == 0)
        return std::to_string(bytes / kKiB) + " KiB";
    return std::to_string(bytes) + (bytes == 1 ? " byte" : " bytes");
}

/** "1,000,000": digits in groups of three. */
inline std::string describeCount(std::uintmax_t count)
{
    const auto digits = std::to_string(count);
    std::string text;
    for (std::size_t i = 0; i < digits.size(); ++i)
    {
        if (i > 0 && (digits.size() - i) % 3 == 0)
            text += ',';
        text += digits[i];
    }
    return text;
}
} // namespace nowave::detail
