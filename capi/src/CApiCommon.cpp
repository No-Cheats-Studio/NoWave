// Shared helpers of the C API, see CApiCommon.h. Moved unchanged from nowave_c.cpp (P2-08).
#include "CApiCommon.h"

#include <cstring>
#include <stdexcept>

namespace nowave::capi
{
namespace
{
thread_local char tlsError[kErrorCapacity] = {};
thread_local int tlsInjectedException = 0;

struct InjectedNonStdException
{
};
} // namespace

const char* lastErrorMessage() noexcept
{
    return tlsError;
}

std::size_t utf8Prefix(std::string_view text, std::size_t capacity) noexcept
{
    if (text.size() <= capacity)
        return text.size();
    std::size_t n = capacity;
    while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0u) == 0x80u)
        --n; // text[n] continues a sequence that starts before n: cut before that sequence
    return n;
}

void copyText(char* destination, std::size_t size, std::string_view text) noexcept
{
    if (size == 0)
        return;
    const std::size_t n = utf8Prefix(text, size - 1);
    std::memcpy(destination, text.data(), n);
    destination[n] = '\0';
}

nw_result fail(nw_result code, std::initializer_list<std::string_view> parts) noexcept
{
    std::size_t used = 0;
    for (const std::string_view part : parts)
    {
        const std::size_t n = utf8Prefix(part, kErrorCapacity - 1 - used);
        std::memcpy(tlsError + used, part.data(), n);
        used += n;
        if (n < part.size())
            break;
    }
    tlsError[used] = '\0';
    return code;
}

nw_result invalid(const char* function, std::string_view message) noexcept
{
    return fail(NW_ERROR_INVALID_ARGUMENT, { function, ": ", message });
}

nw_result invalidState(const char* function, std::string_view message) noexcept
{
    return fail(NW_ERROR_INVALID_STATE, { function, ": ", message });
}

std::size_t boundedLength(const char* text, std::size_t limit) noexcept
{
    for (std::size_t i = 0; i < limit; ++i)
        if (text[i] == '\0')
            return i;
    return kNoTerminator;
}

void throwIfInjected()
{
    switch (tlsInjectedException)
    {
        case 1: throw std::runtime_error("injected test exception");
        case 2: throw std::bad_alloc();
        case 3: throw InjectedNonStdException {};
        default: break;
    }
}
} // namespace nowave::capi

namespace nowave::capi_testing
{
void setInjectedException(int kind) noexcept
{
    capi::tlsInjectedException = kind;
}
} // namespace nowave::capi_testing
